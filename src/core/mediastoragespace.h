// SPDX-License-Identifier: MIT
#pragma once
#include <QAbstractButton>
#include <QEvent>
#include <QLayout>
#include <QPointer>
#include <QScopedValueRollback>
#include <QTimer>
#include <array>

namespace Unbound {
// Resolve allocates these siblings explicitly. While Clone needs the Storage
// selector, remove just the empty column from that allocation.
class MediaStorageSpace final : public QObject {
    struct Region {
        QPointer<QWidget> widget;
        QRect native, applied;
        bool hiddenByUs=false;
    };
public:
    MediaStorageSpace(QWidget *slot,QAbstractButton *selector)
        : QObject(slot->parentWidget()), m_selector(selector) {
        setObjectName("unboundMediaStorageSpace");
        auto regions=slot->parentWidget();
        auto sibling=[regions](const char *name) {
            return regions->findChild<QWidget *>(name,Qt::FindDirectChildrenOnly);
        };
        m_storage.widget=slot;
        m_clone.widget=sibling("frameMediaPageCloneTool");
        m_viewer.widget=sibling("frameMediaPageVideoPlayers");
        m_storageDivider.widget=sibling("mediaStorageRightAnchor_Splitter");
        m_cloneDivider.widget=sibling("cloneToolRightAnchor_Splitter");
        // Leave placement to Qt if another page arrangement uses a layout manager.
        if(auto layout=regions->layout(); layout && layout->indexOf(slot)>=0) return;
        for(auto r:regionsToAdjust()) if(r->widget) r->widget->installEventFilter(this);
        m_attached=true;
        apply();
    }
    ~MediaStorageSpace() override { restore(); }

    static MediaStorageSpace *forSlot(QWidget *slot) {
        if(!slot || !slot->parentWidget()) return nullptr;
        return dynamic_cast<MediaStorageSpace *>(slot->parentWidget()->findChild<QObject *>(
            "unboundMediaStorageSpace",Qt::FindDirectChildrenOnly));
    }
    QRect nativeBounds(QWidget *w) {
        for(auto r:regionsToAdjust())
            if(r->widget==w) return nativeRect(*r);
        return w->geometry();
    }
    bool nativeHidden(QWidget *w) const {
        if((m_storage.widget==w && m_storage.hiddenByUs) ||
            (m_storageDivider.widget==w && m_storageDivider.hiddenByUs)) return false;
        return w->isHidden();
    }
    // A floating Metadata sidebar measures some of the same native regions.
    // Let it read/write that allocation before applying the left-column change.
    class NativeAllocation {
    public:
        explicit NativeAllocation(QWidget *slot) {
            m_space=forSlot(slot);
            if(m_space) {
                ++m_space->m_depth;
                if(m_space->m_depth==1) m_space->restore();
            }
        }
        ~NativeAllocation() {
            if(m_space && --m_space->m_depth==0) m_space->apply();
        }
        NativeAllocation(const NativeAllocation &)=delete;
    private:
        QPointer<MediaStorageSpace> m_space;
    };
private:
    std::array<Region *,5> regionsToAdjust() {
        return {&m_storage,&m_clone,&m_viewer,&m_storageDivider,&m_cloneDivider};
    }
    QRect nativeRect(const Region &r) const {
        if(!r.widget) return {};
        QRect rect=r.widget->geometry();
        const int shift=m_clone.applied.isValid() ? m_clone.native.left()-m_clone.applied.left() : 0;
        const bool cloneShifted=shift>0 && m_clone.widget && m_clone.widget->geometry().left()==m_clone.applied.left();
        if(&r==&m_clone) {
            if(cloneShifted) rect.translate(shift,0);
            return rect;
        }
        if(&r==&m_viewer || &r==&m_cloneDivider) {
            if(r.applied.isValid() && rect.left()==r.applied.left()) {
                if(&r==&m_viewer) rect.setLeft(r.native.left());
                else rect.moveLeft(r.native.left());
            } else if(cloneShifted) {
                // An incremental splitter drag moves Clone's divider and viewer
                // from their shifted positions while Clone stays left-aligned.
                const int shiftedEdge=m_clone.widget->geometry().right();
                const int nativeEdge=shiftedEdge+shift;
                if(qAbs(rect.left()-shiftedEdge) < qAbs(rect.left()-nativeEdge)) {
                    if(&r==&m_viewer) rect.setLeft(qMin(rect.left()+shift,rect.right()));
                    else rect.translate(shift,0);
                }
            }
            return rect;
        }
        return rect;
    }
    void restore() {
        QScopedValueRollback<bool> changing(m_changing,true);
        const auto regions=regionsToAdjust();
        std::array<QRect,5> restored;
        for(size_t i=0;i<regions.size();++i)
            if(auto w=regions[i]->widget.data(); w && w->parent()==parent() && regions[i]->applied.isValid())
                restored[i]=nativeRect(*regions[i]);
        for(size_t i=0;i<regions.size();++i) if(auto w=regions[i]->widget.data(); w && w->parent()==parent()) {
            if(restored[i].isValid() && w->geometry()!=restored[i]) w->setGeometry(restored[i]);
            regions[i]->applied={};
            if(regions[i]->hiddenByUs && m_selector && m_selector->isChecked()) w->show();
            regions[i]->hiddenByUs=false;
        }
    }
    void apply() {
        if(!m_attached || m_changing || m_depth || !m_selector || !m_selector->isChecked()) return;
        for(auto r:regionsToAdjust()) if(auto w=r->widget.data()) {
            if(w->parent()!=parent()) { restore(); return; }
            r->native=nativeRect(*r);
        }
        if(!m_storage.widget || !m_clone.widget || !m_viewer.widget ||
            !m_clone.widget->isVisible() || !m_viewer.widget->isVisible()) { restore(); return; }
        const auto clone=m_clone.native, viewer=m_viewer.native, storage=m_storage.native;
        const int shift=clone.left()-storage.left();
        if(shift<=0 || clone.left()<=storage.right() || viewer.left()<=clone.right()
            || storage.bottom()<clone.top() || clone.bottom()<storage.top()
            || viewer.bottom()<clone.top() || clone.bottom()<viewer.top()) {
            restore(); return;
        }
        QScopedValueRollback<bool> changing(m_changing,true);
        for(auto r:{&m_storage,&m_storageDivider}) if(r->widget && !r->widget->isHidden()) {
            r->hiddenByUs=true;
            r->widget->hide();
        }
        for(auto r:{&m_clone,&m_viewer,&m_cloneDivider}) if(auto w=r->widget.data()) {
            auto bounds=r->native;
            if(r==&m_viewer) bounds.setLeft(bounds.left()-shift);
            else bounds.translate(-shift,0);
            if(w->geometry()!=bounds) w->setGeometry(bounds);
            r->applied=w->geometry();
        }
    }
    bool eventFilter(QObject *,QEvent *event) override {
        if(m_changing || m_depth || m_queued) return false;
        switch(event->type()) {
        case QEvent::Move: case QEvent::Resize: case QEvent::Show:
        case QEvent::Hide: case QEvent::ParentChange:
            m_queued=true;
            QTimer::singleShot(0,this,[this] {m_queued=false; apply();});
            break;
        default: break;
        }
        return false;
    }
    QPointer<QAbstractButton> m_selector;
    Region m_storage,m_clone,m_viewer,m_storageDivider,m_cloneDivider;
    int m_depth=0;
    bool m_attached=false,m_changing=false,m_queued=false;
};
}
