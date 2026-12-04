// SPDX-License-Identifier: MIT
#pragma once
#include <QAbstractButton>
#include <QChildEvent>
#include <QPointer>
#include <QScopedValueRollback>
#include <QSet>
#include <QShortcutEvent>
#include <QStackedWidget>
#include <QTimer>
#include <functional>
#include "layoutpendingwork.h"
#include "mediarowspace.h"
#include "panecatalogue.h"

namespace Unbound {
// The Media toolbar and page bar remain part of the real main window. The
// empty region can reach zero height without hiding any native selector's data source.
class MediaWorkspaceHeight final : public QObject {
public:
    MediaWorkspaceHeight(QWidget *regions,QStackedWidget *stack,QWidget *page,QObject *parent)
        : QObject(parent),m_regions(regions),m_stack(stack),m_page(page),m_main(stack->window()),m_rows(new MediaRowSpace(regions)) {
        for(auto w:regions->findChildren<QWidget *>(QString(),Qt::FindDirectChildrenOnly))
            w->installEventFilter(this);
        for(auto w:{regions,page,m_main.data()}) w->installEventFilter(this);
        for(auto b:page->findChildren<QAbstractButton *>()) observeSelector(b);
    }
    ~MediaWorkspaceHeight() override { expand(); delete m_rows.data(); }
    std::function<bool(QWidget *)> floating;
    std::function<bool()> canShrink;
    std::function<void(int)> expandedHeightChanged;

    void observeSelector(QAbstractButton *b) {
        if(!b || !b->objectName().startsWith(QLatin1String("btnMediaToggle")) || !b->parentWidget()) return;
        const auto bar=b->parentWidget()->objectName();
        if((bar!="frameMediaTopBarLeft" && bar!="frameMediaTopBarRight") || m_selectors.contains(b)) return;
        m_selectors.insert(b);
        b->installEventFilter(this);
        connect(b,&QObject::destroyed,this,[this,b]{ m_selectors.remove(b); });
        // Resolve can decline the toggle before showing the panel if its
        // allocation is zero. Restore the workspace before native clicked().
        connect(b,&QAbstractButton::pressed,this,[this,b] {
            if(!m_expandedHeight || b->isChecked() || floatingSelector(b)) return;
            m_pressed=b;
            expand();
        });
        connect(b,&QAbstractButton::released,this,[this,b] {
            if(m_pressed==b) { m_pressed=nullptr; schedule(); }
        });
        // Menu actions and keyboard shortcuts can activate a docked selector
        // without emitting pressed(). Expand synchronously before native layout.
        connect(b,&QAbstractButton::toggled,this,[this,b](bool on) {
            if(!on || !m_expandedHeight || m_changing || floatingSelector(b)) return;
            expand();
            schedule();
        });
        connect(b,&QAbstractButton::clicked,this,[this,b] {
            if(!m_expandedHeight || m_changing || (b->isCheckable() && !b->isChecked()) || floatingSelector(b)) return;
            expand();
            schedule();
        });
    }

