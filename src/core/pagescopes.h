// SPDX-License-Identifier: MIT
#pragma once
#include <QAction>
#include <QScopedValueRollback>
#include "nativescopescontent.h"
#include "panedecoration.h"
#include "panesettings.h"
#include "panegeometryrestore.h"
#include "panemainresizegeometry.h"
#include "cinemapanevisibility.h"
#include "nativemenutracking.h"

namespace Unbound {
// Media and Edit open Scopes through Workspace > Video Scopes. Native visibility
// commands open directly into this host; returning/closing means native Close.
// The content lease releases synchronously on departure, before Color acquires
// the same renderer. Floating intent and host geometry remain page-local.
class PageScopes final : public QObject {
public:
    static QString nativeName() {return QStringLiteral("UiWaveformWindow");}
    std::function<void(QWidget *,const QPoint &)> contextMenu;
    std::function<void(const QString &)> report;
    PageScopes(QWidget *main,QWidget *page,PaneSettings &settings,const PaneCatalogue::PaneDescriptor &descriptor)
        : QObject(page),m_main(main),m_page(page),m_settings(settings),m_descriptor(descriptor),m_key(descriptor.settingsKey()),m_content(this) {
        setObjectName("UnboundPageScopes");
        m_enabled=settings.floating(m_key);
        page->installEventFilter(this);
        // Controller discovery observes the shared native shell once for all pages.
        m_save.setSingleShot(true);m_save.setInterval(750);
        connect(&m_save,&QTimer::timeout,this,[this] {flushGeometry();});
        m_content.dockRequested=[this] {close();};
        refresh();
    }
    ~PageScopes() override {
        m_stopping=true;flushGeometry();
        const bool released=release();
        if(m_button) m_button->contextMenu={};
        delete m_mainGeometry.data(); m_mainGeometry=nullptr;
        if(m_page)m_page->removeEventFilter(this);
        if(m_host) {
            m_host->removeEventFilter(this);
            if(released) delete m_host.data();
            else {
                // Never delete a host that still owns Resolve's global Scopes window.
                m_host->hide();
                if(m_main) m_host->setParent(m_main,m_host->windowFlags());
            }
        }
    }
    bool active() const {return m_enabled;}
    QWidget *host() const {return m_host;}
    void flushGeometry() {
        m_save.stop();
        if(m_host && !m_host->isMinimized()) {
            if(m_host->interactiveDragActive()){m_save.start();return;}
            check(m_settings.save(m_key,m_host->saveGeometry()));
        }
    }
    void close() {
        if(m_stopping || m_mutating)return;
        m_activateRequested=false;
        flushGeometry();
        if(!release())return;
        m_enabled=false;check(m_settings.saveFloating(m_key,false));
        if(m_host){m_host->hide();m_host->deleteLater();m_host=nullptr;m_mainGeometry=nullptr;}
    }
    void prepareLayout(const QJsonObject &panes) {
        if(!panes.value(m_descriptor.objectName).toObject().value("floating").toBool())close();
    }
    void restoreLayout() {
        m_activateRequested=false;
        m_save.stop();m_enabled=m_settings.floating(m_key);
        if(m_host) {
            m_host->setProperty("unboundKeepAtop",m_settings.keepAtop(m_key));
            applyGeometry(m_settings.geometry(m_key));
        }
        queue();
    }
    void refresh() {
        if(!m_main || !m_page || m_stopping)return;
        auto action=m_main->findChild<QAction *>(m_descriptor.nativeVisibilityAction);
        if(action && action!=m_action) {
            disconnect(m_actionConnection);m_action=action;
            m_actionConnection=connect(action,&QAction::triggered,this,[this](bool on) {
                if(m_mutating || !onPage())return;
                if(!on){close();return;}
                m_activateRequested=true;
                m_enabled=true;check(m_settings.saveFloating(m_key,true));queue();
            });
        }
        if(!onPage() || m_mutating || QApplication::activeModalWidget())return;
        auto dialog=m_main->findChild<QWidget *>(m_descriptor.objectName);
        // Startup/native 1/2/4-up commands can show the window without emitting
        // the On action. Adopt a genuinely visible native window on this page.
        if(dialog && dialog->isWindow() && dialog->isVisible()) {
            m_enabled=true;check(m_settings.saveFloating(m_key,true));
        }
        if(m_enabled && !m_embedded)queue();
    }
protected:
    bool eventFilter(QObject *object,QEvent *event) override {
        if(m_stopping)return false;
        if(object==m_page) {
            if(event->type()==QEvent::Hide) {
                m_activateRequested=false;
                onPanePageHide(this,m_page,m_host,[this,host=m_host] {
                    if(m_host!=host)return;
                    flushGeometry();
                    if(m_main && m_main->isVisible() && !m_main->isMinimized())release();
                    if(m_host)m_host->hide();
                });
            } else if(event->type()==QEvent::Show)queue();
        }
        if(object==m_host) {
            if(event->type()==QEvent::Close){close();event->ignore();return true;}
            if(!m_mutating && (event->type()==QEvent::Move || event->type()==QEvent::Resize
                || event->type()==QEvent::WindowStateChange))m_save.start();
        }
        return false;
    }
private:
    bool onPage() const {return m_page && m_page->isVisible() && m_main && m_main->isVisible();}
    void check(const QString &error) {if(!error.isEmpty() && report)report(error);}
    void queue() {
        if(m_queued || m_stopping)return;
        m_queued=true;m_work.set(m_page);
        QTimer::singleShot(0,this,[this] {
            m_queued=false;m_work.clear();
            const bool activate=m_activateRequested;m_activateRequested=false;
            if(!onPage() || m_mutating || m_stopping || QApplication::activeModalWidget())return;
            auto dialog=m_main->findChild<QWidget *>(m_descriptor.objectName);
            if(!m_enabled && dialog && dialog->isWindow() && dialog->isVisible()) {
                m_enabled=true;check(m_settings.saveFloating(m_key,true));
            }
            if(m_enabled && !m_embedded)open();
            else if(m_enabled && m_embedded && m_host && !m_host->isVisible()) {
                m_host->show();applyGeometry(m_settings.geometry(m_key));
            }
            // Explicit Workspace opening has the same activation semantics as
            // manual undocking. Native initialization during recall stays passive.
            if(activate && m_embedded && m_host && m_host->isVisible()
                && nativeApplicationActive() && !QApplication::activeModalWidget())
                m_host->activateWindow();
        });
    }
    void applyGeometry(const QByteArray &geometry) {
        if(!m_host || geometry.isEmpty())return;
        m_host->restoreGeometry(geometry);
        restoreReachablePaneClientGeometry(m_host,geometry);
        if(m_mainGeometry)m_mainGeometry->reset(geometry);
        QRect client;
        if(readRectangle(qtGeometryJson(geometry).value("clientRect"),client)) {
            const QPointer<PaneFloatingWindow> host=m_host;
            new PaneGeometryTransaction(host,client.size(),[host] {return host && host->isVisible();},
                [host,geometry] {if(host){host->restoreGeometry(geometry);restoreReachablePaneClientGeometry(host,geometry);}});
        }
    }
    void open() {
        QScopedValueRollback<bool> changing(m_mutating,true);
        auto dialog=m_main->findChild<QWidget *>(m_descriptor.objectName);
        if(dialog && !dialog->isWindow())return; // Another page owns the renderer.
        if(!dialog || !dialog->isVisible()) {
            if(!m_action || !m_action->isEnabled())return;
            // Trigger only when native Scopes is actually closed; keep its own
            // renderer initialization and command routing intact.
            m_action->trigger();
            dialog=m_main->findChild<QWidget *>(m_descriptor.objectName);
        }
        if(!dialog || !dialog->isVisible() || !dialog->isWindow())return;
        auto anchor=dialog->findChild<QWidget *>("btnWaveformViewerOptions");
        auto row=anchor ? qobject_cast<QBoxLayout *>(anchor->parentWidget()->layout()) : nullptr;
        auto title=dialog->findChild<QWidget *>("titleFrame");
        if(!row || !title)return; // Leave native Scopes usable if its header changed.
        const bool created=!m_host;
        if(created) {
            m_host=new PaneFloatingWindow;
            m_host->setObjectName("unboundFloating_"+m_key);m_host->setWindowTitle("Scopes");
            m_host->setProperty("unboundPage",m_page->objectName());
            m_host->setAttribute(Qt::WA_ShowWithoutActivating);
            inheritPaneTaskbarIdentity(m_host,m_main);
            m_host->resize(dialog->size());m_host->installEventFilter(this);
        }
        const auto error=m_content.adopt(m_page,dialog,m_host,m_page,false);
        if(!error.isEmpty()) {
            if(created) { delete m_host.data(); m_host=nullptr; }
            check(error);return;
        }
        m_embedded=true;
        m_expand=new ColorExpandGuard(m_host,this);
        m_button=new UndockButton(anchor->parentWidget());
        m_button->setObjectName("resolvePaneUndockButton");m_button->setProperty("unboundPaneName",m_key);
        m_button->setIcon(QIcon(new UndockIconEngine));m_button->setIconSize(QSize(20,20));
        m_button->setFixedSize(20,20);m_button->setCheckable(true);m_button->setFocusPolicy(Qt::NoFocus);
        m_button->setFloatingState(true);m_button->setToolTip("Click to close; drag to move");m_button->setAccessibleName("Close Scopes");
        const QPointer<PageScopes> self(this);
        m_button->contextMenu=[self](QWidget *button,const QPoint &position){if(self && self->contextMenu)self->contextMenu(button,position);};
        connect(m_button,&QToolButton::clicked,this,[this]{close();});
        row->insertWidget(row->indexOf(anchor),m_button,0,Qt::AlignVCenter);m_button->show();
        m_drag=new PaneHeaderDrag(title,this);
        m_host->setProperty("unboundKeepAtop",m_settings.keepAtop(m_key));
        applyPaneDarkCaption(m_host,m_main);
        const auto geometry=m_settings.geometry(m_key);
        if(geometry.isEmpty())centerNewPane(m_host,panePlacementWorkArea(m_page));
        else applyGeometry(geometry);
        m_host->show();
        if(geometry.isEmpty())centerNewPane(m_host,panePlacementWorkArea(m_page));
        else applyGeometry(geometry);
        ensureReachablePaneGeometry(m_host);
        if(!m_mainGeometry)m_mainGeometry=new PaneMainResizeGeometry(m_host,m_main,[self](const QByteArray &bytes){
            if(self && self->m_host){self->m_host->restoreGeometry(bytes);restoreReachablePaneClientGeometry(self->m_host,bytes);}
        });
        flushGeometry();
    }
    bool release() {
        if(!m_embedded)return true;
        QScopedValueRollback<bool> changing(m_mutating,true);
        if(!m_content.stop())return false;
        delete m_drag.data();m_drag=nullptr;
        delete m_button.data();m_button=nullptr;
        delete m_expand.data();m_expand=nullptr;
        m_embedded=false;return true;
    }
    QPointer<QWidget> m_main,m_page;
    PaneSettings &m_settings;
    const PaneCatalogue::PaneDescriptor &m_descriptor;
    const QString m_key;
    NativeScopesContent m_content;
    QPointer<QAction> m_action;
    QMetaObject::Connection m_actionConnection;
    QPointer<PaneFloatingWindow> m_host;
    QPointer<UndockButton> m_button;
    QPointer<PaneHeaderDrag> m_drag;
    QPointer<ColorExpandGuard> m_expand;
    QPointer<PaneMainResizeGeometry> m_mainGeometry;
    QTimer m_save;
    LayoutPendingWork m_work;
    bool m_enabled=false,m_embedded=false,m_mutating=false,m_queued=false,m_stopping=false;
    bool m_activateRequested=false;
};
}
