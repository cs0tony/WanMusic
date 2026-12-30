// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.

// 设置项通过 Config 写入并同步到守护进程，监听 optionChanged 刷新显示。
#include "SettingsPage.h"
#include "QWSliders.h"
#include "QWPage.h"

#include "PluginCenterPage.h"
#include "SettingsUi.h"
#include "ShortcutPage.h"
#include "../../controls/QWElidedLabel.h"
#include "../../controls/QWLists.h"
#include "../../controls/QWTheme.h"
#include "../../controls/QWSpinBox.h"
#include "../../controls/QWWidgets.h"
#include "../../controls/QWDialogs.h"
#include "../../Config.h"
#include "../../Style.h"
#include "../../App.h"
#include "../../controls/QWOverlayScrollBar.h"
#include "../../controls/SourceSelector.h"
#include "../../../cpp/audio/AudioEngine.h"
#include "../../../cpp/LogManager.h"
#include "../../../cpp/playback/Playback.h"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyleHints>
#include <QTimer>
#include <QVBoxLayout>

namespace {

constexpr int kRightWidth = 260;

QScrollArea *makeScroll(QWidget *content)
{
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    // 内容仅纵向滚动，说明文字按可用宽度换行。
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    QWOverlayScrollBar::attach(scroll);
    return scroll;
}

QComboBox *makeCombo(const QStringList &items, QWidget *parent)
{
    auto *cb = new QWComboBox(parent);
    cb->addItems(items);
    cb->setFixedWidth(kRightWidth);
    return cb;
}

QWSwitch *makeSwitch(QWidget *parent)
{
    auto *sw = new QWSwitch(parent);
    return sw;
}

QWSpinBox *makeSpin(QWidget *parent)
{
    auto *spin = new QWSpinBox(parent);
    spin->setFixedWidth(kRightWidth);
    return spin;
}

// QWSpinBox ↔ Config 双向绑定（SettingsUi::bindSlider 同约定：写 set_xxx、
// 读 optionChanged 回显 + QSignalBlocker 防回环）。本地实现，不动 SettingsUi。
void bindSpin(QWSpinBox *spin, const char *key,
              std::function<int()> read, std::function<void(int)> write)
{
    spin->setValue(read());
    QObject::connect(spin, &QWSpinBox::valueChanged, spin,
                     [write](int v) { write(v); });
    QObject::connect(Config::instance(), &Config::optionChanged, spin,
                     [spin, key, read](const QString &k, const QVariant &) {
                         if (k != QLatin1String(key))
                             return;
                         const QSignalBlocker blocker(spin);
                         spin->setValue(read());
                     });
}

// 滑杆行右槽：滑杆 + 当前值文本
QWidget *makeSliderRow(int from, int to, int step, const QString &suffix,
                       QSlider **out, QWidget *parent)
{
    auto *wrap = new QWidget(parent);
    auto *h = new QHBoxLayout(wrap);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(8);
    auto *slider = new QWSlider(Qt::Horizontal, wrap);
    slider->setRange(from, to);
    slider->setSingleStep(step);
    slider->setPageStep(step);
    slider->setFixedWidth(kRightWidth - 70);
    auto *value = new QLabel(wrap);
    value->setFixedWidth(62);
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    SettingsUi::bindThemeStyle(value, QWTheme::Role::Ink,
                               QStringLiteral("color: %1; font-size: 12px;"));
    auto updateText = [slider, suffix, value] {
        value->setText(QString::number(slider->value()) + suffix);
    };
    updateText();
    QObject::connect(slider, &QSlider::valueChanged, wrap, updateText);
    h->addWidget(slider, 1);
    h->addWidget(value);
    if (out)
        *out = slider;
    return wrap;
}

// 下载与在线播放缓存共用目录选择行。长路径在中间省略，悬停可看完整路径。
void addDirectoryRow(SettingsUi::Card *card, const QString &name, const QString &label,
                     const QString &hint, const QString &caption,
                     std::function<QString()> read, void (Config::*write)(const QString &),
                     void (Config::*changed)())
{
    auto *cfg = Config::instance();
    auto *wrap = new QWidget(card);
    auto *h = new QHBoxLayout(wrap);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(8);
    auto policy = wrap->sizePolicy();
    policy.setHorizontalStretch(1);
    wrap->setSizePolicy(policy);
    auto *path = new QWElidedLabel(wrap);
    path->setObjectName(name);
    path->setElideMode(Qt::ElideMiddle);
    path->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    SettingsUi::bindThemeStyle(path, QWTheme::Role::Ink,
                               QStringLiteral("color: %1; font-size: 12px;"));
    auto sync = [path, read] { path->setText(read()); };
    sync();
    QObject::connect(cfg, changed, path, sync);
    auto *choose = new QWButton(QWButton::Variant::Ghost, QStringLiteral("更改"), wrap);
    QObject::connect(choose, &QWButton::clicked, wrap, [cfg, choose, caption, read, write, label] {
        const QString dir = QFileDialog::getExistingDirectory(choose, caption, read());
        if (!dir.isEmpty()) {
            (cfg->*write)(dir);
            QWTip::show(QStringLiteral("已更改%1").arg(label), 1);
        }
    });
    h->addWidget(path, 1);
    h->addWidget(choose);
    addRow(card, label, hint, wrap);
}

SettingsUi::Row *addDownloadToggle(SettingsUi::Card *card, const char *key,
                                   const QString &label, const QString &tip,
                                   bool (Config::*read)() const, void (Config::*write)(const bool &),
                                   bool last = false)
{
    auto *cfg = Config::instance();
    auto *toggle = makeSwitch(card);
    toggle->setObjectName(QString::fromLatin1(key));
    SettingsUi::bindSwitch(toggle, key, [cfg, read] { return (cfg->*read)(); },
                           [cfg, write](bool on) { (cfg->*write)(on); });
    auto *row = new SettingsUi::Row(label, tip, toggle, card);
    row->setNoLine(last);
    card->body()->addWidget(row);
    return row;
}

void addDownloadSection(QWidget *content, QVBoxLayout *col, Config *cfg)
{
    col->addWidget(SettingsUi::heading(QStringLiteral("下载"), content));
    auto *files = new SettingsUi::Card(content);
    addDirectoryRow(files, QStringLiteral("downloadFolder"), QStringLiteral("下载目录"),
                    QStringLiteral("新下载的歌曲将保存到这里"), QStringLiteral("选择默认下载目录"),
                    [cfg] {
                        if (!cfg->downloadFolder().isEmpty())
                            return cfg->downloadFolder();
                        const QDir music(QStandardPaths::writableLocation(QStandardPaths::MusicLocation));
                        return music.filePath(QStringLiteral("WanMusic"));
                    }, &Config::set_downloadFolder, &Config::downloadFolderChanged);
    addDownloadToggle(files, "downloadAskPath", QStringLiteral("每次下载时询问保存位置"),
                      QStringLiteral("关闭后可右键选择「另存为」"),
                      &Config::downloadAskPath, &Config::set_downloadAskPath);

    auto *pattern = new QWLineEdit(files);
    pattern->setObjectName(QStringLiteral("downloadNamePattern"));
    pattern->setFixedWidth(kRightWidth);
    pattern->setPlaceholderText(Config::defaultDownloadNamePattern());
    auto syncPattern = [cfg, pattern] {
        pattern->setText(cfg->downloadNamePattern());
        pattern->setToolTip(pattern->text());
    };
    syncPattern();
    QObject::connect(pattern, &QLineEdit::editingFinished, pattern, [cfg, pattern, syncPattern] {
        cfg->set_downloadNamePattern(pattern->text().trimmed());
        syncPattern(); // 清空时恢复默认模板，即使设置值没有变化。
    });
    QObject::connect(cfg, &Config::downloadNamePatternChanged, pattern, syncPattern);
    addRow(files, QStringLiteral("文件命名格式"),
           QStringLiteral("{artist} 歌手、{title} 歌曲名、{album} 专辑名"), pattern);

    auto *conflict = makeCombo({ QStringLiteral("自动重命名"), QStringLiteral("跳过") }, files);
    conflict->setObjectName(QStringLiteral("downloadConflict"));
    SettingsUi::bindCombo(conflict, "downloadConflict", [cfg] { return cfg->downloadConflict(); },
                          [cfg](int i) { cfg->set_downloadConflict(i); });
    addRow(files, QStringLiteral("遇到同名文件"), QStringLiteral("保留已有文件"), conflict);

    auto *concurrency = makeSpin(files);
    concurrency->setObjectName(QStringLiteral("downloadConcurrency"));
    concurrency->setRange(1, 6);
    bindSpin(concurrency, "downloadConcurrency", [cfg] { return cfg->downloadConcurrency(); },
             [cfg](int n) { cfg->set_downloadConcurrency(n); });
    addRow(files, QStringLiteral("同时下载任务数"), QStringLiteral("可设置 1 至 6 个任务"), concurrency, true);
    col->addWidget(files);

    auto *extras = new SettingsUi::Card(content);
    addDownloadToggle(extras, "downloadLyrics", QStringLiteral("自动下载歌词"),
                      QStringLiteral("获取音源提供的歌词"),
                      &Config::downloadLyrics, &Config::set_downloadLyrics);
    addDownloadToggle(extras, "downloadCover", QStringLiteral("自动下载封面"),
                      QStringLiteral("获取歌曲封面图片"),
                      &Config::downloadCover, &Config::set_downloadCover);
    auto *embed = addDownloadToggle(extras, "downloadEmbed", QStringLiteral("内嵌歌词和封面"),
                                   QStringLiteral("关闭或格式不支持时另存为同名 .lrc 或 .jpg 文件"),
                                   &Config::downloadEmbed, &Config::set_downloadEmbed);
    auto syncEmbed = [cfg, embed] {
        embed->setVisible(cfg->downloadLyrics() || cfg->downloadCover());
    };
    syncEmbed();
    QObject::connect(cfg, &Config::downloadLyricsChanged, embed, syncEmbed);
    QObject::connect(cfg, &Config::downloadCoverChanged, embed, syncEmbed);
    addDownloadToggle(extras, "downloadMetadata", QStringLiteral("自动写入音频元数据"),
                      QStringLiteral("写入歌曲名、歌手和专辑等信息"),
                      &Config::downloadMetadata, &Config::set_downloadMetadata);
    addDownloadToggle(extras, "downloadAutoImport", QStringLiteral("下载完成后加入本地音乐库"),
                      QStringLiteral("在本地库中查看已下载的歌曲"),
                      &Config::downloadAutoImport, &Config::set_downloadAutoImport, true);
    col->addWidget(extras);
}

} // namespace

