// SPDX-License-Identifier: Apache-2.0

#include "QWSpinBox.h"
#include "QWContextMenu.h"
#include "QWWheel.h"

#include "AppFont.h"
#include "QWTheme.h"
#include "QWToolTip.h"

#include <QEvent>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QRegularExpressionValidator>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

namespace {
constexpr int kBoxH = 30;
constexpr int kRadius = 9;
constexpr int kBtnW = 26;
constexpr int kPadX = 10;
constexpr int kBtnGap = 4;
}

QWSpinBox::QWSpinBox(QWidget *parent)
    : QWidget(parent)
{
    setFixedHeight(kBoxH);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);

    m_edit = new QLineEdit(this);
    QWContextMenu::installOn(m_edit);
    // 数字输入字体钉文本主族（AppFont 链 lucide 居首时数字字形/度量失真）
    {
        QFont ef = font();
        ef.setFamily(AppFont::textFamily());
        m_edit->setFont(ef);
    }
    m_edit->setFrame(false);
    m_edit->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
    // 允许清空，确保空输入失焦或回车时仍能触发 editingFinished 恢复原值。
    m_edit->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("[0-9]{0,9}")), m_edit));
    m_edit->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_edit->installEventFilter(this);
    // 例如键入 1024 MB 时，1、10、102 都是尚未达到最小值的中间态。
    // 范围内的有效输入实时生效，越界只在回车或失焦时收敛。
    connect(m_edit, &QLineEdit::textChanged, this, [this] {
        bool ok = false;
        const int v = m_edit->text().toInt(&ok);
        if (ok && v >= m_minimum && v <= m_maximum)
            setValue(v);
    });
    connect(m_edit, &QLineEdit::editingFinished, this, [this] {
        bool ok = false;
        const int v = m_edit->text().toInt(&ok);
        if (ok)
            setValue(v);
        const QSignalBlocker blocker(m_edit);
        m_edit->setText(QString::number(m_value));
    });

    // 长按连发：按下即刻步进一拍，400ms 起拍后每 70ms 一拍（QSpinBox
    // StepUp/StepDown 按住语义），释放/离开即停。
    connect(&m_repeat, &QTimer::timeout, this, [this] {
        if (m_repeat.interval() != 70)
            m_repeat.setInterval(70);
        stepBy(m_pressedBtn);
    });
}

void QWSpinBox::setRange(int minimum, int maximum)
{
    m_minimum = minimum;
    m_maximum = maximum;
    setValue(m_value);
}

void QWSpinBox::setValue(int v)
{
    v = qBound(m_minimum, v, m_maximum);
    if (v == m_value)
        return;
    m_value = v;
    const QString text = QString::number(v);
    if (m_edit->text() != text) {
        const QSignalBlocker blocker(m_edit);
        m_edit->setText(text);
    }
    emit valueChanged(v);
    update();
}

void QWSpinBox::stepBy(int delta)
{
    setValue(m_value + delta * m_step);
}

QRect QWSpinBox::minusRect() const
{
    return QRect(width() - kPadX / 2 - 2 * kBtnW - kBtnGap, (height() - kBoxH + 8) / 2,
                 kBtnW, kBoxH - 8);
}

QRect QWSpinBox::plusRect() const
{
    return QRect(width() - kPadX / 2 - kBtnW, (height() - kBoxH + 8) / 2, kBtnW, kBoxH - 8);
}

void QWSpinBox::layoutEdit()
{
    const int btnLeft = minusRect().left();
    const QFontMetrics fm(m_edit->font());
    const int suffixW = m_suffix.isEmpty() ? 0 : fm.horizontalAdvance(m_suffix) + 4;
    m_edit->setGeometry(kPadX, 0, qMax(20, btnLeft - kPadX - suffixW - 6), height());
}

void QWSpinBox::resizeEvent(QResizeEvent *)
{
    layoutEdit();
}

