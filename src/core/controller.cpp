// SPDX-License-Identifier: MIT
#include <QApplication>
#include <QAbstractButton>
#include <QTimer>
#include <QMap>
#include <QSet>
#include <QMessageBox>
#include <QChildEvent>
#include <atomic>
#include "appeventhub.h"
#include "panesettings.h"
#include "windowintegration.h"
#include "controller.h"
#include "commandapi.h"
#include "scriptcommandfallback.h"
#include "layoutcommandgate.h"
#include <QThread>
#include "mainwindowplacement.h"
#include "sidebarfloatsession.h"
#include "mediastorageselector.h"
#include "mediaworkspaceheight.h"
#include "panedecoration.h"
#include "editviewers.h"
#include "pagescopes.h"
#include "colortoolselection.h"
#include "primariespickeractivation.h"
#include "pagelayoutmenu.h"
#include "pagefocus.h"
#include "gridreferenceevent.h"
#include "panegridreferences.h"
#include "layouttransition.h"
#include "layoutrestorepolicy.h"
#include "pagetransition.h"
#include "panepagecontext.h"

namespace {
std::atomic<int> resolveEdition{-1};
namespace Catalogue = Unbound::PaneCatalogue;
const auto mediaCloneName=QLatin1String("frameMediaPageCloneTool");
const auto mediaStorageName=QLatin1String("frameMediaPageMediaStorage");
bool preservesNativeLayout(const QString &name) {
    const auto pane=Catalogue::find(name);
    return pane && pane->preserveNativeLayout();
}
bool matchesNativeToggle(const QString &name,const QString &buttonName) {
    const auto pane=Catalogue::find(name);
    return pane && pane->toggleNames().contains(buttonName);
}
QString settingsKey(const QString &name) {
    const auto pane=Catalogue::find(name);
    return pane ? pane->settingsKey() : QString();
}
class Controller : public QObject
{
public:
    Controller() : QObject(qApp)
    {
        setObjectName(QStringLiteral("UnboundPaneController"));
        m_commandGate.pending=[this] {return commandWorkPending();};
        m_mainPlacement.error = [this](const QString &message) { settingsError(message); };
        m_mainPlacement.normalPlacementRestored=[this] { if(m_mediaHeight) m_mediaHeight->schedule(); };
        m_names = Catalogue::sidebarNames();
        // Resolve can restore ordinary docked choices itself. Only this pair
        // needs Unbound to replay it when Media's selectors become available.
        const auto storageKey=settingsKey(mediaStorageName), cloneKey=settingsKey(mediaCloneName);
        if(!m_settings.floating(storageKey) && !m_settings.floating(cloneKey)
            && m_settings.hasToggle(storageKey) && !m_settings.toggle(storageKey) && m_settings.toggle(cloneKey)) {
            m_pendingLayoutToggles.insert(mediaCloneName);
            m_pendingLayoutToggles.insert(mediaStorageName);
        }
        m_pageTransition.hasFloating=[this](const QString &page) {
            if(auto scopes=m_scopes.value(page); scopes && scopes->active())return true;
            if(page=="WStackPage_Conform" && m_viewers && m_viewers->hasFloating())return true;
            for(auto it=m_sessions.cbegin();it!=m_sessions.cend();++it)
                if(Unbound::PaneSettings::pageForPane(settingsKey(it.key()))==page && it.value()->active())return true;
            for(const auto &pane:Catalogue::panes())
                if(Catalogue::page(pane.page).objectName==page && m_settings.floating(pane.settingsKey()))return true;
            return false;
        };
        m_pageTransition.arrived=[this] {scheduleDiscovery();};
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { delete this; }, Qt::DirectConnection);
        m_events.subscribe(this,{Unbound::GridReferenceEvent::eventType(),QEvent::ApplicationDeactivate,
            QEvent::ChildAdded,QEvent::ChildPolished,QEvent::Show,QEvent::ParentChange,
            QEvent::LayoutRequest,QEvent::Hide});
        // One initial inventory. Later work is restricted to newly added
        // branches and the small set of supported panes/selectors we retain.
        for (auto window : QApplication::topLevelWidgets())
            if (window->objectName() == QLatin1String("UiMainWindow")) indexBranch(window);
        for(auto window:QApplication::topLevelWidgets())
            for(const auto &page:Catalogue::pages()) if(!page.auxiliaryWindow.isEmpty()) {
                if(window->objectName()==page.auxiliaryWindow)indexBranch(window);
                else if(auto auxiliary=window->findChild<QWidget *>(page.auxiliaryWindow))indexBranch(auxiliary);
            }
        discover();
        if(resolveEdition.load()==0) new Unbound::ScriptCommandFallback(this);
    }
    ~Controller() override
    {
        m_events.unsubscribe();
        if(m_mediaHeight) { m_mediaHeight->expand(); delete m_mediaHeight.data(); }
        endStorageCollapse();
        delete m_layoutMenu.data();
        delete m_colorTray.data();
        delete m_colorTools.data();
        qDeleteAll(m_scopes);
        m_scopes.clear();
        delete m_viewers.data();
        m_mainPlacement.flush();
        m_mainPlacement.error = {};
        m_mainSnap.setWindow(nullptr);
        m_windowGroup.setWindow(nullptr);
        m_pageFocus.attach(nullptr);
        m_pageTransition.attach(nullptr);
        qDeleteAll(m_decorations);
        m_decorations.clear();
        qDeleteAll(m_sessions);
        m_sessions.clear();
    }
    void executeCommand(const Unbound::CommandRequest &request) {
        if(!m_window || !Unbound::nativeApplicationActive() || QApplication::activeModalWidget()
            || QApplication::activePopupWidget() || m_window->isMinimized())return;
        const auto page=currentPage();
        bool supported=false;
        for(const auto &entry:Catalogue::pages())if(entry.objectName==page)supported=entry.supported;
        if(!supported)return;
        const QPointer<Controller> alive=this;
        int feedback=0; // -1: unavailable action, +1: saved
        bool admitted=false;
        const auto message=m_commandGate.run(m_window,[&]() -> QString {
            admitted=true;
            if(request.name=="layout.activate") {
                const auto item=m_settings.layoutAtSlot(page,request.slot);
                if(item.isEmpty()) {feedback=-1;return {};}
                bool applied=false;
                return recallLayout(page,item.value("id").toString(),applied);
            }
            if(request.name=="layout.dockAll")return dockAll(page);
            if(request.name=="layout.save") {
                const auto id=m_settings.activeLayout(page);
                if(id.isEmpty())return {};
                const auto error=updateSavedLayout(page,id);
                if(error.isEmpty())feedback=1;
                return error;
            }
            if(m_settings.layouts(page).size()>=5) {
                feedback=-1;
                return {};
            }
            QString name;
            const auto error=saveNewLayout(page,name);
            if(error.isEmpty())feedback=1;
            return error;
        });
        if(!alive)return;
        if(m_layoutMenu && m_layoutMenu->page()==page)m_layoutMenu->refreshDockingWarning();
        if(admitted && !message.isEmpty())error(message);
        if(feedback)commandFeedback(feedback>0);
    }
protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if(object==qApp && event->type()==Unbound::GridReferenceEvent::eventType()) {
            QList<QRect> areas;for(auto screen:QGuiApplication::screens())areas.append(screen->availableGeometry());
            static_cast<Unbound::GridReferenceEvent *>(event)->rectangles=Unbound::gridPageReferences(
                m_settings,currentPage(),areas,[this](const QJsonObject &saved) {
                    return Unbound::Platform::windowPlacementReference(m_window,saved);
                });
            return true;
        }
        const auto type=event->type();
        if((type==QEvent::ApplicationDeactivate && !Unbound::nativeApplicationActive())
            || ((type==QEvent::Show || type==QEvent::Hide)
                && (object==m_window || (object->isWidgetType()
                    && (m_pages.contains(static_cast<QWidget *>(object))
                        || !Catalogue::pageForRoot(object->objectName()).isEmpty())))))
            ++Unbound::commandContext();
        switch (type) {
        case QEvent::ChildAdded:
        case QEvent::ChildPolished:
            // ChildAdded can arrive before the child is a complete QWidget.
            // Inspect it only after construction, on this same GUI thread.
            if (object->isWidgetType()) queueBranch(static_cast<QChildEvent *>(event)->child());
            break;
        case QEvent::Show:
        case QEvent::ParentChange:
            if (object->isWidgetType()) {
                auto widget=static_cast<QWidget *>(object);
                const auto name=widget->objectName();
                if (!name.isEmpty()) {
                    if (name==QLatin1String("UiMainWindow") && widget!=m_window) queueBranch(widget);
                    else if (const auto auxiliary=Unbound::auxiliaryPanePage(widget);
                        auxiliary && name==auxiliary->auxiliaryWindow) queueBranch(widget);
                    else if (!Catalogue::pageForRoot(name).isEmpty())
                        { if (!m_pages.contains(widget)) queueBranch(widget); else scheduleDiscovery(); }
                    else if (m_names.contains(name) || name=="frameEditPageVideoPlayers" || name=="UiWaveformWindow") { indexWidget(widget); scheduleDiscovery(); }
                }
                if (!m_watchedToggles.isEmpty() && m_watchedToggles.contains(qobject_cast<QAbstractButton *>(widget))) scheduleDiscovery();
            }
            break;
        case QEvent::LayoutRequest:
            // A supported slot can acquire its layout/content after creation.
            if (const auto name=object->objectName(); !name.isEmpty() && m_names.contains(name)) scheduleDiscovery();
            break;
        case QEvent::Hide:
            if (object->isWidgetType() && static_cast<QWidget *>(object)->isModal()) scheduleDiscovery(); // Resume deferred restoration.
            break;
        default: break; // No work on paint, input, timer or playback events.
        }
        return false;
    }
