// SPDX-License-Identifier: MIT
#import <AppKit/AppKit.h>
#include "windowbackend.h"
#include "appeventhub.h"
#include "quirks/keywindowfocus.h"
#include "panesnap.h"
#include "panegridsnap.h"
#include "panegridguide.h"
#include "geometryjson.h"
#include "panegeometryrestore.h"
#include "panewindowappearance.h"
#include "windowinteraction.h"
#include "resizeinput.h"
#include <QApplication>
#include <QCursor>
#include <QElapsedTimer>
#include <QEvent>
#include <QIcon>
#include <QLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QTimer>
#include <QWindow>

namespace Unbound {
static NSWindow *nativeWindow(QWidget *widget)
{
    if (!widget || !widget->testAttribute(Qt::WA_WState_Created)
        || QGuiApplication::platformName()!=QLatin1String("cocoa")) return nil;
    return reinterpret_cast<NSView *>(widget->effectiveWinId()).window;
}
static bool primaryDesktopTop(CGFloat &top)
{
    NSScreen *first = NSScreen.screens.firstObject;
    if (!first) return false;
    top = NSMaxY(first.frame);
    return true;
}
// QWidget geometry and QCursor are logical, top-left screen coordinates.
// Cocoa frames are bottom-left points. Only native event hit-testing uses Cocoa;
// all snap proposals and constraints stay in Qt coordinates.
class MacWindowInteraction : public QObject {
public:
    MacWindowInteraction(QWidget *window, bool floating) : m_window(window), m_floating(floating)
    {
        if (!m_floating) {
            auto native=nativeWindow(m_window);
            if (native && (native.styleMask & NSWindowStyleMaskFullSizeContentView)) {
                // Resolve moves its integrated title bar through QWidget::move.
                // Cocoa's concurrent window-server drag can deliver competing
                // positions even outside snap zones. Leave movement to Resolve;
                // NSWindow resizing and our shared snap policy remain active.
                m_hostDragWindow=native;
                m_originalMovable=native.movable;
                native.movable=NO;
            }
        }
        m_clock.start();
        m_frame.setInterval(PaneSnapFrameIntervalMs); m_frame.setTimerType(Qt::PreciseTimer);
        connect(&m_frame, &QTimer::timeout, this, [this] { update(m_cursor); });
        m_events.subscribe(this,{QEvent::ApplicationDeactivate,QEvent::Hide,QEvent::Destroy,QEvent::MouseButtonRelease});
        QPointer<MacWindowInteraction> alive(this);
        m_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:
            NSEventMaskLeftMouseDown | NSEventMaskLeftMouseDragged | NSEventMaskLeftMouseUp | NSEventMaskKeyDown | NSEventMaskFlagsChanged
            handler:^NSEvent *(NSEvent *event) {
                return alive ? alive->nativeEvent(event) : event;
            }];
        auto center = NSNotificationCenter.defaultCenter;
        m_beginResize = [center addObserverForName:NSWindowWillStartLiveResizeNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
            if (!alive || note.object != nativeWindow(alive->m_window)) return;
            alive->mainResizeGesture(true);
            if ((!alive->m_floating && !alive->m_resizePress) || alive->m_button) return;
            // Cocoa owns the cursor and its complete edge/corner hit regions.
            // Some native resize starts lie outside our thin frame press band.
            if (!alive->m_active) alive->begin({},false,true);
            else alive->m_nativeResize=true;
            if (alive->m_active && alive->m_floating) alive->deferLayout();
        }];
        m_move = [center addObserverForName:NSWindowDidMoveNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
            if (!alive || note.object != nativeWindow(alive->m_window) || !alive->followsNativeFrame() || alive->m_applying) return;
            if (!alive->m_active && alive->m_pendingTitleDrag) {
                alive->m_pendingTitleDrag = false;
                if (alive->begin({})) alive->m_start = alive->m_pendingTitleStart;
            }
            if (alive->m_active) alive->updateNativeGeometry();
        }];
        m_resize = [center addObserverForName:NSWindowDidResizeNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
            if (alive && note.object == nativeWindow(alive->m_window) && alive->followsNativeFrame() && alive->m_active && !alive->m_applying)
                alive->updateNativeGeometry();
        }];
        m_end = [center addObserverForName:NSWindowDidEndLiveResizeNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
            if (!alive || note.object != nativeWindow(alive->m_window)) return;
            if (alive->followsNativeFrame()) alive->finish(false);
            alive->mainResizeGesture(false);
        }];
    }
    ~MacWindowInteraction() override
    {
        // Never mutate geometry or show overlays while the owning widget is tearing down.
        m_active = m_button = m_nativeResize = m_resizePress = m_pendingTitleDrag = false;
        m_frame.stop();
        m_gridGuide.hide();
        if (m_layout) { auto layout=m_layout.data(); m_layout=nullptr; layout->setEnabled(true); }
        mainResizeGesture(false);
        if (m_hostDragWindow && nativeWindow(m_window)==m_hostDragWindow)
            m_hostDragWindow.movable=m_originalMovable;
        m_events.unsubscribe();
        if (m_monitor) [NSEvent removeMonitor:m_monitor];
        for (id observer : {m_beginResize, m_move, m_resize, m_end}) if (observer) [NSNotificationCenter.defaultCenter removeObserver:observer];
    }
    bool active() const { return m_active; }
    bool begin(Qt::Edges edges, bool button = false, bool nativeResize = false, bool activate = true)
    {
        if (!m_window || !m_window->isVisible() || m_active || m_window->isFullScreen()) return false;
        ++m_gesture;
        m_releasePending=false;
        WindowInteractionEvent::notify(m_window);
        if (m_window->isMaximized()) m_window->showNormal();
        m_edges = edges; m_button = button; m_nativeResize = nativeResize; m_active = true;
        if (activate) m_window->activateWindow();
        m_start = m_window->geometry(); m_startCursor = m_cursor = QCursor::pos();
        m_nativeProposal = m_target = m_start;
        m_margins = QMargins(m_start.left()-m_window->frameGeometry().left(), m_start.top()-m_window->frameGeometry().top(),
            m_window->frameGeometry().right()-m_start.right(), m_window->frameGeometry().bottom()-m_start.bottom());
        m_minimum = m_window->minimumSize().expandedTo(m_window->minimumSizeHint()).expandedTo(QSize(1,1));
        m_maximum = m_window->maximumSize().expandedTo(m_minimum);
        m_targets.clear(); m_areas.clear(); m_transition.reset();m_grid.reset();m_gridMode=false;
        for (auto peer : QApplication::topLevelWidgets())
            if (peer != m_window && peer->isVisible() && !peer->isMinimized()
                && (peer->property("unboundFloatingWindow").toBool() || peer->objectName() == "UiMainWindow"))
                m_targets.append(peer->frameGeometry());
        for (auto screen : QGuiApplication::screens()) m_areas.append(screen->availableGeometry());
        if (m_floating && (edges || nativeResize)) deferLayout();
        return true;
    }
    void deferLayout()
    {
        if (m_window && !m_layout && m_window->layout() && m_window->layout()->isEnabled()) {
            m_layout = m_window->layout(); m_layout->setEnabled(false);
        }
    }
    void update(QPoint cursor, bool settle = false)
    {
        if (!m_active || !m_window || m_applying) return;
        m_cursor = cursor;
        const QPoint delta = cursor - m_startCursor;
        QRect desired = followsNativeFrame() ? m_nativeProposal : m_start;
        const bool moving = !m_edges && !m_nativeResize;
        const bool left = moving || m_edges.testFlag(Qt::LeftEdge), right = moving || m_edges.testFlag(Qt::RightEdge);
        const bool top = moving || m_edges.testFlag(Qt::TopEdge), bottom = moving || m_edges.testFlag(Qt::BottomEdge);
        if (!followsNativeFrame() && moving) desired.translate(delta);
        QRect frame = desired.marginsAdded(m_margins);
        QPoint correction, engaged;
        const bool bypass = ([NSEvent modifierFlags] & NSEventModifierFlagOption) != 0;
        const bool grid=([NSEvent modifierFlags]&NSEventModifierFlagShift)!=0;
        if(grid!=m_gridMode) {m_grid.reset();m_transition.reset();m_gridMode=grid;}
        if(grid && !bypass)m_gridGuide.show(paneGridArea(cursor,m_areas));else m_gridGuide.hide();
        if(!bypass && grid) correction=m_grid.offset(frame,paneGridArea(cursor,m_areas),PaneGridSpacing,left,right,top,bottom,
            m_minimum+QSize(m_margins.left()+m_margins.right(),m_margins.top()+m_margins.bottom()),
            m_maximum+QSize(m_margins.left()+m_margins.right(),m_margins.top()+m_margins.bottom()),&engaged);
        else if (!bypass) correction = paneSnapOffset(frame, m_targets, PaneSnapDistance, left, right, top, bottom,
            m_minimum+QSize(m_margins.left()+m_margins.right(),m_margins.top()+m_margins.bottom()),
            m_maximum+QSize(m_margins.left()+m_margins.right(),m_margins.top()+m_margins.bottom()),m_areas,&engaged);
        if (bypass) { m_transition.reset();m_grid.reset(); m_frame.stop(); }
        else if (!settle) {
            correction = m_transition.update(correction,engaged,m_clock.elapsed(),m_grid.takeChanged());
            if (m_transition.animating()) { if (!m_frame.isActive()) m_frame.start(); }
            else m_frame.stop();
        }
        if (moving) frame.translate(correction);
        else {
            if (left) frame.setLeft(frame.left()+correction.x());
            if (right) frame.setRight(frame.right()+correction.x());
            if (top) frame.setTop(frame.top()+correction.y());
            if (bottom) frame.setBottom(frame.bottom()+correction.y());
        }
        m_target = frame.marginsRemoved(m_margins);
        applyGeometry(m_target);
    }
    void finish(bool cancel, bool settle = true)
    {
        if (m_active && m_window) {
            if (cancel) applyGeometry(m_start);
            else if (settle) {
                update(m_cursor,true);
                if (followsNativeFrame()) {
                    // The local mouse-up monitor runs before Cocoa finishes its
                    // native gesture. Cocoa may subsequently publish its final
                    // unsnapped frame. Commit the exact target once more after
                    // that event has returned, without recomputing it from the
                    // native frame or an intermediate animation position.
                    queueFinalCommit(m_target);
                }
            }
        }
        m_active = m_button = m_nativeResize = m_resizePress = m_pendingTitleDrag = false; m_frame.stop();m_gridGuide.hide();
        if (m_layout) { auto layout=m_layout.data(); m_layout=nullptr; layout->setEnabled(true); layout->invalidate(); layout->activate(); }
    }
protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object==m_window && event->type()==QEvent::Destroy) {
            ++m_gesture; m_releasePending=false; m_pendingTitleDrag=false;
            m_active=m_button=m_nativeResize=m_resizePress=false;
            m_frame.stop(); m_gridGuide.hide(); m_layout=nullptr;
            mainResizeGesture(false);
            return false;
        }
        if (event->type()==QEvent::ApplicationDeactivate
            || (object==m_window && event->type()==QEvent::Hide)) {
            ++m_gesture; m_releasePending=false; m_pendingTitleDrag=false;
            if (m_active) finish(true);
        }
        if (m_releasePending && m_window && event->type()==QEvent::MouseButtonRelease) {
            const auto mouse=static_cast<QMouseEvent *>(event);
            const auto widget=qobject_cast<QWidget *>(object);
            if (mouse->button()==Qt::LeftButton && mouse->timestamp()==m_releaseTimestamp
                && (object==m_window->windowHandle() || (widget && widget->window()==m_window))) {
                // Resolve's custom title bar receives Qt's queued release after
                // Cocoa's monitor and can move back to its unsnapped position.
                // Let that handler run normally, then commit this gesture's
                // saved target. Cocoa and Qt 5.15 use the same timestamp in ms;
                // matching it excludes unrelated later releases and restores.
                m_releasePending=false;
                queueFinalCommit(m_releaseTarget);
            }
        }
        return false;
    }
