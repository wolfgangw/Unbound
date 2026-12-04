// SPDX-License-Identifier: MIT
#pragma once
#include <QAbstractButton>
#include <QEvent>
#include <QCoreApplication>
#include <QLayout>
#include <QPointer>
#include <QScopedValueRollback>
#include <QTimer>
#include <QVector>
#include <utility>
#include "nativetogglestate.h"
#include "mediastoragespace.h"
#include "mediarowspace.h"
#include "windowinteraction.h"

namespace Unbound {
// Media's native selector enables both its sidebar and clip-selection updates.
// Measure the page's own closed allocation, then keep the data source enabled.
class MediaMetadataSpace final : public QObject {
public:
    MediaMetadataSpace(QWidget *slot, QWidget *page, QAbstractButton *button)
        : m_slot(slot), m_page(page), m_button(button) {
        m_page->installEventFilter(this);
        m_main=m_page->window();
        if(m_main!=m_page) m_main->installEventFilter(this);
        connect(button,&QAbstractButton::clicked,this,[this] {
            if(!m_changing) setExpanded(m_reclaimed);
        });
        connect(button,&QAbstractButton::toggled,this,[this](bool on) {
            if(!on && m_reclaimed && !m_changing) queueMeasure();
        });
    }
    ~MediaMetadataSpace() override {
        QScopedValueRollback<bool> guard(m_changing,true);
        restoreRegions();
        if(m_page) m_page->removeEventFilter(this);
        if(m_main && m_main!=m_page) m_main->removeEventFilter(this);
        if(m_button && NativeToggleState::temporary(m_button) && m_button->isChecked()
            && !QCoreApplication::closingDown()) m_button->click();
        m_intent.end();
    }
    bool expanded() const { return !m_reclaimed; }
    bool updating() const { return m_changing; }
    QAbstractButton *button() const { return m_button; }
    void setExpanded(bool expanded) {
        ChangeGuard guard(this);
        m_reclaimed=!expanded;
        restoreRegions();
        m_intent.end();
        if(!available()) return;
        if(expanded) {
            if(!m_button->isChecked()) m_button->click();
        } else if(m_resizing) closeForResize();
        else measure();
    }
private:
    struct ChangeGuard {
        QPointer<MediaMetadataSpace> owner;
        bool previous=false;
        explicit ChangeGuard(MediaMetadataSpace *target) : owner(target), previous(target->m_changing) {
            target->m_changing=true;
        }
        ~ChangeGuard() { if(owner) owner->m_changing=previous; }
    };
    struct Region {
        QPointer<QWidget> widget;
        QRect closed, open;
        bool closedHidden, openHidden;
    };
    bool available() const {
        return m_page && m_page->isVisible() && m_slot && m_slot->parentWidget()
            && m_button && m_button->isVisible() && m_button->isEnabled();
    }
    MediaRowSpace *rows() const {
        return m_rows ? m_rows.data() : MediaRowSpace::forSlot(m_slot);
    }
    QRect nativeBounds(QWidget *w) const {
        const auto bounds=w->geometry();
        auto r=rows();
        return r ? r->nativeBounds(w,bounds) : bounds;
    }
    QRect displayedBounds(QWidget *w,QRect bounds) const {
        auto r=rows();
        return r ? r->displayedBounds(w,bounds) : bounds;
    }
    void restoreRegions(bool restoreBounds=true) {
        if(m_regions.isEmpty() && !m_parent) return;
        // A native selector change may already have closed the sidebar while
        // recalling other panes. Its closed allocation is now the baseline.
        restoreBounds=restoreBounds && m_button && m_button->isChecked();
        MediaStorageSpace::NativeAllocation allocation(m_slot);
        const auto regions=std::move(m_regions);
        m_regions.clear();
        for(const auto &r:regions) if(auto w=r.widget.data()) {
            w->removeEventFilter(this);
            if(!restoreBounds || w->parentWidget()!=m_parent) continue;
            if(!r.openHidden && nativeBounds(w)==r.closed && r.open!=r.closed) {
                const auto target=displayedBounds(w,r.open);
                if(w->geometry()!=target) w->setGeometry(target);
            }
            if(r.openHidden!=r.closedHidden && w->isHidden()==r.closedHidden) w->setVisible(!r.openHidden);
        }
        if(m_parent && m_parent!=m_page && m_parent!=m_main) m_parent->removeEventFilter(this);
        m_parent=nullptr;
    }
    void closeForResize() {
        // Leave the already reclaimed bounds in place. Resolve can now allocate
        // the page normally for every intermediate size, even during a long hold.
        ChangeGuard guard(this);
        restoreRegions(false);
        if(m_button && m_button->isChecked()) m_button->click();
        if(!guard.owner) return;
        m_intent.end();
    }
    void measure() {
        if(!available()) return;
        if(m_slot->parentWidget()->height()<=0) {
            // While Media is compacted to chrome height, Resolve can decline
            // reopening Metadata. Keep clip delivery active without toggling off.
            ChangeGuard guard(this);
            m_intent.begin(m_button,false);
            if(!m_button->isChecked()) m_button->click();
            if(!guard.owner) return;
            if(!available() || !m_button->isChecked()) m_intent.end();
            else if(m_slot && !m_slot->isHidden()) m_slot->hide();
            return;
        }
        ChangeGuard guard(this);
        MediaStorageSpace::NativeAllocation allocation(m_slot);
        restoreRegions();
        m_intent.end();
        if(m_button->isChecked()) m_button->click();
        if(!guard.owner || !available() || m_button->isChecked()) return;
        m_intent.begin(m_button);
        m_parent=m_slot->parentWidget();
        m_rows=MediaRowSpace::forSlot(m_slot);
        m_parentSize=m_parent->size();
        QPointer<QLayout> layout=m_parent->layout();
        if(layout) layout->activate();
        for(auto w:m_parent->findChildren<QWidget *>(QString(),Qt::FindDirectChildrenOnly))
            if(!w->isWindow()) m_regions.append({w,nativeBounds(w),{},w->isHidden(),true});
        // Opening the selector for data briefly reinstates the dock allocation.
        // Keep that intermediate layout out of the page's paint on release.
        struct PaintGuard {
            QPointer<QWidget> surface;
            bool restore=false;
            ~PaintGuard() { if(restore && surface) surface->setUpdatesEnabled(true); }
        } paintGuard{m_parent,m_parent->updatesEnabled()};
        if(paintGuard.restore) m_parent->setUpdatesEnabled(false);
        m_button->click();
        if(!guard.owner) return;
        if(layout) layout->activate();
        for(auto &r:m_regions) if(auto w=r.widget.data()) {
            r.open=nativeBounds(w);
            r.openHidden=w->isHidden();
        }
        applyClosed();
        if(paintGuard.restore && paintGuard.surface) {
            paintGuard.surface->setUpdatesEnabled(true);
            paintGuard.restore=false;
        }
        for(const auto &r:m_regions) if(r.widget) r.widget->installEventFilter(this);
        if(m_parent && m_parent!=m_page && m_parent!=m_main) m_parent->installEventFilter(this);
    }
    void applyClosed() {
        if(!m_parent) return;
        QScopedValueRollback<bool> guard(m_changing,true);
        MediaStorageSpace::NativeAllocation allocation(m_slot);
        QPointer<QLayout> layout=m_parent->layout();
        for(const auto &r:m_regions) if(auto w=r.widget.data()) {
            if(w->parentWidget()!=m_parent) continue;
            if(r.closedHidden!=r.openHidden && w->isHidden()!=r.closedHidden) w->setVisible(!r.closedHidden);
            const auto target=displayedBounds(w,r.closed);
            if(!layout && !r.closedHidden && r.closed!=r.open && w->geometry()!=target) w->setGeometry(target);
        }
        if(layout) layout->activate();
    }
    void queueMeasure() {
        if(m_resizing || m_queued) return;
        m_queued=true;
        QTimer::singleShot(0,this,[this] {
            m_queued=false;
            if(m_resizing || !m_reclaimed || !available()) return;
            if(m_slot->parentWidget()->height()<=0) {
                if(m_button->isChecked() && NativeToggleState::temporary(m_button)) {
                    if(!m_slot->isHidden()) {
                        QScopedValueRollback<bool> guard(m_changing,true);
                        m_slot->hide();
                    }
                    return;
                }
                measure();
                return;
            }
            // Ignore our own deferred layout notifications and changes to hidden
            // siblings. A native reallocation is measured once per event turn.
            if(m_parent==m_slot->parentWidget() && m_parent->size()==m_parentSize && m_button->isChecked()) {
                bool newLayout=false, alreadyClosed=true;
                auto storage=MediaStorageSpace::forSlot(m_slot);
                auto rowSpace=rows();
                for(const auto &r:m_regions) if(auto w=r.widget.data()) {
                    const bool hidden=storage ? storage->nativeHidden(w) : w->isHidden();
                    auto bounds=storage ? storage->nativeBounds(w) : w->geometry();
                    if(rowSpace) bounds=rowSpace->nativeBounds(w,bounds);
                    const bool managed=m_parent->layout()!=nullptr;
                    const bool closed=hidden==r.closedHidden && (hidden || managed || bounds==r.closed);
                    const bool open=hidden==r.openHidden && (hidden || managed || bounds==r.open);
                    if(w->parentWidget()!=m_parent || (!closed && !open)) { newLayout=true; break; }
                    if(!closed) alreadyClosed=false;
                }
                // If Resolve merely reasserted the last open layout, return the
                // space without toggling Metadata or triggering a new measurement.
                if(!newLayout) { if(!alreadyClosed) applyClosed(); return; }
            }
            measure();
        });
    }
    bool eventFilter(QObject *object,QEvent *event) override {
        if(object==m_main && event->type()==MainWindowResizeEvent::eventType()) {
            m_resizing=static_cast<MainWindowResizeEvent *>(event)->started;
            if(m_reclaimed && available()) {
                if(m_resizing) closeForResize();
                else queueMeasure();
            }
            return false;
        }
        if(m_changing || !m_reclaimed || (object==m_main && object!=m_page && object!=m_parent)) return false;
        if(object==m_page && event->type()==QEvent::Hide) {
            ChangeGuard guard(this);
            restoreRegions();
            if(m_button && NativeToggleState::temporary(m_button) && m_button->isChecked()
                && !QCoreApplication::closingDown()) m_button->click();
            if(!guard.owner) return false;
            m_intent.end();
        } else switch(event->type()) {
        case QEvent::Move: case QEvent::Resize: case QEvent::ShowToParent:
        case QEvent::HideToParent: case QEvent::Show: case QEvent::ParentChange:
            queueMeasure(); break;
        default: break;
        }
        return false;
    }
    QPointer<QWidget> m_slot,m_page,m_parent,m_main;
    QPointer<MediaRowSpace> m_rows;
    QPointer<QAbstractButton> m_button;
    QSize m_parentSize;
    QVector<Region> m_regions;
    NativeToggleState m_intent;
    bool m_reclaimed=false,m_changing=false,m_queued=false,m_resizing=false;
};
}
