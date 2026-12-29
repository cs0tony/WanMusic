// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QAbstractScrollArea>
#include <QCoreApplication>
#include <QScrollBar>
#include <QWheelEvent>

namespace QWWheel {

inline void sendToViewport(QWidget *target, QWheelEvent *event)
{
    QWheelEvent wheel(target->mapFromGlobal(event->globalPosition()), event->globalPosition(),
                      event->pixelDelta(), event->angleDelta(), event->buttons(),
                      event->modifiers(), event->phase(), event->inverted(),
                      event->source(), event->pointingDevice());
    wheel.setTimestamp(event->timestamp());
    QCoreApplication::sendEvent(target, &wheel);
    event->setAccepted(wheel.isAccepted());
}

// Ignoring a wheel event on a focused input can leave a scroll area stationary.
// Forward the original gesture without crossing the boundary of a popup window.
inline void scrollParent(QWidget *control, QWheelEvent *event)
{
    event->ignore();
    const QPoint delta = event->pixelDelta().isNull() ? event->angleDelta() : event->pixelDelta();
    const bool vertical = qAbs(delta.y()) >= qAbs(delta.x());
    for (QWidget *p = control; p && !p->isWindow();) {
        p = p->parentWidget();
        auto *area = qobject_cast<QAbstractScrollArea *>(p);
        if (!area)
            continue;
        auto *bar = vertical ? area->verticalScrollBar() : area->horizontalScrollBar();
        if (bar->maximum() <= bar->minimum())
            continue;
        sendToViewport(area->viewport(), event);
        if (event->isAccepted())
            return;
    }
}

} // namespace QWWheel
