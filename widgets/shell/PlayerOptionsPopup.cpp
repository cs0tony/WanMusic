// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.

#include "PlayerOptionsPopup.h"

#include "../controls/QWElidedLabel.h"
#include "../controls/QWTheme.h"
#include "../controls/QWOverlayScrollBar.h"
#include "../controls/QWSliders.h"
#include "../controls/QWWidgets.h"
#include "../Config.h"
#include "../pages/settings/SettingsUi.h"
#include "cpp/audio/AudioEngine.h"
#include "cpp/playback/Playback.h"

#include <QCloseEvent>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QPropertyAnimation>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

namespace {
constexpr int kPopupWidth = 640;
constexpr int kContentMargin = 20;
constexpr double kRates[6] = { 0.5, 0.75, 1.0, 1.25, 1.5, 2.0 };
constexpr int kSeekSteps[5] = { 3, 5, 10, 15, 30 };
constexpr int kSampleRates[6] = { 0, 44100, 48000, 88200, 96000, 192000 };
constexpr int kPeriodFrames[6] = { 0, 256, 512, 1024, 2048, 4096 };
constexpr int kEqBands = 10;      // EqualizerPanel eqBands
constexpr double kEqMax = 24.0;   // EqualizerPanel eqMax
constexpr int kFaderHeight = 148; // EqualizerPanel faderHeight

int tableIndexOf(const int *table, int n, int value)
{
    for (int i = 0; i < n; ++i)
        if (table[i] == value)
            return i;
    return 0;   // 设备默认/自动
}

QString fmtDb(qreal v, int digits)
{
    return QString::number(double(v), 'f', digits) + QStringLiteral(" dB");
}

QString fmtSigned(qreal v, int digits, const QString &suffix = QString())
{
    QString text;
    if (v > 0)
        text += QLatin1Char('+');
    text += QString::number(double(v), 'f', digits);
    if (!suffix.isEmpty())
        text += suffix;
    return text;
}

// 返回行指针，便于联动更新整行透明度。
SettingsUi::Row *addOptionsRow(SettingsUi::Card *card, const QString &label,
                        const QString &tip, QWidget *right, bool last = false)
{
    auto *row = new SettingsUi::Row(label, tip, right, card);
    row->setNoLine(last);
    card->body()->addWidget(row);
    return row;
}
} // namespace

PlayerOptionsPopup::PlayerOptionsPopup(QWidget *anchor, QWidget *parent)
    : QWPopup(QWPopup::ActivateMode::NonActivating, parent)
{
    setAnchor(anchor);
    setPreferredEdge(Edge::Above);
    setAnchorAlign(Qt::AlignRight);
    buildUi();
}

Playback *PlayerOptionsPopup::pb() const
{
    return Playback::create(nullptr, nullptr);
}

