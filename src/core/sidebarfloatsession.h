// SPDX-License-Identifier: MIT
#ifndef UNBOUND_SIDEBARFLOATSESSION_H
#define UNBOUND_SIDEBARFLOATSESSION_H

#include <QBoxLayout>
#include <QAbstractButton>
#include <QAction>
#include <QGridLayout>
#include <QCloseEvent>
#include <QLabel>
#include <QPointer>
#include <QPropertyAnimation>
#include <QScopedValueRollback>
#include <QTimer>
#include <QSplitter>
#include <QWidget>
#include <functional>
#include <memory>
#include "windowintegration.h"
#include "layoutreadiness.h"
#include "mediametadataspace.h"
#include "nodescanvasbounds.h"
#include "paneactivationbridge.h"
#include "auditionplayeractivation.h"
#include "paneheaderdrag.h"
#include "paneundockdrag.h"
#include "panecatalogue.h"
#include "paneelidinglabels.h"
#include "panedockingguard.h"
#include "colorclipsadapter.h"
#include "colorexpandguard.h"
#include "colornativepalette.h"
#include "colortimelineheader.h"
#include "colortoolactivation.h"
#include "colorwheelsminimum.h"
#include "activestacksize.h"
#include "layoutrestorepolicy.h"
#include "panegeometryrestore.h"
#include "panegeometrytransaction.h"
#include "panemainresizegeometry.h"
#include "cinemapanevisibility.h"

