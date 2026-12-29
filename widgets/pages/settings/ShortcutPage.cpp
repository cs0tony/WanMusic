// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.

#include "ShortcutPage.h"
#include "QWPage.h"

#include "../../controls/QWElidedLabel.h"
#include "../../controls/QWTheme.h"
#include "../../controls/QWOverlayScrollBar.h"
#include "../../controls/QWWidgets.h"
#include "../../controls/QWDialogs.h"
#include "../../Config.h"
#include "../../AppSettings.h"
#include "../../AppShortcuts.h"
#include "RecordingKeyCapture.h"

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QPainter>
#include <QPropertyAnimation>
#include <QScrollArea>
#include <QScopeGuard>
#include <QVBoxLayout>

namespace {
using AppShortcuts::ActionDef;
using AppShortcuts::kAppActions;

// 系统快捷键的动作 ID 和默认键位由后端提供，这里只负责显示名称。
QString osDescOf(const QString &id)
{
    static const QHash<QString, QString> kOsDesc = {
        { QStringLiteral("play"), QStringLiteral("播放/暂停") },
        { QStringLiteral("back"), QStringLiteral("上一首") },
        { QStringLiteral("forward"), QStringLiteral("下一首") },
        { QStringLiteral("volumeUp"), QStringLiteral("音量增大") },
        { QStringLiteral("volumeDown"), QStringLiteral("音量减小") },
        { QStringLiteral("seekBack"), QStringLiteral("快退") },
        { QStringLiteral("seekForward"), QStringLiteral("快进") },
        { QStringLiteral("mute"), QStringLiteral("静音切换") },
        { QStringLiteral("abLoop"), QStringLiteral("A-B 片段循环") },
        { QStringLiteral("favorite"), QStringLiteral("收藏当前曲目") },
        { QStringLiteral("mainWindow"), QStringLiteral("主窗口显隐") },
    };
    return kOsDesc.value(id, id);
}

QString appDescOf(const QString &id)
{
    const int n = int(sizeof(kAppActions) / sizeof(kAppActions[0]));
    for (int i = 0; i < n; ++i)
        if (id == QLatin1String(kAppActions[i].id))
            return QString::fromUtf8(kAppActions[i].desc);
    return id;
}

QString appDefaultOf(const QString &id)
{
    const int n = int(sizeof(kAppActions) / sizeof(kAppActions[0]));
    for (int i = 0; i < n; ++i)
        if (id == QLatin1String(kAppActions[i].id))
            return QString::fromLatin1(kAppActions[i].def);
    return QString();
}

// 应用内和系统全局键共用 PortableText。仅显示时转为当前键盘上的名称，
// macOS 的 Qt Ctrl / Meta 与 MacHotkeyBackend 一致，分别对应 ⌘ / ⌃。
QString displayKey(const QString &portable)
{
#ifdef Q_OS_MACOS
    // 播放列表默认键是单独的修饰键，不构成 QKeySequence。
    if (portable == QLatin1String("Alt"))
        return QStringLiteral("⌥ Option");
    const auto key = QKeySequence::fromString(portable, QKeySequence::PortableText);
    const auto native = key.toString(QKeySequence::NativeText);
    return native.isEmpty() ? portable : native;
#else
    QString text = portable;
#ifdef Q_OS_WIN
    return text.replace(QStringLiteral("Meta+"), QStringLiteral("Win+"));
#else
    return text.replace(QStringLiteral("Meta+"), QStringLiteral("Super+"));
#endif
#endif
}

QString globalKeyHint()
{
#ifdef Q_OS_MACOS
    return QStringLiteral("请配合 ⌘、⌥ 或 ⌃，也可单按 F1–F12");
#elif defined(Q_OS_WIN)
    return QStringLiteral("请配合 Ctrl、Alt 或 Win，也可单按 F1–F12");
#else
    // X11 后端不注册没有修饰键的裸键。
    return QStringLiteral("请配合 Ctrl、Alt 或 Super");
#endif
}

// 录制横幅固定在页面视口顶部，不随列表滚动。
class RecordingBanner final : public QWidget
{
public:
    explicit RecordingBanner(QWidget *parent)
        : QWidget(parent)
    {
        setFocusPolicy(Qt::StrongFocus);
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event);
        QPainter p(this);
        const QWTheme *theme = QWTheme::instance();
        QWTheme::drawRoundedFrame(&p, QRectF(rect()), 16,
                                  theme->color(QWTheme::Role::BubbleBg),
                                  theme->color(QWTheme::Role::BubbleBorder), 1.0);
    }
};
} // namespace

