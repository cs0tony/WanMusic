// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "QWToolTip.h"

#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>

// 自绘文字只保存已被截断的行。复用绘制时的字体、换行和落点，移动时不重排文字。
class QWElidedTips
{
public:
    void clear() { m_fields.clear(); }

    void add(const QRect &bounds, const QString &full)
    {
        if (bounds.isValid() && !full.isEmpty())
            m_fields.append({bounds, full});
    }

    void draw(QPainter &p, const QRect &box, const QString &full, int flags = Qt::AlignVCenter)
    {
        if (!box.isValid())
            return;
        const QString shown = p.fontMetrics().elidedText(full, Qt::ElideRight, box.width());
        QRect bounds;
        p.drawText(box, flags, shown, shown == full ? nullptr : &bounds);
        if (shown != full)
            add(bounds.intersected(box), full);
    }

    bool handle(QWidget *owner, QEvent *event) const
    {
        if (m_fields.isEmpty())
            return false;
        const bool help = event->type() == QEvent::ToolTip;
        if (!help && event->type() != QEvent::MouseMove && event->type() != QEvent::Enter)
            return false;
        const QPoint pos = help ? static_cast<QHelpEvent *>(event)->pos()
                                : static_cast<QSinglePointEvent *>(event)->position().toPoint();
        for (const auto &[box, text] : m_fields) {
            if (box.contains(pos)) {
                QWToolTip::showForRect(owner, box, text, owner->mapToGlobal(pos), help ? 0 : 550);
                return help; // 不拦截点击、悬停与歌手链接
            }
        }
        return false;
    }

private:
    QList<QPair<QRect, QString>> m_fields;
};
