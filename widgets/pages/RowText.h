// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "PageKit.h"
#include "widgets/controls/QWToolTip.h"
#include <QAbstractItemView>
#include <QHelpEvent>
#include <QPainter>

// 自绘列表的绘制和悬停使用同一文本、字体与视口矩形。
namespace PageKit {
struct RowText
{
    QRect rect;
    QFont font;
    QString text;
    bool twoLines = false;

    QString visibleText(bool *cut = nullptr) const
    {
        const QFontMetrics fm(font);
        const int w = qMax(0, rect.width());
        if (twoLines)
            return elideTwoLine(text.simplified(), fm, w, cut).join(QLatin1Char('\n'));
        const auto shown = fm.elidedText(text, Qt::ElideRight, w, Qt::TextSingleLine);
        if (cut)
            *cut = shown != text;
        return shown;
    }

    void draw(QPainter *p, const QColor &color) const
    {
        p->setFont(font);
        p->setPen(color);
        const int flags = twoLines ? int(Qt::AlignTop) : int(Qt::AlignVCenter) | Qt::TextSingleLine;
        p->drawText(rect, flags, visibleText());
    }

    bool help(QHelpEvent *event, QAbstractItemView *view) const
    {
        if (event->type() != QEvent::ToolTip || !rect.contains(event->pos()))
            return false;
        bool cut;
        visibleText(&cut);
        if (!cut)
            return false;
        QWToolTip::showForRect(view->viewport(), rect, text, event->globalPos());
        return true;
    }
};
} // namespace PageKit