ShortcutPage::ShortcutPage(QWidget *parent)
    : QWidget(parent)
{
    Config *cfg = Config::instance();
    auto *content = new QWidget(this);
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(QWPage::kSettings);
    col->setSpacing(12);

    col->addWidget(SettingsUi::pageTitle(QStringLiteral("快捷键"), content));

    // —— 应用快捷键 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("应用快捷键"), content));
    {
        auto *card = new SettingsUi::Card(content);
        auto *sw = new QWSwitch(card);
        SettingsUi::bindSwitch(sw, "openShortCut",
                               [cfg] { return cfg->openShortCut(); },
                               [cfg](bool v) { cfg->set_openShortCut(v); });
#ifdef Q_OS_MACOS
        const auto tip = QStringLiteral("⌘ Command　⌥ Option　⌃ Control　⇧ Shift");
#else
        const auto tip = QStringLiteral("开启后在本应用程序用快捷键控制播放");
#endif
        SettingsUi::addRow(card, QStringLiteral("启用应用快捷键"), tip, sw, true);
        col->addWidget(card);
    }

    col->addWidget(SettingsUi::heading(QStringLiteral("快捷键列表"), content));
    {
        auto *card = new SettingsUi::Card(content);
        const int n = int(sizeof(kAppActions) / sizeof(kAppActions[0]));
        for (int i = 0; i < n; ++i) {
            const ActionDef &def = kAppActions[i];
            const QString id = QString::fromLatin1(def.id);
            const QString defKey = QString::fromLatin1(def.def);

            auto *keyLabel = new QWElidedLabel(card);
            SettingsUi::bindThemeStyle(keyLabel, QWTheme::Role::Ink, QStringLiteral("color: %1;"));
            keyLabel->setFixedWidth(110);

            // 每个动作独立控制是否启用。
            auto *enableSw = new QWSwitch(card);
            const QString prop = AppShortcuts::enableFlag(id);
            enableSw->setChecked(AppSettings::value(QStringLiteral("ShortCuts"), prop, true).toBool());
            connect(enableSw, &QWSwitch::toggled, card, [prop](bool on) {
                AppSettings::setValue(QStringLiteral("ShortCuts"), prop, on);
                AppSettings::sync();
            });

            auto *setBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("设置"), card);
            connect(setBtn, &QWButton::clicked, card, [this, id] { startRecording(id, false); });

            // 恢复默认键位。
            auto *resetBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("重置"), card);
            connect(resetBtn, &QWButton::clicked, card, [this, id, defKey] {
                saveBinding(id, false, defKey, true);
            });

            auto *wrap = new QWidget(card);
            auto *h = new QHBoxLayout(wrap);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(8);
            h->addWidget(keyLabel);
            h->addWidget(enableSw);
            h->addWidget(setBtn);
            h->addWidget(resetBtn);
            auto *row = new SettingsUi::Row(QString::fromUtf8(def.desc),
                                            QStringLiteral("默认键位：") + displayKey(defKey), wrap, card);
            row->setNoLine(i == n - 1);
            card->body()->addWidget(row);
            m_appRows.append({ id, keyLabel });
            refreshAppRow(id);
        }
        col->addWidget(card);
    }

    // —— 系统全局快捷键 ——
    col->addWidget(SettingsUi::heading(QStringLiteral("系统全局快捷键"), content));
    SettingsUi::Card *osCard = new SettingsUi::Card(content);
    col->addWidget(osCard);
    {
        auto *masterSw = new QWSwitch(osCard);
        masterSw->setObjectName(QStringLiteral("systemShortcutMaster"));
        SettingsUi::bindSwitch(masterSw, "openOsHotkey",
                               [cfg] { return cfg->openOsHotkey(); },
                               [cfg](bool v) { cfg->set_openOsHotkey(v); });
        const QString hint = QStringLiteral("开启后，切换到其他应用也能控制播放");
        auto *masterRow = new SettingsUi::Row(QStringLiteral("启用系统全局快捷键"), hint, masterSw, osCard);
        osCard->body()->addWidget(masterRow);
        const auto syncBackend = [this, masterRow, cfg, hint] {
            const auto status = cfg->osHotkeyStatus();
            const bool unsupported = status.contains("backend") && status.value("backend").toString().isEmpty();
#ifdef Q_OS_LINUX
            const auto unavailable = QStringLiteral("当前环境不支持系统全局快捷键，请在 X11 下使用。系统媒体键不受影响。");
#else
            const auto unavailable = QStringLiteral("当前环境不支持系统全局快捷键。系统媒体键不受影响。");
#endif
            masterRow->setTip(unsupported ? unavailable : hint);
            refreshOsRows();
        };
        connect(cfg, &Config::osHotkeyStatusChanged, osCard, syncBackend);

        // 动作行：id/默认键位取自 Config::osHotkeyActions()（C++ 单一事实源）
        const QVariantList defs = cfg->osHotkeyActions();
        for (int i = 0; i < defs.size(); ++i) {
            const QVariantMap def = defs.at(i).toMap();
            const QString id = def.value(QStringLiteral("id")).toString();
            const QString defKey = def.value(QStringLiteral("defaultKey")).toString();

            auto *keyLabel = new QWElidedLabel(QStringLiteral("未设置"), osCard);
            SettingsUi::bindThemeStyle(keyLabel, QWTheme::Role::Ink, QStringLiteral("color: %1;"));
            keyLabel->setFixedWidth(110);
            auto syncKey = [this, id, keyLabel] {
                const QString key = osBinding(id).value(QStringLiteral("key")).toString();
                keyLabel->setText(key.isEmpty() ? QStringLiteral("未设置") : displayKey(key));
            };
            syncKey();

            // 注册状态由宿主同步回来："failed" 表示 OS 注册被拒（键被其他程序占用）
            auto *statusLabel = SettingsUi::themedLabel(
                QStringLiteral("未能启用，请换一个组合键"), QWTheme::Role::Danger,
                QStringLiteral("color: %1; font-size: 12px;"), osCard);
            statusLabel->setFixedWidth(110);
            statusLabel->setWordWrap(true);
            statusLabel->hide();

            auto *enableSw = new QWSwitch(osCard);
            enableSw->setToolTip(QStringLiteral("该全局键是否生效"));
            enableSw->setChecked(osBinding(id).value(QStringLiteral("enabled")).toBool());
            connect(enableSw, &QWSwitch::toggled, osCard, [this, id](bool on) {
                writeOsBinding(id, { { QStringLiteral("enabled"), on } });
            });

            auto *setBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("设置"), osCard);
            connect(setBtn, &QWButton::clicked, osCard, [this, id] { startRecording(id, true); });

            auto *resetBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("重置"), osCard);
            connect(resetBtn, &QWButton::clicked, osCard, [this, id] {
                saveBinding(id, true, osDefaultKey(id), true);
            });

            // JSON 远端回显（set_osHotkeys 广播 → 合并缺省后重显）
            connect(cfg, &Config::optionChanged, osCard,
                    [this, id, syncKey, enableSw](const QString &k) {
                        if (k != QLatin1String("osHotkeys"))
                            return;
                        syncKey();
                        const QSignalBlocker b(enableSw);
                        enableSw->setChecked(osBinding(id).value(QStringLiteral("enabled")).toBool());
                    });

            auto *wrap = new QWidget(osCard);
            auto *h = new QHBoxLayout(wrap);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(8);
            h->addWidget(keyLabel);
            h->addWidget(statusLabel);
            h->addWidget(enableSw);
            h->addWidget(setBtn);
            h->addWidget(resetBtn);
            const QString baseTip = defKey.isEmpty()
                                        ? QStringLiteral("默认未设置，由用户自行录制")
                                        : QStringLiteral("默认键位：%1").arg(displayKey(defKey));
            auto *row = new SettingsUi::Row(osDescOf(id), baseTip, wrap, osCard);
            row->setNoLine(i == defs.size() - 1);
            osCard->body()->addWidget(row);
            m_osRows.append({ id, keyLabel, statusLabel });
        }
        syncBackend();
    }

    col->addStretch(1);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(scroll);
    scroll->setWidget(content);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll);

    m_banner = new RecordingBanner(this);
    m_banner->setObjectName(QStringLiteral("recordingBanner"));
    m_banner->setFixedHeight(56);
    m_banner->hide();
    auto *bannerLayout = new QHBoxLayout(m_banner);
    bannerLayout->setContentsMargins(16, 8, 16, 8);
    bannerLayout->setSpacing(8);
    auto *cancelBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("取消[Esc]"), m_banner);
    connect(cancelBtn, &QWButton::clicked, this, [this] { stopRecording(false); });
    m_bannerLabel = SettingsUi::themedLabel(QString(), QWTheme::Role::BubbleInk,
                                            QStringLiteral("color: %1;"), m_banner);
    m_bannerLabel->setWordWrap(true);
    bannerLayout->addWidget(cancelBtn, 0, Qt::AlignVCenter);
    bannerLayout->addWidget(m_bannerLabel, 1, Qt::AlignVCenter);

    // 在提示下方短距离滑入/滑出，动画中也不遮住「取消」。
    m_bannerSlide = new QPropertyAnimation(m_banner, "pos", this);
    m_bannerSlide->setDuration(240);
    m_bannerSlide->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_bannerSlide, &QPropertyAnimation::finished, this, [this] {
        if (!m_isRecording)
            m_banner->hide();
    });

    // 原生捕获结果仅用于系统快捷键，归一化后交给同一录制流程。
    connect(RecordingKeyCapture::instance(), &RecordingKeyCapture::captured, this,
            [this](int modifiers, int key) {
                if (!m_isRecording || m_recordingLevel != QLatin1String("os"))
                    return;
                const QString seq = modifiersAndKeyToSequence(
                    Qt::KeyboardModifiers(modifiers), key);
                if (seq.isEmpty())
                    return;
                stopRecording(true, seq);
            });
}

