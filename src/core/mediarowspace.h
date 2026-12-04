// SPDX-License-Identifier: MIT
#pragma once
#include <QLayout>
#include <QPointer>
#include <QRegion>
#include <QWidget>
#include <algorithm>
#include <functional>

namespace Unbound {
// Media explicitly positions sibling panes and splitter handles. Only change
// their vertical extent when adjacent rows share the same horizontal coverage.
class MediaRowSpace final : public QObject {
    struct Change {
        QPointer<QWidget> widget;
        QRect native, applied;
    };
    struct Row {
        int top, bottom;
        QList<QWidget *> panes, dividers;
        QRegion span;
    };
    QVector<Change> m_changes;
    QPointer<QWidget> m_regions;
    static QRect span(const QRect &r) { return {r.x(),0,r.width(),1}; }
    static bool matchesHeight(const QRect &a,const QRect &b) {
        return a.top()==b.top() && a.height()==b.height();
    }
    static QRect vertical(QRect rect,const QRect &height) {
        rect.setRect(rect.x(),height.y(),rect.width(),height.height());
        return rect;
    }
public:
    explicit MediaRowSpace(QWidget *regions) : QObject(regions),m_regions(regions) {
        setObjectName("unboundMediaRowSpace");
    }
    static MediaRowSpace *forSlot(QWidget *slot) {
        auto parent=slot ? slot->parentWidget() : nullptr;
        return parent ? dynamic_cast<MediaRowSpace *>(parent->findChild<QObject *>(
            "unboundMediaRowSpace",Qt::FindDirectChildrenOnly)) : nullptr;
    }
    static bool divider(QWidget *w) {
        return w->inherits("UiLayout::UiSplitterHandle") || w->objectName().endsWith("_Splitter");
    }
    QRect nativeBounds(QWidget *w,QRect bounds) const {
        for(const auto &change:m_changes)
            if(change.widget==w && matchesHeight(bounds,change.applied)) return vertical(bounds,change.native);
        return bounds;
    }
    QRect displayedBounds(QWidget *w,QRect native) const {
        for(const auto &change:m_changes)
            if(change.widget==w && matchesHeight(native,change.native)) return vertical(native,change.applied);
        return native;
    }
    void restore() {
        for(const auto &change:m_changes) if(auto w=change.widget.data(); w && w->parentWidget()==m_regions) {
            const auto native=nativeBounds(w,w->geometry());
            if(native!=w->geometry()) w->setGeometry(native);
        }
        m_changes.clear();
    }
    void reconcile(const std::function<bool(QWidget *)> &floating) {
        if(!m_regions || m_regions->layout()) { restore(); return; }
        QVector<Row> rows;
        QList<QWidget *> handles;
        const auto bounds=[this](QWidget *w){return nativeBounds(w,w->geometry());};
        for(auto w:m_regions->findChildren<QWidget *>(QString(),Qt::FindDirectChildrenOnly)) {
            if(w->isHidden() || w->isWindow()) continue;
            if(divider(w)) { handles.append(w); continue; }
            const auto r=bounds(w);
            if(!r.isValid()) continue;
            auto row=std::find_if(rows.begin(),rows.end(),[&](const Row &v){return r.top()==v.top && r.bottom()==v.bottom;});
            if(row==rows.end()) { rows.append({r.top(),r.bottom(),{},{},{}}); row=rows.end()-1; }
            row->panes.append(w);
            row->span+=span(r);
        }
        for(auto w:handles) {
            const auto r=bounds(w);
            Row *owner=nullptr;
            for(auto &row:rows) {
                if(r.top()>row.top || r.bottom()<row.bottom) continue;
                // A column handle can extend into the horizontal seam.
                // A handle spanning several rows must keep its native extent.
                if(owner) { owner=nullptr; break; }
                owner=&row;
            }
            if(owner) {
                owner->dividers.append(w);
                owner->span+=span(r);
            }
        }
        QHash<QWidget *,QRect> plan;
        for(const auto &vacant:rows) {
            if(!std::all_of(vacant.panes.begin(),vacant.panes.end(),floating)) continue;
            for(const auto &used:rows) {
                if(used.span!=vacant.span || !std::none_of(used.panes.begin(),used.panes.end(),floating)) continue;
                const int upperBottom=qMin(used.bottom,vacant.bottom),lowerTop=qMax(used.top,vacant.top);
                if(upperBottom>=lowerTop) continue;
                QList<QWidget *> seam;
                QRegion seamSpan;
                for(auto w:handles) {
                    const auto r=bounds(w);
                    if(r.top()<=upperBottom+1 && r.bottom()>=lowerTop-1 && used.span.contains(span(r))
                        && !used.dividers.contains(w) && !vacant.dividers.contains(w)) {
                        seam.append(w); seamSpan+=span(r);
                    }
                }
                if(lowerTop>upperBottom+1 && seamSpan!=used.span) continue;
                // A third, overlapping native region retains its allocation.
                const bool occupied=std::any_of(rows.begin(),rows.end(),[&](const Row &other){
                    return &other!=&used && &other!=&vacant && other.top<=qMax(used.bottom,vacant.bottom)
                        && other.bottom>=qMin(used.top,vacant.top) && other.span.intersects(used.span);
                });
                if(occupied) continue;
                for(auto w:used.panes+used.dividers) {
                    auto r=bounds(w);
                    r.setTop(qMin(used.top,vacant.top)); r.setBottom(qMax(used.bottom,vacant.bottom));
                    plan.insert(w,r);
                }
                for(auto w:vacant.panes+vacant.dividers+seam) {
                    auto r=bounds(w);
                    r.moveTop(m_regions->height()); r.setHeight(0);
                    plan.insert(w,r);
                }
                break;
            }
        }
        QVector<Change> applied;
        for(const auto &change:m_changes) if(auto w=change.widget.data(); w && w->parentWidget()==m_regions && !plan.contains(w)) {
            const auto native=bounds(w);
            if(w->geometry()!=native) w->setGeometry(native);
        }
        for(auto it=plan.cbegin();it!=plan.cend();++it) {
            auto w=it.key();
            const auto native=bounds(w);
            if(w->geometry()!=it.value()) w->setGeometry(it.value());
            applied.append({w,native,w->geometry()});
        }
        m_changes=std::move(applied);
    }
};
}
