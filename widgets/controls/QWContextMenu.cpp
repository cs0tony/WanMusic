// SPDX-License-Identifier: Apache-2.0
#include "QWContextMenu.h"

#include "QWListItem.h"
#include "QWMenu.h"
#include "QWToolTip.h"
#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>

QWContextMenu::QWContextMenu(QWidget *owner)
    : QWPopup(ActivateMode::Grabbing, owner)
    , m_menu(QWMenu::createDropDown(this))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAnchorGap(0);
    setMovePolicy(MovePolicy::CloseOnMove);
    m_menu->setMinimumContentWidth(120);
    connect(m_menu, &QWMenu::rowSelected, this, [this](int index) {
        if (!isVisible() || !m_menu->item(index) || !m_menu->item(index)->isEnabled())
            return;
        if (m_entries.at(index).subMenu)
            return openSubMenu(index);

        // 回调有可能销毁宿主或开启新的事件循环。
        auto action = m_entries.at(index).action;
        auto *root = this;
        while (root->m_parentMenu)
            root = root->m_parentMenu;
        root->close();
        if (action)
            action();
    });
}

QWListItem *QWContextMenu::addItem(const QString &icon, const QString &title,
                                   std::function<void()> action)
{
    auto *row = m_menu->addItem(title);
    row->setIconName(icon);
    m_entries.append(Entry{std::move(action)});
    return row;
}

void QWContextMenu::addSeparator()
{
    m_menu->addSeparator();
}

QWContextMenu *QWContextMenu::addSubMenu(const QString &icon, const QString &title)
{
    const int index = m_menu->count();
    auto *row = addItem(icon, title, {});
    row->setTrailingText(QStringLiteral("❯"));
    auto *child = new QWContextMenu(this);
    m_entries.last().subMenu = child;
    child->m_parentMenu = this;
    child->setAttribute(Qt::WA_DeleteOnClose, false);
    child->setPreferredEdge(Edge::Right);
    child->setMouseTracking(true);
    child->m_hoverDelay.setSingleShot(true);
    connect(&child->m_hoverDelay, &QTimer::timeout, this, [this, index] {
        if (isVisible())
            openSubMenu(index);
    });
    connect(this, &QWPopup::closed, child, &QWidget::close);
    connect(row, &QWListItem::hoveredChanged, child, [child](bool hovered) {
        if (hovered)
            child->m_hoverDelay.start(180);
        else
            child->m_hoverDelay.stop();
    });
    return child;
}

void QWContextMenu::openSubMenu(int index)
{
    auto *child = m_entries.at(index).subMenu;
    if (!child || child->isVisible())
        return;
    auto *row = m_menu->item(index);
    m_menu->setCurrentRow(index);
    child->setAnchor(row, row->rect());
    child->showMenu();
}

void QWContextMenu::popupAt(const QPoint &globalPos)
{
    auto *owner = parentWidget();
    setAnchor(owner, QRect(owner->mapFromGlobal(globalPos), QSize(1, 1)));
    showMenu();
}

void QWContextMenu::showMenu()
{
    if (m_entries.isEmpty()) {
        close();
        return;
    }
    QWToolTip::hide();
    const QRect screen = anchorAvailableGeometry();
    if (screen.isValid())
        m_menu->limitHeight(screen.height() - 2 * contentMargin() - 8);
    popup();
    m_menu->setFocus(Qt::PopupFocusReason);
}

void QWContextMenu::mouseMoveEvent(QMouseEvent *event)
{
    // 子窗抓鼠标时，指针移回父菜单的其他行就退回上一层。
    const QPoint global = event->globalPosition().toPoint();
    if (m_parentMenu && anchor() && !anchor()->rect().contains(anchor()->mapFromGlobal(global))
        && m_parentMenu->bubbleRect().contains(m_parentMenu->mapFromGlobal(global))) {
        close();
        m_parentMenu->menu()->setCurrentRow(-1);
        return;
    }
    QWPopup::mouseMoveEvent(event);
}

bool QWContextMenu::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_menu && event->type() == QEvent::KeyPress) {
        for (const auto &entry : std::as_const(m_entries))
            if (entry.subMenu)
                entry.subMenu->m_hoverDelay.stop();
        const auto key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Left && m_parentMenu) {
            close();
            return true;
        }
        const int index = m_menu->currentRow();
        if (key == Qt::Key_Right && index >= 0 && m_entries.at(index).subMenu) {
            openSubMenu(index);
            return true;
        }
    }
    return QWPopup::eventFilter(watched, event);
}

void QWContextMenu::installOn(QLineEdit *edit)
{
    edit->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(edit, &QWidget::customContextMenuRequested, edit, [edit](QPoint pos) {
        auto *popup = new QWContextMenu(edit);
        auto *standard = edit->createStandardContextMenu();
        standard->setParent(popup, standard->windowFlags());
        popup->addEditActions(standard);
        popup->popupAt(edit->mapToGlobal(pos));
    });
}

void QWContextMenu::addEditActions(QMenu *menu)
{
    for (auto *action : menu->actions()) {
        if (!action->isVisible())
            continue;
        if (action->isSeparator()) {
            addSeparator();
            continue;
        }
        const auto text = action->text();
        auto title = text.section('\t', 0, 0);
        title.remove('&');
        if (auto *sub = action->menu()) {
            addSubMenu({}, title)->addEditActions(sub);
            continue;
        }
        auto *row = addItem({}, title, [action] { action->trigger(); });
        row->setEnabled(action->isEnabled());
        row->setTrailingText(text.section('\t', 1));
    }
}

void QWContextMenu::installOn(QLabel *label)
{
    label->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(label, &QWidget::customContextMenuRequested, label, [label](QPoint pos) {
        auto *popup = new QWContextMenu(label);
        const auto selection = label->selectedText();
        popup->addItem({}, tr("复制"), [selection] {
            QApplication::clipboard()->setText(selection);
        })->setEnabled(!selection.isEmpty());
        popup->addItem({}, tr("全选"), [label] {
            label->setSelection(0, label->text().size());
        })->setEnabled(!label->text().isEmpty());
        popup->popupAt(label->mapToGlobal(pos));
    });
}