// 启动和切换主题时共用此入口。Style.theme 的 0、1、2 分别表示浅色、深色和跟随系统。
void applyStyleTheme(int theme)
{
    if (theme == 2) {
        const auto scheme = QGuiApplication::styleHints()->colorScheme();
        QWTheme::instance()->setDark(scheme != Qt::ColorScheme::Light);
    } else {
        QWTheme::instance()->setDark(theme == 1);
    }
}

// ================================================================ 容器

SettingsPage::SettingsPage(QWidget *parent)
    : QWidget(parent)
{
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *side = new QWidget(this);
    side->setFixedWidth(210);
    side->setObjectName(QStringLiteral("sidebar"));
    auto *sideLayout = new QVBoxLayout(side);
    constexpr int navSide = 10;
    sideLayout->setContentsMargins(0, 12, 0, 14);
    sideLayout->setSpacing(8);
    auto *headRow = new QWidget(side);
    auto *headLayout = new QHBoxLayout(headRow);
    headLayout->setContentsMargins(navSide, 0, navSide, 0);
    headLayout->setSpacing(6);
    auto *returnBtn = QWButton::icon(QStringLiteral("chevron-left"),
                                     QStringLiteral("返回主界面"), headRow);
    returnBtn->setObjectName(QStringLiteral("modeToggle"));
    returnBtn->setFixedSize(28, 28);
    connect(returnBtn, &QWButton::clicked, this, &SettingsPage::closeRequested);
    headLayout->addWidget(returnBtn);
    auto *title = new QLabel(QStringLiteral("应用设置"), headRow);
    title->setObjectName(QStringLiteral("brand"));
    headLayout->addWidget(title, 1);
    sideLayout->addWidget(headRow);

    m_nav = new QWNavList(side, navSide);
    m_nav->setObjectName(QStringLiteral("navList"));
    m_nav->setNavIconSize(15);
    const QList<QPair<QString, QString>> sections = {
        { QStringLiteral("通用"), QStringLiteral("settings") },
        { QStringLiteral("界面"), QStringLiteral("palette") },
        { QStringLiteral("播放器"), QStringLiteral("circle-play") },
        { QStringLiteral("音频"), QStringLiteral("volume-2") },
        { QStringLiteral("快捷键"), QStringLiteral("keyboard") },
        { QStringLiteral("插件中心"), QStringLiteral("package") },
        { QStringLiteral("关于"), QStringLiteral("info") },
        { QStringLiteral("Debug"), QStringLiteral("bug") },
    };
    for (const auto &s : sections)
        m_nav->addNav(s.first, {}, s.second);
    sideLayout->addWidget(m_nav, 1);
    root->addWidget(side);

    // 只建立分区槽位。访问后保留表单、滚动位置和已有的双向绑定。
    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("settingsBody"));
    for (int i = 0; i < sections.size(); ++i)
        m_stack->addWidget(new QWidget(m_stack));
    root->addWidget(m_stack, 1);
    m_nav->setCurrentRow(0);
    connect(m_nav, &QListWidget::currentRowChanged, this, &SettingsPage::activateSection);
}

void SettingsPage::showSection(int index)
{
    if (index == -1)
        index = m_nav->currentRow();
    if (index < 0 || index >= m_nav->count())
        return;
    if (index == m_nav->currentRow())
        activateSection(index);
    else
        m_nav->setCurrentRow(index);
}

void SettingsPage::activateSection(int index)
{
    QWidget *slot = m_stack->widget(index);
    if (!slot)
        return;
    if (!slot->layout()) {
        auto *layout = new QVBoxLayout(slot);
        layout->setContentsMargins(0, 0, 0, 0);
        switch (index) {
        case 0: layout->addWidget(makeScroll(buildGeneralPage())); break;
        case 1: layout->addWidget(makeScroll(buildInterfacePage())); break;
        case 2: layout->addWidget(makeScroll(buildPlayerPage())); break;
        case 3: layout->addWidget(makeScroll(buildAudioPage())); break;
        case 4: layout->addWidget(new ShortcutPage(slot)); break;
        case 5: layout->addWidget(new PluginCenterPage(slot)); break;
        case 6: layout->addWidget(makeScroll(buildAboutPage())); break;
        case 7: layout->addWidget(makeScroll(buildDebugPage())); break;
        }
    }
    if (m_nav->currentRow() == index)
        m_stack->setCurrentIndex(index);
}

// ================================================================ 通用