private:
    bool commandWorkPending() const {
        const auto page=currentPage();
        for(const auto &name:m_initializingNative)
            if(Unbound::PaneSettings::pageForPane(settingsKey(name))==page)return true;
        // Discovery reconciles the latest intent on the GUI thread; it can safely
        // follow a new command. It is not an in-flight pane mutation.
        // Saved toggle intentions can await unavailable native controls indefinitely;
        // only queued work, not those dormant intentions, blocks new commands.
        for(auto work:Unbound::LayoutPendingWork::registry())if(work!=&m_discoveryWork && work->pending && work->scope) {
            auto scope=work->scope.data();
            if(scope==m_window || scope->isVisible())return true;
        }
        return false;
    }
    void commandFeedback(bool success) {
        // Action-scoped inventory only: inactive pages' buttons are hidden.
        // No timers, discovery scans or window activation between actions.
        for(auto widget:QApplication::allWidgets())
            if(auto button=dynamic_cast<Unbound::UndockButton *>(widget))
                button->pulseFeedback(success);
    }
    QString saveNewLayout(const QString &page,QString &name) {
        if(m_settings.layouts(page).size()>=5)return QStringLiteral("All layout slots are occupied");
        Unbound::PaneSettings::Batch batch(m_settings);
        const auto error=capturePage(page);
        if(!error.isEmpty()) return error;
        const auto saved=m_settings.saveLayout(page,name);
        if(!saved.isEmpty()) return saved;
        return batch.commit();
    }
    QString updateSavedLayout(const QString &page,const QString &id) {
        Unbound::PaneSettings::Batch batch(m_settings);
        const auto error=capturePage(page);
        if(!error.isEmpty()) return error;
        const auto updated=m_settings.updateLayout(page,id);
        if(!updated.isEmpty()) return updated;
        return batch.commit();
    }
    QWidget *panePage(QWidget *pane) const {return Unbound::panePageContext(pane,m_window);}
    QStackedWidget *pageStack() const {
        if(!m_window) return nullptr;
        if(m_pageStack && m_window->isAncestorOf(m_pageStack)) return m_pageStack;
        return m_window->findChild<QStackedWidget *>("widgetStack_Panel");
    }
    QString currentPage() const {
        if(!m_window) return {};
        if(auto stack=pageStack())
            if(auto page=stack->currentWidget()) return page->objectName();
        // Some supported fixtures/early native layouts have no page stack yet.
        const auto visiblePage=[this](QWidget *page) {
            return page && page->isVisible() && (m_window->isAncestorOf(page) || Unbound::auxiliaryPanePage(page));
        };
        for(auto page:m_pages) if(visiblePage(page)
            && Catalogue::pageForRoot(page->objectName())==page->objectName()) return page->objectName();
        for(auto page:m_pages) if(visiblePage(page)) {
            const auto key=Catalogue::pageForRoot(page->objectName());
            if(!key.isEmpty()) return key;
        }
        return {};
    }
    QString capturePage(const QString &page) {
        if(!m_settings.readError().isEmpty()) return m_settings.readError();
        if(currentPage()!=page) return QStringLiteral("Return to this page before saving its configuration.");
        m_lastSettingsError.clear();
        Unbound::PaneSettings::Batch batch(m_settings);
        m_mainPlacement.refresh(); m_mainPlacement.flush();
        if(page=="WStackPage_Conform" && m_viewers) m_viewers->flushGeometry();
        if(auto scopes=m_scopes.value(page))scopes->flushGeometry();
        for(auto it=m_names.cbegin();it!=m_names.cend();++it) {
            const auto key=settingsKey(it.key());
            if(Unbound::PaneSettings::pageForPane(key)!=page) continue;
            const auto session=m_sessions.value(it.key());
            if(session && session->active()) session->rememberGeometry();
            // Preserve still-pending startup intent for a lazily available pane.
            if(!m_settings.floating(key) || m_restoreAttempted.contains(it.key()))
                settingsError(m_settings.saveFloating(key,session && session->active()));
            auto pane=m_candidates.value(it.key());
            if(pane) if(auto toggle=nativeToggle(pane,it.key()))
                settingsError(m_settings.saveToggle(key,Unbound::LayoutRestorePolicy::ToggleState::checked(toggle)));
        }
        settingsError(batch.commit());
        return m_lastSettingsError;
    }
    QWidget *floatingHost(const QString &page,const QString &name) const {
        if(name==Unbound::PageScopes::nativeName()) {
            auto scopes=m_scopes.value(page);
            return scopes ? scopes->host() : nullptr;
        }
        if(auto session=m_sessions.value(name)) return session->floatingWindow();
        for(auto window:QApplication::topLevelWidgets())
            if(window->property("unboundFloatingWindow").toBool()
                && window->layout() && window->objectName()=="unboundFloating_"+name) return window;
        return nullptr;
    }
    void openLayouts(const QString &page,QWidget *button,const QPoint &position,const QString &name={}) {
        if(!m_window || currentPage()!=page) return;
        settingsError(capturePage(page));
        delete m_layoutMenu.data();
        auto menu=new Unbound::PageLayoutMenu(m_settings,page,m_window,[this,page] {
            if(currentPage()!=page) return false;
            if(auto scopes=m_scopes.value(page); scopes && scopes->host())return true;
            if(page=="WStackPage_Conform" && m_viewers && m_viewers->hasFloating()) return true;
            for(auto it=m_sessions.cbegin();it!=m_sessions.cend();++it)
                if(Unbound::PaneSettings::pageForPane(settingsKey(it.key()))==page && it.value()->active()) return true;
            return false;
        });
        m_layoutMenu=menu;
        menu->feedback=[this](bool success) {commandFeedback(success);};
        const QPointer<Unbound::UndockButton> warningButton=dynamic_cast<Unbound::UndockButton *>(button);
        menu->dockingWarning=[warningButton] { return warningButton ? warningButton->dockingFailure() : QString(); };
        menu->save=[this,page](QString &name) {
            return m_commandGate.run(m_window,[&] {return saveNewLayout(page,name);});
        };
        menu->recall=[this,page](const QString &id,bool &applied) { return m_commandGate.run(m_window,[&] {return recallLayout(page,id,applied);}); };
        menu->remove=[this,page](const QString &id) { return m_commandGate.run(m_window,[&] {return m_settings.deleteLayout(page,id);}); };
        menu->update=[this,page](const QString &id) {
            return m_commandGate.run(m_window,[&] {return updateSavedLayout(page,id);});
        };
        menu->rename=[this,page](const QString &id,const QString &name) { return m_commandGate.run(m_window,[&] {return m_settings.renameLayout(page,id,name);}); };
        menu->dockAll=[this,page] { return m_commandGate.run(m_window,[&] {return dockAll(page);}); };
        if(const auto pane=Catalogue::find(name,page)) {
            const auto key=pane->settingsKey();
            menu->setPaneContext(key,[this,page,name] { return floatingHost(page,name)!=nullptr; });
            menu->setKeepAtop=[this,page,name,key](bool value) {
                if(m_commandGate.busy())return QStringLiteral("A layout change is still in progress. Please try again.");
                auto host=floatingHost(page,name);
                if(!host) return QStringLiteral("Undock this pane before changing its stacking preference.");
                const auto error=m_settings.saveKeepAtop(key,value);
                if(error.isEmpty()) {
                    if(auto session=m_sessions.value(name)) session->setKeepAtop(value);
                    else host->setProperty("unboundKeepAtop",value);
                }
                return error;
            };
        }
        menu->popup(button ? button->mapToGlobal(QPoint(0,button->height())) : position,button);
    }
    QString dockAll(const QString &page) {
        if(page=="WStackPage_Color" && m_colorTools)m_colorTools->cancel();
        if(currentPage()!=page) return QStringLiteral("Return to this page before docking its panels.");
        if(!m_settings.readError().isEmpty()) return m_settings.readError();
        for(const auto &name:m_initializingNative)
            if(Unbound::PaneSettings::pageForPane(settingsKey(name))==page)
                return QStringLiteral("Panels are still initializing. Please try again.");
        if(page=="WStackPage_Color" && m_colorTray)m_colorTray->reset();
        Unbound::PaneSettings::Batch batch(m_settings);
        // Dock all is an ordinary, fully docked layout transition. Keep one
        // playback lease across every native return and restore Color controls
        // before leaving the Lightbox context used by floating Clips.
        Unbound::LayoutRestorePolicy::PlaybackRecall playbackRecall(m_colorPlayback);
        const auto outgoingClips=m_sessions.value("m_pLightBox");
        m_colorPlayback=Unbound::LayoutRestorePolicy::pauseForRecall(m_window,page,{},
            outgoingClips && outgoingClips->active());
        if(page=="WStackPage_Color" && outgoingClips && outgoingClips->active())
            outgoingClips->suspendClipsMode(true);
        for(auto it=m_sessions.cbegin();it!=m_sessions.cend();++it) {
            if(Unbound::PaneSettings::pageForPane(settingsKey(it.key()))!=page || !it.value()->active()) continue;
            const auto error=it.value()->dock();
            if(!error.isEmpty()) {
                if(page=="WStackPage_Color" && outgoingClips && outgoingClips->active()) outgoingClips->suspendClipsMode(false);
                scheduleDiscovery();
                return error;
            }
        }
        normalColorLayout(page,{});
        if(const auto pane=Catalogue::find(Unbound::PageScopes::nativeName(),page)) {
            auto scopes=m_scopes.value(page);
            if(scopes) scopes->close();
            if(!scopes || !scopes->host()) {
                const auto error=m_settings.saveFloating(pane->settingsKey(),false);
                if(!error.isEmpty()) { scheduleDiscovery(); return error; }
            }
        }
        if(page=="WStackPage_Conform" && m_viewers) m_viewers->prepareLayout({});
        // Clear retained startup intent too: a not-yet-created native pane or
        // Source viewer must not float later after the user chose Dock all.
        for(auto it=m_names.cbegin();it!=m_names.cend();++it) {
            const auto key=settingsKey(it.key());
            if(Unbound::PaneSettings::pageForPane(key)!=page) continue;
            const auto error=m_settings.saveFloating(key,false); if(!error.isEmpty()) return error;
            m_pendingLayoutToggles.remove(it.key()); m_pendingColorToggles.remove(it.key());
            m_activationRequested.remove(it.key()); m_restoreAttempted.insert(it.key());
        }
        if(page=="WStackPage_Conform") {
            for(const auto &pane:Catalogue::panes()) {
                if(pane.kind!=Catalogue::Kind::Viewer || Catalogue::page(pane.page).objectName!=page) continue;
                const auto key=pane.settingsKey();
                const auto error=m_settings.saveFloating(key,false); if(!error.isEmpty()) return error;
            }
            if(m_viewers) m_viewers->restoreLayout();
        }
        const auto error=m_settings.clearActiveLayout(page); if(!error.isEmpty()) return error;
        const auto committed=batch.commit(); if(!committed.isEmpty()) return committed;
        scheduleDiscovery(); playbackRecall.complete(); return {};
    }
    void normalColorLayout(const QString &page,const QJsonObject &panes)
    {
        if(!Unbound::LayoutRestorePolicy::normalColorMode(page,panes)) return;
        // Lightbox is an implementation detail of floating Clips. Explicitly
        // recalling an ordinary Color layout must not inherit that outgoing
        // session's pre-float mode (manual docking still restores it).
        m_deferredLightbox=nullptr;
        if(auto clips=m_sessions.value("m_pLightBox")) clips->returnClipsToNormalMode();
        if(!m_window) return;
        const auto buttons=m_window->findChildren<QAbstractButton *>("btnColorToggleLightbox");
        if(buttons.size()==1 && buttons.first()->isEnabled() && buttons.first()->isChecked())
            buttons.first()->click();
    }
    QString recallLayout(const QString &page,const QString &layoutId,bool &applied) {
        if(page=="WStackPage_Color" && m_colorTools)m_colorTools->cancel();
        applied=false;
        if(currentPage()!=page) return QStringLiteral("Return to this page before recalling its configuration.");
        if(!m_settings.readError().isEmpty()) return m_settings.readError();
        const auto configuration=m_settings.layout(page,layoutId);
        if(configuration.isEmpty()) return QStringLiteral("The panel layout no longer exists.");
        for(const auto &name:m_initializingNative)
            if(Unbound::PaneSettings::pageForPane(settingsKey(name))==page)
                return QStringLiteral("Panels are still initializing. Please try again.");
        Unbound::PaneSettings::Batch batch(m_settings);
        const auto captured=capturePage(page);
        if(!captured.isEmpty()) return captured;
        if(m_settings.activeLayout(page)==layoutId && !m_settings.layoutDirty(page,layoutId)) {
            const auto committed=batch.commit();
            if(!committed.isEmpty()) return committed;
            const auto incoming=configuration.value("panes").toObject();
            auto pause=Unbound::LayoutRestorePolicy::pauseForRecall(m_window,page,incoming,false,true);
            normalColorLayout(page,configuration.value("panes").toObject());
            updateReadiness();
            return {};
        }
        Unbound::LayoutTransitionRecall transition(m_window,page,[page](const QString &reason) {
            Unbound::LayoutRestorePolicy::presentationEnded(page,reason);
        },m_layoutMenu);
        if(page=="WStackPage_Browse" && m_mediaHeight) m_mediaHeight->expand();
        Unbound::LayoutRestorePolicy::PlaybackRecall playbackRecall(m_colorPlayback);
        const auto outgoingClips=m_sessions.value("m_pLightBox");
        m_colorPlayback=Unbound::LayoutRestorePolicy::pauseForRecall(m_window,page,
            configuration.value("panes").toObject(),outgoingClips && outgoingClips->active());
        applied=true;
        if(page=="WStackPage_Color" && m_colorTray)m_colorTray->reset();
        if(page=="WStackPage_Color") if(auto clips=m_sessions.value("m_pLightBox"))
            clips->suspendClipsMode(true);
        const auto panes=configuration.value("panes").toObject();
        // Dock only differences, before activating the saved settings: outgoing
        // geometry/dock callbacks must not overwrite the incoming configuration.
        for(auto it=m_sessions.cbegin();it!=m_sessions.cend();++it) {
            if(Unbound::PaneSettings::pageForPane(settingsKey(it.key()))!=page || !it.value()->active()) continue;
            if(!panes.value(it.key()).toObject().value("floating").toBool()) {
                const auto error=it.value()->dock();
                if(!error.isEmpty()) {
                    if(page=="WStackPage_Color") if(auto clips=m_sessions.value("m_pLightBox")) clips->suspendClipsMode(false);
                    scheduleDiscovery();
                    return error;
                }
            }
        }
        if(page=="WStackPage_Conform" && m_viewers) m_viewers->prepareLayout(panes);
        if(auto scopes=m_scopes.value(page))scopes->prepareLayout(panes);
        const auto error=m_settings.activateLayout(page,layoutId);
        const auto committed=error.isEmpty() ? batch.commit() : error;
        if(!committed.isEmpty()) {
            if(page=="WStackPage_Color") if(auto clips=m_sessions.value("m_pLightBox")) clips->suspendClipsMode(false);
            scheduleDiscovery();
            return committed;
        }
        normalColorLayout(page,panes);
        for(auto it=m_names.cbegin();it!=m_names.cend();++it) {
            const auto key=settingsKey(it.key());
            if(Unbound::PaneSettings::pageForPane(key)!=page) continue;
            m_pendingDockToggles.remove(it.key()); m_pendingColorToggles.remove(it.key());
            m_activationRequested.remove(it.key()); m_restoreAttempted.remove(it.key());
            if(auto session=m_sessions.value(it.key())) {
                session->setKeepAtop(m_settings.keepAtop(key));
                session->applySavedGeometry(m_settings.geometry(key));
                if(session->active()) m_restoreAttempted.insert(it.key());
            }
            if(m_settings.hasToggle(key)) m_pendingLayoutToggles.insert(it.key());
            else m_pendingLayoutToggles.remove(it.key());
        }
        m_mainPlacement.reloadCurrent();
        if(page=="WStackPage_Conform" && m_viewers) m_viewers->restoreLayout();
        if(auto scopes=m_scopes.value(page))scopes->restoreLayout();
        scheduleDiscovery();
        transition.complete();
        playbackRecall.complete();
        return {};
    }
    void restoreLayoutToggles() {
        const auto page=currentPage();
        for(auto it=m_decorations.cbegin();it!=m_decorations.cend();++it) {
            const auto key=settingsKey(it.key());
            if(it.key()==QLatin1String("m_pLightBox") || Unbound::PaneSettings::pageForPane(key)!=page || !m_settings.floating(key) || m_restoreAttempted.contains(it.key())) continue;
            auto pane=it.value()->pane();
            if(pane && panePage(pane) && panePage(pane)->isVisible() && pane->layout() && (pane->layout()->count() || Unbound::ColorNativePalette::palette(pane))) return;
        }
        m_restoringToggles=true;
        auto restoreToggle=[this,&page](const QString &name) {
            const auto key=settingsKey(name);
            if(Unbound::PaneSettings::pageForPane(key)!=page) return;
            const bool checked=m_settings.toggle(key);
            auto pane=m_candidates.value(name);
            if(!pane) return;
            auto toggle=nativeToggle(pane,name);
            if(!toggle) return;
            auto session=m_sessions.value(name);
            if(m_settings.floating(key) && (!session || !session->active())) return;
            if(name==mediaStorageName) {
                m_storageOpenedForClone.clear();
                if(checked) endStorageCollapse();
                else if(toggle->isChecked() && independentDockedStorage(toggle)) {
                    hideDockedStorage(toggle);
                    m_pendingLayoutToggles.remove(name);
                    return;
                }
            }
            if(name==QLatin1String("frameMediaPageMetadataWidget") && session && session->active()) {
                session->setMediaMetadataExpanded(toggle,checked);
            } else if(toggle->isChecked()!=checked) {
                if(!checked && session && session->active() && !preservesNativeLayout(name)) reclaimPaneSpace(name,session,toggle);
                else toggle->click();
            }
            m_pendingLayoutToggles.remove(name);
        };
        for(bool checked:{false,true}) for(const auto &name:m_pendingLayoutToggles.values())
            if(name!=mediaStorageName && m_settings.toggle(settingsKey(name))==checked) restoreToggle(name);
        // Opening Clone can also open Storage. The recalled Storage choice wins.
        if(m_pendingLayoutToggles.contains(mediaStorageName) && !m_pendingLayoutToggles.contains(mediaCloneName))
            restoreToggle(mediaStorageName);
        m_restoringToggles=false;

        if(m_layoutMenu && m_layoutMenu->page()==page) m_layoutMenu->finishRecall();
    }
    void scheduleDiscovery()
    {
        if (m_discoveryQueued || QCoreApplication::closingDown()) return;
        m_discoveryQueued=true;
        m_discoveryWork.set(m_window);
        QTimer::singleShot(0,this,[this] {
            m_discoveryQueued=false;
            m_discoveryWork.clear();
            const auto pending=m_pendingBranches;
            m_pendingBranches.clear();
            for (const auto &object : pending) {
                if (!object) continue;
                bool covered=false;
                for (auto parent=object->parent();parent;parent=parent->parent())
                    if (pending.contains(parent) && pending.value(parent)) { covered=true; break; }
                if (!covered) if (auto widget=qobject_cast<QWidget *>(object.data())) indexBranch(widget);
            }
            discover();
        });
    }
    void queueBranch(QObject *object)
    {
        if (!object || QCoreApplication::closingDown()) return;
        m_pendingBranches.insert(object,object);
        scheduleDiscovery();
    }
    void indexBranch(QWidget *root)
    {
        if (root->objectName()==QLatin1String("UiMainWindow") && m_window!=root) {
            m_window=root;
            m_pageStack=root->findChild<QStackedWidget *>(QStringLiteral("widgetStack_Panel"));
            m_mainSnap.setWindow(root);
            m_windowGroup.setWindow(root);
            m_mainPlacement.attach(root,m_pageStack,false);
            m_pageFocus.attach(root,m_pageStack);
            m_pageTransition.attach(root,m_pageStack);
        }
        if (!m_window || (root!=m_window && !m_window->isAncestorOf(root) && !Unbound::auxiliaryPanePage(root))) return;
        indexWidget(root);
        for (auto widget:root->findChildren<QWidget *>()) indexWidget(widget);
    }
    void indexWidget(QWidget *widget)
    {
        if (!m_window || (widget!=m_window && !m_window->isAncestorOf(widget) && !Unbound::auxiliaryPanePage(widget))) return;
        m_mainPlacement.observeWidget(widget);
        m_windowGroup.observeNativePage(widget);
        const auto name=widget->objectName();
        if (name==QLatin1String("widgetStack_Panel")) {
            auto stack=qobject_cast<QStackedWidget *>(widget);
            if (stack && m_pageStack!=stack && m_window->isAncestorOf(stack)) {
                m_pageStack=stack;
                m_mainPlacement.attach(m_window,stack,false); m_pageFocus.attach(m_window,stack);
                m_pageTransition.attach(m_window,stack);
            }
        }
        if(name=="frameMediaPageWidgetsContainer" && !m_mediaHeight) {
            auto stack=pageStack();
            auto page=widget->parentWidget();
            while(page && page->objectName()!="WStackPage_Browse") page=page->parentWidget();
            if(stack && page && stack->indexOf(page)>=0) {
                m_mediaHeight=new Unbound::MediaWorkspaceHeight(widget,stack,page,this);
                m_mediaHeight->floating=[this](QWidget *slot) {
                    auto session=m_sessions.value(slot->objectName());
                    return session && session->active() && m_candidates.value(slot->objectName())==slot;
                };
                m_mediaHeight->canShrink=[this] { return m_mainPlacement.canCompactMedia(); };
                m_mediaHeight->expandedHeightChanged=[this](int height) { m_mainPlacement.setExpandedHeight(height); };
                connect(widget,&QObject::destroyed,m_mediaHeight,&QObject::deleteLater);
            }
        }
        if(name=="frameEditPageVideoPlayers") m_editPlayers=widget;
        if (!Catalogue::pageForRoot(name).isEmpty() && !m_pages.contains(widget)) {
            m_pages.insert(widget);
            if(const auto pane=Catalogue::find(Unbound::PageScopes::nativeName(),name)) {
                delete m_scopes.take(name).data();
                auto scopes=new Unbound::PageScopes(m_window,widget,m_settings,*pane);
                m_scopes.insert(name,scopes);
                scopes->report=[this](const QString &message){settingsError(message);};
                scopes->contextMenu=[this,name](QWidget *button,const QPoint &position) {
                    openLayouts(name,button,position,Unbound::PageScopes::nativeName());
                };
            }
            connect(widget,&QObject::destroyed,this,[this,widget] { m_pages.remove(widget); });
        }
        if (m_names.contains(name) && panePage(widget)) {
            if (m_candidates.value(name)!=widget) {
                m_candidates.insert(name,widget);
                connect(widget,&QObject::destroyed,this,[this] { scheduleDiscovery(); });
            }
        }
        auto button=qobject_cast<QAbstractButton *>(widget);
        if (!button || m_watchedToggles.contains(button)) return;
        if(m_mediaHeight) m_mediaHeight->observeSelector(button);
        for (auto it=m_names.cbegin();it!=m_names.cend();++it) {
            if (!matchesNativeToggle(it.key(),name)) continue;
            m_toggles[it.key()].append(button);
            m_watchedToggles.insert(button);
            if(it.key()==mediaCloneName) observeMediaClone(button);
            if(it.key()==mediaStorageName) observeMediaStorage(button);
            connect(button,&QAbstractButton::clicked,this,[this,button,name=it.key()] {
                if(name==mediaCloneName || name==mediaStorageName) rememberStorageAndClone(button);
                if(name==QLatin1String("frameMediaPageMetadataWidget")) {
                    auto session=m_sessions.value(name);
                    if(session && session->mediaMetadataUpdating()) return;
                    queueRememberUserToggles();
                } else if(!Unbound::LayoutRestorePolicy::ToggleState::temporary(button)) queueRememberUserToggles();
                scheduleDiscovery();
            });
            connect(button,&QObject::destroyed,this,[this,button,paneName=it.key()] {
                m_watchedToggles.remove(button);
                auto &list=m_toggles[paneName];
                for(int i=list.size()-1;i>=0;--i) if(!list[i] || list[i]==button) list.removeAt(i);
                scheduleDiscovery();
            });
            if (auto session=m_sessions.value(it.key()))
                if (session->active() && preservesNativeLayout(it.key())) session->observeNativeToggle(button);
            break;
        }
    }
    void rememberStorageAndClone(QAbstractButton *button) {
        if(m_restoringToggles) return;
        for(const auto pane:{mediaStorageName,mediaCloneName})
            if(auto selector=nativeToggle(button,pane))
                settingsError(m_settings.saveToggle(settingsKey(pane),Unbound::NativeToggleState::checked(selector)));
    }
    bool independentDockedStorage(QAbstractButton *button) {
        auto session=m_sessions.value(mediaStorageName);
        auto slot=m_candidates.value(mediaStorageName);
        if((session && session->active()) || !slot || nativeToggle(slot,mediaStorageName)!=button) return false;
        if(m_storageSpace && m_storageSpace->hiddenDocked() && m_deferredStorageCollapse.button()==button) return true;
        auto cloneSession=m_sessions.value(mediaCloneName);
        auto clone=m_candidates.value(mediaCloneName);
        return (!cloneSession || !cloneSession->active()) && clone && clone->isVisible() && slot->isVisible();
    }
    void hideDockedStorage(QAbstractButton *button) {
        beginStorageCollapse(button);
        if(m_storageSpace && m_storageSpace->hideDockedStorage()) m_storageOpenedForClone.clear();
        else endStorageCollapse();
    }
    void observeMediaStorage(QAbstractButton *button) {
        new Unbound::MediaStorageSelector(button,this,
            [this,button] { return independentDockedStorage(button); },
            [this,button] {
                if(m_storageSpace && m_storageSpace->hiddenDocked()) endStorageCollapse();
                else hideDockedStorage(button);
                rememberStorageAndClone(button);
                scheduleDiscovery();
            });
        connect(button,&QAbstractButton::toggled,this,[this,button](bool open) {
            if(!open && m_storageOpenedForClone==button) m_storageOpenedForClone.clear();
            if(m_deferredStorageCollapse.button()==button &&
                (!open || (m_storageSpace && m_storageSpace->hiddenDocked()))) endStorageCollapse();
        });
    }
    void observeMediaClone(QAbstractButton *clone)
    {
        connect(clone,&QAbstractButton::toggled,this,[this](bool open) {
            if(!open && m_deferredStorageCollapse.button()) scheduleDiscovery();
        });
        // Resolve can open Storage in its own Clone handler. Sample before
        // that handler, and claim the change only after a completed opening.
        connect(clone,&QAbstractButton::pressed,this,[this,clone] {
            m_storageBeforeClone.clear();
            if(clone->isChecked()) return;
            auto storage=nativeToggle(clone,mediaStorageName);
            if(storage && !storage->isChecked()) m_storageBeforeClone=storage;
        });
        connect(clone,&QAbstractButton::clicked,this,[this,clone](bool open) {
            if(open && m_storageBeforeClone) {
                m_storageOpenedForClone=m_storageBeforeClone;
                auto storageSession=m_sessions.value(mediaStorageName);
                if(storageSession && storageSession->active())
                    beginStorageCollapse(m_storageBeforeClone);
            }
            m_storageBeforeClone.clear();
            if(!open && m_storageSpace && m_storageSpace->hiddenDocked()) finishDeferredStorageCollapse();
            if(open || !m_storageOpenedForClone) return;
            auto session=m_sessions.value(mediaCloneName);
            if(session && session->active()) return; // Only the original slot closed.
            auto storage=m_storageOpenedForClone;
            m_storageOpenedForClone.clear();
            if(m_deferredStorageCollapse.button()==storage) return; // Reclaim after native close settles.
            if(storage==nativeToggle(clone,mediaStorageName) && storage->isChecked()) storage->click();
        });
    }
    void beginStorageCollapse(QAbstractButton *toggle)
    {
        if(m_storageSpace && m_deferredStorageCollapse.button()==toggle) {
            auto storage=m_sessions.value(mediaStorageName);
            if(storage && storage->active() && m_storageSpace->hiddenDocked())
                m_storageSpace->clearDockedHidden();
            return;
        }
        endStorageCollapse();
        m_deferredStorageCollapse.begin(toggle,false);
        auto slot=m_candidates.value(mediaStorageName);
        if(slot && slot->parentWidget()) m_storageSpace=new Unbound::MediaStorageSpace(slot,toggle);
    }
    void endStorageCollapse()
    {
        delete m_storageSpace.data();
        m_deferredStorageCollapse.end();
    }
    void reclaimPaneSpace(const QString &name,Unbound::SidebarFloatSession *session,QAbstractButton *toggle)
    {
        if(name==mediaStorageName) {
            auto clone=nativeToggle(toggle,mediaCloneName);
            if(clone && clone->isChecked()) {
                // Resolve closes docked Clone when Storage is switched off.
                // Keep its selector on and reclaim the column geometrically.
                beginStorageCollapse(toggle);
                return;
            }
        }
        session->reclaimNativeSpace(toggle);
    }
    void finishDeferredStorageCollapse()
    {
        auto storage=m_deferredStorageCollapse.button();
        if(!storage || !storage->isVisible() || !storage->isEnabled()) return;
        auto clone=nativeToggle(storage,mediaCloneName);
        if(!clone || clone->isChecked() || m_pendingLayoutToggles.contains(mediaCloneName)) return;
        const bool dockedHidden=m_storageSpace && m_storageSpace->hiddenDocked();
        endStorageCollapse();
        auto session=m_sessions.value(mediaStorageName);
        if(session && session->active()) session->reclaimNativeSpace(storage);
        else if(dockedHidden && storage->isChecked()) storage->click();
    }
    QAbstractButton *nativeToggle(QWidget *pane, const QString &name)
    {
        // Use Resolve's own toggle to initialize the pane, including lazy
        // content and internal visibility state. Do not unhide descendants:
        // some of them are alternative meter views that must remain hidden.
        QAbstractButton *toggle = nullptr;
        QAbstractButton *peerToggle = nullptr;
        bool ambiguousPeer = false;
        for (auto button : m_toggles.value(name)) {
            if (!button || !button->isVisible()
                || !button->isCheckable() || !button->isEnabled()) continue;
            if (button->window()!=pane->window()) {
                // A Dual Screen toolbar may control a pane on the other display.
                // Follow only a selector in the same logical page or its named auxiliary.
                const auto &page=Catalogue::page(Catalogue::find(name)->page);
                const auto auxiliary=Unbound::auxiliaryPanePage(button);
                bool samePage=auxiliary==&page;
                if (!auxiliary) for(auto owner=button->parentWidget();owner;owner=owner->parentWidget())
                    if(owner->objectName()==page.objectName) { samePage=true; break; }
                if (samePage) {
                    ambiguousPeer=ambiguousPeer || peerToggle;
                    peerToggle=button;
                }
                continue;
            }
            if (toggle) return nullptr; // Ambiguous UI: never click an arbitrary control.
            toggle = button;
        }
        return toggle ? toggle : (ambiguousPeer ? nullptr : peerToggle);
    }
    void rememberUserToggles()
    {
        if (m_restoringToggles || QCoreApplication::closingDown()) return;
        Unbound::PaneSettings::Batch batch(m_settings);
        for (auto it=m_sessions.cbegin(); it!=m_sessions.cend(); ++it) {
            if(m_pendingLayoutToggles.contains(it.key())) continue;
            if (!it.value()->active()) continue;
            auto decoration=m_decorations.value(it.key());
            auto pane=decoration ? decoration->pane() : nullptr;
            if (!pane || !panePage(pane) || !panePage(pane)->isVisible()) continue;
            if (auto toggle=nativeToggle(pane,it.key()))
                settingsError(m_settings.saveToggle(settingsKey(it.key()),Unbound::LayoutRestorePolicy::ToggleState::checked(toggle)));
        }
        settingsError(batch.commit());
    }
    void queueRememberUserToggles()
    {
        if (m_restoringToggles) return;
        // Resolve can update exclusive sibling selectors in a queued handler.
        QTimer::singleShot(0,this,[this] { rememberUserToggles(); });
    }
    void restoreColorToggles()
    {
        if (m_pendingColorToggles.isEmpty()) return;
        for (const auto &name : m_pendingColorToggles) {
            auto decoration=m_decorations.value(name);
            auto pane=decoration ? decoration->pane() : nullptr;
            if (!pane || !panePage(pane) || !panePage(pane)->isVisible()) return;
        }
        for (auto it=m_decorations.cbegin();it!=m_decorations.cend();++it) {
            if (it.key()==QLatin1String("m_pLightBox") || !preservesNativeLayout(it.key()) || !m_settings.floating(settingsKey(it.key()))) continue;
            auto pane=it.value()->pane();
            auto page=pane ? panePage(pane) : nullptr;
            if (page && page->isVisible() && !m_restoreAttempted.contains(it.key())) return;
        }
        m_restoringToggles=true;
        // Off first, then the selected pane: do not let an off action hide a
        // shared sidebar after its selected pane has already been restored.
        for (bool checked : {false,true}) for (const auto &name : m_pendingColorToggles) {
            if (m_settings.toggle(settingsKey(name))!=checked) continue;
            auto decoration=m_decorations.value(name);
            auto pane=decoration ? decoration->pane() : nullptr;
            if (!pane) continue;
            if (auto toggle=nativeToggle(pane,name))
                if(toggle->isChecked()!=checked) toggle->click();
        }
        m_pendingColorToggles.clear();
        m_restoringToggles=false;
    }
    bool prepareNativePane(QWidget *pane, const QString &name, bool &requested)
    {
        if (m_initializingNative.contains(name)) { requested=true; return false; }
        auto toggle=nativeToggle(pane,name);
        if (!toggle) return false;
        if (!toggle->isChecked()) {
            if (m_activationRequested.contains(name)) return false;
            m_activationRequested.insert(name);
            m_initializingNative.insert(name);

            requested = true;
            m_restoringToggles = true;
            toggle->click();
            m_restoringToggles = false;
            // Other widget events may already have queued discovery ahead of
            // Resolve's toggle handler. Do not detach until that handler ran.
            QTimer::singleShot(0,this,[this,name] {
                m_initializingNative.remove(name);
                scheduleDiscovery();
            });
            return false; // Let Resolve finish its handlers before detaching.
        }
        return true;
    }
    void settingsError(const QString &message)
    {
        if(!message.isEmpty()) m_lastSettingsError=message;
        if (!message.isEmpty() && !m_settingsErrorShown) {
            m_settingsErrorShown = true;
            error(message);
        }
    }
    void showDockedPanes()
    {
        for (const auto &name : m_pendingDockToggles.values()) {
            const auto descriptor=Catalogue::find(name);
            if(!descriptor || (descriptor->toggleNames().isEmpty() && !Catalogue::colorControl(name))) {
                // Returning content is sufficient for panes without a native
                // visibility action. Never wait for a toggle that cannot exist.
                m_pendingDockToggles.remove(name);
                continue;
            }
            auto decoration = m_decorations.value(name);
            auto pane = decoration ? decoration->pane() : nullptr;
            auto root = pane ? panePage(pane) : nullptr;
            // A close on an inactive page must not select that page. Apply its
            // native toggle when the user returns and its toolbar is available.
            if (!root || !root->isVisible()) continue;
            if(const auto control=Catalogue::colorControl(name)) {
                if(auto bottom=root->findChild<QWidget *>("frameColorBottom"))
                    for(auto button:bottom->findChildren<QAbstractButton *>(control->selector))
                        if(button->isVisible() && button->isEnabled()) { button->click(); break; }
                m_pendingDockToggles.remove(name);
                continue;
            }
            if (auto toggle = nativeToggle(pane, name)) {
                if (!toggle->isChecked()) toggle->click();
                settingsError(m_settings.saveToggle(settingsKey(name), toggle->isChecked()));
                m_pendingDockToggles.remove(name);
            }
        }
    }
    QWidget *colorViewerWindow() const {
        if(currentPage()!=QLatin1String("WStackPage_Color"))return nullptr;
        const auto session=m_sessions.value("m_pFramePlayer");
        if(session && session->active())return session->floatingWindow();
        const auto viewer=m_candidates.value("m_pFramePlayer");
        return viewer && viewer->isVisible() ? viewer->window() : nullptr;
    }
    void undock(const QString &name, bool automatic = false)
    {
        auto decoration = m_decorations.value(name);
        if (!decoration || !decoration->pane()) return;
        auto session = m_sessions.value(name);
        if (!session) {
            session = new Unbound::SidebarFloatSession(this);
            if(const auto descriptor=Catalogue::find(name); descriptor && descriptor->page==Catalogue::Page::Media)
                session->beforeDock=[this] { if(m_mediaHeight) m_mediaHeight->expand(); };
            session->setKeepAtop(m_settings.keepAtop(settingsKey(name)));
            session->setSavedGeometry(m_settings.geometry(settingsKey(name)));
            session->geometrySaved = [this, name](const QByteArray &geometry) {
                settingsError(m_settings.save(settingsKey(name), geometry));
            };
            session->userDocked = [this, name] {
                if(name==mediaStorageName) {
                    endStorageCollapse();
                    m_storageOpenedForClone.clear();
                }
                settingsError(m_settings.saveFloating(settingsKey(name), false));
                // Also suppress retries if saving the user's choice failed.
                m_restoreAttempted.insert(name);
                const auto descriptor=Catalogue::find(name);
                if(descriptor && (!descriptor->toggleNames().isEmpty() || Catalogue::colorControl(name)))
                    m_pendingDockToggles.insert(name);
                if (auto decoration=m_decorations.value(name)) decoration->setFloating(false);
                showDockedPanes();
            };
            session->dockingFailed = [this,name] {
                m_pendingDockToggles.remove(name);
                m_pendingLayoutToggles.remove(name); m_pendingColorToggles.remove(name);
                m_restoreAttempted.insert(name);
                settingsError(m_settings.saveFloating(settingsKey(name),true));
                auto recovered=m_sessions.value(name);
                if(recovered && recovered->active()) {
                    if(name==QLatin1String("colorWheelsTab")) {
                        const QPointer<Controller> owner(this);
                        new Unbound::PrimariesPickerActivation(recovered->floatingWindow(),
                            [owner] { return owner ? owner->colorViewerWindow() : nullptr; });
                    }
                    if(preservesNativeLayout(name)) for(auto button:m_toggles.value(name))
                        if(button) recovered->observeNativeToggle(button);
                }
                if(auto decoration=m_decorations.value(name)) {
                    decoration->setFloating(true);
                    decoration->setDockingFailure(Unbound::dockingFailureMessage(name));
                    if(auto pane=decoration->pane()) if(auto toggle=nativeToggle(pane,name)) {
                        const auto key=settingsKey(name);
                        if(name==QLatin1String("frameMediaPageMetadataWidget") && recovered && recovered->active()) {
                            recovered->setMediaMetadataExpanded(toggle,m_settings.hasToggle(key) && m_settings.toggle(key));
                        } else if(name==mediaStorageName && recovered && recovered->active() && toggle->isChecked()) {
                            reclaimPaneSpace(name,recovered,toggle);
                        }
                        settingsError(m_settings.saveToggle(key,Unbound::NativeToggleState::checked(toggle)));
                    }
                }
                if(m_layoutMenu) m_layoutMenu->refreshDockingWarning();
            };
            session->dockingSucceeded = [this,name] {
                if(auto decoration=m_decorations.value(name)) decoration->setDockingFailure({});
                if(m_layoutMenu) m_layoutMenu->refreshDockingWarning();
            };
            session->report = [this](const QString &text) { error(text); scheduleDiscovery(); };
            m_sessions.insert(name, session);
        }
        session->setColorToolTray(m_colorTray);
        if (session->active()) {
            // Dock explicitly. Resolve can intercept a host Close event before
            // the session sees it, leaving hidden content and a live placeholder.
            // The title-bar Close handler calls this same docking operation.
            if (!automatic) session->dock();
            decoration->setFloating(session->active());
            return;
        }
        m_pendingDockToggles.remove(name);
        auto pane = decoration->pane();
        auto toggle = nativeToggle(pane,name);
        const bool preserveNativeLayout = preservesNativeLayout(name);
        error(session->start(pane, m_names.value(name), panePage(pane),
            name == QStringLiteral("frameEditAudioMeter") || name == QStringLiteral("frameTimelineMixerContainer"), automatic, preserveNativeLayout));
        if (session->active()) {
            if (name == QLatin1String("colorWheelsTab")) {
                new Unbound::PrimariesPickerActivation(session->floatingWindow(),
                    [owner=QPointer<Controller>(this)] { return owner ? owner->colorViewerWindow() : nullptr; });
            }
            // Manual detachment also resolves startup intent. Lifecycle events
            // must not interpret its newly saved floating state as a restore.
            m_restoreAttempted.insert(name);
            if (preserveNativeLayout) for (auto button : m_toggles.value(name))
                if (button) session->observeNativeToggle(button);
            if (toggle) {
                const bool savedChoice=automatic && m_settings.hasToggle(settingsKey(name));
                if (name==QLatin1String("frameMediaPageMetadataWidget")) {
                    session->setMediaMetadataExpanded(toggle,savedChoice && m_settings.toggle(settingsKey(name)));
                } else if (savedChoice && preserveNativeLayout) m_pendingColorToggles.insert(name);
                else if (savedChoice) {
                    m_restoringToggles = true;
                    if (toggle->isChecked() != m_settings.toggle(settingsKey(name))) {
                        if (toggle->isChecked()) reclaimPaneSpace(name,session,toggle);
                        else toggle->click();
                    }
                    m_restoringToggles = false;
                }
                else if (!automatic && toggle->isChecked()) {
                    // Detach first, then let Resolve collapse the original slot
                    // through its native handler. Never alter a failed detach.
                    reclaimPaneSpace(name,session,toggle);
                }
                if (!savedChoice) settingsError(m_settings.saveToggle(settingsKey(name),Unbound::NativeToggleState::checked(toggle)));
            }
            session->rememberGeometry();
            settingsError(m_settings.saveFloating(settingsKey(name), true));
        }
        decoration->setFloating(session->active());
    }
    void error(const QString &text)
    {
        if (text.isEmpty() || QCoreApplication::closingDown()) return;
        auto box = new QMessageBox(QMessageBox::Warning, QStringLiteral("Unbound"), text, QMessageBox::Ok);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setAttribute(Qt::WA_QuitOnClose, false);
        box->show();
    }
    bool pendingColorPanes() const
    {
        // Include not-yet-discovered panes: sorting the current decorations is
        // insufficient when project startup creates native content lazily.
        for(auto it=m_names.cbegin();it!=m_names.cend();++it) {
            if(it.key()==QLatin1String("m_pLightBox")) continue;
            const auto key=settingsKey(it.key());
            if(Unbound::PaneSettings::pageForPane(key)==QLatin1String("WStackPage_Color")
                && m_settings.floating(key) && !m_restoreAttempted.contains(it.key())) return true;
        }
        return false;
    }
    void restoreDeferredLightbox()
    {
        if(!m_deferredLightbox) return;
        auto mode=m_deferredLightbox; m_deferredLightbox=nullptr;
        if(!mode->isChecked()) mode->click();
    }
    void prepareColorRestoration()
    {
        if(currentPage()!=QLatin1String("WStackPage_Color")) return;
        if(!pendingColorPanes()) return;
        if(auto clips=m_sessions.value("m_pLightBox")) {
            if(clips->active()) { clips->suspendClipsMode(true); return; }
        }
        if(!m_window) return;
        const auto buttons=m_window->findChildren<QAbstractButton *>("btnColorToggleLightbox");
        if(buttons.size()!=1) return;
        auto mode=buttons.first();
        if(mode->isVisible() && mode->isEnabled() && mode->isChecked()) {
            // Native Lightbox may be restored by the outgoing Clips dock, even
            // after recall suspended it. Ordinary incoming panels need the
            // toolbar too, whether or not the incoming layout floats Clips.
            // Preserve the native choice until all restoration work finishes.
            m_deferredLightbox=mode;
            mode->click();
        }
    }
    void updateReadiness() {
#ifdef UNBOUND_LAYOUT_TRANSITIONS
        if(!Unbound::LayoutReadiness::active()) return;
        int toggles=0,floating=0,initializing=0;
        const auto page=currentPage();
        for(const auto &name:m_initializingNative) if(Unbound::PaneSettings::pageForPane(settingsKey(name))==page) ++initializing;
        for(const auto &name:(m_pendingLayoutToggles | m_pendingColorToggles | m_pendingDockToggles)) {
            if(Unbound::PaneSettings::pageForPane(settingsKey(name))!=page) continue;
            auto pane=m_candidates.value(name);
            if(pane && (nativeToggle(pane,name) || Catalogue::colorControl(name))) ++toggles;
        }
        for(auto it=m_names.cbegin();it!=m_names.cend();++it) {
            if(Unbound::PaneSettings::pageForPane(settingsKey(it.key()))!=page || !m_settings.floating(settingsKey(it.key()))
                || m_restoreAttempted.contains(it.key())) continue;
            auto decoration=m_decorations.value(it.key());
            auto pane=decoration ? decoration->pane() : nullptr;
            const auto descriptor=Catalogue::find(it.key());
            if(!pane || !descriptor) continue;
            if(descriptor->requireNativeHeader() && !decoration->usesNativeHeader()) continue;
            if(descriptor->initializeBeforeRestore && m_activationRequested.contains(it.key())
                && !m_initializingNative.contains(it.key())) continue;
            ++floating;
        }
        Unbound::LayoutReadiness::pending(m_discoveryQueued?1:0,initializing,toggles,floating);
#endif
    }
    void discover()
    {
        for (auto it = m_decorations.begin(); it != m_decorations.end();) {
            if (!it.value()->pane()) {
                m_activationRequested.remove(it.key());
                m_restoreAttempted.remove(it.key());
                delete it.value(); it = m_decorations.erase(it);
            }
            else {
                const auto page=panePage(it.value()->pane());
                it.value()->refreshNativeHeader(page && page->isVisible());
                ++it;
            }
        }
        for (auto pane : m_candidates) {
            if (!pane) continue;
            const auto name = pane->objectName();
            if (!m_names.contains(name) || m_decorations.contains(name) || !panePage(pane)
                || (!qobject_cast<QBoxLayout *>(pane->layout()) && !qobject_cast<QGridLayout *>(pane->layout()))) continue;
            auto decoration = new Unbound::PaneDecoration(pane, this, [this, name] {
                undock(name);
            },[this,name](QWidget *button,const QPoint &position) {
                openLayouts(Unbound::PaneSettings::pageForPane(settingsKey(name)),button,position,name);
            });
            m_decorations.insert(name, decoration);
        }
        // Project Manager/other pages can exist before Edit is ready. Keep
        // intent pending, without selecting a page or touching empty layouts.
        if (QCoreApplication::closingDown() || QApplication::activeModalWidget()) return;
        if(!m_colorTools && m_window)if(auto page=m_window->findChild<QWidget *>("WStackPage_Color")) {
            m_colorTools=new Unbound::ColorToolSelection(page,this);
            const QPointer<Controller> owner(this);
            m_colorTray=new Unbound::ColorToolTray(page,
                [owner](const QString &name) { return owner ? owner->m_candidates.value(name).data() : nullptr; },
                [owner](const QString &name) -> QWidget * {
                    auto session=owner ? owner->m_sessions.value(name) : nullptr;
                    return session ? session->floatingWindow() : nullptr;
                },[owner] { return owner ? owner->colorViewerWindow() : nullptr; },this);
            m_colorTools->displayedSelector=[this](const QString &name) {
                return m_colorTray ? m_colorTray->displayedSelector(name) : name;
            };
        }
        if(auto scopes=m_scopes.value(currentPage())) scopes->refresh();
        if (!m_viewers && m_window) {
            auto page=m_window->findChild<QWidget *>("WStackPage_Conform");
            auto players=page && page->isVisible() ? m_editPlayers.data() : nullptr;
            auto program=players ? players->findChild<QWidget *>("widgetEditTimelinePlayer") : nullptr;
            auto source=players ? players->findChild<QWidget *>("stackedEditSourceOfflinePlayers") : nullptr;
            if (program && source) {
                m_viewers=new EditViewers(m_window,players,program,source,m_settings,this,
                    [this](QWidget *button,const QPoint &position) {
                        openLayouts("WStackPage_Conform",button,position,button ? button->property("unboundPaneName").toString() : QString());
                    });
                m_viewers->dockingWarningChanged=[this] { if(m_layoutMenu) m_layoutMenu->refreshDockingWarning(); };
            }
        }
        if(auto metadata=m_sessions.value("frameMediaPageMetadataWidget"); metadata && metadata->active()) {
            const QString name=QStringLiteral("frameMediaPageMetadataWidget");
            if(auto pane=m_candidates.value(name); pane && panePage(pane) && panePage(pane)->isVisible())
                metadata->refreshMediaMetadataSelector(nativeToggle(pane,name));
        }
        prepareColorRestoration();
        Unbound::PaneSettings::Batch restoreBatch(m_settings);
        showDockedPanes();
        auto restoreOrder=m_decorations.keys();
        // Native Lightbox replaces the toolbar. Initialize other Color panes
        // before entering it, so their lazy content and selectors remain usable.
        if(restoreOrder.removeOne("m_pLightBox")) restoreOrder.append("m_pLightBox");
        for (const auto &name : restoreOrder) {
            if (!m_settings.floating(settingsKey(name)) || m_restoreAttempted.contains(name)) continue;
            auto decoration=m_decorations.value(name);
            auto pane = decoration->pane();
            auto root = pane ? panePage(pane) : nullptr;
            if (!root || !root->isVisible() || !pane->layout() || (!pane->layout()->count() && !Unbound::ColorNativePalette::palette(pane))) continue;
            bool requested = false;
            const auto &descriptor=*Catalogue::find(name);
            if (descriptor.initializeBeforeRestore
                && !prepareNativePane(pane, name, requested)) {
                // Shared sidebar selectors are mutually exclusive. Let one
                // native activation finish and detach it before selecting next.
                if (requested && descriptor.serializeInitialization()) {
                    settingsError(restoreBatch.commit());
                    updateReadiness();
                    return;
                }
                continue;
            }
            // Fairlight controls belong beside native header actions, never in
            // a fallback strip. Lazy native initialization may create them.
            if (descriptor.requireNativeHeader() && !decoration->usesNativeHeader()) continue;
            if(name==QLatin1String("m_pLightBox")) {
                if(pendingColorPanes()) continue;
                restoreColorToggles(); restoreLayoutToggles();
                restoreDeferredLightbox();
            }
            m_restoreAttempted.insert(name); // No repeated errors for incompatible panes.

            undock(name, true);
        }
        settingsError(restoreBatch.commit());
        restoreColorToggles();
        restoreLayoutToggles();
        finishDeferredStorageCollapse();
        if(m_mediaHeight) m_mediaHeight->schedule();
        if(!pendingColorPanes()) {
            restoreDeferredLightbox();
            if(auto clips=m_sessions.value("m_pLightBox")) clips->suspendClipsMode(false);
            m_colorPlayback.reset();
        }
        updateReadiness();
    }
    QPointer<QAbstractButton> m_deferredLightbox;
    Unbound::LayoutRestorePolicy::PlaybackHold m_colorPlayback;
    QPointer<QWidget> m_window;
    QPointer<QStackedWidget> m_pageStack;
    QPointer<EditViewers> m_viewers;
    QMap<QString,QPointer<Unbound::PageScopes>> m_scopes;
    QPointer<Unbound::ColorToolTray> m_colorTray;
    QPointer<Unbound::ColorToolSelection> m_colorTools;
    QPointer<QWidget> m_editPlayers;
    Unbound::LayoutCommandGate m_commandGate;
    QPointer<Unbound::PageLayoutMenu> m_layoutMenu;
    QSet<QWidget *> m_pages;
    QMap<QString,QPointer<QWidget>> m_candidates;
    QMap<QString,QList<QPointer<QAbstractButton>>> m_toggles;
    QMap<QObject *,QPointer<QObject>> m_pendingBranches;
    bool m_discoveryQueued=false;
    Unbound::LayoutPendingWork m_discoveryWork;
    Unbound::PaneSettings m_settings;
    Unbound::MainWindowPlacement m_mainPlacement{m_settings};
    Unbound::MainWindowSnap m_mainSnap;
    Unbound::WindowGroupActivation m_windowGroup;
    Unbound::PageFocus m_pageFocus;
    Unbound::PageTransition m_pageTransition;
    bool m_settingsErrorShown = false;
    QString m_lastSettingsError;
    bool m_restoringToggles = false;
    QSet<QAbstractButton *> m_watchedToggles;
    QPointer<QAbstractButton> m_storageBeforeClone, m_storageOpenedForClone;
    Unbound::NativeToggleState m_deferredStorageCollapse;
    QPointer<Unbound::MediaStorageSpace> m_storageSpace;
    QPointer<Unbound::MediaWorkspaceHeight> m_mediaHeight;
    QSet<QString> m_activationRequested;
    QSet<QString> m_initializingNative;
    QSet<QString> m_restoreAttempted;
    QSet<QString> m_pendingColorToggles;
    QSet<QString> m_pendingDockToggles;
    QSet<QString> m_pendingLayoutToggles;
    QMap<QString, QString> m_names;
    QMap<QString, Unbound::PaneDecoration *> m_decorations;
    QMap<QString, Unbound::SidebarFloatSession *> m_sessions;
    Unbound::AppEventSubscription m_events;
};
std::atomic<bool> started{false};
}

