// SPDX-License-Identifier: Apache-2.0

// 空态包括图标、标题、副标题和可选操作按钮。
#ifndef WANMUSIC_CONTROLS_QWEMPTYSTATE_H
#define WANMUSIC_CONTROLS_QWEMPTYSTATE_H

#include <QLabel>
#include <QWidget>

#include "QWIcon.h"

class QPushButton;

class QWEmptyState : public QWidget
{
    Q_OBJECT
public:
    explicit QWEmptyState(QWidget *parent = nullptr);

    void setup(const QString &lucideName, const QString &title, const QString &hint,
               const QString &actionText = QString());

signals:
    void actionClicked();

private:
    QWIconWidget *m_icon = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_hint = nullptr;
    QPushButton *m_action = nullptr;
};

#endif // WANMUSIC_CONTROLS_QWEMPTYSTATE_H