QWidget *SettingsPage::buildGeneralPage()
{
    Config *cfg = Config::instance();
    Playback *pb = Playback::create(nullptr, nullptr);

    auto *content = new QWidget(this);
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(QWPage::kSettings);
    col->setSpacing(12);

    col->addWidget(SettingsUi::pageTitle(QStringLiteral("通用"), content));

    // —— 应用程序 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("应用程序"), content));
    auto *appCard = new SettingsUi::Card(content);
    {
        // 自动检查更新
        auto *updSw = makeSwitch(appCard);
        SettingsUi::bindSwitch(updSw, "autoUpdate",
                               [cfg] { return cfg->autoUpdate(); },
                               [cfg](bool v) { cfg->set_autoUpdate(v); });
        addRow(appCard, QStringLiteral("自动检查更新"),
               QStringLiteral("启动时检查新版本（当前版本 ")
                   + QStringLiteral(WANMUSIC_VERSION) + QStringLiteral("）"), updSw);

        // 全局音量（Playback 直绑：写 setVolume，读 volumeChanged 回显）
        QSlider *volSlider = nullptr;
        auto *volRowWidget = makeSliderRow(0, 100, 1, QStringLiteral(" %"), &volSlider, appCard);
        volSlider->setValue(int(pb->volume() * 100));
        connect(volSlider, &QSlider::valueChanged, appCard,
                [pb](int v) { pb->setVolume(v / 100.0); });
        connect(pb, &Playback::volumeChanged, appCard, [pb, volSlider] {
            const QSignalBlocker b(volSlider);
            volSlider->setValue(int(pb->volume() * 100));
        });
        appCard->body()->addWidget(new SettingsUi::Row(
            QStringLiteral("全局音量"), QStringLiteral("设置本应用音乐播放的音量"),
            volRowWidget, appCard));

        auto *closeSw = makeSwitch(appCard);
        SettingsUi::bindSwitch(closeSw, "closeToManage",
                               [cfg] { return cfg->closeToManage(); },
                               [cfg](bool v) { cfg->set_closeToManage(v); });
        addRow(appCard, QStringLiteral("关闭主窗口后驻留托盘"),
               QStringLiteral("开启后点击关闭按钮驻留后台；关闭则退出整个应用"), closeSw);

        // 说明随驻留档位更新。
        static const char *kLevelTips[] = {
            "重开最快（瞬时恢复），后台内存占用最多",
            "销毁窗口、后台保留进程，重开较快",
            "关窗后进程换新（退出并预热替补），重开较快且后台内存干净",
            "关窗后完全退出，后台占用极小，但重新打开窗口会有明显延迟",
        };
        auto *levelCb = makeCombo({ QStringLiteral("无"), QStringLiteral("低"),
                                    QStringLiteral("高"), QStringLiteral("极高") }, appCard);
        auto *levelRow = new SettingsUi::Row(QStringLiteral("轻量程度"), QString(),
                                             levelCb, appCard);
        appCard->body()->addWidget(levelRow);
        auto applyLevelRow = [levelRow, cfg] {
            levelRow->setTip(QStringLiteral("%1（当前档位：%2）")
                                 .arg(QString::fromUtf8(kLevelTips[qBound(0, cfg->lightweightLevel(), 3)]))
                                 .arg(cfg->lightweightLevel()));
        };
        SettingsUi::bindCombo(levelCb, "lightweightLevel",
                              [cfg] { return qBound(0, cfg->lightweightLevel(), 3); },
                              [cfg, applyLevelRow](int v) {
                                  cfg->set_lightweightLevel(v);
                                  // 变档目标必须严格大于当前档位：抬高档位后目标非法时钳到当前+1（≤极高）
                                  if (cfg->escalationTargetLevel() <= v)
                                      cfg->set_escalationTargetLevel(qMin(v + 1, 3));
                                  applyLevelRow();
                              });

        // 延迟变档开关 + 延迟时间 + 目标档位（display 条件 = closeToManage &&
        // level < 3；target 行再加 escalationEnabled）
        auto *escSw = makeSwitch(appCard);
        SettingsUi::bindSwitch(escSw, "escalationEnabled",
                               [cfg] { return cfg->escalationEnabled(); },
                               [cfg](bool v) { cfg->set_escalationEnabled(v); });
        auto *escRow = new SettingsUi::Row(
            QStringLiteral("延迟变档"),
            QStringLiteral("关窗驻留后，若在延迟时间内没有重新打开窗口，再切换到更轻档位"),
            escSw, appCard);
        appCard->body()->addWidget(escRow);

        auto *delayCb = makeCombo({ QStringLiteral("1 分钟"), QStringLiteral("5 分钟"),
                                    QStringLiteral("10 分钟"), QStringLiteral("30 分钟") }, appCard);
        const QList<int> delays = { 60, 300, 600, 1800 };
        SettingsUi::bindCombo(delayCb, "escalationDelaySec",
                              [cfg, delays] { return qMax(0, delays.indexOf(cfg->escalationDelaySec())); },
                              [cfg, delays](int i) { cfg->set_escalationDelaySec(delays.value(i, 300)); });
        auto *delayRow = new SettingsUi::Row(
            QStringLiteral("变档延迟时间"),
            QStringLiteral("关闭窗口后经过该时长仍未重新打开，才执行变档"), delayCb, appCard);
        appCard->body()->addWidget(delayRow);

        auto *targetCb = makeCombo({ QStringLiteral("低"), QStringLiteral("高"),
                                     QStringLiteral("极高") }, appCard);
        auto *targetRow = new SettingsUi::Row(
            QStringLiteral("延迟后进入"),
            QStringLiteral("变档目标必须比当前「轻量程度」更轻"), targetCb, appCard);
        appCard->body()->addWidget(targetRow);
        auto rebuildTargets = [targetCb, cfg] {
            const QSignalBlocker blocker(targetCb);
            targetCb->clear();
            const QStringList names = { QStringLiteral("低"), QStringLiteral("高"),
                                        QStringLiteral("极高") };
            const int cur = cfg->escalationTargetLevel();
            int pick = 0;
            for (int lv = 1; lv <= 3; ++lv) {
                if (lv <= cfg->lightweightLevel())
                    continue;
                if (lv == cur)
                    pick = targetCb->count();
                targetCb->addItem(names.at(lv - 1), lv);
            }
            if (targetCb->count() == 0)
                targetCb->addItem(names.at(qMin(cfg->lightweightLevel() + 1, 3) - 1),
                                  qMin(cfg->lightweightLevel() + 1, 3));
            targetCb->setCurrentIndex(pick);
        };
        connect(targetCb, &QComboBox::activated, targetCb, [cfg, targetCb](int index) {
            const int lv = targetCb->itemData(index).toInt();
            if (lv > 0)
                cfg->set_escalationTargetLevel(lv);
        });
        auto syncVisibility = [cfg, levelRow, escRow, delayRow, targetRow, rebuildTargets] {
            const bool stay = cfg->closeToManage();
            const bool under3 = cfg->lightweightLevel() < 3;
            levelRow->setVisible(stay);
            escRow->setVisible(stay && under3);
            delayRow->setVisible(stay && under3 && cfg->escalationEnabled());
            targetRow->setVisible(stay && under3 && cfg->escalationEnabled());
            if (stay && under3)
                rebuildTargets();
        };
        connect(closeSw, &QWSwitch::toggled, appCard, syncVisibility);
        connect(escSw, &QWSwitch::toggled, appCard, syncVisibility);
        connect(levelCb, &QComboBox::activated, appCard, syncVisibility);
        auto syncAll = [syncVisibility, applyLevelRow] {
            applyLevelRow();
            syncVisibility();
        };
        connect(cfg, &Config::optionChanged, appCard, [appCard, syncAll](const QString &k) {
            const static QSet<QString> keys = { QStringLiteral("closeToManage"),
                QStringLiteral("lightweightLevel"), QStringLiteral("escalationEnabled"),
                QStringLiteral("escalationDelaySec"), QStringLiteral("escalationTargetLevel") };
            if (keys.contains(k))
                QTimer::singleShot(0, appCard, syncAll);
        });
        syncAll();

        // 托盘左键点击
        auto *trayCb = makeCombo({ QStringLiteral("打开托盘菜单"), QStringLiteral("打开主窗口"),
                                   QStringLiteral("播放/暂停") }, appCard);
        SettingsUi::bindCombo(trayCb, "trayLeftClickAction",
                              [cfg] { return qBound(0, cfg->trayLeftClickAction(), 2); },
                              [cfg](int i) { cfg->set_trayLeftClickAction(i); });
        addRow(appCard, QStringLiteral("托盘左键点击"),
               QStringLiteral("左键点击托盘图标时执行的动作；右键始终打开托盘菜单"), trayCb);

        // 记住窗口
        auto *rememberSw = makeSwitch(appCard);
        SettingsUi::bindSwitch(rememberSw, "rememberWindow",
                               [cfg] { return cfg->rememberWindow(); },
                               [cfg](bool v) { cfg->set_rememberWindow(v); });
        addRow(appCard, QStringLiteral("记住窗口"),
               QStringLiteral("下次启动将恢复原来的窗口位置和大小"), rememberSw);

        // 系统媒体控制（SMTC/MPRIS/NowPlaying，daemon MediaSession 跟随 Config）
        auto *mediaSw = makeSwitch(appCard);
        SettingsUi::bindSwitch(mediaSw, "mediaControls",
                               [cfg] { return cfg->mediaControls(); },
                               [cfg](bool v) { cfg->set_mediaControls(v); });
        addRow(appCard, QStringLiteral("系统媒体控制"),
               QStringLiteral("把播放状态同步到系统媒体中心（Mac 控制中心等）"), mediaSw, false);

        auto *lyricSw = makeSwitch(appCard);
        SettingsUi::bindSwitch(lyricSw, "desktopLyricsOn",
                               [cfg] { return cfg->desktopLyricsOn(); },
                               [cfg](bool v) { cfg->set_desktopLyricsOn(v); });
        addRow(appCard, QStringLiteral("桌面歌词"),
               QStringLiteral("在桌面显示跟随播放的歌词"), lyricSw);
        auto *miniSw = makeSwitch(appCard);
        SettingsUi::bindSwitch(miniSw, "desktopMiniPlayerOn",
                               [cfg] { return cfg->desktopMiniPlayerOn(); },
                               [cfg](bool v) { cfg->set_desktopMiniPlayerOn(v); });
        addRow(appCard, QStringLiteral("桌面迷你播放器"),
               QStringLiteral("在桌面显示迷你播放控件"), miniSw, true);
    }
    col->addWidget(appCard);
    addDownloadSection(content, col, cfg);

    // —— 图片缓存 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("图片缓存"), content));
    auto *cacheCard = new SettingsUi::Card(content);
    {
        auto *cacheBtn = new QWButton(QWButton::Variant::Ghost, QString(), cacheCard);
        auto updateCacheUrl = [cfg, cacheBtn] {
            cacheBtn->setText(cfg->cacheUrl().isEmpty() ? QStringLiteral("系统默认")
                                                        : QStringLiteral("自定义目录"));
            cacheBtn->setToolTip(cfg->cacheUrl());
        };
        updateCacheUrl();
        connect(cacheBtn, &QWButton::clicked, cacheCard, [cfg, updateCacheUrl] {
            const QString dir = QFileDialog::getExistingDirectory(
                nullptr, QStringLiteral("选择缓存目录"), cfg->cacheUrl());
            if (dir.isEmpty())
                return;
            cfg->set_cacheUrl(dir);
            Playback::create(nullptr, nullptr)->coverHelper()->setCacheDir(dir);
            updateCacheUrl();
            QWTip::show(QStringLiteral("已设置封面缓存目录"), 1);
        });
        addRow(cacheCard, QStringLiteral("默认缓存位置"),
               QStringLiteral("设置封面等图片缓存文件的存放目录"), cacheBtn);

        auto *picSw = makeSwitch(cacheCard);
        SettingsUi::bindSwitch(picSw, "picCache",
                               [cfg] { return cfg->picCache(); },
                               [cfg](bool v) { cfg->set_picCache(v); });
        addRow(cacheCard, QStringLiteral("自动缓存图片"),
               QStringLiteral("加载的图片将自动缓存到内存中，可以提高性能，但会占用更多内存"),
               picSw);

        auto *clearBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("清理"), cacheCard);
        connect(clearBtn, &QWButton::clicked, cacheCard, [] {
            QWDialog::confirm(QStringLiteral("清除图片缓存"),
                              QStringLiteral("将删除缓存到磁盘的图片文件，是否继续？"), [] {
                                  Playback::create(nullptr, nullptr)->coverHelper()->clearCache();
                                  QWTip::show(QStringLiteral("已清除图片缓存"), 1);
                              });
        });
        addRow(cacheCard, QStringLiteral("清除图片缓存"),
               QStringLiteral("清除缓存到磁盘的图片文件"), clearBtn, true);
    }
    col->addWidget(cacheCard);

    col->addStretch(1);
    return content;
}

