// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "widgets/controls/QWWidgets.h"
#include <QApplication>
#include <QMenu>
#include <QTimer>

namespace TrackMenuProbe {
struct Result {
    bool favorite = false;
    QStringList labels;
};

// Exercise the real popup and its exec() return path, without a native file picker.
inline Result open(QWidget *bar, const QString &choice = {}, const QString &shot = {},
                   QWidget *rightClick = nullptr)
{
    QWButton *more = nullptr;
    for (auto *b : bar->findChildren<QWButton *>())
        if (b->toolTip() == "更多" && b->isVisible()) more = b;
    if (!more || !more->isEnabled()) return {};
    Result result;
    QObject guard;
    QTimer::singleShot(60, &guard, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu) return;
        if (!shot.isEmpty()) menu->grab().save(shot);
        QAction *selected = nullptr;
        for (auto *a : menu->actions()) {
            if (a->isSeparator()) continue;
            result.labels.append(a->text());
            if (a->text() == "收藏到收藏夹") result.favorite = a->isChecked();
            if (a->text() == choice) selected = a;
        }
        if (selected) {
            menu->setActiveAction(selected);
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(menu, &enter);
        }
        if (menu->isVisible()) menu->close();
    });
    if (rightClick) {
        const auto pos = rightClick->rect().center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, pos, rightClick->mapToGlobal(pos));
        QApplication::sendEvent(rightClick, &event);
    } else more->click();
    return result;
}
} // namespace TrackMenuProbe