void PlayerOptionsPopup::buildUi()
{
    auto *content = new QWidget;
    content->setFixedWidth(kPopupWidth);
    auto *root = new QVBoxLayout(content);
    // 滚动视口比卡片多 10px，复用右侧留白，卡片始终 600px。
    constexpr int rail = QWOverlayScrollBar::kThickness;
    root->setContentsMargins(kContentMargin, kContentMargin, kContentMargin - rail,
                             kContentMargin);
    root->setSpacing(10);

    auto *title = new QLabel(QStringLiteral("播放器选项"), content);
    SettingsUi::bindThemeStyle(title, QWTheme::Role::Ink,
                               QStringLiteral(" color: %1; font-size: 20px; font-weight: bold;"));
    root->addWidget(title);

    auto *tabs = new QWTabBar(content);
    m_tabs = tabs;
    tabs->addTab_(QStringLiteral("播放控制"));
    tabs->addTab_(QStringLiteral("音频处理"));
    tabs->addTab_(QStringLiteral("声道与增益"));
    tabs->setFixedWidth(kPopupWidth - 2 * kContentMargin);
    root->addWidget(tabs);

    m_stack = new QStackedWidget(content);
    m_stack->setStyleSheet(QStringLiteral("QStackedWidget { background: transparent; }"));
    using Builder = QWidget * (PlayerOptionsPopup::*)();
    const Builder builders[3] = { &PlayerOptionsPopup::buildPage1,
                                  &PlayerOptionsPopup::buildPage2,
                                  &PlayerOptionsPopup::buildPage3 };
    for (int i = 0; i < 3; ++i) {
        m_pages[i] = (this->*builders[i])();
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setStyleSheet(QStringLiteral(
            "QScrollArea { background: transparent; }"
            " QScrollArea > QWidget > QWidget { background: transparent; }"));
        QWOverlayScrollBar::attach(scroll);
        scroll->setWidget(m_pages[i]);
        // 页面采用固定内容宽度，避免滚动条出现时挤压布局。
        m_pages[i]->setFixedWidth(kPopupWidth - 2 * kContentMargin);
        m_scrolls[i] = scroll;
        m_stack->addWidget(scroll);
    }
    root->addWidget(m_stack, 1);

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(0, 0, rail, 0);
    footer->addStretch(1);
    auto *done = QWButton::primary(QStringLiteral("完成"), content);
    done->setFixedSize(108, 36);
    connect(done, &QWButton::clicked, this, [this] {
        emit confirmed();
        close();
    });
    footer->addWidget(done);
    root->addLayout(footer);

    setContent(content);

    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
        m_stack->setCurrentIndex(index);
        goTop();   // 切页时回到顶部
    });

    // 通过信号同步后端状态，使用 QSignalBlocker 避免循环写入。
    AudioEngine *engine = pb()->player();
    connect(engine, &AudioEngine::playbackRateChanged, this, &PlayerOptionsPopup::refreshRateUi);
    connect(engine, &AudioEngine::pitchCompensationChanged, this, [this] {
        const QSignalBlocker blocker(m_pitchSw);
        m_pitchSw->setChecked(pb()->player()->pitchCompensation());
    });
    connect(engine, &AudioEngine::followSystemDeviceChanged, this, [this] {
        const QSignalBlocker blocker(m_followSw);
        m_followSw->setChecked(pb()->player()->followSystemDevice());
        setDim(m_deviceRow, pb()->player()->followSystemDevice());
    });
    connect(engine, &AudioEngine::deviceIndexChanged, this, &PlayerOptionsPopup::refreshDeviceCombo);
    connect(engine, &AudioEngine::audioDevicesChanged, this, &PlayerOptionsPopup::refreshDeviceCombo);
    connect(pb(), &Playback::abChanged, this, &PlayerOptionsPopup::refreshAbButtons);
    connect(pb(), &Playback::sleepChanged, this, &PlayerOptionsPopup::refreshSleepUi);
    connect(engine, &AudioEngine::eqChanged, this, &PlayerOptionsPopup::refreshEqFaders);
    connect(engine, &AudioEngine::dspChanged, this, &PlayerOptionsPopup::refreshStatusLine);
    connect(engine, &AudioEngine::outputFormatChanged, this, &PlayerOptionsPopup::refreshStatusLine);
    connect(engine, &AudioEngine::metaDataChanged, this, &PlayerOptionsPopup::refreshStatusLine);
    // 主题切换 → 状态行 DSP 态色重取（Accent/Ink2 按现态重刷）
    connect(QWTheme::instance(), &QWTheme::changed, this, &PlayerOptionsPopup::refreshStatusLine);
    connect(engine, &AudioEngine::pitchChanged, this, [this] {
        const QSignalBlocker blocker(m_semiSlider);
        m_semiSlider->setValue(int(qRound(pb()->player()->pitchSemitones())));
    });
    connect(Config::instance(), &Config::optionChanged, this, [this](const QString &key, const QVariant &) {
        Config *cfg = Config::instance();
        if (key == QLatin1String("playerRateIndex")) {
            const QSignalBlocker blocker(m_rateBox);
            m_rateBox->setCurrentIndex(qBound(0, cfg->playerRateIndex(), 6));
            refreshRateUi();
        } else if (key == QLatin1String("soundQuality")) {
            const QSignalBlocker blocker(m_qualityBox);
            m_qualityBox->setCurrentIndex(qBound(0, cfg->soundQuality(), 2));
        } else if (key == QLatin1String("sleepMinutes")) {
            const QSignalBlocker blocker(m_sleepSlider);
            m_sleepSlider->setValue(qBound(1, cfg->sleepMinutes(), 120));
        } else if (key == QLatin1String("fadeEnabled")) {
            const QSignalBlocker blocker(m_fadeSw);
            m_fadeSw->setChecked(cfg->fadeEnabled());
            refreshFadeUi();
        } else if (key == QLatin1String("fadeMs")) {
            const QSignalBlocker blocker(m_fadeSlider);
            m_fadeSlider->setValue(qBound(0, cfg->fadeMs(), 500));
        } else if (key == QLatin1String("seekStep")) {
            const int i = tableIndexOf(kSeekSteps, 5, cfg->seekStep());
            if (kSeekSteps[i] == cfg->seekStep()) {
                const QSignalBlocker blocker(m_seekBox);
                m_seekBox->setCurrentIndex(i);
            }
        } else if (key == QLatin1String("shuffleAvoid")) {
            const QSignalBlocker blocker(m_shuffleSlider);
            m_shuffleSlider->setValue(qBound(0, cfg->shuffleAvoid(), 5));
        } else if (key == QLatin1String("autoPlay")) {
            const QSignalBlocker blocker(m_autoPlaySw);
            m_autoPlaySw->setChecked(cfg->autoPlay());
        }
    });

    // 初值（构造一次，后续走信号回显）
    refreshRateUi();
    refreshDeviceCombo();
    refreshAbButtons();
    refreshSleepUi();
    refreshFadeUi();
    refreshStatusLine();
    refreshEqFaders();
}

QWidget *PlayerOptionsPopup::makeSliderRow(QSlider **out, int from, int to,
                                           int step, QWidget *parent, int widthPx)
{
    auto *wrap = new QWidget(parent);
    auto *h = new QHBoxLayout(wrap);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(8);
    auto *slider = new QWSlider(Qt::Horizontal, wrap);
    slider->setRange(from, to);
    slider->setSingleStep(step);
    slider->setPageStep(step * 4);
    slider->setFixedWidth(widthPx);
    auto *value = new QLabel(wrap);
    value->setFixedWidth(58);
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    SettingsUi::bindThemeStyle(value, QWTheme::Role::Ink,
                               QStringLiteral("color: %1; font-size: 12px;"));
    h->addWidget(slider);
    h->addWidget(value);
    wrap->setFixedWidth(widthPx + 66);
    *out = slider;
    return wrap;
}