ShortcutPage::~ShortcutPage()
{
    // 页面若在录制中销毁，仍要恢复两个快捷键开关并卸载原生过滤器。
    if (m_isRecording) {
        Config *cfg = Config::instance();
        cfg->set_openShortCut(m_oldShortCut);
        cfg->set_openOsHotkey(m_oldOsHotkey);
        if (m_recordingLevel == QLatin1String("os"))
            RecordingKeyCapture::instance()->endCapture();
    }
}

void ShortcutPage::startRecording(const QString &action, bool osLevel)
{
    if (m_isRecording)
        return;
    Config *cfg = Config::instance();
    m_pendingAction.clear();
    m_recordingAction = action;
    m_recordingLevel = osLevel ? QStringLiteral("os") : QStringLiteral("app");
    m_isRecording = true;
    m_oldShortCut = cfg->openShortCut();
    m_oldOsHotkey = cfg->openOsHotkey();
    cfg->set_openShortCut(false);   // 录制期间屏蔽应用内快捷键（兼容旧逻辑）
    cfg->set_openOsHotkey(false);   // 同时注销系统全局注册，防止录制键触发动作
    // 通过应用级事件过滤器优先接收录制按键。
    qApp->installEventFilter(this);
    m_bannerLabel->setText(osLevel
        ? QStringLiteral("设置「%1」全局快捷键\n%2").arg(actionDesc(action), globalKeyHint())
        : QStringLiteral("请按下「%1」的新快捷键").arg(actionDesc(action)));
    m_bannerSlide->stop();
    positionBanner();
    const QPoint target = m_banner->pos();
    m_banner->move(target - QPoint(0, 8));
    m_banner->show();
    m_banner->raise();
    m_bannerSlide->setStartValue(m_banner->pos());
    m_bannerSlide->setEndValue(target);
    m_bannerSlide->start();
    m_banner->setFocus(Qt::ActiveWindowFocusReason);
    if (osLevel)
        RecordingKeyCapture::instance()->beginCapture();
    QWTip::show(QStringLiteral("按下新的快捷键... (按 Esc 取消)"), 0);
}