// Queue all widget work on Resolve's existing GUI thread.
bool Unbound::startController()
{
    auto app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app || QCoreApplication::closingDown()) return 0;
    if (started.exchange(true)) return 1;
    if (!QMetaObject::invokeMethod(app, [app] {
        // The GUI thread owns one controller, including repeated startup requests
        // from separate helper images with independent guards.
        if (!QCoreApplication::closingDown() && !app->findChild<QObject *>(QStringLiteral("UnboundPaneController"))) new Controller;
    }, Qt::QueuedConnection)) {
        started = false;
        return 0;
    }
    return 1;
}

// Strings are borrowed only during this call; the queued request owns its data.
extern "C" Q_DECL_EXPORT int UnboundExecuteCommand(unsigned int version,const char *command,const char *argumentsJson)
{
    using namespace Unbound;
    auto app=qobject_cast<QApplication *>(QCoreApplication::instance());
    if(!app || QCoreApplication::closingDown())return CommandUnavailable;
    auto bounded=[](const char *text,int maximum) {
        if(!text)return QByteArray();
        int length=0;while(length<=maximum && text[length])++length;
        return length>maximum ? QByteArray() : QByteArray(text,length);
    };
    CommandRequest request;
    const auto result=parseCommand(version,bounded(command,64),bounded(argumentsJson,1024),request);
    if(result!=CommandAccepted)return result;
    if(commandOperationActive() || commandQueued().exchange(true))return CommandBusy;
    if(commandOperationActive()) {commandQueued()=false;return CommandBusy;}
    const auto context=commandContext().load();
    if(!QMetaObject::invokeMethod(app,[app,request,context] {
        commandQueued()=false;
        if(QCoreApplication::closingDown() || context!=commandContext().load())return;
        if(auto controller=dynamic_cast<Controller *>(app->findChild<QObject *>(QStringLiteral("UnboundPaneController"))))
            controller->executeCommand(request);
    },Qt::QueuedConnection)) {commandQueued()=false;return CommandUnavailable;}
    return CommandAccepted;
}

// Called by the Qt-free loader before controller construction. Unknown edition
// retains the existing script route; only confirmed Free enables the fallback.
extern "C" Q_DECL_EXPORT void UnboundSetResolveEdition(int edition)
{
    resolveEdition=edition;
}