void QWSpinBox::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const QWTheme *t = QWTheme::instance();
    const bool focused = m_edit->hasFocus();

    QWTheme::drawRoundedFrame(&p, QRectF(rect()), kRadius,
                              t->color(QWTheme::Role::Raised),
                              t->color(focused ? QWTheme::Role::Accent : QWTheme::Role::Line),
                              focused ? 1.5 : 1.0);

    // 单位后缀：锚在步进钮左侧（宽随字型，避免与输入数字重叠）
    if (!m_suffix.isEmpty()) {
        const QFontMetrics fm(m_edit->font());
        const int suffixW = fm.horizontalAdvance(m_suffix);
        const int x = minusRect().left() - suffixW - 6;
        p.setFont(m_edit->font());
        p.setPen(t->color(QWTheme::Role::Ink2));
        p.drawText(QRect(x, 0, suffixW + 4, height()), Qt::AlignVCenter, m_suffix);
    }

    // −/+ 步进钮：Hover 垫 + Ink 字形（自绘线条，不依赖图标字体）
    for (int which : { -1, 1 }) {
        const QRect r = which < 0 ? minusRect() : plusRect();
        const bool hovered = m_hoverBtn == which || m_pressedBtn == which;
        if (hovered) {
            QPainterPath hp;
            hp.addRoundedRect(r, 6, 6);
            p.fillPath(hp, t->color(QWTheme::Role::Hover));
        }
        p.setPen(QPen(t->color(QWTheme::Role::Ink), 1.6));
        const QPoint c = r.center();
        p.drawLine(c.x() - 4, c.y(), c.x() + 4, c.y());
        if (which > 0)
            p.drawLine(c.x(), c.y() - 4, c.x(), c.y() + 4);
    }
}

bool QWSpinBox::event(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        auto *help = static_cast<QHelpEvent *>(event);
        const bool plus = plusRect().contains(help->pos());
        if (plus || minusRect().contains(help->pos())) {
            QWToolTip::showForRect(this, plus ? plusRect() : minusRect(),
                                   plus ? tr("增加") : tr("减少"), help->globalPos());
            return true;
        }
    }
    return QWidget::event(event);
}

void QWSpinBox::wheelEvent(QWheelEvent *event)
{
    QWWheel::scrollParent(this, event);
}

void QWSpinBox::mouseMoveEvent(QMouseEvent *e)
{
    const int btn = plusRect().contains(e->pos()) ? 1
        : minusRect().contains(e->pos()) ? -1 : 0;
    if (m_pressedBtn && btn != m_pressedBtn) {
        m_repeat.stop();
        m_pressedBtn = 0;
        update();
    }
    if (btn != m_hoverBtn) {
        m_hoverBtn = btn;
        setCursor(btn != 0 ? Qt::PointingHandCursor : Qt::IBeamCursor);
        update();
    }
    QWidget::mouseMoveEvent(e);
}

void QWSpinBox::mousePressEvent(QMouseEvent *e)
{
    const int btn = plusRect().contains(e->pos()) ? 1
        : minusRect().contains(e->pos()) ? -1 : 0;
    if (btn != 0 && e->button() == Qt::LeftButton) {
        m_pressedBtn = btn;
        // 同一个定时器负责首次等待与连发。换向时旧的等待不会提前触发。
        m_repeat.start(400);
        stepBy(btn);
        update();
        return;
    }
    QWidget::mousePressEvent(e);
}

void QWSpinBox::mouseReleaseEvent(QMouseEvent *e)
{
    m_pressedBtn = 0;
    m_repeat.stop();
    update();
    QWidget::mouseReleaseEvent(e);
}

void QWSpinBox::mouseDoubleClickEvent(QMouseEvent *e)
{
    // 双击的第二次按下仍按当前按钮步进，编辑区保留文本选择。
    mousePressEvent(e);
}

void QWSpinBox::leaveEvent(QEvent *e)
{
    m_hoverBtn = 0;
    m_pressedBtn = 0;
    m_repeat.stop();
    update();
    QWidget::leaveEvent(e);
}

bool QWSpinBox::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_edit) {
        // 聚焦编辑区时也不以滚轮修改数值。
        if (event->type() == QEvent::Wheel) {
            QWWheel::scrollParent(this, static_cast<QWheelEvent *>(event));
            return true;
        }
        // 聚焦态描边重绘
        if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)
            update();
    }
    return QWidget::eventFilter(watched, event);
}