// -------------------------------------------------------------- 页 1 播放控制
QWidget *PlayerOptionsPopup::buildPage1()
{
    auto *page = new QWidget;
    auto *col = new QVBoxLayout(page);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    auto *card = new SettingsUi::Card(page);
    col->addWidget(card);

    AudioEngine *engine = pb()->player();
    Config *cfg = Config::instance();

    // 1 播放倍速（写 Config.playerRateIndex，预设档同步引擎）
    m_rateBox = new QWComboBox(card);
    m_rateBox->addItems({ QStringLiteral("0.5x"), QStringLiteral("0.75x"),
                          QStringLiteral("1x-默认"), QStringLiteral("1.25x"),
                          QStringLiteral("1.5x"), QStringLiteral("2x"),
                          QStringLiteral("自定义") });
    m_rateBox->setFixedWidth(160);
    connect(m_rateBox, &QComboBox::activated, this, [this](int index) {
        Config::instance()->set_playerRateIndex(index);
        if (index >= 0 && index < 6)
            pb()->player()->setPlaybackRate(kRates[index]);
    });
    addOptionsRow(card, QStringLiteral("播放倍速"),
           QStringLiteral("快速设置播放的速度倍数"), m_rateBox);

    // 2 自定义倍速仅在选择自定义档时生效。
    auto *rateWrap = makeSliderRow(&m_rateSlider, 5, 40, 1, card);   // 0.5..4.0 step 0.1（×10）
    QLabel *rateValue = rateWrap->findChild<QLabel *>();
    connect(m_rateSlider, &QSlider::valueChanged, this, [this, rateValue](int v) {
        rateValue->setText(QString::number(v / 10.0, 'f', 1) + QStringLiteral("x"));
        if (Config::instance()->playerRateIndex() == 6)
            pb()->player()->setPlaybackRate(v / 10.0);
    });
    m_rateRow = addOptionsRow(card, QStringLiteral("自定义倍速"),
                       QStringLiteral("精细自定义播放的速度倍数"), rateWrap);

    // 3 音高补偿
    m_pitchSw = new QWSwitch(card);
    m_pitchSw->setChecked(engine->pitchCompensation());
    connect(m_pitchSw, &QWSwitch::toggled, this, [this](bool on) {
        pb()->player()->setPitchCompensation(on);
    });
    addOptionsRow(card, QStringLiteral("音高补偿"),
           QStringLiteral("在使用不同播放倍速时保持同种音高"), m_pitchSw);

    // 4 在线音质
    m_qualityBox = new QWComboBox(card);
    m_qualityBox->addItems({ QStringLiteral("标准-128k"), QStringLiteral("高清-320k"),
                             QStringLiteral("无损-500+k") });
    m_qualityBox->setFixedWidth(160);
    connect(m_qualityBox, &QComboBox::activated, this, [](int index) {
        Config::instance()->set_soundQuality(index);
    });
    addOptionsRow(card, QStringLiteral("在线音质"),
           QStringLiteral("设置在线音乐默认播放的音质等级"), m_qualityBox);

    // 5 默认输出设备（跟随系统）
    m_followSw = new QWSwitch(card);
    m_followSw->setChecked(engine->followSystemDevice());
    connect(m_followSw, &QWSwitch::toggled, this, [this](bool on) {
        pb()->player()->setFollowSystemDevice(on);
    });
    addOptionsRow(card, QStringLiteral("默认输出设备"),
           QStringLiteral("跟随系统当前默认的音频输出设备播放"), m_followSw);

    // 6 跟随系统时调低透明度，仍允许选择输出设备。
    m_deviceBox = new QWComboBox(card);
    m_deviceBox->setFixedWidth(160);
    connect(m_deviceBox, &QComboBox::activated, this, [this](int index) {
        pb()->player()->setDeviceIndex(index);
    });
    m_deviceRow = addOptionsRow(card, QStringLiteral("自定输出设备"),
                         QStringLiteral("指定播放时使用的音频输出设备"), m_deviceBox);

    // 7 设置 A-B 循环的起点和终点，或清除循环。
    auto *abWrap = new QWidget(card);
    auto *abRow = new QHBoxLayout(abWrap);
    abRow->setContentsMargins(0, 0, 0, 0);
    abRow->setSpacing(8);
    m_abA = new QWButton(QWButton::Variant::Ghost, QStringLiteral("设 A"), abWrap);
    m_abB = new QWButton(QWButton::Variant::Ghost, QStringLiteral("设 B"), abWrap);
    m_abClear = QWButton::ghost(QStringLiteral("清除"), abWrap);
    for (QWButton *b : { m_abA, m_abB, m_abClear }) {
        b->setFixedHeight(36);
        b->setCursor(Qt::PointingHandCursor);
    }
    connect(m_abA, &QWButton::clicked, this, [this] { pb()->setAbPoint(0); });
    connect(m_abB, &QWButton::clicked, this, [this] { pb()->setAbPoint(1); });
    connect(m_abClear, &QWButton::clicked, this, [this] { pb()->clearAb(); });
    abRow->addWidget(m_abA);
    abRow->addWidget(m_abB);
    abRow->addWidget(m_abClear);
    abWrap->setFixedWidth(240);
    addOptionsRow(card, QStringLiteral("A-B 片段循环"),
           QStringLiteral("设置起点和终点以在该片段进行播放循环"), abWrap);

    // 8 睡眠定时
    m_sleepBox = new QWComboBox(card);
    m_sleepBox->addItems({ QStringLiteral("关闭"), QStringLiteral("倒计时"),
                           QStringLiteral("播完本首") });
    m_sleepBox->setFixedWidth(160);
    connect(m_sleepBox, &QComboBox::activated, this, [this](int index) {
        pb()->armSleep(index, Config::instance()->sleepMinutes());
    });
    addOptionsRow(card, QStringLiteral("睡眠定时"),
           QStringLiteral("设置播放完自动睡眠的方式"), m_sleepBox);

    // 9 定时剩余（非倒计时段整行半透明）
    auto *sleepWrap = makeSliderRow(&m_sleepSlider, 1, 120, 1, card);
    QLabel *sleepValue = sleepWrap->findChild<QLabel *>();
    connect(m_sleepSlider, &QSlider::valueChanged, this, [sleepValue](int v) {
        sleepValue->setText(QString::number(v) + QStringLiteral("分"));
        Config::instance()->set_sleepMinutes(v);
    });
    m_sleepRow = addOptionsRow(card, QStringLiteral("定时剩余"),
                        QStringLiteral("设置定时剩余多长时间睡眠"), sleepWrap);

    // 10 淡入淡出
    m_fadeSw = new QWSwitch(card);
    m_fadeSw->setChecked(cfg->fadeEnabled());
    connect(m_fadeSw, &QWSwitch::toggled, this, [this](bool on) {
        Config::instance()->set_fadeEnabled(on);
    });
    addOptionsRow(card, QStringLiteral("淡入淡出"),
           QStringLiteral("切歌或暂停时对音量淡入淡出，避免爆音"), m_fadeSw);

    // 11 淡变时长（关闭时整行半透明）
    auto *fadeWrap = makeSliderRow(&m_fadeSlider, 0, 500, 50, card);
    QLabel *fadeValue = fadeWrap->findChild<QLabel *>();
    connect(m_fadeSlider, &QSlider::valueChanged, this, [fadeValue](int v) {
        fadeValue->setText(QString::number(v) + QStringLiteral("ms"));
        Config::instance()->set_fadeMs(v);
    });
    m_fadeRow = addOptionsRow(card, QStringLiteral("淡变时长"),
                       QStringLiteral("淡入淡出动画持续的毫秒数"), fadeWrap);

    // 12 跳转步长
    m_seekBox = new QWComboBox(card);
    m_seekBox->addItems({ QStringLiteral("3 秒"), QStringLiteral("5 秒"),
                          QStringLiteral("10 秒"), QStringLiteral("15 秒"),
                          QStringLiteral("30 秒") });
    m_seekBox->setFixedWidth(160);
    connect(m_seekBox, &QComboBox::activated, this, [this](int index) {
        if (index >= 0 && index < 5)
            Config::instance()->set_seekStep(kSeekSteps[index]);
    });
    addOptionsRow(card, QStringLiteral("跳转步长"),
           QStringLiteral("设置跳转的时长"), m_seekBox);

    // 13 随机避免最近
    auto *shuffleWrap = makeSliderRow(&m_shuffleSlider, 0, 5, 1, card);
    QLabel *shuffleValue = shuffleWrap->findChild<QLabel *>();
    connect(m_shuffleSlider, &QSlider::valueChanged, this, [shuffleValue](int v) {
        shuffleValue->setText(QString::number(v) + QStringLiteral("首"));
        Config::instance()->set_shuffleAvoid(v);
    });
    addOptionsRow(card, QStringLiteral("随机避免最近"),
           QStringLiteral("随机播放时避免重复最近播放的歌曲数量"), shuffleWrap);

    // 14 自动播放
    m_autoPlaySw = new QWSwitch(card);
    m_autoPlaySw->setChecked(cfg->autoPlay());
    connect(m_autoPlaySw, &QWSwitch::toggled, this, [this](bool on) {
        Config::instance()->set_autoPlay(on);
    });
    addOptionsRow(card, QStringLiteral("自动播放"),
           QStringLiteral("当切换歌曲时是否自动播放"), m_autoPlaySw, true);
    return page;
}