namespace Unbound {
// Move the entire layout, including all widgets/spacers/stretch factors. This
// preserves multi-part panes such as Edit Index without guessing a content child.
// A hidden outer slot is normal when the user selects another sidebar toggle.
class SidebarFloatSession : public QObject
{
public:
    explicit SidebarFloatSession(QObject *parent = nullptr) : QObject(parent)
    {
        m_geometryTimer = new QTimer(this);
        m_geometryTimer->setSingleShot(true);
        m_geometryTimer->setInterval(750);
        connect(m_geometryTimer, &QTimer::timeout, this, [this] { rememberGeometry(); });
        m_returnFade = new QPropertyAnimation(this);
        m_returnFade->setPropertyName("windowOpacity");
        m_returnFade->setDuration(150);
        m_returnFade->setStartValue(0.0);
        m_returnFade->setEndValue(1.0);
        m_returnFade->setEasingCurve(QEasingCurve::OutCubic);
    }
    ~SidebarFloatSession() override
    {
        m_dockingGuard.cancel();
        report = {};
        restore();
        if (m_host && m_slot && cinemaBorrowingColorViewer(m_content)) {
            // At shutdown Resolve may still have a queued return to this host.
            // Keep its return address alive until the native workspace is destroyed.
            m_content->setProperty(floatingColorViewerProperty,QVariant());
            m_host->setParent(m_slot,m_host->windowFlags());
        } else if (m_host) delete m_host.data();
    }
    std::function<void(const QString &)> report;
    std::function<void(const QByteArray &)> geometrySaved;
    std::function<void()> userDocked;
    std::function<void()> beforeDock;
    std::function<void()> dockingFailed;
    std::function<void()> dockingSucceeded;
    void setColorToolTray(ColorToolTray *tray) { m_colorToolTray=tray; }
    void setSavedGeometry(const QByteArray &geometry) { if (!active()) m_savedGeometry = geometry; }
    void setKeepAtop(bool value) {
        m_keepAtop=value;
        if(m_host) m_host->setProperty("unboundKeepAtop",value);
    }
    void applySavedGeometry(const QByteArray &geometry) {
        ++m_initialGeometryGeneration;
        if(m_mainResizeGeometry) m_mainResizeGeometry->reset(geometry);
        m_geometryTimer->stop(); m_savedGeometry=geometry;
        if(m_host && !geometry.isEmpty()) static_cast<PaneFloatingWindow *>(m_host.data())->restoreGeometry(geometry);
        preserveRestoredGeometry(geometry);
    }
    void rememberGeometry()
    {
        m_geometryTimer->stop();
        if (!m_host) return;
        if (static_cast<PaneFloatingWindow *>(m_host.data())->interactiveDragActive()) {
            m_geometryTimer->start();
            return;
        }
        // Keep the normal/maximized placement, never persist a minimized startup.
        if (m_host->isMinimized()) return;
        m_savedGeometry = m_host->saveGeometry();
        if (geometrySaved) geometrySaved(m_savedGeometry);
    }
    bool active() const { return !m_host.isNull(); }
    QWidget *floatingWindow() const { return m_host.data(); }
    bool suspendClipsMode(bool suspend) { return !m_clipsAdapter || m_clipsAdapter->suspendNativeMode(suspend); }
    void returnClipsToNormalMode() { if(m_clipsAdapter) m_clipsAdapter->returnToNormalMode(); }
    QString dock()
    {
        if (!active() || m_restoring) return QString();
        if(beforeDock) beforeDock();
        const auto slot=m_slot, root=m_root;
        const auto label=m_host->windowTitle();
        const bool splitter=bool(m_splitter), native=bool(m_nativeLayout);
        const auto error = restore();
        if (m_dockOnCinemaReturn) return {};
        if (error.isEmpty()) {
            if(userDocked) userDocked();
            m_dockingGuard.watch(slot,root,[this,slot,root,label,splitter,native](bool failed) {
                if(!failed) { if(dockingSucceeded) dockingSucceeded(); return; }
                if(!slot || !root || active()) return;
                // Use the same reversible transfer and the last floating geometry.
                // Automatic recovery must not activate a window or change page.
                const auto error=start(slot,label,root,splitter,false,native,false);
                if(error.isEmpty()) { if(dockingFailed) dockingFailed(); }
                else if(report) report(error);
            });
        }
        if (report) report(error);
        return error;
    }
    bool mediaMetadataUpdating() const { return m_metadataSpace && m_metadataSpace->updating(); }
    void refreshMediaMetadataSelector(QAbstractButton *button)
    {
        if(m_metadataSpace && button && m_metadataSpace->button()!=button)
            setMediaMetadataExpanded(button,m_metadataSpace->expanded());
    }
    void setMediaMetadataExpanded(QAbstractButton *button, bool expanded)
    {
        if (!m_host || !m_root || !m_slot || !button) return;
        if (!m_metadataSpace || m_metadataSpace->button()!=button) {
            m_metadataSpace.reset();
            m_metadataSpace=std::make_unique<MediaMetadataSpace>(m_slot,m_root,button);
        }
        m_metadataSpace->setExpanded(expanded);
    }
    void reclaimNativeSpace(QAbstractButton *button)
    {
        if (!m_host || !button || !button->isChecked()) return;
        if(m_slot && m_slot->objectName()==QLatin1String("m_pLightBox")) return; // Adapter reclaims the Lightbox allocation.
        const auto host = m_host;
        const auto generation = m_generation;
        // Fairlight's Mixer toggle can hide the transferred content's current
        // container (our host), whereas child-only recovery suffices for Edit.
        const bool restoreHost = m_slot && m_slot->objectName()==QLatin1String("frameTimelineMixerContainer")
            && host->isVisible();
        QList<QPointer<QWidget>> visibleContent;
        // Some Edit handlers hide their retained content pointers as well as
        // the native slot. Preserve only the floating layout's visible children;
        // explicitly hidden alternate views must stay hidden.
        if (!m_nativeLayout) for (auto child : host->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
            if (!child->isHidden()) visibleContent.append(child);
        button->click();
        // Let Resolve's queued toggle handler finish before restoring content.
        // Parent checks also make a quick dock safe before this callback runs.
        QTimer::singleShot(0, this, [this, host, visibleContent, generation, restoreHost] {
            if (!host || m_host!=host || m_generation!=generation) return;
            for (auto child : visibleContent)
                if (child && child->parentWidget() == host) child->show();
            if (restoreHost && m_root && !m_root->isVisible()) {
                m_hiddenByPage=true; // The native hide may precede page Hide.
            } else if (restoreHost && m_root && !host->isVisible()) {
                host->show();
            }
        });
    }
    void observeNativeToggle(QAbstractButton *button)
    {
        if (!active() || !button || !m_nativeLayout) return;
        m_nativeToggleConnections.append(connect(button, &QAbstractButton::clicked, this,
            [this] { queueGraphRecovery(); }));
        m_nativeToggleConnections.append(connect(button, &QAbstractButton::toggled, this,
            [this] { queueGraphRecovery(); }));
    }

    QString start(QWidget *slot, const QString &label, QWidget *pageRoot = nullptr, bool reclaimSplitterSpace = false, bool fadeIn = false, bool preserveNativeLayout = false, bool activate = true)
    {
        m_dockingGuard.cancel();
        if (active()) return QStringLiteral("This pane is already floating.");
        if (!slot || slot->isWindow() || !slot->parentWidget() || !(pageRoot ? pageRoot : slot->parentWidget())->isVisible())
            return QStringLiteral("Open this pane's Resolve page before undocking it.");
        auto layoutSlot=slot;
        const auto control=PaneCatalogue::colorControl(slot->objectName());
        if(control && m_colorToolTray)m_colorToolTray->prepareTransfer(slot);
        if(control && !control->retainedContainer.isEmpty()) {
            // Resolve looks up these tools through the native stack even when
            // another tool/page is selected. Transfer their layout contents,
            // retaining the native tool identity and its original stack slot.
            layoutSlot=slot->findChild<QWidget *>(control->retainedContainer,Qt::FindDirectChildrenOnly);
            if(!layoutSlot)
                return QStringLiteral("The native tool container is unavailable; no changes made.");
            preserveNativeLayout=false;
        }
        const bool nativePalette=ColorNativePalette::supports(slot);
        auto layout = layoutSlot->layout();
        if (!layout || (!qobject_cast<QBoxLayout *>(layout) && !qobject_cast<QGridLayout *>(layout)) || (!nativePalette && layout->count() == 0))
            return QStringLiteral("Expected a nonempty box or grid layout; no changes made.");
        auto nativeGrid = qobject_cast<QGridLayout *>(layout);
        if (!nativePalette && preserveNativeLayout && (layout->count() != 1 || !layout->itemAt(0)->widget()))
            return QStringLiteral("Expected a layout containing one content widget; no changes made.");
        const bool clips=slot->objectName()==QLatin1String("m_pLightBox")
            && pageRoot && pageRoot->objectName()==QLatin1String("WStackPage_Color");
        if(clips) {
            if(!m_clipsAdapter) {
                m_clipsAdapter=new ColorClipsAdapter(pageRoot,this);
                m_clipsAdapter->nativeDockRequested=[this] { if(active()) dock(); };
            }
            if(!m_clipsAdapter->valid()) return QStringLiteral("The native Color Lightbox layout is unavailable; no changes made.");
        }
        auto splitter = qobject_cast<QSplitter *>(slot->parentWidget());
        if (reclaimSplitterSpace && (!splitter || splitter->indexOf(slot) < 0))
            return QStringLiteral("Expected Mixer inside a QSplitter; no changes made.");
        if (reclaimSplitterSpace) {
            m_splitter = splitter;
            m_splitterSizes = splitter->sizes();
            for (int i = 0; i < splitter->count(); ++i) m_splitterWidgets.append(splitter->widget(i));
            m_slotWasHidden = slot->isHidden();
        }
        ++m_generation;
        m_slot = slot;
        m_layoutSlot = layoutSlot;
        m_root = pageRoot ? pageRoot : slot->parentWidget();
        m_layout = layout;

        auto host = new PaneFloatingWindow;
        host->setProperty("unboundKeepAtop",m_keepAtop);
        host->setProperty("unboundPage",PaneCatalogue::pageForRoot(m_root->objectName()));
        // Keep the Fairlight Media Pool's original Qt ownership/ancestor path
        // while its host remains an independent top-level window.
        if (slot->objectName()==QLatin1String("frameAudioPanelMediaPoolContainer"))
            host->setParent(slot, host->windowFlags());
        inheritPaneTaskbarIdentity(host, slot->window());
        m_host = host;
        host->setObjectName(QStringLiteral("unboundFloating_") + slot->objectName());
        host->setWindowTitle(label);
        host->resize(slot->size().expandedTo(QSize(360, 300)));

        if (nativePalette) {
            m_nativePalette=new ColorNativePalette(this);
            const auto error=m_nativePalette->start(slot,host,m_root);
            if(!error.isEmpty()) { delete host; clear(); return error; }
            m_nativePalette->dockRequested=[this] { if(active()) dock(); };
            if(slot->objectName()!=QLatin1String("scopesWidget")) {
                auto placeholder=new QLabel(QStringLiteral("%1 is floating.").arg(label),slot);
                placeholder->setObjectName(QStringLiteral("unboundSidebarPlaceholder"));
                placeholder->setAlignment(Qt::AlignCenter);
                m_placeholder=placeholder;
                layout->addWidget(placeholder); placeholder->show();
            }
        } else if (preserveNativeLayout) {
            // Retain Resolve's native layout during visibility/selector changes.
            // Move only its sole content widget and preserve its layout slot.
            m_nativeLayout = layout;
            auto item = layout->itemAt(0);
            m_content = item->widget();
            if (slot->objectName()==QLatin1String("m_pFramePlayer")
                && m_content->objectName()==QLatin1String("UiMainViewerForm"))
                m_content->setProperty(floatingColorViewerProperty,true);
            m_contentAlignment = item->alignment();
            m_contentWasHidden = m_content->isHidden();
            if (nativeGrid) nativeGrid->getItemPosition(0, &m_gridRow, &m_gridColumn, &m_gridRows, &m_gridColumns);
            else m_boxStretch=static_cast<QBoxLayout *>(layout)->stretch(0);
            layout->removeWidget(m_content);
            auto hostLayout = new QVBoxLayout(host);
            hostLayout->setContentsMargins(0, 0, 0, 0);
            hostLayout->addWidget(m_content);
            m_content->show();
            m_hostLayout = hostLayout;
            auto placeholder = new QLabel(QStringLiteral("%1 is floating.").arg(label), slot);
            placeholder->setObjectName(QStringLiteral("unboundSidebarPlaceholder"));
            placeholder->setAlignment(Qt::AlignCenter);
            m_placeholder = placeholder;
            addNativeContent(placeholder);
            placeholder->show();
            m_content->installEventFilter(this);
        } else {
        // QWidget::setLayout takes the existing layout off its previous widget
        // and reparents its child widgets into the new host.
        host->setLayout(layout);
        if (layoutSlot->layout() || host->layout() != layout) {
            delete host;
            clear();
            return QStringLiteral("Could not transfer the pane layout.");
        }
        auto placeholderLayout = new QVBoxLayout(layoutSlot);
        m_placeholderLayout = placeholderLayout;
        auto placeholder = new QLabel(QStringLiteral("%1 is floating.").arg(label), slot);
        m_placeholder = placeholder;
        placeholder->setObjectName(QStringLiteral("unboundSidebarPlaceholder"));
        placeholder->setAlignment(Qt::AlignCenter);
        placeholderLayout->addWidget(placeholder);
        placeholder->show();
        }

        m_elidingLabels=std::make_unique<PaneElidingLabels>(host,slot->objectName());
        // Native mode stacks budget hidden tools too. Their heights must not
        // constrain a floating control's selected mode. Keep the common width
        // budget; useful native minimum widths remain stable between modes.
        if(!m_nativePalette && PaneCatalogue::colorControl(slot->objectName()))
            for(auto stack:host->findChildren<QStackedWidget *>("m_WidgetPanel"))
                m_modeSizes.append(new ActiveStackSize(stack,this,false));
        if(slot->objectName()==QLatin1String("colorWheelsTab")) {
            if(auto wheels=host->findChild<QWidget *>("colorWheelsStackedWidget")) {
                // Resolve grows each wheel group's explicit minimum to its last
                // allocated width. Use the intrinsic group hints for a stable
                // floating minimum, rather than feeding that allocation back.
                const int minimum=colorWheelsMinimumWidth(wheels);
                if(minimum>0) {
                    m_wheels=wheels; m_wheelsPolicy=wheels->sizePolicy(); m_wheelsMinimum=wheels->minimumWidth();
                    auto policy=m_wheelsPolicy; policy.setHorizontalPolicy(QSizePolicy::Ignored);
                    wheels->setSizePolicy(policy); wheels->setMinimumWidth(minimum);
                    for(auto parent=wheels;parent;parent=parent->parentWidget()) {
                        if(parent->layout()) parent->layout()->invalidate();
                        parent->updateGeometry(); if(parent==host) break;
                    }
                    host->layout()->activate();
                }
            }
        }
        const bool fairlightAudition = slot->objectName() == QLatin1String("frameAudioPanelMediaPoolContainer")
            && m_root->objectName() == QLatin1String("WStackPage_Audio");
        const bool soundLibraryAudition =
            (slot->objectName() == QLatin1String("frameEditPageSoundLibrary")
                && m_root->objectName() == QLatin1String("frameEditPageWidgetsContainer"))
            || (slot->objectName() == QLatin1String("frameAudioPanelSoundLibraryContainer")
                && m_root->objectName() == QLatin1String("WStackPage_Audio"));
        if ((fairlightAudition || soundLibraryAudition)
            && m_root->window()->objectName() == QLatin1String("UiMainWindow")) {
            // One targeted lookup inside this pane per detach, before its first
            // activation (also for startup restoration). No recurring discovery.
            if (auto preview = host->findChild<QWidget *>(soundLibraryAudition
                    ? QStringLiteral("m_PlayerPreview") : QStringLiteral("previewPlayer"))) {
                m_activationBridge = new PaneActivationBridge(m_root->window(), m_root, preview, this, host->objectName());
                if(soundLibraryAudition)
                    m_auditionActivation=new AuditionPlayerActivation(host,m_root,preview,this);
                if (auto header = fairlightAudition ? preview->findChild<QWidget *>(QStringLiteral("framePlayerTime"), Qt::FindDirectChildrenOnly) : nullptr)
                    m_auditionHeaderDrag = new PaneHeaderDrag(header, this);
            }
        }
        // Bind once before the first show, using the persistent logical page
        // even when Resolve keeps the native dock slot in its auxiliary window.
        // The host is the visibility target: its native slot is hidden to reclaim
        // space. Existing audition panes retain their player visibility guard.
        if (!fairlightAudition && !soundLibraryAudition) {
            const auto descriptor=PaneCatalogue::find(slot->objectName());
            if (descriptor && descriptor->needsActivationBridge()
                && PaneCatalogue::page(descriptor->page).paneRoot==m_root->objectName()
                && m_root->window()->objectName()==QLatin1String("UiMainWindow"))
                m_activationBridge=new PaneActivationBridge(m_root->window(),m_root,host,this,host->objectName());
        }
        if(PaneCatalogue::colorControl(slot->objectName()))
            m_expandGuard=new ColorExpandGuard(host,this,slot);
        if(control && control->selectOnFloatingInput
            && m_root->objectName()==QLatin1String("WStackPage_Color"))
            m_colorToolActivation=new ColorToolActivation(host,m_root,control->selector,this,m_colorToolTray,slot);
        host->installEventFilter(this);
        m_root->installEventFilter(this);
        // If Resolve deletes the original slot, dispose only of our displaced
        // content: it would otherwise have been owned by that deleted slot.
        m_destroyConnection = connect(slot, &QObject::destroyed, this, [this]() {
            if (m_root) m_root->removeEventFilter(this);
            if (m_host) { m_host->hide(); m_host->deleteLater(); }
            clear();
        });
        if (m_splitter) {
            slot->installEventFilter(this);
            slot->hide();
        }
        // The custom Color timeline reports no useful minimum width. Keep its
        // track-label gutter plus a usable clip-bar area in Qt logical pixels.
        // Constrain only our host, before geometry recall; native docking is unchanged.
        if (slot->objectName()==QLatin1String("timelineFrame")
            && m_root->objectName()==QLatin1String("WStackPage_Color")) {
            host->setMinimumWidth(qMax(host->minimumWidth(),240));
            m_timelineHeader=new ColorTimelineHeader(host,m_content,label,this);
        }
        if(clips) {
            host->setMinimumSize(360,240);
            if(!m_clipsAdapter->start(host)) {
                restore();
                return QStringLiteral("The native Lightbox controls are unavailable; Clips remains docked.");
            }
        }

        const auto initialArea=panePlacementWorkArea(slot);
        const bool newPlacement=m_savedGeometry.isEmpty() || !host->restoreGeometry(m_savedGeometry);
        if(newPlacement) centerNewPane(host,initialArea);
        applyPaneDarkCaption(host, slot->window());
        if (fadeIn) {
            m_returnFade->setTargetObject(host);
            host->setWindowOpacity(0.0);
        }

        PaneUndockDrag::prepareHost(host);
        host->show();

        if(newPlacement) centerNewPane(host,initialArea);
        // First-time OS placement and show-time minimum sizing need the same
        // recovery as saved geometry. Never constrain subsequent user dragging.
        ensureReachablePaneGeometry(host);
        if(!newPlacement) preserveRestoredGeometry(m_savedGeometry);
        m_mainResizeGeometry=new PaneMainResizeGeometry(host,m_root->window(),[host](const QByteArray &geometry) {
            host->restoreGeometry(geometry);
        });
        if(!newPlacement) m_mainResizeGeometry->reset(m_savedGeometry);
        if(!fadeIn && activate && !PaneUndockDrag::ownsHost(host)) host->activateWindow();
        if (preserveNativeLayout && slot->objectName()==QStringLiteral("m_pFrameNodeGraph"))
            m_nodesBounds=new NodesCanvasBounds(m_content,this);
        if (fadeIn) {
            host->repaint();
            m_returnFade->start();
        }
        return QString();
    }

    QString restore()
    {
        ++m_initialGeometryGeneration;
        m_dockingGuard.cancel();
        if (!active()) return QString();
        if (m_restoring) return QString();
        if(m_colorToolTray && m_slot && PaneCatalogue::colorControl(m_slot->objectName()))m_colorToolTray->prepareTransfer(m_slot);
        // Cinema remembers the original host. A deliberate dock must give
        // Resolve the opportunity to return its viewer before retiring that host.
        if (auto cinema=cinemaBorrowingColorViewer(m_content)) {
            if (!m_dockOnCinemaReturn) {
                m_dockOnCinemaReturn=true;
                QScopedValueRollback<bool> restoring(m_restoring,true);
                auto action=m_root ? m_root->window()->findChild<QAction *>("workspaceViewerModeCinemaViewer") : nullptr;
                if (action && action->isChecked() && action->isEnabled()) action->trigger();
                else cinema->close();
            }
            if (cinemaBorrowingColorViewer(m_content)) return {};
        }
        m_dockOnCinemaReturn=false;
        // A close can arrive before the queued native-toggle recovery.
        recoverFloatingGraph();
        const bool layoutIntact = m_nativePalette ? m_nativePalette->intact() : m_nativeLayout
            ? (m_content && m_hostLayout && m_slot && m_slot->layout() == m_nativeLayout
                && m_host->layout() == m_hostLayout && m_content->parentWidget() == (m_contentReturned ? m_slot : m_host))
            : (m_slot && m_layoutSlot && m_layout && m_placeholderLayout && m_layoutSlot->layout() == m_placeholderLayout
                && m_host->layout() == m_layout);
        if (!layoutIntact || (!m_nativePalette && !m_placeholder))
            return QStringLiteral("Resolve changed this pane's layout. Restart Resolve to reset the experiment.");
        const QPointer<SidebarFloatSession> alive(this);
        m_restoring = true;
        disconnect(m_destroyConnection);
        if(m_clipsAdapter)m_clipsAdapter->prepareModeChange();
        if(!alive) return {};
        if(m_host) static_cast<PaneFloatingWindow *>(m_host.data())->finishDeferredResize();
        if(m_host) rememberGeometry();
        m_metadataSpace.reset();
        if(!alive) return {};
        delete m_timelineHeader; m_timelineHeader=nullptr;
        stopColorToolActivation();
        stopActivationBridge();
        restoreNativeExpand();
        const bool nativePalette=bool(m_nativePalette);
        if(nativePalette) {
            delete m_placeholder.data();
            const bool stopped=m_nativePalette->stop();
            if(!alive) return {};
            if(!stopped) {
                if(m_slot && m_host) {
                    if(m_slot->objectName()!=QLatin1String("scopesWidget") && m_layout) {
                        auto placeholder=new QLabel(QStringLiteral("%1 is floating.").arg(m_host->windowTitle()),m_slot);
                        placeholder->setObjectName(QStringLiteral("unboundSidebarPlaceholder"));
                        placeholder->setAlignment(Qt::AlignCenter);
                        m_placeholder=placeholder; m_layout->addWidget(placeholder); placeholder->show();
                    }
                    m_expandGuard=new ColorExpandGuard(m_host,this);
                    m_destroyConnection = connect(m_slot, &QObject::destroyed, this, [this]() {
                        if (m_root) m_root->removeEventFilter(this);
                        if (m_host) { m_host->hide(); m_host->deleteLater(); }
                        clear();
                    });
                    m_restoring=false;
                    return QStringLiteral("DaVinci Resolve could not return this palette; it remains floating.");
                }
                // Slot or host vanished during stop(); retire the session cleanly.
                auto survivingHost=m_host.data();
                clear();
                if(survivingHost) { survivingHost->hide(); survivingHost->deleteLater(); }
                m_restoring=false;
                return {};
            }
            delete m_nativePalette; m_nativePalette=nullptr;
        }
        m_elidingLabels.reset();
        restoreModeSizes();
        restoreWheelsPolicy();
        if (m_root) m_root->removeEventFilter(this);
        if (m_host) m_host->removeEventFilter(this);
        if (m_nativeLayout) {
            if (m_content) m_content->removeEventFilter(this);
            if (!m_contentReturned && m_hostLayout && m_content) m_hostLayout->removeWidget(m_content);
            delete m_placeholder.data();
            if (!m_contentReturned && m_content && m_slot) addNativeContent(m_content);
            if (m_content) m_content->setVisible(!m_contentWasHidden);
        } else if(!nativePalette) {
            delete m_placeholderLayout.data();
            delete m_placeholder.data();
            if (m_layoutSlot && m_layout) m_layoutSlot->setLayout(m_layout);
        }
        if(m_clipsAdapter) m_clipsAdapter->stop();
        if(!alive) return {};
        if (m_layout) m_layout->activate();
        if (m_splitter && m_slot) {
            m_slot->removeEventFilter(this);
            m_slot->setVisible(!m_slotWasHidden);
            bool sameChildren = m_splitter->count() == m_splitterWidgets.size();
            for (int i = 0; sameChildren && i < m_splitterWidgets.size(); ++i)
                sameChildren = m_splitterWidgets[i] && m_splitter->widget(i) == m_splitterWidgets[i];
            if (sameChildren) m_splitter->setSizes(m_splitterSizes);
        }
        // Other sidebar slots retain their current toolbar visibility.
        auto host = m_host.data();
        clear();
        if (host) {
            host->hide();
            host->deleteLater();
        }
        m_restoring = false;
        return QString();
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == m_content && !m_restoring && !m_recoveringGraph
            && (event->type() == QEvent::ParentChange || event->type() == QEvent::Hide))
            queueGraphRecovery();
        if (object == m_host && (event->type() == QEvent::Move || event->type() == QEvent::Resize
            || event->type() == QEvent::WindowStateChange)) m_geometryTimer->start();
        if (object == m_root && !m_restoring && m_host) {
            if (event->type() == QEvent::Hide) {
                onPanePageHide(this,m_root,m_host,[this,generation=m_generation] {
                    if(m_host && m_generation==generation) hideForPage();
                });
            } else if (event->type() == QEvent::Show && m_hiddenByPage) {
                m_pageReturnWork.set(m_host);
                const auto generation = m_generation;
                // Let Resolve finish the page's Show handling before revealing
                // its floating windows. Do not pump a nested event loop.
                QTimer::singleShot(0, this, [this, generation]() {
                    if(m_generation!=generation)return;
                    m_pageReturnWork.clear();
                    if (!m_host || !m_root || !m_root->isVisible() || !m_hiddenByPage || m_generation != generation) return;
                    m_hiddenByPage = false;
                    if(m_nativePalette && !m_nativePalette->resumeForPage()) {
                        m_hiddenByPage=true;return;
                    }
                    if(m_nativePageSuspended) {
                        m_expandGuard=new ColorExpandGuard(m_host,this);m_nativePageSuspended=false;
                    }
                    returnSharedContent(false);
                    const auto returningGeometry=m_mainResizeGeometry
                        ?m_mainResizeGeometry->intendedGeometry(m_savedGeometry):m_savedGeometry;
                    if (m_host->layout()) m_host->layout()->activate();
                    applyPaneDarkCaption(m_host, m_root->window());
                    // Returning pages reuse their windows at full opacity.
                    // Cancel any initial-restoration fade still in progress.
                    m_returnFade->stop();
                    m_host->setWindowOpacity(1.0);
                    m_host->show();
                    // Native palettes can briefly grow their minimum on page
                    // return just as on recall. Preserve the outgoing working
                    // size through those layout requests, not a preset snapshot.
                    preserveRestoredGeometry(returningGeometry);
                    // Reuse the existing widget tree and let Qt coalesce its
                    // pending paints. Forcing a synchronous repaint here makes
                    // every returning pane finish painting before the next can
                    // appear, producing a sequential rebuild look.
                    m_host->update();
                });
            }
        }
        if (object == m_slot && m_splitter && !m_restoring && event->type() == QEvent::Show) {
            const auto generation = m_generation;
            QTimer::singleShot(0, this, [this, generation]() {
                if (active() && m_splitter && m_slot && m_generation == generation) m_slot->hide();
            });
        }
        if (object == m_host && (event->type() == QEvent::WindowActivate || event->type() == QEvent::WindowDeactivate)) {
            QTimer::singleShot(0, this, [this]() {
                if (m_host && m_root) applyPaneDarkCaption(m_host, m_root->window());
            });
        }
        if (object == m_host && event->type() == QEvent::Close) {
            const auto error = dock();
            static_cast<QCloseEvent *>(event)->setAccepted(error.isEmpty());
            return true;
        }
        return QObject::eventFilter(object, event);
    }

private:
    void hideForPage() {
        m_hiddenByPage = m_hiddenByPage || m_host->isVisible();
        if (m_hiddenByPage) {
            m_pageReturnWork.clear();
            static_cast<PaneFloatingWindow *>(m_host.data())->finishDeferredResize();
            rememberGeometry();
            m_returnFade->stop();
        }
        returnSharedContent(true);
        if(m_nativePalette && m_root->window()->isVisible() && !m_root->window()->isMinimized())
            if(m_nativePalette->suspendForPage()) {
                restoreNativeExpand();m_nativePageSuspended=true;
            }
        // Native shared windows must retire their visible state before
        // hiding the host suppresses their own visibility transition.
        if(m_hiddenByPage) {
            m_host->hide();
            m_host->setWindowOpacity(1.0);
        }
    }
    void preserveRestoredGeometry(const QByteArray &requested) {
        auto host=static_cast<PaneFloatingWindow *>(m_host.data());
        if(!host || host->isMaximized() || host->isFullScreen()) return;
        QRect client;
        if(!readRectangle(qtGeometryJson(requested).value("clientRect"),client)) return;
        const auto state=host->windowState();
        const auto generation=++m_initialGeometryGeneration;
        QPointer<SidebarFloatSession> session(this);
        new PaneGeometryTransaction(host,client.size(),[session,host,state,generation] {
            return session && session->m_host==host && generation==session->m_initialGeometryGeneration
                && host->windowState()==state;
        },[host,requested] { host->restoreGeometry(requested); });
    }
    void stopActivationBridge()
    {
        delete m_auditionActivation; m_auditionActivation=nullptr;
        delete m_auditionHeaderDrag; m_auditionHeaderDrag = nullptr;
        if (!m_activationBridge) return;
        m_activationBridge->stop();
        // Native event processing can dock reentrantly. Keep the stopped filter
        // alive until its synthetic notification has finished unwinding.
        m_activationBridge->deleteLater();
        m_activationBridge = nullptr;
    }
    void stopColorToolActivation() {
        if(!m_colorToolActivation)return;
        m_colorToolActivation->stop();
        m_colorToolActivation->deleteLater();
        m_colorToolActivation=nullptr;
    }
    void restoreModeSizes() { qDeleteAll(m_modeSizes); m_modeSizes.clear(); }
    QList<ActiveStackSize *> m_modeSizes;
    void restoreWheelsPolicy() {
        if(m_wheels) { m_wheels->setSizePolicy(m_wheelsPolicy); m_wheels->setMinimumWidth(m_wheelsMinimum); }
        m_wheels=nullptr;
    }
    QPointer<QWidget> m_wheels;
    QSizePolicy m_wheelsPolicy;
    int m_wheelsMinimum=0;
    void addNativeContent(QWidget *widget)
    {
        if (auto grid=qobject_cast<QGridLayout *>(m_nativeLayout.data()))
            grid->addWidget(widget,m_gridRow,m_gridColumn,m_gridRows,m_gridColumns,m_contentAlignment);
        else if (auto box=qobject_cast<QBoxLayout *>(m_nativeLayout.data()))
            box->insertWidget(0,widget,m_boxStretch,m_contentAlignment);
    }
    void queueGraphRecovery()
    {
        if (m_graphRecoveryQueued || m_restoring || !m_nativeLayout) return;
        m_graphRecoveryQueued = true;
        const auto generation = m_generation;
        // Resolve's toolbar handler must finish hiding/reallocating the native
        // slot first. It may also move or hide the graph; reclaim only that
        // graph, leaving its toolbar state and the native slot untouched.
        QTimer::singleShot(0, this, [this, generation] {
            if (generation != m_generation) return;
            m_graphRecoveryQueued = false;
            if (m_dockOnCinemaReturn && !cinemaBorrowingColorViewer(m_content)) dock();
            else recoverFloatingGraph();
        });
    }
    void recoverFloatingGraph()
    {
        if (m_contentReturned || m_restoring || m_recoveringGraph || !m_nativeLayout || !m_slot
            || m_slot->layout() != m_nativeLayout || !m_content || !m_host || !m_hostLayout
            || m_host->layout() != m_hostLayout || cinemaBorrowingColorViewer(m_content)) return;
        m_recoveringGraph = true;
        if (m_content->parentWidget() != m_host || m_hostLayout->indexOf(m_content) < 0)
            m_hostLayout->addWidget(m_content);
        if (m_content->isHidden()) m_content->show();
        m_recoveringGraph = false;
    }
    void returnSharedContent(bool returned)
    {
        // Resolve moves the same Clips slot into Fusion. Keep Color's host and
        // floating intent, but let the native page borrow its real content.
        if(!m_clipsAdapter || !m_nativeLayout || !m_content || !m_slot || !m_hostLayout
            || returned==m_contentReturned) return;
        m_recoveringGraph=true;
        m_contentReturned=returned;
        if(returned) {
            if(m_placeholder) {
                m_nativeLayout->removeWidget(m_placeholder);
                m_placeholder->hide();
            }
            m_hostLayout->removeWidget(m_content);
            addNativeContent(m_content);
        } else {
            m_nativeLayout->removeWidget(m_content);
            m_hostLayout->addWidget(m_content);
            if(m_placeholder) {
                addNativeContent(m_placeholder);
                m_placeholder->show();
            }
        }
        m_content->show();
        m_recoveringGraph=false;
    }
    void restoreNativeExpand() { delete m_expandGuard; m_expandGuard=nullptr; }
    ColorExpandGuard *m_expandGuard=nullptr;
    ColorNativePalette *m_nativePalette=nullptr;
    void clear()
    {
        m_pageReturnWork.clear();
        m_metadataSpace.reset();
        delete m_mainResizeGeometry; m_mainResizeGeometry=nullptr;
        delete m_timelineHeader; m_timelineHeader=nullptr;
        delete m_nativePalette; m_nativePalette=nullptr;
        restoreNativeExpand();
        stopColorToolActivation();
        stopActivationBridge();
        m_elidingLabels.reset();
        restoreModeSizes();
        restoreWheelsPolicy();
        delete m_nodesBounds; m_nodesBounds=nullptr;
        m_geometryTimer->stop();
        m_returnFade->stop();
        m_returnFade->setTargetObject(nullptr);
        for (const auto &connection : m_nativeToggleConnections) disconnect(connection);
        m_nativeToggleConnections.clear();
        if (m_content) {
            m_content->removeEventFilter(this);
            if (m_content->property(floatingColorViewerProperty).toBool())
                m_content->setProperty(floatingColorViewerProperty,QVariant());
        }
        m_graphRecoveryQueued = false;
        m_dockOnCinemaReturn = false;
        m_contentReturned = false;
        m_nativePageSuspended = false;
        m_nativeLayout = nullptr; m_hostLayout = nullptr; m_content = nullptr;
        m_hiddenByPage = false;
        m_splitter = nullptr; m_splitterSizes.clear(); m_splitterWidgets.clear();
        m_slot = nullptr; m_layoutSlot=nullptr; m_root = nullptr; m_host = nullptr;
        m_layout = nullptr; m_placeholderLayout = nullptr; m_placeholder = nullptr;
    }
    QPointer<QWidget> m_slot, m_layoutSlot, m_root, m_host, m_placeholder;
    QPointer<PaneMainResizeGeometry> m_mainResizeGeometry;
    std::unique_ptr<PaneElidingLabels> m_elidingLabels;
    std::unique_ptr<MediaMetadataSpace> m_metadataSpace;
    NodesCanvasBounds *m_nodesBounds=nullptr;
    ColorClipsAdapter *m_clipsAdapter=nullptr;
    ColorTimelineHeader *m_timelineHeader=nullptr;
    QPointer<PaneActivationBridge> m_activationBridge;
    QPointer<ColorToolTray> m_colorToolTray;
    QPointer<ColorToolActivation> m_colorToolActivation;
    QPointer<AuditionPlayerActivation> m_auditionActivation;
    PaneHeaderDrag *m_auditionHeaderDrag = nullptr;
    QPointer<QLayout> m_layout;
    QPointer<QLayout> m_nativeLayout;
    int m_boxStretch=0;
    QPointer<QLayout> m_hostLayout;
    QPointer<QWidget> m_content;
    QList<QMetaObject::Connection> m_nativeToggleConnections;
    bool m_graphRecoveryQueued = false;
    bool m_dockOnCinemaReturn = false;
    bool m_contentReturned = false;
    bool m_nativePageSuspended = false;
    bool m_recoveringGraph = false;
    Qt::Alignment m_contentAlignment;
    int m_gridRow = 0, m_gridColumn = 0, m_gridRows = 1, m_gridColumns = 1;
    bool m_contentWasHidden = false;
    QPointer<QBoxLayout> m_placeholderLayout;
    QPointer<QSplitter> m_splitter;
    QList<int> m_splitterSizes;
    QList<QPointer<QWidget>> m_splitterWidgets;
    bool m_slotWasHidden = false;
    QTimer *m_geometryTimer = nullptr;
    QPropertyAnimation *m_returnFade = nullptr;
    QMetaObject::Connection m_destroyConnection;
    QByteArray m_savedGeometry; // Retained across restore/start for this pane.
    unsigned m_initialGeometryGeneration=0;
    bool m_keepAtop=false;
    unsigned m_generation = 0;
    bool m_hiddenByPage = false;
    bool m_restoring = false;
    PaneDockingGuard m_dockingGuard{this};
    LayoutPendingWork m_pageReturnWork;
};
}
#endif
