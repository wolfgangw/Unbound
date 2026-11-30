// SPDX-License-Identifier: MIT
#pragma once
#include <QAbstractButton>
#include <QEvent>
#include <QLayout>
#include <QPainter>
#include <QPointer>
#include <QScopedValueRollback>
#include <QTimer>
#include <array>

namespace Unbound {
// Resolve allocates these siblings explicitly. While Clone needs the Storage
// selector, remove just the empty column from that allocation.
class MediaStorageSpace final : public QObject {
    class HiddenIndicator final : public QWidget {
    public:
        explicit HiddenIndicator(QAbstractButton *button) : QWidget(button) {
            setObjectName("unboundHiddenStorageIndicator");
            setAttribute(Qt::WA_TransparentForMouseEvents);
            // A native toolbar stylesheet can give ordinary children an opaque
            // background. Keep the native glyph underneath our only paint.
            setStyleSheet(QStringLiteral("background: transparent; border: none;"));
            setAttribute(Qt::WA_NoSystemBackground);
            setGeometry(button->rect());
        }
    protected:
        void paintEvent(QPaintEvent *) override {
            auto parent=parentWidget();
            if(!parent) return;
            auto tint=parent->palette().color(QPalette::Window);
            tint.setAlphaF(0.5);
            QPainter(this).fillRect(rect(),tint);
        }
    };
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
    ~MediaStorageSpace() override {
        delete m_hiddenIndicator.data();
        restore();
    }
    bool hideDockedStorage() {
        if(!m_storage.hiddenByUs || !m_selector) return false;
        m_hiddenDocked=true;
        // Resolve reads the native checked state even with signals blocked.
        // Keep it on for Clone and mute only the button's appearance.
        if(!m_hiddenIndicator) {
            m_hiddenIndicator=new HiddenIndicator(m_selector);
            m_selector->installEventFilter(this);
            m_hiddenIndicator->show();
        }
        return true;
    }
    void clearDockedHidden() {
        m_hiddenDocked=false;
        if(m_selector) m_selector->removeEventFilter(this);
        delete m_hiddenIndicator.data();
    }
    bool hiddenDocked() const { return m_hiddenDocked; }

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
    // A divider drag changes widths within the already collapsed row. Compare
    // the measured gaps, including the divider, even for a one-pixel Storage slot.
    bool followsCollapsedSplit() const {
        if(!m_clone.widget || !m_viewer.widget || !m_clone.applied.isValid() || !m_viewer.applied.isValid())
            return false;
        const auto clone=m_clone.widget->geometry();
        const int growth=clone.width()-m_clone.applied.width();
        return clone.left()==m_clone.applied.left()
            && m_viewer.widget->x()==m_viewer.applied.left()+growth
            && (!m_cloneDivider.widget || !m_cloneDivider.applied.isValid()
                || m_cloneDivider.widget->x()==m_cloneDivider.applied.left()+growth);
    }
    QRect nativeRect(const Region &r) const {
        if(!r.widget) return {};
        QRect rect=r.widget->geometry();
        if((&r==&m_clone || &r==&m_viewer || &r==&m_cloneDivider) && followsCollapsedSplit()) {
            int growth=m_clone.widget->width()-m_clone.applied.width();
            // A wide Clone may fit only while Storage floats. In that case
            // return to Resolve's measured split when Storage needs its space.
            const int viewerRoom=m_viewer.widget->geometry().right()-m_viewer.native.left()+1;
            const int maxGrowth=viewerRoom-qMax(1,m_viewer.widget->minimumWidth());
            if(growth>maxGrowth) growth=qMin(0,maxGrowth);
            if(&r==&m_clone) {
                rect.moveLeft(r.native.left());
                rect.setWidth(qMax(m_clone.widget->minimumWidth(),r.native.width()+growth));
            } else if(&r==&m_viewer) rect.setLeft(r.native.left()+growth);
            else rect.moveLeft(r.native.left()+growth);
            return rect;
        }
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
                const int shiftedEdge=r.applied.left()+m_clone.widget->width()-m_clone.applied.width();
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
    void hideStorage() {
        for(auto r:{&m_storage,&m_storageDivider}) if(r->widget && !r->widget->isHidden()) {
            r->hiddenByUs=true;
            r->widget->hide();
        }
    }
    void apply() {
        if(!m_attached || m_changing || m_depth || !m_selector || !m_selector->isChecked()) return;
        for(auto r:regionsToAdjust()) if(auto w=r->widget.data()) {
            if(w->parent()!=parent()) { restore(); return; }
        }
        if(!m_storage.widget || !m_clone.widget || !m_viewer.widget ||
            !m_clone.widget->isVisible() || !m_viewer.widget->isVisible()) { restore(); return; }
        // Resolve has already placed this drag in the reclaimed space. Leave
        // the displayed split alone and retain its native reference for docking.
        if(followsCollapsedSplit() && m_storage.widget->geometry()==m_storage.native) {
            QScopedValueRollback<bool> changing(m_changing,true);
            hideStorage();
            return;
        }
        const auto regions=regionsToAdjust();
        std::array<QRect,5> measured;
        for(size_t i=0;i<regions.size();++i) measured[i]=nativeRect(*regions[i]);
        for(size_t i=0;i<regions.size();++i) regions[i]->native=measured[i];
        const auto clone=m_clone.native, viewer=m_viewer.native, storage=m_storage.native;
        const int shift=clone.left()-storage.left();
        if(shift<=0 || clone.left()<=storage.right() || viewer.left()<=clone.right()
            || storage.bottom()<clone.top() || clone.bottom()<storage.top()
            || viewer.bottom()<clone.top() || clone.bottom()<viewer.top()) {
            restore(); return;
        }
        QScopedValueRollback<bool> changing(m_changing,true);
        hideStorage();
        for(auto r:{&m_clone,&m_viewer,&m_cloneDivider}) if(auto w=r->widget.data()) {
            auto bounds=r->native;
            if(r==&m_viewer) bounds.setLeft(bounds.left()-shift);
            else bounds.translate(-shift,0);
            if(w->geometry()!=bounds) w->setGeometry(bounds);
            r->applied=w->geometry();
        }
    }
    bool eventFilter(QObject *object,QEvent *event) override {
        if(object==m_selector) {
            if(event->type()==QEvent::Resize && m_hiddenIndicator) m_hiddenIndicator->setGeometry(m_selector->rect());
            return false;
        }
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
    bool m_attached=false,m_changing=false,m_queued=false,m_hiddenDocked=false;
    QPointer<QWidget> m_hiddenIndicator;
};
}