// -------------------------------------------------------------- 页 2 音频处理
QWidget *PlayerOptionsPopup::buildPage2()
{
    auto *page = new QWidget;
    auto *col = new QVBoxLayout(page);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(12);

    // 音源状态
    auto *statusCard = new SettingsUi::Card(page);
    {
        auto *row = new QHBoxLayout;
        row->setContentsMargins(4, 8, 4, 8);
        row->setSpacing(14);
        m_statusText = new QWElidedLabel(statusCard);
        m_dspText = new QWElidedLabel(statusCard);
        // 固定宽度内优先保留 DSP 状态，音频参数挤不下时悬停可读全文。
        SettingsUi::bindThemeStyle(m_statusText, QWTheme::Role::Ink2,
                                   QStringLiteral("color: %1; font-size: 11px;"));
        SettingsUi::bindThemeStyle(m_dspText, QWTheme::Role::Ink2,
                                   QStringLiteral("color: %1; font-size: 11px;"));
        row->addWidget(m_statusText, 1);
        row->addWidget(m_dspText, 0);
        statusCard->body()->addLayout(row);
    }
    col->addWidget(statusCard);

    auto *card = new SettingsUi::Card(page);
    col->addWidget(card, 1);

    AudioEngine *engine = pb()->player();

    // 1 音频处理总开关
    m_dspSw = new QWSwitch(card);
    m_dspSw->setChecked(engine->dspEnabled());
    connect(m_dspSw, &QWSwitch::toggled, this, [this](bool on) {
        pb()->player()->setDspEnabled(on);
    });
    addOptionsRow(card, QStringLiteral("音频处理总开关"),
           QStringLiteral("关闭后全链直通，不做均衡/限幅/声道处理"), m_dspSw);

    // 2 输出采样率（0 = 设备默认不重采样）
    m_sampleRateBox = new QWComboBox(card);
    m_sampleRateBox->addItems({ QStringLiteral("设备默认"), QStringLiteral("44100 Hz"),
                                QStringLiteral("48000 Hz"), QStringLiteral("88200 Hz"),
                                QStringLiteral("96000 Hz"), QStringLiteral("192000 Hz") });
    m_sampleRateBox->setFixedWidth(160);
    m_sampleRateBox->setCurrentIndex(tableIndexOf(kSampleRates, 6, engine->outputSampleRate()));
    connect(m_sampleRateBox, &QComboBox::activated, this, [this](int index) {
        if (index >= 0 && index < 6)
            pb()->player()->setOutputSampleRate(kSampleRates[index]);
    });
    addOptionsRow(card, QStringLiteral("输出采样率"),
           QStringLiteral("设备默认时不重采样；改此项会重开输出并保留播放位置"),
           m_sampleRateBox);

    // 3 输出周期（0 = 自动协商）
    m_periodBox = new QWComboBox(card);
    m_periodBox->addItems({ QStringLiteral("自动（推荐）"), QStringLiteral("256 帧"),
                            QStringLiteral("512 帧"), QStringLiteral("1024 帧"),
                            QStringLiteral("2048 帧"), QStringLiteral("4096 帧") });
    m_periodBox->setFixedWidth(160);
    m_periodBox->setCurrentIndex(tableIndexOf(kPeriodFrames, 6, engine->periodFrames()));
    connect(m_periodBox, &QComboBox::activated, this, [this](int index) {
        if (index >= 0 && index < 6)
            pb()->player()->setPeriodFrames(kPeriodFrames[index]);
    });
    addOptionsRow(card, QStringLiteral("输出周期"),
           QStringLiteral("默认自动交由系统与设备协商（蓝牙设备建议保持自动）；改此项会重开输出"),
           m_periodBox);

    // 4 音高（半音 ±12，不影响速度）
    auto *semiWrap = makeSliderRow(&m_semiSlider, -12, 12, 1, card);
    QLabel *semiValue = semiWrap->findChild<QLabel *>();
    m_semiSlider->setValue(int(qRound(engine->pitchSemitones())));
    connect(m_semiSlider, &QSlider::valueChanged, this, [this, semiValue](int v) {
        semiValue->setText(fmtSigned(v, 0, QStringLiteral(" 半音")));
        pb()->player()->setPitchSemitones(v);
    });
    semiValue->setText(fmtSigned(int(qRound(engine->pitchSemitones())), 0, QStringLiteral(" 半音")));
    addOptionsRow(card, QStringLiteral("音高"),
           QStringLiteral("半音为单位，±12 半音（一个八度）；不影响播放速度"), semiWrap);

    // 5 启用均衡器
    m_eqSw = new QWSwitch(card);
    m_eqSw->setChecked(engine->eqEnabled());
    connect(m_eqSw, &QWSwitch::toggled, this, [this](bool on) {
        pb()->player()->setEqEnabled(on);
    });
    addOptionsRow(card, QStringLiteral("启用均衡器"),
           QStringLiteral("10 段参数均衡，增益范围 ±24 dB"), m_eqSw);

    // 6 预设（eqPresetNames 真源；applyEqPreset 后 eqChanged 回刷推子）
    m_presetBox = new QWComboBox(card);
    m_presetBox->addItems(engine->eqPresetNames());
    m_presetBox->setFixedWidth(160);
    connect(m_presetBox, &QComboBox::activated, this, [this](int index) {
        if (index < 0 || index >= m_presetBox->count())
            return;
        pb()->player()->applyEqPreset(m_presetBox->itemText(index));
    });
    addOptionsRow(card, QStringLiteral("预设"),
           QStringLiteral("套用后可直接微调各频段"), m_presetBox);

    // 7 前级增益（±24 step 0.5 → ×2 整数）
    auto *preampWrap = makeSliderRow(&m_preampSlider, -48, 48, 1, card);
    QLabel *preampValue = preampWrap->findChild<QLabel *>();
    connect(m_preampSlider, &QSlider::valueChanged, this, [this, preampValue](int v) {
        preampValue->setText(fmtDb(v / 2.0, 1));
        pb()->player()->setPreampDb(v / 2.0);
    });
    m_preampSlider->setValue(int(qRound(engine->preampDb() * 2)));
    preampValue->setText(fmtDb(engine->preampDb(), 1));
    addOptionsRow(card, QStringLiteral("前级增益"),
           QStringLiteral("整体电平补偿，避免 EQ 抬升后削波"), preampWrap);

    // 8 频段 Q 值（0.3..4 step 0.05 → ×100 整数）
    auto *qWrap = makeSliderRow(&m_eqQSlider, 30, 400, 5, card);
    QLabel *qValue = qWrap->findChild<QLabel *>();
    connect(m_eqQSlider, &QSlider::valueChanged, this, [this, qValue](int v) {
        qValue->setText(QString::number(v / 100.0, 'f', 2));
        pb()->player()->setEqQ(v / 100.0);
    });
    m_eqQSlider->setValue(int(qRound(engine->eqQ() * 100)));
    qValue->setText(QString::number(engine->eqQ(), 'f', 2));
    addOptionsRow(card, QStringLiteral("频段 Q 值"),
           QStringLiteral("越小过渡越平缓，越大越窄；影响全部频段"), qWrap);

    // 9 自动余量
    m_headroomSw = new QWSwitch(card);
    m_headroomSw->setChecked(engine->autoHeadroom());
    connect(m_headroomSw, &QWSwitch::toggled, this, [this](bool on) {
        pb()->player()->setAutoHeadroom(on);
    });
    addOptionsRow(card, QStringLiteral("自动余量"),
           QStringLiteral("按 EQ 最大抬升量自动回退增益，降低削波风险"), m_headroomSw);

    // 10 十段均衡器推子
    auto *faderHost = new QWidget(card);
    auto *faderRow = new QHBoxLayout(faderHost);
    faderRow->setContentsMargins(0, 4, 0, 0);
    faderRow->setSpacing(2);
    const QStringList bandLabels = engine->eqBandLabels();
    for (int i = 0; i < kEqBands; ++i) {
        auto *cell = new QVBoxLayout;
        cell->setSpacing(2);
        auto *fader = new QWSlider(Qt::Vertical, faderHost);
        fader->setRange(-int(kEqMax * 2), int(kEqMax * 2));   // ±24 step 0.5
        fader->setSingleStep(1);
        fader->setPageStep(2);
        fader->setInvertedAppearance(true);   // 上正下负
        fader->setFixedHeight(kFaderHeight);
        fader->setFixedWidth(44);
        auto *value = new QLabel(QStringLiteral("0.0"), faderHost);
        value->setAlignment(Qt::AlignHCenter);
        SettingsUi::bindThemeStyle(value, QWTheme::Role::Ink,
                                   QStringLiteral("color: %1; font-size: 11px;"));
        auto *band = new QLabel(bandLabels.value(i), faderHost);
        band->setAlignment(Qt::AlignHCenter);
        SettingsUi::bindThemeStyle(band, QWTheme::Role::Ink2,
                                   QStringLiteral("color: %1; font-size: 11px;"));
        connect(fader, &QSlider::valueChanged, this, [this, i, value](int v) {
            value->setText(fmtSigned(v / 2.0, 1));
            pb()->player()->setEqBand(i, v / 2.0);
        });
        m_faders.append(fader);
        m_faderValues.append(value);
        cell->addWidget(fader, 0, Qt::AlignHCenter);
        cell->addWidget(value);
        cell->addWidget(band);
        auto *cellHost = new QWidget(faderHost);
        cellHost->setLayout(cell);
        faderRow->addWidget(cellHost);
    }
    faderRow->addStretch(1);
    auto *faderCard = new SettingsUi::Card(page);
    {
        auto *fCol = new QVBoxLayout;
        fCol->setContentsMargins(4, 10, 4, 10);
        fCol->setSpacing(6);
        fCol->addWidget(faderHost, 0, Qt::AlignHCenter);
        auto *hint = new QLabel(QStringLiteral("频段中心频率（Hz）"), faderCard);
        hint->setAlignment(Qt::AlignHCenter);
        SettingsUi::bindThemeStyle(hint, QWTheme::Role::Ink2,
                                   QStringLiteral("color: %1; font-size: 11px;"));
        fCol->addWidget(hint);
        faderCard->body()->addLayout(fCol);
    }
    col->addWidget(faderCard);

    // 11 重置各频段和前级增益并关闭均衡器
    auto *reset = QWButton::ghost(QStringLiteral("重置"), card);
    reset->setToolTip(QStringLiteral("重置均衡器"));
    reset->setFixedHeight(32);
    connect(reset, &QWButton::clicked, this, [this] {
        AudioEngine *eng = pb()->player();
        QVariantList zeros;
        for (int i = 0; i < kEqBands; ++i)
            zeros << qreal(0);
        eng->setEqGains(zeros);
        eng->setPreampDb(0);
        eng->setEqEnabled(false);
    });
    auto *resetHost = new QWidget(card);
    auto *resetRow = new QHBoxLayout(resetHost);
    resetRow->setContentsMargins(0, 0, 0, 0);
    resetRow->addStretch(1);
    resetRow->addWidget(reset);
    resetHost->setFixedWidth(240);
    addOptionsRow(card, QStringLiteral("重置"),
           QStringLiteral("所有频段归零并关闭均衡"), resetHost, true);
    return page;
}

