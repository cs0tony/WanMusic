// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "QWPopup.h"
#include <QTimer>
#include <functional>

class QLineEdit;
class QLabel;
class QMenu;
class QWListItem;
class QWMenu;

// 一次性右键菜单。由宿主控件持有，选中后先收起整条菜单再执行操作。
class QWContextMenu final : public QWPopup
{
    Q_OBJECT
public:
    explicit QWContextMenu(QWidget *owner);
    QWMenu *menu() const { return m_menu; }
    QWListItem *addItem(const QString &icon, const QString &title, std::function<void()> action);
    void addSeparator();
    QWContextMenu *addSubMenu(const QString &icon, const QString &title);
    void popupAt(const QPoint &globalPos);

    // 编辑项及可用状态仍由 QLineEdit 提供。
    static void installOn(QLineEdit *edit);
    static void installOn(QLabel *label);

protected:
    void mouseMoveEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void addEditActions(QMenu *menu);
    void openSubMenu(int index);
    void showMenu();
    struct Entry {
        std::function<void()> action;
        QWContextMenu *subMenu = nullptr;
    };
    QWMenu *m_menu;
    QList<Entry> m_entries;
    QWContextMenu *m_parentMenu = nullptr;
    QTimer m_hoverDelay;
};