// ================================================================ 界面

// 通过可搜索列表预览并选择字体。
QWidget *SettingsPage::buildInterfacePage()
{
    Style *style = Style::instance();

    auto *content = new QWidget(this);
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(QWPage::kSettings);
    col->setSpacing(12);

    col->addWidget(SettingsUi::pageTitle(QStringLiteral("界面"), content));

    col->addWidget(SettingsUi::heading(QStringLiteral("全局主题"), content));
    auto *themeCard = new SettingsUi::Card(content);
    {
        auto *cb = makeCombo({ QStringLiteral("浅色主题"), QStringLiteral("深色主题"),
                               QStringLiteral("跟随系统") }, themeCard);
        cb->setCurrentIndex(style->theme());
        connect(cb, &QComboBox::activated, themeCard, [style](int index) {
            style->set_theme(index);
        });
        connect(style, &Style::themeChanged, themeCard, [style, cb] {
            const QSignalBlocker blocker(cb);
            cb->setCurrentIndex(style->theme());
        });
        addRow(themeCard, QStringLiteral("全局主题"),
               QStringLiteral("设置应用的全局主题"), cb, true);
    }
    col->addWidget(themeCard);

#ifdef Q_OS_WIN
    col->addWidget(SettingsUi::heading(QStringLiteral("侧边栏背景"), content));
    auto *sidebarCard = new SettingsUi::Card(content);
    {
        auto *cb = makeCombo({QStringLiteral("Mica"), QStringLiteral("Acrylic"),
                              QStringLiteral("不透明纯色")}, sidebarCard);
        const bool available = Style::windowsSidebarMaterialSupported()
            && !Config::instance()->noWindowKit();
        auto syncSelection = [cb, style, available] {
            const QSignalBlocker blocker(cb);
            cb->setCurrentIndex(available
                ? qBound(int(Style::WindowsSidebarMica), style->windowsSidebarMaterial(),
                         int(Style::WindowsSidebarSolid))
                : int(Style::WindowsSidebarSolid));
        };
        syncSelection();
        cb->setEnabled(available);
        connect(cb, &QComboBox::activated, sidebarCard, [style](int index) {
            style->set_windowsSidebarMaterial(index);
        });
        connect(style, &Style::windowsSidebarMaterialChanged, sidebarCard, syncSelection);
        addRow(sidebarCard, QStringLiteral("侧边栏背景"),
               available
                   ? QStringLiteral("系统透明效果关闭或材质不可用时使用纯色")
                   : QStringLiteral("需 Windows 11 22H2 或更新版本及自定义窗口；当前使用纯色"),
               cb, true);
    }
    col->addWidget(sidebarCard);
#endif

    col->addWidget(SettingsUi::heading(QStringLiteral("字体"), content));
    auto *fontCard = new SettingsUi::Card(content);
    {
        auto *cb = makeCombo({ QStringLiteral("Figtree"), QStringLiteral("系统默认"),
                               QStringLiteral("自定义字体") }, fontCard);
        cb->setCurrentIndex(style->globalFont());
        connect(cb, &QComboBox::activated, fontCard, [style](int index) {
            style->set_globalFont(index);
        });
        connect(style, &Style::globalFontChanged, fontCard, [cb, style] {
            QSignalBlocker b(cb);
            cb->setCurrentIndex(style->globalFont());
        });
        addRow(fontCard, QStringLiteral("全局字体"),
               QStringLiteral("Figtree / 系统默认 / 自定义"), cb, false);

        auto *pickBtn = new QWButton(QWButton::Variant::Ghost,
                                     QStringLiteral("选择字体…"), fontCard);
        auto *row = new SettingsUi::Row(
            QStringLiteral("自定义字体"),
            style->globalFont() == 2 && !style->fontStyle().isEmpty()
                ? style->fontStyle()
                : QStringLiteral("选择界面使用的字体族"),
            pickBtn, fontCard);
        auto syncFontRow = [row, pickBtn, style] {
            const bool custom = style->globalFont() == 2;
            row->setTip(custom && !style->fontStyle().isEmpty()
                            ? style->fontStyle()
                            : QStringLiteral("选择界面使用的字体族"));
            row->setEnabled(custom);
            pickBtn->setEnabled(custom);
        };
        syncFontRow();
        connect(style, &Style::globalFontChanged, fontCard, syncFontRow);
        connect(style, &Style::fontStyleChanged, fontCard, syncFontRow);
        connect(pickBtn, &QWButton::clicked, fontCard, [fontCard, style] {
            auto *dlg = new QWDialog(fontCard);
            dlg->setTitle(QStringLiteral("选择字体"));
            dlg->hideButtons();
            auto *search = new QLineEdit(dlg);
            search->setPlaceholderText(QStringLiteral("搜索字体…"));
            search->setClearButtonEnabled(true);
            dlg->contentLayout()->addWidget(search);
            auto *list = new QListWidget(dlg);
            list->setFixedHeight(360);
            QWOverlayScrollBar::attach(list);
            const QStringList families = QFontDatabase::families();
            for (const QString &family : families) {
                // 用各自的字体显示字体名。
                auto *item = new QListWidgetItem(family, list);
                QFont f(family);
                f.setPointSize(13);
                item->setFont(f);
            }
            dlg->contentLayout()->addWidget(list);
            connect(search, &QLineEdit::textChanged, list,
                    [list](const QString &t) {
                        const QString needle = t.trimmed();
                        for (int i = 0; i < list->count(); ++i)
                            list->setRowHidden(
                                i, !needle.isEmpty()
                                       && !list->item(i)->text().contains(
                                           needle, Qt::CaseInsensitive));
                    });
            connect(list, &QListWidget::itemClicked, dlg, [dlg, style](QListWidgetItem *it) {
                style->set_fontStyle(it->text());
                style->set_globalFont(2);
                dlg->reject();
            });
            dlg->openInWindow();
        });
        fontCard->body()->addWidget(row);
        row->setNoLine(true);
    }
    col->addWidget(fontCard);

    col->addStretch(1);
    return content;
}

// ================================================================ 播放器

