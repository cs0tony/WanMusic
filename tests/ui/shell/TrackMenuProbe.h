// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "widgets/controls/QWContextMenu.h"
#include "widgets/controls/QWListItem.h"
#include "widgets/controls/QWMenu.h"
#include "widgets/controls/QWWidgets.h"
#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QPointer>

namespace TrackMenuProbe {
struct Result {
    bool favorite = false;
    QStringList labels;
};

inline QWContextMenu *active()
{
    auto *popup = qobject_cast<QWContextMenu *>(QApplication::activePopupWidget());
    return popup && popup->isVisible() ? popup : nullptr;
}

// Exercise keyboard activation and verify that the menu dismisses itself.
inline bool select(QWContextMenu *popup, const QString &choice)
{
    if (!popup) return false;
    auto *menu = popup->menu();
    for (int i = 0; i < menu->count(); ++i) {
        auto *row = menu->item(i);
        if (row->title() != choice || !row->isEnabled()) continue;
        QPointer<QWContextMenu> guard(popup);
        menu->setCurrentRow(i);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(menu, &enter);
        return !guard || !guard->isVisible();
    }
    popup->close();
    return false;
}

inline Result open(QWidget *bar, const QString &choice = {}, const QString &shot = {},
                   QWidget *rightClick = nullptr)
{
    QWButton *more = nullptr;
    for (auto *b : bar->findChildren<QWButton *>())
        if (b->toolTip() == "更多" && b->isVisible()) more = b;
    if (!more || !more->isEnabled()) return {};
    if (rightClick) {
        const auto pos = rightClick->rect().center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, pos, rightClick->mapToGlobal(pos));
        QApplication::sendEvent(rightClick, &event);
    } else more->click();
    auto *popup = active();
    if (!popup) return {};
    if (!shot.isEmpty()) popup->grab().save(shot);
    Result result;
    auto *menu = popup->menu();
    for (int i = 0; i < menu->count(); ++i) {
        auto *row = menu->item(i);
        result.labels.append(row->title());
        if (row->title() == "收藏到收藏夹") result.favorite = row->isChecked();
    }
    if (choice.isEmpty()) popup->close();
    else if (!select(popup, choice)) return {};
    return result;
}
} // namespace TrackMenuProbe