void ShortcutPage::stopRecording(bool success, const QString &sequence)
{
    const bool osLevel = m_recordingLevel == QLatin1String("os");
    const QString action = m_recordingAction;
    m_isRecording = false;
    Config *cfg = Config::instance();
    // 写入新键后再恢复开关，避免短暂重新注册旧键。取消和校验失败也走同一路径。
    const auto restore = qScopeGuard([this, cfg] {
        cfg->set_openShortCut(m_oldShortCut);
        cfg->set_openOsHotkey(m_oldOsHotkey);
    });
    m_recordingAction.clear();
    m_recordingLevel = QStringLiteral("app");
    qApp->removeEventFilter(this);
    m_banner->clearFocus();
    m_bannerSlide->stop();
    m_bannerSlide->setStartValue(m_banner->pos());
    m_bannerSlide->setEndValue(m_banner->pos() + QPoint(0, 8));
    m_bannerSlide->start();
    // 原生捕获只用于系统快捷键，结束操作可重复调用。
    if (osLevel)
        RecordingKeyCapture::instance()->endCapture();
    if (!success || sequence.isEmpty()) {
        if (isVisible())
            QWTip::show(QStringLiteral("已取消"), 0);
        return;
    }
    saveBinding(action, osLevel, sequence, false);
}