private:
    void mainResizeGesture(bool started) {
        if(m_floating || m_mainResizing==started) return;
        m_mainResizing=started;
        MainWindowResizeEvent::notify(m_window,started);
    }
    bool m_mainResizing=false;
    bool followsNativeFrame() const { return !m_floating || m_nativeResize; }
    void queueFinalCommit(const QRect &target)
    {
        const auto gesture=m_gesture;
        QTimer::singleShot(0,this,[this,target,gesture] {
            if (m_window && !m_active && gesture==m_gesture && m_window->isVisible()
                && !m_window->isMaximized() && !m_window->isFullScreen()) applyGeometry(target);
        });
    }
    void applyGeometry(const QRect &target)
    {
        m_applying=true;
        if (m_floating && m_button) {
            if (target!=m_window->geometry()) m_window->setGeometry(target);
        } else if (auto native=nativeWindow(m_window)) {
            // Qt's cached geometry can still describe our previous correction
            // while Cocoa is delivering a new native frame. Compare and apply
            // in native coordinates so that cache cannot suppress a correction.
            CGFloat desktopTop=0;
            if (primaryDesktopTop(desktopTop)) {
                const auto contact=target.marginsAdded(m_margins);
                const NSRect frame=NSMakeRect(contact.x(),desktopTop-contact.y()-contact.height(),
                    contact.width(),contact.height());
                if (!NSEqualRects(native.frame,frame)) [native setFrame:frame display:YES];
            }
        }
        m_applying=false;
    }
    void updateNativeGeometry()
    {
        auto native = nativeWindow(m_window);
        CGFloat desktopTop = 0;
        if (!native || !m_active || m_applying || !primaryDesktopTop(desktopTop)) return;
        // Cocoa owns frame resizing and main-window movement and constraints.
        // Read its proposed frame directly: Qt geometry/cursor delivery can lag
        // the native notification. Keep this proposal separate from our snap
        // corrections so animation/release cannot feed an adjusted frame back in.
        const NSRect frame = native.frame;
        const QRect contact(qRound(frame.origin.x), qRound(desktopTop-NSMaxY(frame)),
            qRound(frame.size.width), qRound(frame.size.height));
        m_nativeProposal = contact.marginsRemoved(m_margins);
        if (m_nativeResize) {
            // Infer the actual moving edges from Cocoa's proposal, not a second
            // hit test that can disagree with its diagonal resize cursor. Keep
            // edges already observed if one axis pauses or returns to its start.
            if (m_nativeProposal.left()!=m_start.left()) m_edges|=Qt::LeftEdge;
            if (m_nativeProposal.right()!=m_start.right()) m_edges|=Qt::RightEdge;
            if (m_nativeProposal.top()!=m_start.top()) m_edges|=Qt::TopEdge;
            if (m_nativeProposal.bottom()!=m_start.bottom()) m_edges|=Qt::BottomEdge;
        }
        update(QCursor::pos());
    }
    NSEvent *nativeEvent(NSEvent *event)
    {
        if (event.type==NSEventTypeLeftMouseDown)
            m_resizePress=m_window && event.window==nativeWindow(m_window) && macResizePress(event);
        // Save the scope before mouse-up finishes the gesture. Ordinary content
        // clicks, header moves, keyboard shortcuts and other windows keep Shift.
        const bool resizing=m_window && !m_button &&
            ((m_active && (m_nativeResize || m_edges)) ||
             (event.window==nativeWindow(m_window) && macResizePress(event)));
        return macResizeInput(handleNativeEvent(event),resizing);
    }
    NSEvent *handleNativeEvent(NSEvent *event)
    {
        if (!m_window) return event;
        if(m_active && event.type==NSEventTypeFlagsChanged)update(m_cursor);
        if (event.type==NSEventTypeLeftMouseDown) {
            // Even a content click must invalidate the preceding gesture's
            // completion; it may trigger a layout or another placement change.
            ++m_gesture; m_releasePending=false; m_pendingTitleDrag=false;
        }
        if (event.type==NSEventTypeLeftMouseUp && m_pendingTitleDrag && !m_active) {
            m_pendingTitleDrag=false;
        }
        if (m_active && event.type == NSEventTypeKeyDown && event.keyCode == 53) { finish(true); return nil; }
        if (m_active && !m_button && event.type == NSEventTypeLeftMouseDragged) {
            if (!followsNativeFrame()) { update(QCursor::pos()); return nil; }
        }
        if (m_active && !m_button && event.type == NSEventTypeLeftMouseUp) {
            const bool consumed=!followsNativeFrame(); m_cursor=QCursor::pos(); finish(false);
            if (!m_floating) {
                m_releasePending=true;
                m_releaseTimestamp=static_cast<ulong>(event.timestamp*1000);
                m_releaseTarget=m_target;
            }
            return consumed ? nil : event;
        }
        if (event.type != NSEventTypeLeftMouseDown || event.window != nativeWindow(m_window) || m_active) return event;
        const NSRect frame=event.window.frame;
        const NSPoint p=event.locationInWindow;
        const CGFloat width=frame.size.width, height=frame.size.height;
        Qt::Edges edges;
        constexpr CGFloat border=5;
        if (p.x < border) edges |= Qt::LeftEdge;
        if (p.x >= width-border) edges |= Qt::RightEdge;
        if (p.y < border) edges |= Qt::BottomEdge;
        if (p.y >= height-border) edges |= Qt::TopEdge;
        if (m_floating) {
            // Keep the press in Cocoa's native resize path. Unbound observes
            // frame proposals for snapping and defers content layout until end.
            if (edges) begin({},false,true);
        } else {
            // Never intercept traffic-light buttons or unmaximize/snap on stationary
            // title-bar clicks. Enter main-window move snapping only once the window moves.
            for (NSWindowButton type : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
                NSButton *button = [event.window standardWindowButton:type];
                if (button && !button.hiddenOrHasHiddenAncestor
                    && NSPointInRect(p, [button convertRect:button.bounds toView:nil])) return event;
            }
            // Cocoa resize presses can lie just outside the content rectangle,
            // including below its bottom edge. Classify those edges before the
            // title bar, or our move handler restores the original window size.
            if (edges) begin(edges);
            else if (!NSPointInRect(p,event.window.contentLayoutRect)) {
                m_pendingTitleDrag=true;
                m_pendingTitleStart=m_window->geometry();
            }
        }
        return event;
    }
    QPointer<QWidget> m_window;
    QPointer<QLayout> m_layout;
    bool m_floating=false, m_active=false, m_button=false, m_applying=false, m_nativeResize=false;
    bool m_resizePress=false, m_pendingTitleDrag=false;
    Qt::Edges m_edges;
    QPoint m_startCursor, m_cursor;
    QRect m_start, m_nativeProposal, m_target, m_pendingTitleStart;
    quint64 m_gesture=0;
    bool m_releasePending=false;
    ulong m_releaseTimestamp=0;
    QRect m_releaseTarget;
    QMargins m_margins;
    QSize m_minimum, m_maximum;
    QVector<QRect> m_targets, m_areas;
    PaneSnapTransition m_transition;
    PaneGridSnap m_grid;
    PaneGridPresentation m_gridGuide;
    bool m_gridMode=false;
    QElapsedTimer m_clock;
    QTimer m_frame;
    id m_monitor=nil, m_beginResize=nil, m_move=nil, m_resize=nil, m_end=nil;
    NSWindow *m_hostDragWindow=nil; // Identity only; Resolve owns the window.
    BOOL m_originalMovable=YES;
    AppEventSubscription m_events;
};
PaneFloatingWindow::PaneFloatingWindow() : QWidget(nullptr,Qt::Window | Qt::FramelessWindowHint),
    m_interaction(new MacWindowInteraction(this,true))
{
    setAttribute(Qt::WA_QuitOnClose,false);
    setAttribute(Qt::WA_ShowWithoutActivating,true);
    setProperty("unboundFloatingWindow",true);
}
PaneFloatingWindow::~PaneFloatingWindow() = default;
bool PaneFloatingWindow::restoreGeometry(const QByteArray &bytes)
{
    const bool restored=QWidget::restoreGeometry(bytes);
    if (restored) restoreReachablePaneClientGeometry(this,bytes);
    return restored;
}
bool PaneFloatingWindow::beginButtonMove(bool activate) { return m_interaction->begin({},true,false,activate); }
void PaneFloatingWindow::updateButtonMove() { m_interaction->update(QCursor::pos()); }
void PaneFloatingWindow::finishButtonMove(bool cancel) { m_interaction->finish(cancel); }
bool PaneFloatingWindow::interactiveDragActive() const { return m_interaction->active(); }
void PaneFloatingWindow::beginDeferredResize() { m_interaction->deferLayout(); }
void PaneFloatingWindow::finishDeferredResize(bool settle) { m_interaction->finish(false, settle); }
bool PaneFloatingWindow::event(QEvent *event)
{
    const bool result=QWidget::event(event);
    if (event->type()==QEvent::Show || event->type()==QEvent::WinIdChange) applyPaneDarkCaption(this,nullptr);
    return result;
}
void PaneFloatingWindow::paintEvent(QPaintEvent *) { QPainter p(this); p.fillRect(rect(),paneWindowBackground()); }
bool applyPaneDarkCaption(QWidget *host,QWidget *)
{
    if (QGuiApplication::platformName()!=QStringLiteral("cocoa")) return false;
    host->winId(); NSWindow *window=nativeWindow(host); if (!window) return false;
    window.appearance=[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    window.backgroundColor=[NSColor colorWithWhite:PaneWindowBackgroundLevel/255.0 alpha:1];
    window.hasShadow=YES;
    window.styleMask |= NSWindowStyleMaskResizable;
    window.hidesOnDeactivate=NO;
    // WindowGroupActivation owns temporary pin levels; appearance refreshes
    // must not reset them on activation, page return or caption updates.
    window.movableByWindowBackground=NO;
    return true;
}
void inheritPaneTaskbarIdentity(QWidget *host,QWidget *mainWindow) { host->setWindowIcon(mainWindow->windowIcon()); }
MainWindowSnap::MainWindowSnap() = default;
MainWindowSnap::~MainWindowSnap() = default;
void MainWindowSnap::setWindow(QWidget *window)
{
    // The controller calls this repeatedly during discovery. Keep the observer,
    // but rebuild it if Resolve recreates the native NSWindow.
    NSWindow *native=nativeWindow(window);
    if (m_interaction && m_interaction->property("window").value<QObject *>()==window
        && m_interaction->property("nativeWindow").value<quintptr>()==reinterpret_cast<quintptr>(native)) return;
    m_interaction.reset();
    if (window) {
        m_interaction.reset(new MacWindowInteraction(window,false));
        m_interaction->setProperty("window",QVariant::fromValue<QObject *>(window));
        m_interaction->setProperty("nativeWindow",QVariant::fromValue<quintptr>(reinterpret_cast<quintptr>(native)));
    }
}
// Pin levels are temporary application-local presentation state. Retain native
// windows until their original level is restored, including native recreation.
class CocoaGroupLevels {
public:
    using Levels = QList<QPair<QPointer<QWidget>,NSInteger>>;
private:
    struct Entry { QPointer<QWidget> widget; NSWindow *window; NSInteger original; };
    QList<Entry> m_entries;
    QList<id> m_observers;
    bool m_applying=false, m_hasPending=false;
    Levels m_pending;
public:
    explicit CocoaGroupLevels(std::function<void(bool)> changed) {
        for(NSString *name in @[NSApplicationWillResignActiveNotification,
            NSApplicationDidResignActiveNotification,NSApplicationDidBecomeActiveNotification,
            NSWindowDidBecomeKeyNotification]) {
            m_observers.append([NSNotificationCenter.defaultCenter addObserverForName:name object:nil queue:nil
                usingBlock:^(NSNotification *note) {
                    changed([note.name isEqualToString:NSApplicationWillResignActiveNotification]
                        || [note.name isEqualToString:NSApplicationDidResignActiveNotification]);
                }]);
        }
    }
    ~CocoaGroupLevels() {
        for(id observer:m_observers) [NSNotificationCenter.defaultCenter removeObserver:observer];
        apply({});
    }
    void apply(const Levels &desired) {
        // Changing NSWindow.level can synchronously re-enter via AppKit/Qt
        // callbacks. Serialize updates and remove before releasing each window.
        if(m_applying) { m_pending=desired; m_hasPending=true; return; }
        m_applying=true;
        auto current=desired;
        for(;;) {
            for(int i=m_entries.size()-1;i>=0;--i) {
                const auto entry=m_entries[i];
                bool keep=false;
                for(const auto &item:current)
                    if(item.first && entry.widget==item.first && nativeWindow(item.first)==entry.window) { keep=true; break; }
                if(!keep) {
                    m_entries.removeAt(i);
                    entry.window.level=entry.original;
                    [entry.window release];
                }
            }
            if(!m_hasPending) {
                for(const auto &item:current) {
                    if(m_hasPending) break;
                    if(!item.first) continue;
                    if(auto window=nativeWindow(item.first)) {
                        bool known=false;
                        for(const auto &entry:m_entries) if(entry.window==window) {known=true;break;}
                        if(!known) m_entries.append({item.first,[window retain],window.level});
                        if(window.level!=item.second) window.level=item.second;
                    }
                }
            }
            if(!m_hasPending) break;
            current=std::move(m_pending);
            m_pending.clear();
            m_hasPending=false;
        }
        m_applying=false;
    }
};
WindowGroupActivation::WindowGroupActivation() : PaneWindowGroup(
    [this](QWidget *selected,const QList<QWidget *> &pins) { return raiseGroup(selected,pins); },
    [](QWidget *widget) { if(auto window=nativeWindow(widget)) [window orderOut:nil]; },
    [](QWidget *widget) { if(auto window=nativeWindow(widget)) [window orderFront:nil]; }) {
    m_keyFocus=std::make_unique<CocoaKeyWindowFocus>([this](QWidget *window) {return member(window);});
    m_levels=std::make_unique<CocoaGroupLevels>([this](bool departing) {
        if(departing) { if(m_levels) m_levels->apply({}); }
        else {refreshLevels(); schedule();}
    });
}
WindowGroupActivation::~WindowGroupActivation() {
    stopObserving();
}
void WindowGroupActivation::setWindow(QWidget *window) {
    if(m_main!=window && m_levels) m_levels->apply({});
    PaneWindowGroup::setWindow(window);
    refreshLevels();
}
void WindowGroupActivation::refreshLevels() {
    if(!m_levels || m_updatingLevels) return;
    m_updatingLevels=true;
    for(int i=m_levelBlockers.size()-1;i>=0;--i)
        if(!m_levelBlockers[i] || !m_levelBlockers[i]->isVisible()) m_levelBlockers.removeAt(i);
    CocoaGroupLevels::Levels desired;
    bool ownsKey=false;
    if(m_levelBlockers.isEmpty() && NSApp.active && NSApp.keyWindow && stackingAllowed())
        for(auto widget:QApplication::topLevelWidgets())
            if(activationMember(widget) && nativeWindow(widget)==NSApp.keyWindow) {ownsKey=true;break;}
    if(ownsKey) {
        const auto pins=pinnedWindows();
        for(auto widget:pins) desired.append({widget,NSFloatingWindowLevel});
        if(!pins.isEmpty()) for(auto widget:QApplication::topLevelWidgets())
            if(layoutMenu(widget) && widget->isVisible())
                desired.append({widget,NSFloatingWindowLevel+1});
    }
    m_levels->apply(desired);
    m_updatingLevels=false;
}
void WindowGroupActivation::scheduleLevels() {
    if(m_levelsQueued) return;
    m_levelsQueued=true;
    QTimer::singleShot(0,this,[this] {m_levelsQueued=false;refreshLevels();});
}
bool WindowGroupActivation::eventFilter(QObject *object,QEvent *event) {
    const bool result=PaneWindowGroup::eventFilter(object,event);
    const auto type=event->type();
    auto window=qobject_cast<QWidget *>(object);
    // Popups/modal windows affect priority while visible, not whenever native
    // menus are constructed or destroyed. Drop levels without scanning windows;
    // defer restoration until Qt has removed its active popup/modal state.
    if(type==QEvent::Show && window && window->isWindow()
        && (window->isModal() || window->windowType()==Qt::Popup)) {
        if(!m_levelBlockers.contains(window)) m_levelBlockers.append(window);
        if(m_levels) m_levels->apply({});
        return result;
    }
    if((type==QEvent::Hide || type==QEvent::Destroy) && window && m_levelBlockers.removeAll(window)>0) {
        scheduleLevels();
        return result;
    }
    if(event->type()==QEvent::Hide && m_keyFocus)if(auto window=qobject_cast<QWidget *>(object))
        if(window->isWindow() && ((window->property("unboundFloatingWindow").toBool() && member(window))
            || window->inherits("UiCinemaViewerDialog")))
            m_keyFocus->hostHidden(window->inherits("UiCinemaViewerDialog"));
    switch(event->type()) {
    case QEvent::DynamicPropertyChange:
        if(groupPropertyChanged(object,event)) refreshLevels();
        break;
    case QEvent::ApplicationActivate: case QEvent::ApplicationDeactivate:
        if(object==qApp) refreshLevels();
        break;
    case QEvent::WindowActivate: case QEvent::Show: case QEvent::Hide:
    case QEvent::WindowStateChange:
    case QEvent::WinIdChange: case QEvent::Destroy:
        if(activationMember(window)) refreshLevels();
        break;
    default: break;
    }
    return result;
}
bool WindowGroupActivation::raiseGroup(QWidget *selected,const QList<QWidget *> &pins)
{
    refreshLevels();
    NSWindow *key=nativeWindow(selected);
    if (!m_main || !selected || !key || NSApp.keyWindow!=key || !NSApp.active
        || QApplication::activeModalWidget() || QApplication::activePopupWidget()) return false;
    QList<NSWindow *> peers;
    const auto widgets=QApplication::topLevelWidgets();
    for (NSWindow *window in NSApp.orderedWindows)
        for (auto widget : widgets)
            if (widget!=selected && member(widget)
                && widget->isVisible() && !widget->isMinimized() && nativeWindow(widget)==window) peers.append(window);
    QList<NSWindow *> ordered;
    for(auto widget:pins) if(auto window=nativeWindow(widget)) {
        peers.removeAll(window); ordered.append(window);
    }
    if(member(selected) && !ordered.contains(key)) ordered.append(key);
    ordered.append(peers);
    // Build the final order per window-level band; AppKit relative ordering
    // does not reliably span NSFloatingWindowLevel and NSNormalWindowLevel.
    QList<NSWindow *> floatingBand, normalBand;
    for (NSWindow *window : ordered) {
        if (window.level >= NSFloatingWindowLevel) floatingBand.append(window);
        else normalBand.append(window);
    }
    auto applyBand = [](QList<NSWindow *> band) {
        if (band.isEmpty()) return;
        NSWindow *front = band.takeFirst();
        [front orderFront:nil];
        NSInteger above = front.windowNumber;
        for (NSWindow *window : band) { [window orderWindow:NSWindowBelow relativeTo:above]; above = window.windowNumber; }
    };
    applyBand(normalBand);
    applyBand(floatingBand);
    return true;
}
}