// ------------------------------------------------------------ 页 3 声道与增益
QWidget *PlayerOptionsPopup::buildPage3()
{
    auto *page = new QWidget;
    auto *col = new QVBoxLayout(page);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(12);
    AudioEngine *engine = pb()->player();

    // 声道
    auto *channelCard = new SettingsUi::Card(page);
    col->addWidget(channelCard);

    // 声道平衡（-1..1 step 0.05 → ×100）
    auto *balanceWrap = makeSliderRow(&m_balanceSlider, -100, 100, 5, channelCard);
    QLabel *balanceValue = balanceWrap->findChild<QLabel *>();
    connect(m_balanceSlider, &QSlider::valueChanged, this, [this, balanceValue](int v) {
        balanceValue->setText(fmtSigned(v / 100.0, 2));
        pb()->player()->setBalance(v / 100.0);
    });
    m_balanceSlider->setValue(int(qRound(engine->balance() * 100)));
    balanceValue->setText(fmtSigned(engine->balance(), 2));
    addOptionsRow(channelCard, QStringLiteral("声道平衡"),
           QStringLiteral("左负右正，0 为居中"), balanceWrap);

    // 立体声宽度（0..2 step 0.05 → ×100）
    auto *widthWrap = makeSliderRow(&m_widthSlider, 0, 200, 5, channelCard);
    QLabel *widthValue = widthWrap->findChild<QLabel *>();
    connect(m_widthSlider, &QSlider::valueChanged, this, [this, widthValue](int v) {
        widthValue->setText(QString::number(v / 100.0, 'f', 2));
        pb()->player()->setStereoWidth(v / 100.0);
    });
    m_widthSlider->setValue(int(qRound(engine->stereoWidth() * 100)));
    widthValue->setText(QString::number(engine->stereoWidth(), 'f', 2));
    addOptionsRow(channelCard, QStringLiteral("立体声宽度"),
           QStringLiteral("0 为单声道叠加，1 为原始，2 为超宽"), widthWrap);

    // 左/右声道增益（±12 step 0.5 → ×2）
    auto *gainLWrap = makeSliderRow(&m_gainLSlider, -24, 24, 1, channelCard);
    QLabel *gainLValue = gainLWrap->findChild<QLabel *>();
    connect(m_gainLSlider, &QSlider::valueChanged, this, [this, gainLValue](int v) {
        gainLValue->setText(fmtDb(v / 2.0, 1));
        pb()->player()->setChannelGainLeft(v / 2.0);
    });
    m_gainLSlider->setValue(int(qRound(engine->channelGainLeft() * 2)));
    gainLValue->setText(fmtDb(engine->channelGainLeft(), 1));
    addOptionsRow(channelCard, QStringLiteral("左声道增益"),
           QStringLiteral("仅作用于左声道"), gainLWrap);

    auto *gainRWrap = makeSliderRow(&m_gainRSlider, -24, 24, 1, channelCard);
    QLabel *gainRValue = gainRWrap->findChild<QLabel *>();
    connect(m_gainRSlider, &QSlider::valueChanged, this, [this, gainRValue](int v) {
        gainRValue->setText(fmtDb(v / 2.0, 1));
        pb()->player()->setChannelGainRight(v / 2.0);
    });
    m_gainRSlider->setValue(int(qRound(engine->channelGainRight() * 2)));
    gainRValue->setText(fmtDb(engine->channelGainRight(), 1));
    addOptionsRow(channelCard, QStringLiteral("右声道增益"),
           QStringLiteral("仅作用于右声道"), gainRWrap);

    // 单声道
    m_monoSw = new QWSwitch(channelCard);
    m_monoSw->setChecked(engine->mono());
    connect(m_monoSw, &QWSwitch::toggled, this, [this](bool on) {
        pb()->player()->setMono(on);
    });
    addOptionsRow(channelCard, QStringLiteral("单声道"),
           QStringLiteral("左右声道叠加后同时输出"), m_monoSw);

    // 交换声道（末行无分隔线）
    m_swapSw = new QWSwitch(channelCard);
    m_swapSw->setChecked(engine->swapChannels());
    connect(m_swapSw, &QWSwitch::toggled, this, [this](bool on) {
        pb()->player()->setSwapChannels(on);
    });
    addOptionsRow(channelCard, QStringLiteral("交换声道"),
           QStringLiteral("左右对调，用于修正接反的音箱"), m_swapSw, true);

    // 增益与动态
    auto *gainCard = new SettingsUi::Card(page);
    col->addWidget(gainCard, 1);

    // ReplayGain 模式
    m_replayBox = new QWComboBox(gainCard);
    m_replayBox->addItems({ QStringLiteral("关闭"), QStringLiteral("单曲"),
                            QStringLiteral("专辑") });
    m_replayBox->setFixedWidth(160);
    m_replayBox->setCurrentIndex(qBound(0, engine->replayGainMode(), 2));
    connect(m_replayBox, &QComboBox::activated, this, [this](int index) {
        pb()->player()->setReplayGainMode(index);
    });
    addOptionsRow(gainCard, QStringLiteral("ReplayGain"),
           QStringLiteral("按标签增益归一化音量：关闭 / 单曲 / 专辑"), m_replayBox);

    // ReplayGain 前级（±12 step 0.5 → ×2）
    auto *replayPreWrap = makeSliderRow(&m_replayPreSlider, -24, 24, 1, gainCard);
    QLabel *replayPreValue = replayPreWrap->findChild<QLabel *>();
    connect(m_replayPreSlider, &QSlider::valueChanged, this, [this, replayPreValue](int v) {
        replayPreValue->setText(fmtDb(v / 2.0, 1));
        pb()->player()->setReplayGainPreampDb(v / 2.0);
    });
    m_replayPreSlider->setValue(int(qRound(engine->replayGainPreampDb() * 2)));
    replayPreValue->setText(fmtDb(engine->replayGainPreampDb(), 1));
    addOptionsRow(gainCard, QStringLiteral("ReplayGain 前级"),
           QStringLiteral("在标签增益基础上再整体增减"), replayPreWrap);

    // 削波保护
    m_clipSw = new QWSwitch(gainCard);
    m_clipSw->setChecked(engine->replayGainPreventClip());
    connect(m_clipSw, &QWSwitch::toggled, this, [this](bool on) {
        pb()->player()->setReplayGainPreventClip(on);
    });
    addOptionsRow(gainCard, QStringLiteral("削波保护"),
           QStringLiteral("按曲目峰值限制增益上限"), m_clipSw);

    // 限幅器
    m_limiterSw = new QWSwitch(gainCard);
    m_limiterSw->setChecked(engine->limiterEnabled());
    connect(m_limiterSw, &QWSwitch::toggled, this, [this](bool on) {
        pb()->player()->setLimiterEnabled(on);
    });
    addOptionsRow(gainCard, QStringLiteral("限幅器"),
           QStringLiteral("输出前的峰值保护，防止数字削波"), m_limiterSw);

    // 限幅阈值（-12..0 step 0.5 → ×2；末行无分隔线）
    auto *limiterWrap = makeSliderRow(&m_limiterSlider, -24, 0, 1, gainCard);
    QLabel *limiterValue = limiterWrap->findChild<QLabel *>();
    connect(m_limiterSlider, &QSlider::valueChanged, this, [this, limiterValue](int v) {
        limiterValue->setText(fmtDb(v / 2.0, 1));
        pb()->player()->setLimiterThresholdDb(v / 2.0);
    });
    m_limiterSlider->setValue(int(qRound(engine->limiterThresholdDb() * 2)));
    limiterValue->setText(fmtDb(engine->limiterThresholdDb(), 1));
    addOptionsRow(gainCard, QStringLiteral("限幅阈值"),
           QStringLiteral("低于 0 dB 更安全，代价是整体响度略降"), limiterWrap, true);
    return page;
}