QWidget *SettingsPage::buildPlayerPage()
{
    Config *cfg = Config::instance();
    Playback *pb = Playback::create(nullptr, nullptr);

    auto *content = new QWidget(this);
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(QWPage::kSettings);
    col->setSpacing(12);
    col->addWidget(SettingsUi::pageTitle(QStringLiteral("播放器"), content));

    // —— 音质与缓存 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("音质与缓存"), content));
    auto *qualityCard = new SettingsUi::Card(content);
    {
        auto *qCb = makeCombo({ QStringLiteral("标准-128k"), QStringLiteral("高清-320k"),
                                QStringLiteral("无损-500+k") }, qualityCard);
        qCb->setObjectName(QStringLiteral("soundQuality"));
        SettingsUi::bindCombo(qCb, "soundQuality",
                              [cfg] { return qBound(0, cfg->soundQuality(), 2); },
                              [cfg](int i) { cfg->set_soundQuality(i); });
        addRow(qualityCard, QStringLiteral("播放音质"),
               QStringLiteral("在线音乐默认播放的音质"), qCb);

        auto *download = makeCombo({ QStringLiteral("跟随播放音质"), QStringLiteral("标准"),
                                     QStringLiteral("高清"), QStringLiteral("无损") }, qualityCard);
        download->setObjectName(QStringLiteral("downloadQuality"));
        SettingsUi::bindCombo(download, "downloadQuality",
                              [cfg] { return cfg->downloadQuality() + 1; },
                              [cfg](int i) { cfg->set_downloadQuality(i - 1); });
        addRow(qualityCard, QStringLiteral("下载音质"),
               QStringLiteral("仅影响新建的下载任务"), download);
        addDownloadToggle(qualityCard, "downloadAllowFallback", QStringLiteral("允许降低下载音质"),
                          QStringLiteral("所选音质不可用时尝试较低音质"),
                          &Config::downloadAllowFallback, &Config::set_downloadAllowFallback);

        auto *srcCb = new SourceSelector(qualityCard);
        srcCb->setFixedWidth(kRightWidth);
        srcCb->setObjectName(QStringLiteral("defaultMusicSource"));
        connect(srcCb, &QComboBox::activated, srcCb, [srcCb](int i) {
            auto *catalog = SourceCatalog::instance();
            const QString id = srcCb->itemData(i).toString();
            if (catalog->isEnabled(id))
                catalog->setCurrentSourceId(id);
        });
        addRow(qualityCard, QStringLiteral("默认音乐源"),
               QStringLiteral("设置在线音乐默认使用的音源平台"), srcCb);

        auto *cacheSpin = makeSpin(qualityCard);
        cacheSpin->setRange(200, 1000);
        cacheSpin->setStep(10);
        cacheSpin->setSuffix(QStringLiteral(" MB"));
        bindSpin(cacheSpin, "cacheSize",
                 [cfg] { return cfg->cacheSize(); },
                 [cfg, pb](int v) {
                     cfg->set_cacheSize(v);
                     pb->coverHelper()->pruneCache(v);
                 });
        qualityCard->body()->addWidget(new SettingsUi::Row(
            QStringLiteral("图片缓存上限"),
            QStringLiteral("设置图片缓存的磁盘占用上限，超出后自动清理"),
            cacheSpin, qualityCard));
    }
    col->addWidget(qualityCard);

    // —— 在线音乐缓存（StreamCache 分组三项 + 占用查询/清除）——
    col->addWidget(SettingsUi::heading(QStringLiteral("在线音乐缓存"), content));
    auto *streamCard = new SettingsUi::Card(content);
    {
        auto *streamSw = makeSwitch(streamCard);
        streamSw->setObjectName(QStringLiteral("streamCacheEnabled"));
        SettingsUi::bindSwitch(streamSw, "streamCacheEnabled",
                               [cfg] { return cfg->streamCacheEnabled(); },
                               [cfg](bool v) {
                                   cfg->set_streamCacheEnabled(v);
                                   if (v)
                                       cfg->refreshStreamCacheUsage();
                               });
        addRow(streamCard, QStringLiteral("启用缓存"),
               QStringLiteral("播放时缓存在线音乐，重复播放时优先使用缓存"),
               streamSw);

        auto *limitSpin = makeSpin(streamCard);
        limitSpin->setObjectName(QStringLiteral("streamCacheLimitMb"));
        limitSpin->setRange(Config::CacheMinimumMb, Config::CacheMaximumMb);
        limitSpin->setStep(Config::CacheStepMb);
        limitSpin->setSuffix(QStringLiteral(" MB"));
        bindSpin(limitSpin, "streamCacheLimitMb",
                 [cfg] { return cfg->streamCacheLimitMb(); },
                 [cfg](int v) { cfg->set_streamCacheLimitMb(v); });
        addRow(streamCard, QStringLiteral("缓存上限"),
               QStringLiteral("可设置 128 MB 至 10 GB，默认 512 MB"), limitSpin);

        addDirectoryRow(streamCard, QStringLiteral("streamCachePath"), QStringLiteral("缓存路径"),
                        QStringLiteral("更改目录后保留原缓存"), QStringLiteral("选择在线音乐缓存目录"),
                        [cfg] { return cfg->streamCacheDir(); }, &Config::set_streamCacheDir,
                        &Config::streamCacheDirChanged);

        auto *usageLabel = new QLabel(streamCard);
        auto updateUsage = [cfg, usageLabel] {
            usageLabel->setText(cfg->streamCacheUsageBytes() < 0
                                    ? QStringLiteral("当前占用 -- MB")
                                    : QStringLiteral("当前占用 %1 MB").arg(
                                          QString::number(cfg->streamCacheUsageBytes() / 1048576)));
        };
        cfg->refreshStreamCacheUsage();
        updateUsage();
        connect(cfg, &Config::streamCacheUsageChanged, streamCard, updateUsage);
        auto *clearBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("清除缓存"), streamCard);
        connect(clearBtn, &QWButton::clicked, streamCard, [cfg] {
            QWDialog::confirm(QStringLiteral("清除缓存"),
                              QStringLiteral("将删除全部已缓存的在线音乐文件，是否继续？"), [cfg] {
                                  if (!cfg->clearStreamCache())
                                      QWTip::show(QStringLiteral("清除未完成，请稍后重试"), 2);
                                  else if (cfg->streamCacheUsageBytes() > 0)
                                      QWTip::show(QStringLiteral("已清除空闲缓存，使用中的文件稍后删除"));
                                  else
                                      QWTip::show(QStringLiteral("已清除在线音乐缓存"), 1);
                              }, QStringLiteral("清除"), true);
        });
        {
            auto *wrap = new QWidget(streamCard);
            auto *h = new QHBoxLayout(wrap);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(8);
            h->addWidget(usageLabel, 1);
            h->addWidget(clearBtn);
            SettingsUi::bindThemeStyle(usageLabel, QWTheme::Role::Ink,
                                       QStringLiteral("color: %1; font-size: 12px;"));
            auto *row = new SettingsUi::Row(QStringLiteral("缓存占用"),
                                            QStringLiteral("统计已缓存歌曲占用的磁盘空间"),
                                            wrap, streamCard);
            row->setNoLine(true);
            streamCard->body()->addWidget(row);
        }
    }
    col->addWidget(streamCard);

    // —— 通用播放 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("通用"), content));
    auto *genCard = new SettingsUi::Card(content);
    {
        AudioEngine *ae = pb->player();
        // 输出设备：跟随系统开关 + 设备下拉（display 联动）
        auto *followSw = makeSwitch(genCard);
        followSw->setChecked(ae->followSystemDevice());
        auto *devCb = new QWComboBox(genCard);
        devCb->setFixedWidth(kRightWidth);
        auto rebuildDevices = [devCb, ae] {
            const QSignalBlocker blocker(devCb);
            devCb->clear();
            devCb->addItems(ae->audioDevices());
            devCb->setCurrentIndex(ae->deviceIndex());
        };
        auto *devRow = new SettingsUi::Row(QStringLiteral("音频输出设备"),
                                           QStringLiteral("指定播放时使用的音频输出设备"),
                                           devCb, genCard);
        genCard->body()->addWidget(devRow);
        auto syncDeviceRows = [genCard, ae, devRow, rebuildDevices, followSw] {
            const QSignalBlocker blocker(followSw);
            followSw->setChecked(ae->followSystemDevice());
            devRow->setVisible(!ae->followSystemDevice());
            if (!ae->followSystemDevice())
                rebuildDevices();
        };
        connect(followSw, &QWSwitch::toggled, genCard, [ae](bool on) {
            ae->setFollowSystemDevice(on);
        });
        connect(devCb, &QComboBox::activated, genCard, [ae](int index) {
            ae->setDeviceIndex(index);
        });
        connect(ae, &AudioEngine::followSystemDeviceChanged, genCard, syncDeviceRows);
        connect(ae, &AudioEngine::audioDevicesChanged, genCard, syncDeviceRows);
        syncDeviceRows();
        addRow(genCard, QStringLiteral("使用默认输出设备"),
               QStringLiteral("跟随系统当前默认的音频输出设备播放"), followSw);

        auto *autoPlaySw = makeSwitch(genCard);
        SettingsUi::bindSwitch(autoPlaySw, "autoPlay",
                               [cfg] { return cfg->autoPlay(); },
                               [cfg](bool v) { cfg->set_autoPlay(v); });
        addRow(genCard, QStringLiteral("自动播放"),
               QStringLiteral("启动应用后自动开始播放"), autoPlaySw);

        auto *recSw = makeSwitch(genCard);
        SettingsUi::bindSwitch(recSw, "recursive",
                               [cfg] { return cfg->recursive(); },
                               [cfg](bool v) { cfg->set_recursive(v); });
        addRow(genCard, QStringLiteral("扫描子目录"),
               QStringLiteral("本地文件夹中将显示子目录下的歌曲"), recSw);

        auto *volStepSpin = makeSpin(genCard);
        volStepSpin->setRange(1, 20);
        volStepSpin->setStep(1);
        volStepSpin->setSuffix(QStringLiteral(" %"));
        bindSpin(volStepSpin, "volumeStep",
                 [cfg] { return cfg->volumeStep(); },
                 [cfg](int v) { cfg->set_volumeStep(v); });
        auto *volStepRow = new SettingsUi::Row(
            QStringLiteral("音量步长"), QStringLiteral("每次滚轮或快捷键调节音量的幅度"),
            volStepSpin, genCard);
        volStepRow->setNoLine(true);
        genCard->body()->addWidget(volStepRow);
    }
    col->addWidget(genCard);

    // —— 播放控制 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("播放控制"), content));
    auto *ctrlCard = new SettingsUi::Card(content);
    {
        auto *seekCb = makeCombo({ QStringLiteral("3 秒"), QStringLiteral("5 秒"),
                                   QStringLiteral("10 秒"), QStringLiteral("15 秒"),
                                   QStringLiteral("30 秒") }, ctrlCard);
        const QList<int> steps = { 3, 5, 10, 15, 30 };
        SettingsUi::bindCombo(seekCb, "seekStep",
                              [cfg, steps] { return qMax(0, steps.indexOf(cfg->seekStep())); },
                              [cfg, steps](int i) { cfg->set_seekStep(steps.value(i, 5)); });
        addRow(ctrlCard, QStringLiteral("精确跳转步长"),
               QStringLiteral("快捷键快进/快退一次跳转的秒数"), seekCb);

        auto *fadeSw = makeSwitch(ctrlCard);
        SettingsUi::bindSwitch(fadeSw, "fadeEnabled",
                               [cfg] { return cfg->fadeEnabled(); },
                               [cfg](bool v) { cfg->set_fadeEnabled(v); });
        addRow(ctrlCard, QStringLiteral("播放淡入淡出"),
               QStringLiteral("切歌或暂停时对音量淡入淡出，避免爆音"), fadeSw);

        auto *fadeSpin = makeSpin(ctrlCard);
        fadeSpin->setRange(0, 500);
        fadeSpin->setStep(50);
        fadeSpin->setSuffix(QStringLiteral(" ms"));
        bindSpin(fadeSpin, "fadeMs",
                 [cfg] { return cfg->fadeMs(); },
                 [cfg](int v) { cfg->set_fadeMs(v); });
        ctrlCard->body()->addWidget(new SettingsUi::Row(
            QStringLiteral("淡变时长"), QStringLiteral("淡入淡出动画持续的毫秒数"),
            fadeSpin, ctrlCard));

        auto *sleepSpin = makeSpin(ctrlCard);
        sleepSpin->setRange(1, 120);
        sleepSpin->setStep(1);
        sleepSpin->setSuffix(QStringLiteral(" 分"));
        bindSpin(sleepSpin, "sleepMinutes",
                 [cfg] { return cfg->sleepMinutes(); },
                 [cfg](int v) { cfg->set_sleepMinutes(v); });
        ctrlCard->body()->addWidget(new SettingsUi::Row(
            QStringLiteral("睡眠定时默认"), QStringLiteral("睡眠定时的默认倒计时分钟数"),
            sleepSpin, ctrlCard));

        auto *shufSpin = makeSpin(ctrlCard);
        shufSpin->setRange(0, 5);
        shufSpin->setStep(1);
        shufSpin->setSuffix(QStringLiteral(" 首"));
        bindSpin(shufSpin, "shuffleAvoid",
                 [cfg] { return cfg->shuffleAvoid(); },
                 [cfg](int v) { cfg->set_shuffleAvoid(v); });
        ctrlCard->body()->addWidget(new SettingsUi::Row(
            QStringLiteral("随机避免最近"), QStringLiteral("随机播放时避免重复最近播放的歌曲数量"),
            shufSpin, ctrlCard));

        auto *restoreSw = makeSwitch(ctrlCard);
        SettingsUi::bindSwitch(restoreSw, "autoRestoreQueue",
                               [cfg] { return cfg->autoRestoreQueue(); },
                               [cfg](bool v) { cfg->set_autoRestoreQueue(v); });
        addRow(ctrlCard, QStringLiteral("恢复上次播放列表"),
               QStringLiteral("下次启动时恢复退出前的播放列表"), restoreSw);

        auto *histSpin = makeSpin(ctrlCard);
        histSpin->setRange(20, 500);
        histSpin->setStep(20);
        histSpin->setSuffix(QStringLiteral(" 条"));
        bindSpin(histSpin, "historyLimit",
                 [cfg] { return cfg->historyLimit(); },
                 [cfg](int v) { cfg->set_historyLimit(v); });
        ctrlCard->body()->addWidget(new SettingsUi::Row(
            QStringLiteral("播放历史上限"), QStringLiteral("最多保留的播放历史条数"),
            histSpin, ctrlCard));

        auto *clearBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("清空"), ctrlCard);
        connect(clearBtn, &QWButton::clicked, ctrlCard, [pb] {
            QWDialog::confirm(QStringLiteral("清空"),
                              QStringLiteral("将清空全部播放历史，是否继续？"), [pb] {
                                  pb->clearHistory();
                                  QWTip::show(QStringLiteral("已清空播放历史"), 1);
                              }, QStringLiteral("清空"), true);
        });
        auto *row = new SettingsUi::Row(QStringLiteral("清空播放历史"),
                                        QStringLiteral("清空全部播放历史记录"), clearBtn, ctrlCard);
        row->setNoLine(true);
        ctrlCard->body()->addWidget(row);
    }
    col->addWidget(ctrlCard);

    col->addStretch(1);
    return content;
}