    void schedule() {
        if(m_changing || m_pending.pending || !m_page || !m_page->isVisible()) return;
        m_pending.set(m_page);
        QTimer::singleShot(0,this,[this] {
            m_pending.clear();
            reconcile();
        });
    }
    void expand() {
        if(m_changing) return;
        QScopedValueRollback<bool> changing(m_changing,true);
        if(m_rows) m_rows->restore();
        if(!m_expandedHeight) return;
        if(m_stack && m_stack->sizePolicy().verticalPolicy()==QSizePolicy::Ignored) {
            auto policy=m_stack->sizePolicy();
            policy.setVerticalPolicy(m_verticalPolicy);
            m_stack->setSizePolicy(policy);
        }
        if(m_main) {
            if(m_main->minimumHeight()==m_compactHeight) m_main->setMinimumHeight(m_minimumHeight);
            if(!(m_main->windowState() & (Qt::WindowMaximized|Qt::WindowFullScreen)))
                m_main->resize(m_main->width(),qMax(m_main->height(),m_expandedHeight));
        }
        m_expandedHeight=0;
        if(expandedHeightChanged) expandedHeightChanged(0);
    }
private:
    bool floatingSelector(QAbstractButton *b) const {
        if(!b || !m_regions || !m_page) return false;
        // Metadata briefly toggles its selector to measure sidebar space.
        // A floating panel's selector cannot add docked workspace content.
        for(auto slot:m_regions->findChildren<QWidget *>(QString(),Qt::FindDirectChildrenOnly)) {
            const auto pane=PaneCatalogue::find(slot->objectName(),m_page->objectName());
            if(pane && pane->toggleNames().contains(b->objectName()) && floating && floating(slot)) return true;
        }
        return false;
    }
    bool emptyWorkspace() {
        bool viewer=false,pool=false,occupied=false;
        m_hasFloating=false;
        for(auto w:m_regions->findChildren<QWidget *>(QString(),Qt::FindDirectChildrenOnly)) {
            const auto name=w->objectName();
            if(w->isWindow() || MediaRowSpace::divider(w)) continue;
            const bool out=floating && floating(w);
            m_hasFloating|=out;
            if(name==QLatin1String("frameMediaPageVideoPlayers")) viewer=out;
            if(name==QLatin1String("frameMediaPageMediaPool")) pool=out;
            if(!out && !w->isHidden()) occupied=true;
        }
        return viewer && pool && !occupied;
    }
    void reconcile() {
        if(!m_regions || !m_stack || !m_page || !m_main || m_changing || (m_pressed && m_pressed->isDown())) return;
        m_pressed=nullptr;
        if(m_stack->currentWidget()!=m_page || !m_regions->isVisible()) {
            expand(); return;
        }
        if(!emptyWorkspace()) {
            if(m_expandedHeight) expand();
            QScopedValueRollback<bool> changing(m_changing,true);
            if(m_rows && m_hasFloating && floating) m_rows->reconcile(floating);
            else if(m_rows) m_rows->restore();
            return;
        }
        if(m_rows) {
            QScopedValueRollback<bool> changing(m_changing,true);
            m_rows->restore();
        }
        if(m_main->isMaximized() || m_main->isFullScreen() || (canShrink && !canShrink())) return;
        if(m_expandedHeight) {
            if(m_returnToCompact) {
                m_returnToCompact=false;
                if(m_regions->height()>0 && m_main->height()>m_regions->height()) {
                    QScopedValueRollback<bool> changing(m_changing,true);
                    m_main->resize(m_main->width(),m_main->height()-m_regions->height());
                }
            }
            return;
        }
        const int compact=m_main->height()-m_regions->height();
        if(compact<=0 || compact>=m_main->height()) return;
        QScopedValueRollback<bool> changing(m_changing,true);
        m_expandedHeight=m_main->height();
        m_minimumHeight=m_main->minimumHeight();
        m_compactHeight=qMin(compact,m_minimumHeight);
        auto policy=m_stack->sizePolicy();
        m_verticalPolicy=policy.verticalPolicy();
        if(expandedHeightChanged) expandedHeightChanged(m_expandedHeight);
        policy.setVerticalPolicy(QSizePolicy::Ignored);
        m_stack->setSizePolicy(policy);
        m_main->setMinimumHeight(m_compactHeight);
        m_main->resize(m_main->width(),compact);
    }
    bool eventFilter(QObject *object,QEvent *event) override {
        if(m_changing) return false;
        const auto type=event->type();
        if(auto button=qobject_cast<QAbstractButton *>(object); button && m_selectors.contains(button)) {
            if(type==QEvent::Shortcut && m_expandedHeight && button->isEnabled() && !button->isChecked()
                && !static_cast<QShortcutEvent *>(event)->isAmbiguous() && !floatingSelector(button)) {
                m_pressed=button;
                expand();
                schedule();
            }
            return false;
        }
        if(object==m_page && type==QEvent::Hide) {
            expand();
            schedule();
        } else if(object==m_main && type==QEvent::WindowStateChange) {
            m_returnToCompact=m_expandedHeight && !m_main->isMaximized() && !m_main->isFullScreen();
            schedule();
        } else if(object==m_regions && type==QEvent::ChildPolished) {
            auto child=static_cast<QChildEvent *>(event)->child();
            if(child->isWidgetType()) child->installEventFilter(this);
            schedule();
        } else if((m_hasFloating && object!=m_main && object!=m_page && (type==QEvent::Resize || type==QEvent::Move)) ||
            type==QEvent::ShowToParent || type==QEvent::HideToParent ||
            type==QEvent::Show || (object==m_regions && type==QEvent::ChildRemoved)) schedule();
        return false;
    }
    QPointer<QWidget> m_regions;
    QPointer<QStackedWidget> m_stack;
    QPointer<QWidget> m_page,m_main;
    QPointer<MediaRowSpace> m_rows;
    QSet<QAbstractButton *> m_selectors;
    QPointer<QAbstractButton> m_pressed;
    LayoutPendingWork m_pending;
    QSizePolicy::Policy m_verticalPolicy=QSizePolicy::Preferred;
    int m_expandedHeight=0,m_minimumHeight=0,m_compactHeight=0;
    bool m_changing=false,m_returnToCompact=false,m_hasFloating=false;
};
}