// ---------------------------------------------------------------- 状态回显
void PlayerOptionsPopup::refreshRateUi()
{
    Config *cfg = Config::instance();
    const int index = qBound(0, cfg->playerRateIndex(), 6);
    {
        const QSignalBlocker blocker(m_rateBox);
        m_rateBox->setCurrentIndex(index);
    }
    m_rateSlider->blockSignals(true);
    m_rateSlider->setValue(int(qRound(pb()->player()->playbackRate() * 10)));
    m_rateSlider->blockSignals(false);
    // 值文本不 blockSignals 也要同步（valueChanged 被 block 时手动刷）
    if (QLabel *value = m_rateSlider->parentWidget() ? m_rateSlider->parentWidget()->findChild<QLabel *>() : nullptr)
        value->setText(QString::number(pb()->player()->playbackRate(), 'f', 1) + QStringLiteral("x"));
    setDim(m_rateRow, index != 6);
}

void PlayerOptionsPopup::refreshDeviceCombo()
{
    AudioEngine *engine = pb()->player();
    const QStringList devices = engine->audioDevices();
    const QSignalBlocker blocker(m_deviceBox);
    if (m_deviceBox->count() != devices.size()) {
        m_deviceBox->clear();
        m_deviceBox->addItems(devices);
    }
    const int index = engine->deviceIndex();
    if (index >= 0 && index < m_deviceBox->count())
        m_deviceBox->setCurrentIndex(index);
}

