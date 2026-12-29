// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "widgets/shell/LyricPageHost.h"
#include <QApplication>
#include <QEventLoop>
#include <QMouseEvent>
#include <QQuickItem>
#include <QQuickWidget>
#include <QTimer>

namespace StyleChecks {
inline QQuickItem *find(QQuickItem *node, const QString &name)
{
    if (!node || node->objectName() == name) return node;
    for (auto *child : node->childItems())
        if (auto *hit = find(child, name)) return hit;
    return nullptr;
}

inline QQuickItem *item(LyricPageHost *host, const QString &name)
{
    return find(qobject_cast<QQuickItem *>(host->stageRootItem()), name);
}

inline void settle(int ms = 240)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

inline bool click(LyricPageHost *host, const QPointF &pos)
{
    auto *view = host->findChild<QQuickWidget *>();
    if (!view) return false;
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent event(type, pos, view->mapToGlobal(pos), Qt::LeftButton,
                          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view, &event);
    }
    return true;
}

inline bool click(LyricPageHost *host, const QString &name)
{
    auto *target = item(host, name);
    return target && click(host, target->mapToScene(target->boundingRect().center()));
}
} // namespace StyleChecks