// ================================================================ 音频

QWidget *SettingsPage::buildAudioPage()
{
    Playback *pb = Playback::create(nullptr, nullptr);
    AudioEngine *ae = pb->player();

    auto *content = new QWidget(this);
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(QWPage::kSettings);
    col->setSpacing(12);
    col->addWidget(SettingsUi::pageTitle(QStringLiteral("音频"), content));

    // —— 均衡器（AudioEngine 直绑；eqChanged 统一回显）——
    col->addWidget(SettingsUi::heading(QStringLiteral("均衡器"), content));
    auto *eqCard = new SettingsUi::Card(content);
    QSlider *preampSlider = nullptr;
    {
        auto *eqSw = makeSwitch(eqCard);
        eqSw->setChecked(ae->eqEnabled());
        connect(eqSw, &QWSwitch::toggled, eqCard, [ae](bool v) { ae->setEqEnabled(v); });
        connect(ae, &AudioEngine::eqChanged, eqCard, [ae, eqSw] {
            const QSignalBlocker b(eqSw);
            eqSw->setChecked(ae->eqEnabled());
        });
        addRow(eqCard, QStringLiteral("启用均衡器"),
               QStringLiteral("10 段均衡器（对全部输出生效）"), eqSw);

        QSlider *dummy = nullptr;
        auto *preampRow = makeSliderRow(-24, 24, 2, QStringLiteral(" dB"), &dummy, eqCard);
        preampSlider = dummy;
        auto *preampWidget = new SettingsUi::Row(QStringLiteral("前置放大"),
                                                 QStringLiteral("均衡链路总增益补偿（0.5 dB 步进，值×2 映射）"),
                                                 preampRow, eqCard);
        eqCard->body()->addWidget(preampWidget);
        // 段滑杆延迟首建 + eqChanged 统一回显（init-capture 列表存于连接对象，
        // 跨信号调用持久，避免重复建行）
        connect(ae, &AudioEngine::eqChanged, content,
                [ae, preampSlider, preampWidget, eqCard,
                 bandSliders = QList<QSlider *> {}]() mutable {
                    const QVariantList gains = ae->eqGains();
                    if (bandSliders.isEmpty()) {
                        QVBoxLayout *body = eqCard->body();
                        const int insertAt = body->indexOf(preampWidget) + 1;
                        const QStringList labels = ae->eqBandLabels();
                        for (int i = 0; i < labels.size(); ++i) {
                            QSlider *slider = nullptr;
                            auto *wrap = makeSliderRow(-12, 12, 1, QStringLiteral(" dB"), &slider, eqCard);
                            bandSliders.append(slider);
                            auto *row = new SettingsUi::Row(labels.at(i),
                                                            QStringLiteral("第 %1 段增益").arg(i + 1),
                                                            wrap, eqCard);
                            row->setNoLine(i == labels.size() - 1);
                            body->insertWidget(insertAt + i, row);
                            const int band = i;
                            connect(slider, &QSlider::valueChanged, eqCard, [ae, band](int v) {
                                ae->setEqBand(band, v);
                            });
                        }
                    }
                    const QSignalBlocker b1(preampSlider);
                    preampSlider->setValue(int(ae->preampDb() * 2));
                    for (int i = 0; i < bandSliders.size() && i < gains.size(); ++i) {
                        const QSignalBlocker b(bandSliders.at(i));
                        bandSliders.at(i)->setValue(int(gains.at(i).toDouble()));
                    }
                });
        // 首次同步（建段滑杆 + 回显当前值）
        emit ae->eqChanged();
        connect(preampSlider, &QSlider::valueChanged, content, [ae](int v) {
            ae->setPreampDb(v / 2.0);
        });
        auto *autoHeadSw = makeSwitch(eqCard);
        autoHeadSw->setChecked(ae->autoHeadroom());
        connect(autoHeadSw, &QWSwitch::toggled, eqCard, [ae](bool v) { ae->setAutoHeadroom(v); });
        connect(ae, &AudioEngine::eqChanged, eqCard, [ae, autoHeadSw] {
            const QSignalBlocker b(autoHeadSw);
            autoHeadSw->setChecked(ae->autoHeadroom());
        });
        addRow(eqCard, QStringLiteral("自动余量"),
               QStringLiteral("按均衡增益自动补偿总音量，避免削波"), autoHeadSw, true);
    }
    col->addWidget(eqCard);

    // —— 声道工具 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("声道工具"), content));
    auto *chCard = new SettingsUi::Card(content);
    {
        QSlider *balSlider = nullptr;
        auto *balRow = makeSliderRow(-10, 10, 1, QString(), &balSlider, chCard);
        connect(balSlider, &QSlider::valueChanged, chCard, [ae](int v) {
            ae->setBalance(v / 10.0);
        });
        chCard->body()->addWidget(new SettingsUi::Row(
            QStringLiteral("平衡"), QStringLiteral("左右声道偏移（0.1 步进）"), balRow, chCard));

        auto *monoSw = makeSwitch(chCard);
        monoSw->setChecked(ae->mono());
        connect(monoSw, &QWSwitch::toggled, chCard, [ae](bool v) { ae->setMono(v); });
        connect(ae, &AudioEngine::eqChanged, chCard, [ae, monoSw] {
            const QSignalBlocker b(monoSw);
            monoSw->setChecked(ae->mono());
        });
        addRow(chCard, QStringLiteral("单声道"), QStringLiteral("左右声道合并输出"), monoSw);

        QSlider *widthSlider = nullptr;
        auto *widthRow = makeSliderRow(0, 20, 1, QString(), &widthSlider, chCard);
        widthSlider->setValue(int(ae->stereoWidth() * 10));
        connect(widthSlider, &QSlider::valueChanged, chCard, [ae](int v) {
            ae->setStereoWidth(v / 10.0);
        });
        connect(ae, &AudioEngine::eqChanged, chCard, [ae, widthSlider] {
            const QSignalBlocker b(widthSlider);
            widthSlider->setValue(int(ae->stereoWidth() * 10));
        });
        chCard->body()->addWidget(new SettingsUi::Row(
            QStringLiteral("立体声宽度"), QStringLiteral("0=单声道、1=原始、2=扩展"), widthRow, chCard));

        auto *swapSw = makeSwitch(chCard);
        swapSw->setChecked(ae->swapChannels());
        connect(swapSw, &QWSwitch::toggled, chCard, [ae](bool v) { ae->setSwapChannels(v); });
        connect(ae, &AudioEngine::eqChanged, chCard, [ae, swapSw] {
            const QSignalBlocker b(swapSw);
            swapSw->setChecked(ae->swapChannels());
        });
        addRow(chCard, QStringLiteral("声道交换"), QStringLiteral("交换左右声道输出"), swapSw);
    }
    col->addWidget(chCard);

    // —— ReplayGain 与限幅器 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("响度与限幅"), content));
    auto *rgCard = new SettingsUi::Card(content);
    {
        auto *rgCb = makeCombo({ QStringLiteral("关闭"), QStringLiteral("按曲目"),
                                 QStringLiteral("按专辑") }, rgCard);
        rgCb->setCurrentIndex(qBound(0, ae->replayGainMode(), 2));
        connect(rgCb, &QComboBox::activated, rgCard, [ae](int i) {
            ae->setReplayGainMode(i);
        });
        connect(ae, &AudioEngine::eqChanged, rgCard, [ae, rgCb] {
            const QSignalBlocker b(rgCb);
            rgCb->setCurrentIndex(qBound(0, ae->replayGainMode(), 2));
        });
        addRow(rgCard, QStringLiteral("ReplayGain"),
               QStringLiteral("按标签响度归一化播放音量"), rgCb);

        QSlider *rgPreSlider = nullptr;
        auto *rgPreRow = makeSliderRow(-24, 24, 2, QStringLiteral(" dB"), &rgPreSlider, rgCard);
        rgPreSlider->setValue(int(ae->replayGainPreampDb() * 2));
        connect(rgPreSlider, &QSlider::valueChanged, rgCard, [ae](int v) {
            ae->setReplayGainPreampDb(v / 2.0);
        });
        connect(ae, &AudioEngine::eqChanged, rgCard, [ae, rgPreSlider] {
            const QSignalBlocker b(rgPreSlider);
            rgPreSlider->setValue(int(ae->replayGainPreampDb() * 2));
        });
        rgCard->body()->addWidget(new SettingsUi::Row(
            QStringLiteral("RG 前置放大"), QStringLiteral("ReplayGain 增益补偿"), rgPreRow, rgCard));

        auto *clipSw = makeSwitch(rgCard);
        clipSw->setChecked(ae->replayGainPreventClip());
        connect(clipSw, &QWSwitch::toggled, rgCard, [ae](bool v) { ae->setReplayGainPreventClip(v); });
        connect(ae, &AudioEngine::eqChanged, rgCard, [ae, clipSw] {
            const QSignalBlocker b(clipSw);
            clipSw->setChecked(ae->replayGainPreventClip());
        });
        addRow(rgCard, QStringLiteral("防削波"), QStringLiteral("ReplayGain 应用时防止样本削波"), clipSw);

        auto *limSw = makeSwitch(rgCard);
        limSw->setChecked(ae->limiterEnabled());
        connect(limSw, &QWSwitch::toggled, rgCard, [ae](bool v) { ae->setLimiterEnabled(v); });
        connect(ae, &AudioEngine::limiterChanged, rgCard, [ae, limSw] {
            const QSignalBlocker b(limSw);
            limSw->setChecked(ae->limiterEnabled());
        });
        addRow(rgCard, QStringLiteral("限幅器"),
               QStringLiteral("压限输出峰值，防止爆音"), limSw);

        QSlider *thrSlider = nullptr;
        auto *thrRow = makeSliderRow(-24, 0, 1, QStringLiteral(" dB"), &thrSlider, rgCard);
        thrSlider->setValue(int(ae->limiterThresholdDb()));
        connect(thrSlider, &QSlider::valueChanged, rgCard, [ae](int v) {
            ae->setLimiterThresholdDb(v);
        });
        connect(ae, &AudioEngine::limiterChanged, rgCard, [ae, thrSlider] {
            const QSignalBlocker b(thrSlider);
            thrSlider->setValue(int(ae->limiterThresholdDb()));
        });
        auto *row = new SettingsUi::Row(QStringLiteral("限幅阈值"),
                                        QStringLiteral("限幅器启动的电平阈值"), thrRow, rgCard);
        row->setNoLine(true);
        rgCard->body()->addWidget(row);
    }
    col->addWidget(rgCard);

    col->addStretch(1);
    return content;
}

