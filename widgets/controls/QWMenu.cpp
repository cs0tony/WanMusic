// SPDX-License-Identifier: Apache-2.0

#include "QWMenu.h"

#include "QWListItem.h"
#include "QWTheme.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QVBoxLayout>

namespace {
// 自绘弹层从外沿起算，4px 已包含描边。
constexpr int kDropDownInset = 4;
constexpr int kDropDownRadius = 10 - kDropDownInset;
constexpr int kRowSpacing = 0;
constexpr int kRowHeight = 30;
} // namespace

QWMenu::QWMenu(QWidget *parent, Variant variant)
    : QWidget(parent)
    , m_variant(variant)
{
    setAutoFillBackground(false);
    setFocusPolicy(Qt::StrongFocus);   // Grabbing 弹层内接键盘导航
    auto *layout = new QVBoxLayout(this);
    const int inset = m_variant == Variant::DropDown ? kDropDownInset : 6;
    layout->setContentsMargins(inset, inset, inset, inset);
    layout->setSpacing(kRowSpacing);
    connect(QWTheme::instance(), &QWTheme::changed, this, QOverload<>::of(&QWidget::update));
}

QWListItem *QWMenu::addItem(const QString &title, const QString &subtitle)
{
    auto *row = new QWListItem(this);
    row->setTitle(title);
    if (!subtitle.isEmpty()) {
        row->setSubtitle(subtitle);
    } else {
        row->setFixedHeight(kRowHeight);
    }
    row->setPillShape(m_variant == Variant::DropDown ? kDropDownRadius : 8);
    layout()->addWidget(row);
    const int idx = m_rows.size();
    m_rows.append(row);
    connect(row, &QWListItem::clicked, this, [this, idx] {
        if (m_current != idx) {
            m_current = idx;
            emit currentRowChanged(idx);
        }
        emit rowSelected(idx);
    });
    updateGeometry();
    return row;
}

QWListItem *QWMenu::item(int row) const
{
    return (row >= 0 && row < m_rows.size()) ? m_rows.at(row) : nullptr;
}

void QWMenu::addSeparator()
{
    auto *line = new QFrame(this);
    line->setFrameShape(QFrame::HLine);
    line->setFixedHeight(1);
    line->setAutoFillBackground(false);
    // Line token（弱描边分隔；自绘透明底上叠一条 1px）
    line->setStyleSheet(QStringLiteral("background: %1; border: none;")
                            .arg(QWTheme::instance()->colorName(QWTheme::Role::Line)));
    layout()->addWidget(line);
}

void QWMenu::clear()
{
    m_current = -1;
    m_rows.clear();
    // 一次性清空子布局（行/分隔线所有权归菜单）
    if (QLayout *lay = layout()) {
        QLayoutItem *child;
        while ((child = lay->takeAt(0)) != nullptr) {
            if (QWidget *w = child->widget()) {
                // 同一事件循环内重开时，旧行还在等延迟销毁，不能再次绘制或响应点击。
                w->hide();
                w->deleteLater();
            }
            delete child;
        }
    }
    updateGeometry();
}

void QWMenu::setCurrentRow(int row)
{
    if (row == m_current)
        return;
    const int old = m_current;
    m_current = (row >= -1 && row < m_rows.size()) ? row : -1;
    if (old >= 0 && old < m_rows.size())
        m_rows.at(old)->setSelected(false);
    if (m_current >= 0) {
        m_rows.at(m_current)->setSelected(true);
        m_rows.at(m_current)->setFocus();
    }
    emit currentRowChanged(m_current);
}

void QWMenu::setMinimumContentWidth(int w)
{
    m_minWidth = qMax(0, w);
    setMinimumWidth(m_minWidth);
    updateGeometry();
}

QSize QWMenu::sizeHint() const
{
    QSize s = QWidget::sizeHint();
    s.setWidth(qMax(s.width(), m_minWidth));
    return s;
}

void QWMenu::keyPressEvent(QKeyEvent *event)
{
    const int n = m_rows.size();
    if (n > 0) {
        switch (event->key()) {
        case Qt::Key_Up:
        case Qt::Key_Left:
            setCurrentRow(m_current < 0 ? n - 1 : qBound(0, m_current - 1, n - 1));
            event->accept();
            return;
        case Qt::Key_Down:
        case Qt::Key_Right:
            setCurrentRow(m_current < 0 ? 0 : qBound(0, m_current + 1, n - 1));
            event->accept();
            return;
        case Qt::Key_Home:
            setCurrentRow(0);
            event->accept();
            return;
        case Qt::Key_End:
            setCurrentRow(n - 1);
            event->accept();
            return;
        case Qt::Key_Enter:
        case Qt::Key_Return:
            if (m_current >= 0) {
                emit rowSelected(m_current);
                event->accept();
                return;
            }
            break;
        default:
            break;
        }
    }
    // Esc 不吞：冒泡给 QWPopup（弹层关闭语义归基座）
    QWidget::keyPressEvent(event);
}
