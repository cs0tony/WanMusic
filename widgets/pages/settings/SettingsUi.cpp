// SPDX-License-Identifier: Apache-2.0

#include "SettingsUi.h"
#include "QWPage.h"

#include "../../controls/QWTheme.h"
#include "../../controls/QWWidgets.h"
#include "../../Config.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QPainter>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

namespace SettingsUi
{

void bindThemeStyle(QLabel *l, QWTheme::Role role, const QString &styleTemplate)
{
    // 初次显示及主题切换时都要更新样式。
    auto apply = [l, role, styleTemplate] {
        l->setStyleSheet(styleTemplate.arg(QWTheme::instance()->colorName(role)));
    };
    apply();
    QObject::connect(QWTheme::instance(), &QWTheme::changed, l, apply);
}

QLabel *themedLabel(const QString &text, QWTheme::Role role,
                    const QString &extraStyle, QWidget *parent)
{
    auto *l = new QLabel(text, parent);
    bindThemeStyle(l, role, QStringLiteral("color: %1;") + extraStyle);
    return l;
}

QLabel *heading(const QString &text, QWidget *parent)
{
    return themedLabel(text, QWTheme::Role::Ink2,
                       QStringLiteral(" font-size: 12px; font-weight: 600;"), parent);
}

QLabel *pageTitle(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text, parent);
    QWPage::setTitleStyle(l);
    return l;
}

// ---------------------------------------------------------------- Card

Card::Card(QWidget *parent)
    : QWidget(parent)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 4, 16, 4);
    outer->setSpacing(0);
    m_body = new QVBoxLayout;
    m_body->setContentsMargins(0, 0, 0, 0);
    m_body->setSpacing(0);
    outer->addLayout(m_body);
}

void Card::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter p(this);
    const QWTheme *theme = QWTheme::instance();
    // 卡片底色(ChipBg)与页面底色已有对比，不再描边
    QWTheme::drawRoundedFrame(&p, QRectF(rect()), 14,
                              theme->color(QWTheme::Role::ChipBg), {}, 0.0);
}

// ---------------------------------------------------------------- Row

Row::Row(const QString &label, const QString &tip, QWidget *right, QWidget *parent)
    : QWidget(parent)
    , m_label(label)
    , m_tip(tip)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(14, 10, 14, 10);
    layout->setSpacing(16);

    auto *textCol = new QVBoxLayout;
    textCol->setSpacing(3);
    auto *name = themedLabel(label, QWTheme::Role::Ink,
                             QStringLiteral(" font-size: 13px; font-weight: 600;"), this);
    name->setWordWrap(true);
    textCol->addWidget(name);
    if (!m_tip.isEmpty()) {
        auto *tip = themedLabel(m_tip, QWTheme::Role::Ink2,
                                QStringLiteral(" font-size: 11px;"), this);
        tip->setWordWrap(true);
        textCol->addWidget(tip);
        m_tipLabel = tip;
    }
    layout->addLayout(textCol, 1);
    if (right)
        layout->addWidget(right);
    setMinimumHeight(52);
}

void Row::setTip(const QString &tip)
{
    m_tip = tip;
    if (m_tipLabel)
        m_tipLabel->setText(tip);
}

void Row::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    if (m_noLine)
        return;
    QPainter p(this);
    p.setPen(QWTheme::instance()->color(QWTheme::Role::Line));
    p.drawLine(QPoint(14, height() - 1), QPoint(width() - 14, height() - 1));
}

// ---------------------------------------------------------------- 行工厂

void addRow(Card *card, const QString &label, const QString &tip, QWidget *right,
            bool last)
{
    auto *row = new Row(label, tip, right, card);
    row->setNoLine(last);
    card->body()->addWidget(row);
}

// ---------------------------------------------------------------- 绑定助手

void bindSwitch(QAbstractButton *sw, const char *key,
                std::function<bool()> read, std::function<void(bool)> write)
{
    sw->setChecked(read());
    QObject::connect(sw, &QAbstractButton::toggled, sw, [write](bool on) { write(on); });
    QObject::connect(Config::instance(), &Config::optionChanged, sw,
                     [sw, key, read](const QString &k, const QVariant &) {
                         if (k != QLatin1String(key))
                             return;
                         // 远端（daemon/IPC）变更回显：阻断信号防写回环
                         const QSignalBlocker blocker(sw);
                         sw->setChecked(read());
                     });
}

void bindCombo(QComboBox *cb, const char *key,
               std::function<int()> readIndex, std::function<void(int)> writeIndex)
{
    cb->setCurrentIndex(readIndex());
    QObject::connect(cb, &QComboBox::activated, cb,
                     [cb, writeIndex](int index) { writeIndex(index); });
    QObject::connect(Config::instance(), &Config::optionChanged, cb,
                     [cb, key, readIndex](const QString &k, const QVariant &) {
                         if (k != QLatin1String(key))
                             return;
                         const QSignalBlocker blocker(cb);
                         cb->setCurrentIndex(readIndex());
                     });
}

void bindSlider(QSlider *slider, const char *key,
                std::function<int()> read, std::function<void(int)> write)
{
    slider->setValue(read());
    QObject::connect(slider, &QSlider::valueChanged, slider,
                     [slider, write](int v) { write(v); });
    QObject::connect(Config::instance(), &Config::optionChanged, slider,
                     [slider, key, read](const QString &k, const QVariant &) {
                         if (k != QLatin1String(key))
                             return;
                         const QSignalBlocker blocker(slider);
                         slider->setValue(read());
                     });
}

} // namespace SettingsUi
