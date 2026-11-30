// SPDX-License-Identifier: MIT
#pragma once
#include <QAbstractButton>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <functional>
#include <utility>

namespace Unbound {
// A native Storage click can close Clone even when Storage still reads On.
// Own the complete gesture on this button while the two panes are independent.
class MediaStorageSelector final : public QObject {
public:
    MediaStorageSelector(QAbstractButton *button,QObject *owner,
                         std::function<bool()> independent,std::function<void()> toggle)
        : QObject(owner),m_button(button),m_independent(std::move(independent)),m_toggle(std::move(toggle)) {
        button->installEventFilter(this);
        connect(button,&QObject::destroyed,this,&QObject::deleteLater);
    }
    ~MediaStorageSelector() override {
        cancel();
        if(m_button) m_button->removeEventFilter(this);
    }
private:
    enum class Press { None, Mouse, Key };
    void cancel() {
        if(m_press!=Press::None && m_button) m_button->setDown(false);
        m_press=Press::None;
    }
    void finish(bool activate) {
        cancel();
        if(activate && m_button && m_button->isEnabled() && m_independent()) m_toggle();
    }
    bool eventFilter(QObject *,QEvent *event) override {
        switch(event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
            if(static_cast<QMouseEvent *>(event)->button()!=Qt::LeftButton || !m_independent()) break;
            m_press=Press::Mouse;
            m_button->setDown(true);
            return true;
        case QEvent::MouseMove:
            if(m_press!=Press::Mouse) break;
            m_button->setDown(m_button->rect().contains(static_cast<QMouseEvent *>(event)->pos()));
            return true;
        case QEvent::MouseButtonRelease: {
            const auto mouse=static_cast<QMouseEvent *>(event);
            if(m_press!=Press::Mouse || mouse->button()!=Qt::LeftButton) break;
            finish(m_button->rect().contains(mouse->pos()));
            return true;
        }
        case QEvent::KeyPress:
        case QEvent::KeyRelease: {
            const auto key=static_cast<QKeyEvent *>(event);
            if(key->key()==Qt::Key_Escape && m_press!=Press::None) { cancel(); return true; }
            if(key->key()!=Qt::Key_Space && key->key()!=Qt::Key_Select) break;
            if(event->type()==QEvent::KeyPress) {
                if(m_press!=Press::Key && !m_independent()) break;
                if(!key->isAutoRepeat()) { m_press=Press::Key; m_button->setDown(true); }
            } else {
                if(m_press!=Press::Key) break;
                if(!key->isAutoRepeat()) finish(true);
            }
            return true;
        }
        case QEvent::Shortcut:
            if(static_cast<QShortcutEvent *>(event)->isAmbiguous() || !m_independent()) break;
            m_toggle();
            return true;
        case QEvent::Hide: case QEvent::FocusOut: case QEvent::WindowDeactivate:
        case QEvent::EnabledChange: case QEvent::UngrabMouse:
            cancel();
            break;
        default: break;
        }
        return false;
    }
    QPointer<QAbstractButton> m_button;
    std::function<bool()> m_independent;
    std::function<void()> m_toggle;
    Press m_press=Press::None;
};
}
