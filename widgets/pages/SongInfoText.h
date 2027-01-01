// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "widgets/controls/QWContextMenu.h"
#include "widgets/controls/QWElidedLabel.h"
#include "widgets/controls/QWToolTip.h"

#include <QLabel>

// 头部标题和歌手可换行。长元数据不能撑宽整张表单。
inline QLabel *songInfoText(QWidget *parent, const QString &text = {})
{
    auto *label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    label->setMinimumWidth(1);
    label->setWordWrap(true);
    label->setText(text);
    QWToolTip::attachElidedTip(label);
    QWContextMenu::installOn(label);
    return label;
}

// 表格值保持单行，避免长路径换行后撑出滚动视口。省略只用于绘制，
// 选择、复制与悬停提示读取的仍是完整原文。
inline QWElidedLabel *songInfoValue(QWidget *parent, const QString &text = {})
{
    auto *label = new QWElidedLabel(text, parent);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    QWContextMenu::installOn(label);
    return label;
}
