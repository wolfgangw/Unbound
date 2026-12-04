// SPDX-License-Identifier: MIT
#pragma once

#include <QApplication>
#include <QEvent>
#include <QPointer>
#include <QWidget>
#include "appeventhub.h"

namespace Unbound {
// Resolve selects a separate-window input scope before delivering WindowActivate
// to a floating pane. Restore the page scope through its normal application notify
// path, then let genuine Qt focus select the subcontrol/player. No private state.
class PaneActivationBridge : public QObject
{
public:
    PaneActivationBridge(QWidget *main, QWidget *page, QWidget *preview, QObject *parent = nullptr,
        QString hostName = QStringLiteral("unboundFloating_frameAudioPanelMediaPoolContainer"))
        : QObject(parent), m_main(main), m_page(page), m_preview(preview), m_hostName(std::move(hostName))
    {
        if (!main || !page || !preview || !main->isWindow() || page->window() != main) return;
        m_enabled = true;
        m_events.subscribe(this, {QEvent::WindowActivate});
    }
    ~PaneActivationBridge() override = default;
    bool enabled() const { return m_enabled; }
    void stop()
    {
        m_enabled = false;
        // Docking during nested native processing must still consume our event.
        if (!m_synthetic) m_events.unsubscribe();
    }
protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        // Native application notify has seen this exact event. Do not deliver
        // fake main-window activation to QWidget or propagate it to children.
        if (event == m_synthetic && object == m_main) return true;
        if (event->type() != QEvent::WindowActivate || !m_enabled || m_synthetic) return false;
        if (!m_main || !m_page || !m_preview || !m_page->isVisible() || !m_preview->isVisible()) return false;
        auto host = m_preview->window();
        if (object != host || host == m_main || !host->isWindow() || host->isMinimized()
            || host->objectName() != m_hostName
            || QApplication::activeWindow() != host || QApplication::activeModalWidget()
            || QApplication::activePopupWidget()) return false;

        // Exactly one notification per root activation, including reactivation
        // of the same host. Child activation, clicks and focus do no work here.
        QEvent notification(QEvent::WindowActivate);
        m_synthetic = &notification;
        QPointer<PaneActivationBridge> alive(this);
        QApplication::sendEvent(m_main, &notification);
        if (!alive) return false;
        m_synthetic = nullptr;
        if (!m_enabled) m_events.unsubscribe();
        return false; // Preserve the original activation and subsequent focus.
    }
private:
    QPointer<QWidget> m_main, m_page, m_preview;
    QString m_hostName;
    QEvent *m_synthetic = nullptr;
    bool m_enabled = false;
    AppEventSubscription m_events;
};
}