// ================================================================ 关于

QWidget *SettingsPage::buildAboutPage()
{
    auto *content = new QWidget(this);
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(QWPage::kSettings);
    col->setSpacing(12);
    col->addWidget(SettingsUi::pageTitle(QStringLiteral("关于应用"), content));

    auto *verCard = new SettingsUi::Card(content);
    {
        auto *row = new QWidget(verCard);
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(14, 14, 14, 14);
        h->setSpacing(16);
        auto *icon = new QLabel(row);
        icon->setPixmap(QIcon(QStringLiteral(":/WanMusic/resources/icon.png"))
                            .pixmap(64, 64));
        icon->setFixedSize(64, 64);
        h->addWidget(icon);
        auto *textCol = new QVBoxLayout;
        textCol->setSpacing(4);
        auto *name = new QLabel(QStringLiteral("WanMusic  ") + QStringLiteral(WANMUSIC_VERSION), row);
        SettingsUi::bindThemeStyle(name, QWTheme::Role::Ink,
                                   QStringLiteral("color: %1; font-size: 17px; font-weight: 700;"));
        auto *desc = new QLabel(QStringLiteral("播放本地和 WebDAV 音乐，在插件中心添加在线平台与歌词界面。"), row);
        desc->setWordWrap(true);
        SettingsUi::bindThemeStyle(desc, QWTheme::Role::Ink2,
                                   QStringLiteral("color: %1; font-size: 12px;"));
        textCol->addWidget(name);
        textCol->addWidget(desc);
        h->addLayout(textCol, 1);
        verCard->body()->addWidget(row);
        verCard->body()->itemAt(0)->widget()->setMinimumHeight(90);
    }
    col->addWidget(verCard);

    col->addWidget(SettingsUi::heading(QStringLiteral("应用信息"), content));
    auto *infoCard = new SettingsUi::Card(content);
    {
        auto *qtLabel = new QLabel(qVersion(), infoCard);
        SettingsUi::bindThemeStyle(qtLabel, QWTheme::Role::Ink,
                                   QStringLiteral("color: %1; font-size: 12px;"));
        addRow(infoCard, QStringLiteral("Qt 版本"), QStringLiteral("应用运行框架"), qtLabel);

        auto *licBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("Apache License 2.0"), infoCard);
        connect(licBtn, &QWButton::clicked, infoCard, [] {
            QWDialog::info(QStringLiteral("开源许可与致谢"),
                           QStringLiteral("WanMusic 的主许可为 Apache License 2.0，全文见 LICENSE。\n\n"
                                          "致谢\n"
                                          "本应用包含来自 QueMusic 的代码。\n"
                                          "Copyright (c) 2025-2026 QueMusic Contributors\n\n"
                                          "上游声明见 NOTICE。第三方代码和资源适用各自的许可，详情见 "
                                          "THIRD_PARTY_NOTICES.md。"));
        });
        auto *row = new SettingsUi::Row(QStringLiteral("开源许可"),
                                        QStringLiteral("查看项目许可、上游声明和第三方组件信息"), licBtn, infoCard);
        row->setNoLine(true);
        infoCard->body()->addWidget(row);
    }
    col->addWidget(infoCard);

    auto *foot = new QLabel(QStringLiteral("© 2026 WanMusic Contributors"), content);
    foot->setWordWrap(true);
    SettingsUi::bindThemeStyle(foot, QWTheme::Role::Ink2,
                               QStringLiteral("color: %1; font-size: 11px;"));
    col->addWidget(foot);

    col->addStretch(1);
    return content;
}

