// SPDX-License-Identifier: Apache-2.0

#include "QWMenu.h"

#include "QWListItem.h"
#include "QWPopup.h"
#include "QWOverlayScrollBar.h"
#include "QWTheme.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QScrollArea>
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

QWMenu *QWMenu::createDropDown(QWPopup *popup)
{
    popup->setMenuFrame(true);
    auto *menu = new QWMenu(popup, Variant::DropDown);
    popup->setContent(menu);
    return menu;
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
        setCurrentRow(idx);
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
        setFocus();   // 长菜单的方向键也由菜单接收，避免滚动区先消费。
    }
    emit currentRowChanged(m_current);
}

void QWMenu::setMinimumContentWidth(int w)
{
    m_minWidth = qMax(0, w);
    setMinimumWidth(m_minWidth);
    updateGeometry();
}

void QWMenu::limitHeight(int height)
{
    const auto natural = sizeHint();
    if (natural.height() <= height || maximumHeight() == minimumHeight())
        return;
    auto *rows = new QWidget;
    rows->setLayout(layout());
    rows->setFixedSize(natural);
    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(rows);
    rows->setAutoFillBackground(false);
    QWOverlayScrollBar::attach(scroll);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll);
    setFixedSize(natural.width(), height);
    connect(this, &QWMenu::currentRowChanged, scroll, [this, scroll](int index) {
        if (auto *row = item(index))
            scroll->ensureWidgetVisible(row, 0, 4);
    });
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
        const auto moveToEnabled = [this, n](int row, int step) {
            for (; row >= 0 && row < n; row += step) {
                if (m_rows.at(row)->isEnabled()) {
                    setCurrentRow(row);
                    break;
                }
            }
        };
        switch (event->key()) {
        case Qt::Key_Up:
        case Qt::Key_Left:
            moveToEnabled(m_current < 0 ? n - 1 : m_current - 1, -1);
            event->accept();
            return;
        case Qt::Key_Down:
        case Qt::Key_Right:
            moveToEnabled(m_current + 1, 1);
            event->accept();
            return;
        case Qt::Key_Home:
            moveToEnabled(0, 1);
            event->accept();
            return;
        case Qt::Key_End:
            moveToEnabled(n - 1, -1);
            event->accept();
            return;
        case Qt::Key_Enter:
        case Qt::Key_Return:
            if (m_current >= 0 && m_rows.at(m_current)->isEnabled()) {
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