void PlayerOptionsPopup::refreshAbButtons()
{
    const int abA = pb()->abA();
    const bool armed = pb()->abArmed();
    m_abA->setText(abA >= 0 ? pb()->fmt(abA) : QStringLiteral("设 A"));
    m_abA->setVariant(abA >= 0 ? QWButton::Variant::Primary : QWButton::Variant::Ghost);
    m_abB->setText(armed ? pb()->fmt(pb()->abB()) : QStringLiteral("设 B"));
    m_abB->setVariant(armed ? QWButton::Variant::Primary : QWButton::Variant::Ghost);
}

void PlayerOptionsPopup::refreshSleepUi()
{
    const int mode = qBound(0, pb()->sleepMode(), 2);
    {
        const QSignalBlocker blocker(m_sleepBox);
        m_sleepBox->setCurrentIndex(mode);
    }
    {
        const QSignalBlocker blocker(m_sleepSlider);
        m_sleepSlider->setValue(qBound(1, Config::instance()->sleepMinutes(), 120));
    }
    if (QLabel *value = m_sleepSlider->parentWidget() ? m_sleepSlider->parentWidget()->findChild<QLabel *>() : nullptr)
        value->setText(QString::number(qBound(1, Config::instance()->sleepMinutes(), 120)) + QStringLiteral("分"));
    setDim(m_sleepRow, mode != 1);
}

void PlayerOptionsPopup::refreshFadeUi()
{
    const bool on = Config::instance()->fadeEnabled();
    {
        const QSignalBlocker blocker(m_fadeSw);
        m_fadeSw->setChecked(on);
    }
    {
        const QSignalBlocker blocker(m_fadeSlider);
        m_fadeSlider->setValue(qBound(0, Config::instance()->fadeMs(), 500));
    }
    if (QLabel *value = m_fadeSlider->parentWidget() ? m_fadeSlider->parentWidget()->findChild<QLabel *>() : nullptr)
        value->setText(QString::number(qBound(0, Config::instance()->fadeMs(), 500)) + QStringLiteral("ms"));
    setDim(m_fadeRow, !on);
}