void ShortcutPage::saveBinding(const QString &action, bool osLevel, const QString &sequence, bool reset)
{
    if (osLevel && !sequence.isEmpty() && !isOsSequenceValid(sequence)) {
        QWTip::show(globalKeyHint(), 0);
        return;
    }
    const QString conflict = bindingConflict(sequence, action);
    if (!conflict.isEmpty()) {
        QWTip::show(QStringLiteral("%1 与%2冲突，请换一个组合键").arg(displayKey(sequence), conflict), 0);
        return;
    }
    auto *cfg = Config::instance();
    const auto saved = (reset ? QStringLiteral("已恢复默认快捷键 ") : QStringLiteral("已保存快捷键 "))
                       + displayKey(sequence);
    if (!osLevel) {
        AppSettings::setValue(QStringLiteral("ShortCuts"), action, sequence);
        AppSettings::sync();
        refreshAppRow(action);
        const bool enabled = (reset ? cfg->openShortCut() : m_oldShortCut)
            && AppSettings::value(QStringLiteral("ShortCuts"), AppShortcuts::enableFlag(action), true).toBool();
        QWTip::show(enabled ? saved : saved + QStringLiteral("，当前未启用"), enabled ? 1 : 0);
        return;
    }
    m_pendingAction.clear();
    writeOsBinding(action, { { QStringLiteral("key"), sequence } });
    if (sequence.isEmpty()) {
        QWTip::show(QStringLiteral("已清除全局快捷键"), 1);
    } else if (!(reset ? cfg->openOsHotkey() : m_oldOsHotkey)) {
        QWTip::show(saved + QStringLiteral("，系统全局快捷键未开启"), 0);
    } else if (!osBinding(action).value("enabled").toBool()) {
        QWTip::show(saved + QStringLiteral("，该快捷键未启用"), 0);
    } else {
        // 先告知已保存，收到该组合的系统注册结果后再反馈是否真正启用。
        m_pendingAction = action;
        m_pendingKey = sequence;
        QWTip::show(saved, 0);
        refreshOsRows();
    }
}

