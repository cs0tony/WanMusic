// SPDX-License-Identifier: Apache-2.0

#include "QWElidedLabel.h"

#include "QWToolTip.h"

#include <QPainter>
#include <QStyle>

QWElidedLabel::QWElidedLabel(QWidget *parent)
    : QLabel(parent)
{
    setTextFormat(Qt::PlainText);
    setTextInteractionFlags(Qt::NoTextInteraction);
    setIndent(0);
    QWToolTip::attachElidedTip(this);
}

QWElidedLabel::QWElidedLabel(const QString &text, QWidget *parent)
    : QWElidedLabel(parent)
{
    setText(text);
}

void QWElidedLabel::setElideMode(Qt::TextElideMode mode)
{
    m_mode = mode;
    update();
}

QRect QWElidedLabel::textRect() const
{
    const int pad = margin();
    QRect box = contentsRect().adjusted(pad, pad, -pad, -pad);
    const auto align = QStyle::visualAlignment(layoutDirection(), alignment());
    if (align & Qt::AlignLeft)
        box.adjust(indent(), 0, 0, 0);
    else if (align & Qt::AlignRight)
        box.adjust(0, 0, -indent(), 0);
    return box;
}

QString QWElidedLabel::displayText() const
{
    // 按当前设备的逻辑像素度量，字体、QSS、宽度、DPR 变化不需要同步缓存。
    return QFontMetricsF(font(), this).elidedText(text(), m_mode, qMax(0, textRect().width()),
                                                  Qt::TextSingleLine);
}

bool QWElidedLabel::isElided() const
{
    return displayText() != text();
}

QSize QWElidedLabel::sizeHint() const
{
    // 外部元数据即使带换行也只占一行。
    ensurePolished();
    const QFontMetricsF fm(font(), this);
    return QSize(qCeil(fm.size(Qt::TextSingleLine, text()).width()) + indent() + 2 * margin(),
                 qCeil(fm.height()) + 2 * margin()).grownBy(contentsMargins());
}

QSize QWElidedLabel::minimumSizeHint() const
{
    // 布局可让出整段文本的宽度，优先保留同行的图标和按钮。
    return QSize(0, sizeHint().height());
}

void QWElidedLabel::paintEvent(QPaintEvent *event)
{
    // 详情字段显式启用选择。选中时交由 QLabel 绘制原文和真实的选区高亮。
    if (hasSelectedText()) {
        QLabel::paintEvent(event);
        return;
    }
    QPainter p(this);
    drawFrame(&p);
    const int flags = int(QStyle::visualAlignment(layoutDirection(), alignment()))
                      | Qt::TextSingleLine;
    const QString shown = displayText();
    if (m_centerInk && !shown.isEmpty()) {
        // 直接按字形算基线，避免 drawItemText 再按字体行高取整偏移。
        const QFontMetricsF fm(font(), this);
        const QRectF box(textRect());
        const qreal dpr = devicePixelRatioF();
        const qreal y = box.center().y() - fm.tightBoundingRect(shown).center().y();
        const qreal x = flags & Qt::AlignRight ? box.right() - fm.horizontalAdvance(shown) : box.left();
        p.setPen(palette().color(foregroundRole()));
        // 字体包围框按边界计，取像素中心时补半个逻辑像素，基线仍对齐设备网格。
        p.translate(0, qRound(.5 * dpr) / dpr);
        p.drawText(QPointF(x, qRound(y * dpr) / dpr), shown);
        return;
    }
    style()->drawItemText(&p, textRect(), flags, palette(), isEnabled(), shown,
                          foregroundRole());
}
