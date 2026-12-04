// SPDX-License-Identifier: MIT
#pragma once
#include <QCoreApplication>
#include <QEvent>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVarLengthArray>
#include <QVector>
#include <array>
#include <initializer_list>

namespace Unbound {
// Single application-wide event filter dispatching by QEvent::Type in LIFO
// order. High-frequency Qt events (Paint, MouseMove, Timer, HoverMove) hit an
// empty direct bucket and return false without walking per-pane listeners.
class AppEventHub final : public QObject {
    static constexpr int DirectBuckets = 256;
    struct Entry {
        quint64 token=0;
        QPointer<QObject> target;
    };
public:
    static AppEventHub *instance() {
        auto *app=QCoreApplication::instance();
        if(!app) return nullptr;
        auto &hub=slot();
        if(!hub) {
            hub=new AppEventHub(app);
            app->installEventFilter(hub);
        }
        return hub;
    }
    static int subscriberCount(QEvent::Type type) {
        auto *hub=slot().data();
        if(!hub) return 0;
        const auto *bucket=hub->findBucket(int(type));
        if(!bucket) return 0;
        int count=0;
        for(const auto &entry:*bucket)
            if(entry.target && hub->m_activeTokens.contains(entry.token)) ++count;
        return count;
    }
    ~AppEventHub() override {
        if(auto *app=QCoreApplication::instance()) app->removeEventFilter(this);
        if(slot()==this) slot()=nullptr;
    }
    quint64 add(QObject *filter,const QVarLengthArray<int,12> &types) {
        if(!filter || types.isEmpty()) return 0;
        const quint64 token=m_nextToken++;
        m_activeTokens.insert(token);
        for(const int type:types) bucketFor(type).append({token,filter});
        return token;
    }
    void remove(quint64 token,const QVarLengthArray<int,12> &types) {
        if(!token) return;
        m_activeTokens.remove(token);
        if(m_dispatchDepth>0) { m_needsCompact=true; return; }
        for(const int type:types)
            if(auto *bucket=findBucket(type)) eraseInactive(*bucket);
    }
protected:
    bool eventFilter(QObject *object,QEvent *event) override {
        const auto *bucket=findBucket(int(event->type()));
        if(!bucket || bucket->isEmpty()) return false;
        QVarLengthArray<Entry,16> snapshot;
        snapshot.reserve(bucket->size());
        for(int i=bucket->size()-1;i>=0;--i) {
            const auto &entry=bucket->at(i);
            if(entry.target && m_activeTokens.contains(entry.token)) snapshot.append(entry);
        }
        if(snapshot.isEmpty()) return false;
        QPointer<AppEventHub> alive(this);
        ++m_dispatchDepth;
        bool consumed=false;
        for(const auto &entry:snapshot) {
            if(!alive) return false;
            if(entry.target && m_activeTokens.contains(entry.token)
                && entry.target->eventFilter(object,event)) {
                consumed=true;
                break;
            }
        }
        if(alive && --m_dispatchDepth==0 && m_needsCompact) compact();
        return consumed;
    }
private:
    explicit AppEventHub(QObject *parent) : QObject(parent) {
        setObjectName(QStringLiteral("UnboundAppEventHub"));
    }
    static QPointer<AppEventHub> &slot() {
        static QPointer<AppEventHub> hub;
        return hub;
    }
    QVector<Entry> &bucketFor(int type) {
        if(type>=0 && type<DirectBuckets) return m_direct[size_t(type)];
        return m_custom[type];
    }
    QVector<Entry> *findBucket(int type) {
        if(type>=0 && type<DirectBuckets) return &m_direct[size_t(type)];
        if(m_custom.isEmpty()) return nullptr;
        auto it=m_custom.find(type);
        return it==m_custom.end() ? nullptr : &it.value();
    }
    const QVector<Entry> *findBucket(int type) const {
        if(type>=0 && type<DirectBuckets) return &m_direct[size_t(type)];
        if(m_custom.isEmpty()) return nullptr;
        auto it=m_custom.constFind(type);
        return it==m_custom.constEnd() ? nullptr : &it.value();
    }
    void eraseInactive(QVector<Entry> &bucket) const {
        int out=0;
        for(int i=0;i<bucket.size();++i)
            if(bucket[i].target && m_activeTokens.contains(bucket[i].token)) {
                if(out!=i) bucket[out]=bucket[i];
                ++out;
            }
        bucket.resize(out);
    }
    void compact() {
        m_needsCompact=false;
        for(auto &bucket:m_direct) if(!bucket.isEmpty()) eraseInactive(bucket);
        for(auto it=m_custom.begin();it!=m_custom.end();) {
            eraseInactive(it.value());
            if(it.value().isEmpty()) it=m_custom.erase(it);
            else ++it;
        }
    }
    std::array<QVector<Entry>,DirectBuckets> m_direct;
    QHash<int,QVector<Entry>> m_custom;
    QSet<quint64> m_activeTokens;
    quint64 m_nextToken=1;
    int m_dispatchDepth=0;
    bool m_needsCompact=false;
};

class AppEventSubscription final {
public:
    AppEventSubscription()=default;
    ~AppEventSubscription() { unsubscribe(); }
    AppEventSubscription(const AppEventSubscription &)=delete;
    AppEventSubscription &operator=(const AppEventSubscription &)=delete;
    void subscribe(QObject *filter,std::initializer_list<QEvent::Type> types) {
        unsubscribe();
        auto *hub=AppEventHub::instance();
        if(!hub || !filter) return;
        m_types.clear();
        for(const auto type:types) {
            const int value=int(type);
            if(!m_types.contains(value)) m_types.append(value);
        }
        m_hub=hub;
        m_token=hub->add(filter,m_types);
    }
    void unsubscribe() {
        if(m_hub && m_token) m_hub->remove(m_token,m_types);
        m_hub=nullptr;
        m_token=0;
        m_types.clear();
    }
    bool active() const { return m_token!=0; }
private:
    QPointer<AppEventHub> m_hub;
    QVarLengthArray<int,12> m_types;
    quint64 m_token=0;
};
}