void ShortcutPage::hideEvent(QHideEvent *event)
{
    if (m_isRecording)
        stopRecording(false);
    m_pendingAction.clear();
    QWidget::hideEvent(event);
}

void ShortcutPage::handleRecordingKey(int key, Qt::KeyboardModifiers modifiers)
{
    if (!m_isRecording)
        return;
    // Esc 取消录制。
    if (key == Qt::Key_Escape) {
        stopRecording(false);
        return;
    }
    const QString seq = modifiersAndKeyToSequence(modifiers, key);
    if (!seq.isEmpty())
        stopRecording(true, seq);
    // 无效键（如单独的修饰键）不处理，等待有效组合
}

bool ShortcutPage::eventFilter(QObject *watched, QEvent *event)
{
    Q_UNUSED(watched);
    // 录制期间拦截 KeyPress 和 ShortcutOverride，避免其他控件提前消费事件。
    if (m_isRecording) {
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        if (event->type() == QEvent::KeyPress) {
            auto *ke = static_cast<QKeyEvent *>(event);
            if (!ke->isAutoRepeat())
                handleRecordingKey(ke->key(), ke->modifiers());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ShortcutPage::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    positionBanner();
}

void ShortcutPage::positionBanner()
{
    if (!m_banner)
        return;
    const int w = qBound(1, width() - 48, 560);
    m_banner->setFixedSize(w, qMax(56, m_banner->layout()->heightForWidth(w)));
    // 横幅在设置页坐标中，轻提示在主窗坐标中。
    const int belowTip = QWTip::kTop + QWTip::kHeight + 12 - mapTo(window(), QPoint()).y();
    const int y = qBound(0, belowTip, qMax(0, height() - m_banner->height()));
    if (m_isRecording && m_bannerSlide->state() == QAbstractAnimation::Running)
        m_bannerSlide->stop();
    m_banner->move((width() - w) / 2, y);
}

// —— 持久化键名（PortableText）——

QString ShortcutPage::modifiersAndKeyToSequence(Qt::KeyboardModifiers modifiers, int key) const
{
    if (key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Shift
        || key == Qt::Key_Meta || key == Qt::Key_unknown || key <= 0)
        return {};
    // macOS 的方向键也带 KeypadModifier。保留实际的四个修饰键和 Qt 主键，
    // Return / Enter、PgUp / PgDown 等均由 Qt 按同一格式写入和解析。
    const auto mods = modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    const auto combo = QKeyCombination(mods, static_cast<Qt::Key>(key));
    const auto sequence = QKeySequence(combo).toString(QKeySequence::PortableText);
    return QKeySequence::fromString(sequence, QKeySequence::PortableText) == QKeySequence(combo)
        ? sequence : QString();
}

QString ShortcutPage::actionDesc(const QString &id) const
{
    const QString app = appDescOf(id);
    if (app != id)
        return app;
    return osDescOf(id);
}

// —— 行回显 ——

void ShortcutPage::refreshAppRow(const QString &id)
{
    for (const AppRow &row : std::as_const(m_appRows)) {
        if (row.id != id)
            continue;
        // 应用快捷键为空时回退到默认值。
        const QString current = AppSettings::value(QStringLiteral("ShortCuts"), id,
                                                   appDefaultOf(id)).toString();
        row.keyLabel->setText(displayKey(current.isEmpty() ? appDefaultOf(id) : current));
    }
}

void ShortcutPage::refreshOsRows()
{
    const auto status = Config::instance()->osHotkeyStatus();
    const auto actions = status.value("actions").toMap();
    for (const OsRow &row : std::as_const(m_osRows))
        row.statusLabel->setVisible(actions.value(row.id).toString() == QLatin1String("failed"));

    if (m_pendingAction.isEmpty())
        return;
    const auto state = actions.value(m_pendingAction).toString();
    if (state == "unsupported") {
        QWTip::show(QStringLiteral("已保存，当前环境不支持系统全局快捷键"), 0);
    } else if (status.value("keys").toMap().value(m_pendingAction).toString() != m_pendingKey) {
        return;
    } else if (state == "failed") {
        QWTip::show(QStringLiteral("%1 未能启用，请换一个组合键").arg(displayKey(m_pendingKey)), 2);
    } else if (state == "registered") {
        QWTip::show(QStringLiteral("已启用全局快捷键 ") + displayKey(m_pendingKey), 1);
    } else {
        return;
    }
    m_pendingAction.clear();
}

// 系统快捷键读写时合并默认值。

QVariantMap ShortcutPage::osBinding(const QString &id) const
{
    const QJsonDocument doc = QJsonDocument::fromJson(
        Config::instance()->osHotkeys().toUtf8());
    const QJsonObject entry = doc.object().value(id).toObject();
    QVariantMap merged;
    merged.insert(QStringLiteral("key"), osDefaultKey(id));
    merged.insert(QStringLiteral("enabled"), true);
    if (!entry.isEmpty()) {
        if (entry.contains(QStringLiteral("key")))
            merged.insert(QStringLiteral("key"), entry.value(QStringLiteral("key")).toString());
        if (entry.contains(QStringLiteral("enabled")))
            merged.insert(QStringLiteral("enabled"),
                          entry.value(QStringLiteral("enabled")).toBool());
    }
    return merged;
}

void ShortcutPage::writeOsBinding(const QString &id, const QVariantMap &patch)
{
    const QJsonDocument doc = QJsonDocument::fromJson(
        Config::instance()->osHotkeys().toUtf8());
    QJsonObject map = doc.object();
    QVariantMap merged = osBinding(id);
    for (auto it = patch.begin(); it != patch.end(); ++it)
        merged.insert(it.key(), it.value());
    map.insert(id, QJsonObject::fromVariantMap(merged));
    Config::instance()->set_osHotkeys(
        QString::fromUtf8(QJsonDocument(map).toJson(QJsonDocument::Compact)));
}

QString ShortcutPage::osDefaultKey(const QString &id) const
{
    const QVariantList defs = Config::instance()->osHotkeyActions();
    for (const QVariant &d : defs) {
        const QVariantMap def = d.toMap();
        if (def.value(QStringLiteral("id")).toString() == id)
            return def.value(QStringLiteral("defaultKey")).toString();
    }
    return QString();
}

// 与 GlobalShortcutManager 的修饰键和功能键范围保持一致。
bool ShortcutPage::isOsSequenceValid(const QString &sequence) const
{
    const QKeySequence parsed(sequence, QKeySequence::PortableText);
    if (parsed.isEmpty())
        return false;
    const auto combo = parsed[0];
    if (combo.keyboardModifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return true;
    const auto key = combo.key();
#ifdef Q_OS_LINUX
    if (!combo.keyboardModifiers())
        return false;
#endif
    return key >= Qt::Key_F1 && key <= Qt::Key_F12;
}

// 同一动作可在两种范围使用同一组合，其他动作不能占用同一个键。
QString ShortcutPage::bindingConflict(const QString &sequence, const QString &selfId) const
{
    if (sequence.isEmpty() || sequence == "Alt")
        return {};
    const QKeySequence target(sequence, QKeySequence::PortableText);
    for (const auto &def : kAppActions) {
        const QString id = QString::fromLatin1(def.id);
        const QString key = AppSettings::value(QStringLiteral("ShortCuts"), id).toString();
        if (id != selfId && QKeySequence(key.isEmpty() ? QString::fromLatin1(def.def) : key,
                                        QKeySequence::PortableText) == target)
            return QStringLiteral("应用快捷键「%1」").arg(QString::fromUtf8(def.desc));
    }
    for (const auto &row : m_osRows) {
        const QString key = osBinding(row.id).value("key").toString();
        if (row.id != selfId && QKeySequence(key, QKeySequence::PortableText) == target)
            return QStringLiteral("全局快捷键「%1」").arg(osDescOf(row.id));
    }
    return {};
}