void PlayerOptionsPopup::refreshStatusLine()
{
    AudioEngine *engine = pb()->player();
    const QString info = QStringLiteral("%1 · %2 Hz · %3ch · %4 kbps")
                             .arg(engine->codecName())
                             .arg(engine->sourceSampleRate())
                             .arg(engine->sourceChannels())
                             .arg(engine->bitRate());
    const QString output = QStringLiteral("输出 %1").arg(engine->outputFormatName());
    const QString decode = QStringLiteral("解码 %1 Hz · 周期 %2")
                               .arg(engine->decodeSampleRate())
                               .arg(engine->periodFrames() > 0
                                        ? QStringLiteral("%1 帧").arg(engine->periodFrames())
                                        : QStringLiteral("自动"));
    m_statusText->setText(QStringLiteral("%1 ｜ %2 ｜ %3").arg(info, output, decode));
    const bool active = engine->dspActive();
    m_dspText->setText(active ? QStringLiteral("DSP 已介入 · 增益 %1 dB")
                                        .arg(QString::number(double(engine->effectiveGainDb()), 'f', 1))
                              : QStringLiteral("直通（未做有损处理）"));
    m_dspText->setStyleSheet(QStringLiteral("color: %1; font-size: 11px;")
                                 .arg(QWTheme::instance()->colorName(active ? QWTheme::Role::Accent
                                                                            : QWTheme::Role::Ink2)));
    // 输出格式变化或重新打开设备后刷新采样率和周期。
    {
        const QSignalBlocker b1(m_sampleRateBox);
        m_sampleRateBox->setCurrentIndex(tableIndexOf(kSampleRates, 6, engine->outputSampleRate()));
        const QSignalBlocker b2(m_periodBox);
        m_periodBox->setCurrentIndex(tableIndexOf(kPeriodFrames, 6, engine->periodFrames()));
    }
}

void PlayerOptionsPopup::refreshEqFaders()
{
    AudioEngine *engine = pb()->player();
    const QVariantList gains = engine->eqGains();
    for (int i = 0; i < m_faders.size() && i < gains.size(); ++i) {
        const qreal gain = gains.at(i).toReal();
        const QSignalBlocker blocker(m_faders.at(i));
        m_faders.at(i)->setValue(int(qRound(gain * 2)));
        m_faderValues.at(i)->setText(fmtSigned(gain, 1));
    }
    {
        const QSignalBlocker blocker(m_eqSw);
        m_eqSw->setChecked(engine->eqEnabled());
    }
    {
        const QSignalBlocker blocker(m_preampSlider);
        m_preampSlider->setValue(int(qRound(engine->preampDb() * 2)));
    }
    if (QLabel *value = m_preampSlider->parentWidget() ? m_preampSlider->parentWidget()->findChild<QLabel *>() : nullptr)
        value->setText(fmtDb(engine->preampDb(), 1));
}

// ---------------------------------------------------------------- 导航/开合
void PlayerOptionsPopup::setCurrentPage(int index)
{
    if (index < 0 || index > 2)
        return;
    m_tabs->setCurrentIndex(index);
}

int PlayerOptionsPopup::currentPage() const
{
    return m_tabs->currentIndex();
}

QWidget *PlayerOptionsPopup::pageBody(int index) const
{
    return (index >= 0 && index < 3) ? m_pages[index] : nullptr;
}

QScrollArea *PlayerOptionsPopup::pageScroll(int index) const
{
    return (index >= 0 && index < 3) ? m_scrolls[index] : nullptr;
}

void PlayerOptionsPopup::goTop()
{
    if (QScrollArea *scroll = m_scrolls[m_stack->currentIndex()])
        scroll->verticalScrollBar()->setValue(0);
}

void PlayerOptionsPopup::setDim(QWidget *w, bool dim)
{
    if (!w)
        return;
    if (dim) {
        auto *effect = new QGraphicsOpacityEffect(w);
        effect->setOpacity(0.5);
        w->setGraphicsEffect(effect);
    } else if (w->graphicsEffect()) {
        delete w->graphicsEffect();
    }
}

void PlayerOptionsPopup::refreshBodyHeight()
{
    int cap = 480;
    if (QWidget *hostWin = anchor() ? anchor()->window() : nullptr)
        cap = qMax(280, hostWin->height() - 320);
    for (int i = 0; i < 3; ++i) {
        const int hint = m_pages[i] ? m_pages[i]->sizeHint().height() : 320;
        m_scrolls[i]->setFixedHeight(qMin(hint, cap));
    }
}

void PlayerOptionsPopup::popup()
{
    if (isVisible()) {
        reposition();
        return;
    }
    refreshBodyHeight();
    setWindowOpacity(0.0);
    QWPopup::popup();
    auto *anim = new QPropertyAnimation(this, "windowOpacity", this);
    anim->setDuration(160);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    connect(anim, &QPropertyAnimation::finished, this, [this] {
        if (isVisible())
            setWindowOpacity(1.0);
    });
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void PlayerOptionsPopup::closeEvent(QCloseEvent *event)
{
    // 按下、释放和 clicked 可能在同一轮调用 close()。退出中只等淡出完成；
    // 恢复不透明度必须留到下次入场，避免在 hide 前闪回一帧。
    if (m_fadingOut) {
        event->ignore();
        return;
    }
    if (isVisible() && windowOpacity() > 0 && anchor() && anchor()->window()->isVisible()) {
        m_fadingOut = true;
        event->ignore();
        auto *anim = new QPropertyAnimation(this, "windowOpacity", this);
        anim->setDuration(120);
        anim->setStartValue(windowOpacity());
        anim->setEndValue(0.0);
        anim->setEasingCurve(QEasingCurve::OutCubic);
        connect(anim, &QPropertyAnimation::finished, this, [this] {
            m_fadingOut = false;
            close();
        });
        anim->start(QAbstractAnimation::DeleteWhenStopped);
        return;
    }
    QWPopup::closeEvent(event);
}