// ================================================================ Debug

QWidget *SettingsPage::buildDebugPage()
{
    Config *cfg = Config::instance();
    LogManager *log = LogManager::create(nullptr, nullptr);

    auto *content = new QWidget(this);
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(QWPage::kSettings);
    col->setSpacing(12);
    col->addWidget(SettingsUi::pageTitle(QStringLiteral("DeBug"), content));

    auto *warn = new QLabel(QStringLiteral("本页设置仅供调试，可能会出现崩溃甚至软件失效，如要恢复请到软件配置目录删除"), content);
    warn->setWordWrap(true);
    SettingsUi::bindThemeStyle(warn, QWTheme::Role::Warn,
                               QStringLiteral("color: %1; font-size: 12px;"));
    col->addWidget(warn);

    // —— 渲染 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("渲染"), content));
    auto *renderCard = new SettingsUi::Card(content);
    {
        auto *sysBarSw = makeSwitch(renderCard);
        SettingsUi::bindSwitch(sysBarSw, "noWindowKit",
                               [cfg] { return cfg->noWindowKit(); },
                               [cfg](bool v) {
                                   cfg->set_noWindowKit(v);
                                   QWDialog::info(QStringLiteral("提示"), QStringLiteral("重启本应用以生效更改。"));
                               });
        addRow(renderCard, QStringLiteral("使用系统标题栏"),
               QStringLiteral("改用系统原生标题栏，关闭无边框窗口效果"), sysBarSw);

        auto *timerSw = makeSwitch(renderCard);
        SettingsUi::bindSwitch(timerSw, "timerAnimator",
                               [cfg] { return cfg->timerAnimator(); },
                               [cfg](bool v) {
                                   cfg->set_timerAnimator(v);
                                   QWDialog::info(QStringLiteral("提示"), QStringLiteral("重启本应用以完全生效更改。"));
                               });
        addRow(renderCard, QStringLiteral("Timer驱动界面"),
               QStringLiteral("用 QTimer 引擎驱动动画，代替 Vsync 垂直同步"), timerSw);

        auto *qmlSw = makeSwitch(renderCard);
        SettingsUi::bindSwitch(qmlSw, "qmlAnimator",
                               [cfg] { return cfg->qmlAnimator(); },
                               [cfg](bool v) {
                                   cfg->set_qmlAnimator(v);
                                   QWDialog::info(QStringLiteral("提示"), QStringLiteral("重启本应用以完全生效更改。"));
                               });
        addRow(renderCard, QStringLiteral("QML动画引擎"),
               QStringLiteral("选择 QML 动画的驱动方式，重启后生效"), qmlSw);

        auto *fpsSw = makeSwitch(renderCard);
        SettingsUi::bindSwitch(fpsSw, "displayFps",
                               [cfg] { return cfg->displayFps(); },
                               [cfg](bool v) { cfg->set_displayFps(v); });
        addRow(renderCard, QStringLiteral("显示渲染帧率"),
               QStringLiteral("在界面右上角显示实时帧率"), fpsSw);

        auto *dbgSw = makeSwitch(renderCard);
        SettingsUi::bindSwitch(dbgSw, "debug",
                               [cfg] { return cfg->debug(); },
                               [cfg](bool v) { cfg->set_debug(v); });
        addRow(renderCard, QStringLiteral("调试模式"),
               QStringLiteral("打开 WanMusic Console 调试窗口"), dbgSw);

        auto *dbgCtlSw = makeSwitch(renderCard);
        SettingsUi::bindSwitch(dbgCtlSw, "displayDebugControl",
                               [cfg] { return cfg->displayDebugControl(); },
                               [cfg](bool v) { cfg->set_displayDebugControl(v); });
        auto *row = new SettingsUi::Row(QStringLiteral("显示调试控件"),
                                        QStringLiteral("在界面上显示调试用途的辅助控件"), dbgCtlSw, renderCard);
        row->setNoLine(true);
        renderCard->body()->addWidget(row);
    }
    col->addWidget(renderCard);

    // —— 日志 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("日志"), content));
    auto *logCard = new SettingsUi::Card(content);
    {
        auto *logSw = makeSwitch(logCard);
        logSw->setChecked(log->enabled());
        connect(logSw, &QWSwitch::toggled, logCard, [log](bool v) { log->setEnabled(v); });
        connect(log, &LogManager::enabledChanged, logCard, [log, logSw] {
            const QSignalBlocker b(logSw);
            logSw->setChecked(log->enabled());
        });
        addRow(logCard, QStringLiteral("启用日志"),
               QStringLiteral("开启后把运行日志写入本地文件"), logSw);

        auto *lvlCb = makeCombo({ QStringLiteral("调试"), QStringLiteral("信息"),
                                  QStringLiteral("警告"), QStringLiteral("错误"),
                                  QStringLiteral("致命") }, logCard);
        SettingsUi::bindCombo(lvlCb, "logLevel",
                              [log] { return qBound(0, log->minimumLevel(), 4); },
                              [log](int i) { log->setMinimumLevel(i); });
        addRow(logCard, QStringLiteral("记录等级"),
               QStringLiteral("设置写入日志的最低等级"), lvlCb);

        auto *openBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("打开"), logCard);
        connect(openBtn, &QWButton::clicked, logCard, [log] { log->openLogFolder(); });
        auto *row = new SettingsUi::Row(QStringLiteral("打开日志目录"),
                                        QStringLiteral("在文件管理器中打开日志文件所在目录"), openBtn, logCard);
        row->setNoLine(true);
        logCard->body()->addWidget(row);
    }
    col->addWidget(logCard);

    col->addStretch(1);
    return content;
}
