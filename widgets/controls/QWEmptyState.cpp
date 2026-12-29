// SPDX-License-Identifier: Apache-2.0

#include "QWEmptyState.h"

#include "QWElidedLabel.h"
#include "QWTheme.h"
#include "QWWidgets.h"

#include <QVBoxLayout>

QWEmptyState::QWEmptyState(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    layout->addStretch(2);

    m_icon = new QWIconWidget(QString(), this);
    m_icon->setIconSize(34);
    m_icon->setRole(QWTheme::Role::Ink2);
    m_icon->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);   // 布局拉伸、字形居中
    m_icon->hide();
    m_title = new QWElidedLabel(this);
    m_title->setAlignment(Qt::AlignCenter);
    {
        QFont f = m_title->font();
        f.setPixelSize(15);
        f.setWeight(QFont::DemiBold);
        m_title->setFont(f);
    }
    m_hint = new QLabel(this);
    m_hint->setObjectName(QStringLiteral("pageHint"));
    m_hint->setAlignment(Qt::AlignCenter);
    m_hint->setWordWrap(true);
    m_action = QWButton::ghost(QString(), this);
    m_action->hide();

    layout->addWidget(m_icon);
    layout->addWidget(m_title);
    layout->addWidget(m_hint);
    layout->addWidget(m_action, 0, Qt::AlignHCenter);
    layout->addStretch(3);

    connect(m_action, &QPushButton::clicked, this, &QWEmptyState::actionClicked);
    // 标题显式绑定主题色，避免深色背景继承黑字。
    auto applyInk = [this] {
        m_title->setStyleSheet(
            QStringLiteral("color: %1;")
                .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink)));
    };
    applyInk();
    connect(QWTheme::instance(), &QWTheme::changed, this, applyInk);
}

void QWEmptyState::setup(const QString &lucideName, const QString &title,
                         const QString &hint, const QString &actionText)
{
    m_icon->setIconName(lucideName);
    m_icon->setVisible(!lucideName.isEmpty());
    m_title->setText(title);
    m_hint->setText(hint);
    m_action->setVisible(!actionText.isEmpty());
    m_action->setText(actionText);
}
