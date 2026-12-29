// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "PopupProbe.h"
#include "cpp/QueueModel.h"
#include "cpp/audio/AudioEngine.h"
#include "cpp/playback/Playback.h"
#include "widgets/Config.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/pages/SearchPage.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/PlayerOptionsPopup.h"
#include "widgets/shell/ShellWindow.h"

// ─────────────────────────── 播放器选项：播放器选项弹层 ───────────────────────────

namespace {
void po6log(const QString &what) { qInfo().noquote() << "[po6]" << what; }
} // namespace

void ShellWindow::runPo6Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_PO6_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-po6-shots"));
    QDir().mkpath(dir);
    po6log(QStringLiteral("driver start %1 -> %2").arg(mode, dir));

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        po6log(QStringLiteral("CHECK %1 = %2%3")
                   .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                        detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail)));
    };
    const auto waitMs = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto shotPopup = PopupProbe::outlineCheck(dir + QStringLiteral("/po6-"), check);
    const auto popupOf = [this]() -> PlayerOptionsPopup * {
        return m_playBar ? m_playBar->optionsPopup() : nullptr;
    };
    const auto openViaButton = [this, popupOf]() -> PlayerOptionsPopup * {
        if (!m_playBar || !m_playBar->optionsButton())
            return nullptr;
        m_playBar->optionsButton()->click();   // 真按钮路径：建弹层 + popup()
        QApplication::processEvents();
        return popupOf();
    };
    const auto bubbleGlobal = PopupProbe::bubbleGlobal;
    const auto rowsIn = [](QWidget *page) {
        int rows = 0;
        for (QWidget *w : page->findChildren<QWidget *>())
            if (w->metaObject()->className() == QLatin1String("SettingsUi::Row"))
                ++rows;
        return rows;
    };

    if (mode == QLatin1String("shots")) {
        QTimer::singleShot(3500, this, [this, check, shotPopup, waitMs, popupOf,
                                        openViaButton, rowsIn] {
            QWTheme::instance()->setDark(true);
            PlayerOptionsPopup *po = openViaButton();
            check("popup-created", po != nullptr);
            if (!po) {
                QApplication::quit();
                return;
            }
            check("popup-visible", po->isVisible());
            check("popup-page0", po->currentPage() == 0);
            check("page1-rows", rowsIn(po->pageBody(0)) == 14,
                  QStringLiteral("rows=%1").arg(rowsIn(po->pageBody(0))));
            check("page2-rows", rowsIn(po->pageBody(1)) == 10,
                  QStringLiteral("rows=%1").arg(rowsIn(po->pageBody(1))));
            check("page3-rows", rowsIn(po->pageBody(2)) == 11,
                  QStringLiteral("rows=%1").arg(rowsIn(po->pageBody(2))));
            waitMs(260);   // 入场动画收敛

            const auto shootPages = [&](const QString &theme) {
                for (int page = 0; page < 3; ++page) {
                    po->setCurrentPage(page);
                    QApplication::processEvents();
                    waitMs(120);   // 布局激活 + 气泡重排
                    const QString tag = QStringLiteral("page%1-%2").arg(page + 1).arg(theme);
                    shotPopup(po, tag);
                }
            };

            // —— 深色三页 ——
            shootPages(QStringLiteral("dark"));

            // 三页导航几何：切页滚动体几何取当前页，
            // 切页后 goTop 回零
            po->setCurrentPage(0);
            QApplication::processEvents();
            QScrollArea *s0 = po->pageScroll(0);
            if (s0 && s0->verticalScrollBar()->maximum() > 0) {
                s0->verticalScrollBar()->setValue(50);
                QApplication::processEvents();
                po->setCurrentPage(1);
                QApplication::processEvents();
                po->setCurrentPage(0);
                QApplication::processEvents();
                check("nav-gotop-reset", s0->verticalScrollBar()->value() == 0,
                      QStringLiteral("value=%1").arg(s0->verticalScrollBar()->value()));
            } else {
                check("nav-gotop-scrollable", false, QStringLiteral("max=%1")
                          .arg(s0 ? s0->verticalScrollBar()->maximum() : -1));
            }
            // 三页行控件全量枚举（结构断言：combo/switch/slider 数目）
            const int combos = po->pageBody(0)->findChildren<QWComboBox *>().size()
                + po->pageBody(1)->findChildren<QWComboBox *>().size()
                + po->pageBody(2)->findChildren<QWComboBox *>().size();
            const int switches = po->pageBody(0)->findChildren<QWSwitch *>().size()
                + po->pageBody(1)->findChildren<QWSwitch *>().size()
                + po->pageBody(2)->findChildren<QWSwitch *>().size();
            const int sliders = po->pageBody(0)->findChildren<QSlider *>().size()
                + po->pageBody(1)->findChildren<QSlider *>().size()
                + po->pageBody(2)->findChildren<QSlider *>().size();
            check("enum-combos", combos == 9, QStringLiteral("%1").arg(combos));
            check("enum-switches", switches == 11, QStringLiteral("%1").arg(switches));
            check("enum-sliders", sliders == 23, QStringLiteral("%1").arg(sliders));

            // —— 浅色三页 ——
            QWTheme::instance()->setDark(false);
            waitMs(450);
            shootPages(QStringLiteral("light"));
            QWTheme::instance()->setDark(true);
            waitMs(300);

            po->close();
            waitMs(250);   // 出场动画
            check("shots-close", !po->isVisible());
            po6log(QStringLiteral("shots done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("assert")) {
        QTimer::singleShot(3500, this, [this, check, waitMs, popupOf, openViaButton] {
            PlayerOptionsPopup *po = openViaButton();
            if (!po) {
                check("popup-created", false);
                QApplication::quit();
                return;
            }
            QApplication::processEvents();
            waitMs(200);
            Playback *pb = Playback::create(nullptr, nullptr);
            AudioEngine *engine = pb->player();
            Config *cfg = Config::instance();

            // 页 1：真实控件信号路径 → 后端回读一致
            const QList<QWComboBox *> p1Boxes = po->pageBody(0)->findChildren<QWComboBox *>();
            const QList<QWSwitch *> p1Switches = po->pageBody(0)->findChildren<QWSwitch *>();
            const QList<QSlider *> p1Sliders = po->pageBody(0)->findChildren<QSlider *>();
            check("p1-controls", p1Boxes.size() == 5 && p1Switches.size() == 4
                      && p1Sliders.size() == 4,
                  QStringLiteral("%1/%2/%3").arg(p1Boxes.size()).arg(p1Switches.size())
                      .arg(p1Sliders.size()));

            // 倍速预设档：activated(3)=1.25x → Config index + 引擎倍速双回读
            QMetaObject::invokeMethod(p1Boxes[0], "activated", Q_ARG(int, 3));
            check("rate-index-readback", cfg->playerRateIndex() == 3,
                  QStringLiteral("index=%1").arg(cfg->playerRateIndex()));
            check("rate-engine-readback", qFuzzyCompare(engine->playbackRate(), 1.25),
                  QStringLiteral("rate=%1").arg(double(engine->playbackRate())));
            // 自定义档：activated(6) + 滑杆 13 → 引擎 1.3
            QMetaObject::invokeMethod(p1Boxes[0], "activated", Q_ARG(int, 6));
            // ×10 缩放：setValue(15)=1.5x——注意不能用 13：refreshRateUi 已把
            // 滑杆自动同步到 qRound(1.25×10)=13，同值 setValue 不发 valueChanged
            p1Sliders[0]->setValue(15);
            check("rate-custom-readback", qFuzzyCompare(engine->playbackRate(), 1.5),
                  QStringLiteral("rate=%1").arg(double(engine->playbackRate())));
            QMetaObject::invokeMethod(p1Boxes[0], "activated", Q_ARG(int, 2));   // 还原 1x
            check("rate-restore", qFuzzyCompare(engine->playbackRate(), 1.0));

            // 音高补偿开关翻转回读
            const bool pitch0 = engine->pitchCompensation();
            p1Switches[0]->setChecked(!pitch0);
            check("pitch-readback", engine->pitchCompensation() == !pitch0);
            p1Switches[0]->setChecked(pitch0);

            // 在线音质：activated(0) → Config 回读，还原 1
            QMetaObject::invokeMethod(p1Boxes[1], "activated", Q_ARG(int, 0));
            check("quality-readback", cfg->soundQuality() == 0,
                  QStringLiteral("q=%1").arg(cfg->soundQuality()));
            QMetaObject::invokeMethod(p1Boxes[1], "activated", Q_ARG(int, 1));

            // 输出设备：设备列表非空才做回读（rig 无设备则记录 SKIP）
            if (engine->audioDevices().isEmpty()) {
                po6log("SKIP device readback (audioDevices empty)");
            } else {
                check("device-list", p1Boxes[2]->count() == engine->audioDevices().size(),
                      QStringLiteral("combo=%1 engine=%2").arg(p1Boxes[2]->count())
                          .arg(engine->audioDevices().size()));
                const int wantIdx = qBound(0, engine->deviceIndex() + 1,
                                           engine->audioDevices().size() - 1);
                QMetaObject::invokeMethod(p1Boxes[2], "activated", Q_ARG(int, wantIdx));
                check("device-readback", engine->deviceIndex() == wantIdx,
                      QStringLiteral("dev=%1 want=%2").arg(engine->deviceIndex()).arg(wantIdx));
                // 跟随系统开关翻转 → followSystemDevice 回读
                const bool follow0 = engine->followSystemDevice();
                p1Switches[1]->setChecked(!follow0);
                check("follow-readback", engine->followSystemDevice() == !follow0);
                p1Switches[1]->setChecked(follow0);
            }

            // A-B 循环：设 A 钮 → abA 回读 + 行文本联动；清除归位
            const QList<QWButton *> p1Buttons = po->pageBody(0)->findChildren<QWButton *>();
            check("ab-buttons", p1Buttons.size() == 3,
                  QStringLiteral("%1").arg(p1Buttons.size()));
            if (p1Buttons.size() == 3) {
                // UiClient 模式 setAbPoint 走 IPC：daemon 落地后快照回播（异步）
                // ——回读前等回包（同进程模式即时，等待两种模式都成立）
                p1Buttons[0]->click();
                QApplication::processEvents();
                waitMs(600);
                check("ab-a-set", pb->abA() >= 0, QStringLiteral("abA=%1").arg(pb->abA()));
                check("ab-a-label", pb->abA() >= 0
                          && p1Buttons[0]->text() == pb->fmt(pb->abA()),
                      QStringLiteral("text=%1").arg(p1Buttons[0]->text()));
                p1Buttons[2]->click();   // 清除
                QApplication::processEvents();
                waitMs(400);
                check("ab-clear", pb->abA() < 0 && !pb->abArmed());
            }

            // 睡眠定时：activated(1)=倒计时 → sleepMode 回读；剩余滑杆 → Config 回读
            QMetaObject::invokeMethod(p1Boxes[3], "activated", Q_ARG(int, 1));
            QApplication::processEvents();
            waitMs(600);   // armSleep IPC 回包（daemon 落地 + sleepChanged 快照回播）
            check("sleep-mode-readback", pb->sleepMode() == 1,
                  QStringLiteral("mode=%1").arg(pb->sleepMode()));
            p1Sliders[1]->setValue(45);
            check("sleep-minutes-readback", cfg->sleepMinutes() == 45,
                  QStringLiteral("min=%1").arg(cfg->sleepMinutes()));
            QMetaObject::invokeMethod(p1Boxes[3], "activated", Q_ARG(int, 0));   // 关闭
            QApplication::processEvents();
            waitMs(400);
            check("sleep-restore", pb->sleepMode() == 0);

            // 淡入淡出 + 淡变时长
            const bool fade0 = cfg->fadeEnabled();
            p1Switches[2]->setChecked(!fade0);
            check("fade-switch-readback", cfg->fadeEnabled() == !fade0);
            p1Switches[2]->setChecked(fade0);
            p1Sliders[2]->setValue(150);
            check("fade-ms-readback", cfg->fadeMs() == 150,
                  QStringLiteral("ms=%1").arg(cfg->fadeMs()));
            p1Sliders[2]->setValue(qBound(0, 200, 500));   // 还原默认 200ms

            // 跳转步长 + 随机避免 + 自动播放
            QMetaObject::invokeMethod(p1Boxes[4], "activated", Q_ARG(int, 3));   // 15 秒
            check("seek-readback", cfg->seekStep() == 15,
                  QStringLiteral("step=%1").arg(cfg->seekStep()));
            QMetaObject::invokeMethod(p1Boxes[4], "activated", Q_ARG(int, 1));   // 还原 5 秒
            p1Sliders[3]->setValue(4);
            check("shuffle-readback", cfg->shuffleAvoid() == 4,
                  QStringLiteral("avoid=%1").arg(cfg->shuffleAvoid()));
            p1Sliders[3]->setValue(2);
            const bool auto0 = cfg->autoPlay();
            p1Switches[3]->setChecked(!auto0);
            check("autoplay-readback", cfg->autoPlay() == !auto0);
            p1Switches[3]->setChecked(auto0);

            // 页 2：DSP/EQ 链
            const QList<QWComboBox *> p2Boxes = po->pageBody(1)->findChildren<QWComboBox *>();
            const QList<QWSwitch *> p2Switches = po->pageBody(1)->findChildren<QWSwitch *>();
            const QList<QSlider *> p2Sliders = po->pageBody(1)->findChildren<QSlider *>();
            check("p2-controls", p2Boxes.size() == 3 && p2Switches.size() == 3
                      && p2Sliders.size() == 13,
                  QStringLiteral("%1/%2/%3").arg(p2Boxes.size()).arg(p2Switches.size())
                      .arg(p2Sliders.size()));
            const bool dsp0 = engine->dspEnabled();
            p2Switches[0]->setChecked(!dsp0);
            check("dsp-readback", engine->dspEnabled() == !dsp0);
            p2Switches[0]->setChecked(dsp0);
            // 采样率 48000 → 回读，还原设备默认（0）
            QMetaObject::invokeMethod(p2Boxes[0], "activated", Q_ARG(int, 2));
            QApplication::processEvents();
            waitMs(600);   // 输出重开 echo（outputFormatChanged 快照回播）
            check("sample-rate-readback", engine->outputSampleRate() == 48000,
                  QStringLiteral("sr=%1").arg(engine->outputSampleRate()));
            QMetaObject::invokeMethod(p2Boxes[0], "activated", Q_ARG(int, 0));
            QApplication::processEvents();
            waitMs(400);
            // 周期 512 帧 → 回读，还原自动（0）
            QMetaObject::invokeMethod(p2Boxes[1], "activated", Q_ARG(int, 2));
            check("period-readback", engine->periodFrames() == 512,
                  QStringLiteral("pf=%1").arg(engine->periodFrames()));
            QMetaObject::invokeMethod(p2Boxes[1], "activated", Q_ARG(int, 0));
            // 音高（半音）
            p2Sliders[0]->setValue(2);
            check("semitone-readback", qFuzzyCompare(engine->pitchSemitones(), qreal(2)),
                  QStringLiteral("semi=%1").arg(double(engine->pitchSemitones())));
            p2Sliders[0]->setValue(0);
            // EQ 开关 + 前级 + Q 值 + 频段推子（faders = 3..12）
            const bool eq0 = engine->eqEnabled();
            p2Switches[1]->setChecked(!eq0);
            check("eq-readback", engine->eqEnabled() == !eq0);
            p2Sliders[1]->setValue(7);   // ×2：3.5 dB
            check("preamp-readback", qFuzzyCompare(engine->preampDb(), qreal(3.5)),
                  QStringLiteral("pre=%1").arg(double(engine->preampDb())));
            p2Sliders[2]->setValue(141);   // ×100：1.41
            check("eqq-readback", qFuzzyCompare(engine->eqQ(), qreal(1.41)),
                  QStringLiteral("q=%1").arg(double(engine->eqQ())));
            p2Sliders[3]->setValue(20);   // 频段 0：+10.0 dB
            check("fader0-readback",
                  engine->eqGains().size() == 10
                      && qFuzzyCompare(engine->eqGains().at(0).toReal(), qreal(10.0)),
                  QStringLiteral("g0=%1")
                      .arg(engine->eqGains().value(0).toReal()));
            // 预设真源 + 应用（applyEqPreset → eqChanged 回刷推子值文本）
            check("preset-source", p2Boxes[2]->count() == engine->eqPresetNames().size()
                      && p2Boxes[2]->count() > 0,
                  QStringLiteral("n=%1").arg(p2Boxes[2]->count()));
            if (p2Boxes[2]->count() > 0)
                QMetaObject::invokeMethod(p2Boxes[2], "activated", Q_ARG(int, 0));
            // 重置：归零 + 关均衡
            p2Switches[2]->setChecked(!engine->autoHeadroom());
            check("headroom-readback", !engine->autoHeadroom());
            p2Switches[2]->setChecked(true);
            const QList<QWButton *> p2Buttons = po->pageBody(1)->findChildren<QWButton *>();
            check("reset-button", p2Buttons.size() == 1,
                  QStringLiteral("%1").arg(p2Buttons.size()));
            if (p2Buttons.size() == 1) {
                p2Buttons[0]->click();
                check("reset-readback", !engine->eqEnabled()
                          && qFuzzyCompare(engine->preampDb(), qreal(0))
                          && engine->eqGains().at(9).toReal() == qreal(0));
            }

            // 页 3：声道与增益链
            const QList<QWComboBox *> p3Boxes = po->pageBody(2)->findChildren<QWComboBox *>();
            const QList<QWSwitch *> p3Switches = po->pageBody(2)->findChildren<QWSwitch *>();
            const QList<QSlider *> p3Sliders = po->pageBody(2)->findChildren<QSlider *>();
            check("p3-controls", p3Boxes.size() == 1 && p3Switches.size() == 4
                      && p3Sliders.size() == 6,
                  QStringLiteral("%1/%2/%3").arg(p3Boxes.size()).arg(p3Switches.size())
                      .arg(p3Sliders.size()));
            p3Sliders[0]->setValue(50);   // 平衡 +0.50
            check("balance-readback", qFuzzyCompare(engine->balance(), qreal(0.5)),
                  QStringLiteral("b=%1").arg(double(engine->balance())));
            p3Sliders[0]->setValue(0);
            p3Sliders[1]->setValue(150);   // 宽度 1.50
            check("width-readback", qFuzzyCompare(engine->stereoWidth(), qreal(1.5)),
                  QStringLiteral("w=%1").arg(double(engine->stereoWidth())));
            p3Sliders[1]->setValue(100);
            p3Sliders[2]->setValue(4);   // 左增益 +2.0 dB
            check("gain-l-readback", qFuzzyCompare(engine->channelGainLeft(), qreal(2.0)));
            p3Sliders[2]->setValue(0);
            p3Sliders[3]->setValue(-6);   // 右增益 -3.0 dB
            check("gain-r-readback", qFuzzyCompare(engine->channelGainRight(), qreal(-3.0)));
            p3Sliders[3]->setValue(0);
            const bool mono0 = engine->mono();
            p3Switches[0]->setChecked(!mono0);
            check("mono-readback", engine->mono() == !mono0);
            p3Switches[0]->setChecked(mono0);
            const bool swap0 = engine->swapChannels();
            p3Switches[1]->setChecked(!swap0);
            check("swap-readback", engine->swapChannels() == !swap0);
            p3Switches[1]->setChecked(swap0);
            QMetaObject::invokeMethod(p3Boxes[0], "activated", Q_ARG(int, 1));   // 单曲
            check("replay-readback", engine->replayGainMode() == 1,
                  QStringLiteral("rg=%1").arg(engine->replayGainMode()));
            QMetaObject::invokeMethod(p3Boxes[0], "activated", Q_ARG(int, 0));
            p3Sliders[4]->setValue(4);   // RG 前级 +2.0 dB
            check("replay-pre-readback",
                  qFuzzyCompare(engine->replayGainPreampDb(), qreal(2.0)));
            p3Sliders[4]->setValue(0);
            const bool clip0 = engine->replayGainPreventClip();
            p3Switches[2]->setChecked(!clip0);
            check("clip-readback", engine->replayGainPreventClip() == !clip0);
            p3Switches[2]->setChecked(clip0);
            const bool lim0 = engine->limiterEnabled();
            p3Switches[3]->setChecked(!lim0);
            check("limiter-readback", engine->limiterEnabled() == !lim0);
            p3Switches[3]->setChecked(lim0);
            p3Sliders[5]->setValue(-5);   // 阈值 -2.5 dB
            check("limiter-thr-readback",
                  qFuzzyCompare(engine->limiterThresholdDb(), qreal(-2.5)),
                  QStringLiteral("thr=%1").arg(double(engine->limiterThresholdDb())));
            p3Sliders[5]->setValue(-1);   // 还原 -0.5 dB

            po->close();
            waitMs(250);
            check("assert-close", !po->isVisible());
            po6log(QStringLiteral("assert done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("close")) {
        QTimer::singleShot(3500, this, [this, check, waitMs, popupOf, openViaButton] {
            // ① 锚点再点收起（按钮 toggle）
            PlayerOptionsPopup *po = openViaButton();
            check("close-open", po && po->isVisible());
            waitMs(220);
            m_playBar->optionsButton()->click();
            waitMs(260);
            check("close-anchor-toggle", !(po && po->isVisible()));

            // ② Esc（NonActivating 应用级过滤器，栈顶分派）
            if (po) {
                po->popup();
                QApplication::processEvents();
                waitMs(120);
                QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                QApplication::sendEvent(this, &esc);
                QApplication::processEvents();
                waitMs(260);
                check("close-esc", !po->isVisible());
            }

            // ③ 外点（过滤器外点即关；事件穿透给落点控件）
            if (po && m_searchInput) {
                po->popup();
                QApplication::processEvents();
                waitMs(120);
                const QPoint target = m_searchInput->mapToGlobal(m_searchInput->rect().center());
                QMouseEvent press(QEvent::MouseButtonPress,
                                  m_searchInput->mapFromGlobal(target), target,
                                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(m_searchInput, &press);
                QApplication::processEvents();
                waitMs(260);
                check("close-outside", !po->isVisible());
            }

            // ④ 宿主 hide → 弹层随关
            if (po) {
                po->popup();
                QApplication::processEvents();
                waitMs(120);
                check("close-host-pre", po->isVisible());
                hide();
                QApplication::processEvents();
                check("close-host-hide", !po->isVisible());
                show();
                QApplication::processEvents();
            }
            po6log(QStringLiteral("close done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("flip")) {
        QTimer::singleShot(3500, this, [this, check, shotPopup, waitMs, openViaButton,
                                        bubbleGlobal] {
            QScreen *screen = QGuiApplication::primaryScreen();
            const QRect av = screen ? screen->availableGeometry() : QRect();
            if (av.isNull()) {
                check("screen-available", false);
                QApplication::quit();
                return;
            }
            // ① 原位开：播放条锚点（弹层高 > 锚点下方空间 → 上翻且不出屏）
            PlayerOptionsPopup *po = openViaButton();
            waitMs(260);
            if (po && po->isVisible()) {
                const QRect bg = bubbleGlobal(po);
                const QRect ag(m_playBar->optionsButton()->mapToGlobal(QPoint(0, 0)),
                               m_playBar->optionsButton()->size());
                check("insitu-on-screen",
                      bg.top() >= av.top() && bg.left() >= av.left()
                          && bg.right() <= av.right() && bg.bottom() <= av.bottom(),
                      QStringLiteral("bubble=%1x%2@%3,%4 av=%5x%6")
                          .arg(bg.width()).arg(bg.height()).arg(bg.x()).arg(bg.y())
                          .arg(av.width()).arg(av.height()));
                shotPopup(po, QStringLiteral("insitu"));
                m_playBar->optionsButton()->click();   // 收
                waitMs(260);
            }
            // ② 贴屏底锚点：同款真实弹层 → 翻锚点上方
            auto *edgeBtn = QWButton::ghost(QStringLiteral("锚"), this);
            edgeBtn->setFixedSize(60, 30);
            edgeBtn->move(320, mapFromGlobal(QPoint(0, av.bottom() - 44)).y());
            edgeBtn->show();
            QApplication::processEvents();
            auto *edgePopup = new PlayerOptionsPopup(edgeBtn, this);
            edgePopup->popup();
            QApplication::processEvents();
            waitMs(300);
            if (edgePopup->isVisible()) {
                const QRect bg = bubbleGlobal(edgePopup);
                const QRect ag(edgeBtn->mapToGlobal(QPoint(0, 0)), edgeBtn->size());
                check("flip-above", bg.bottom() <= ag.top() - 6,
                      QStringLiteral("popupBottom=%1 anchorTop=%2")
                          .arg(bg.bottom()).arg(ag.top()));
                check("flip-on-screen",
                      bg.top() >= av.top() && bg.left() >= av.left()
                          && bg.right() <= av.right() && bg.bottom() <= av.bottom());
                shotPopup(edgePopup, QStringLiteral("flip"));
                edgePopup->close();
                waitMs(260);
            } else {
                check("flip-open", false);
            }
            delete edgePopup;
            edgeBtn->deleteLater();
            po6log(QStringLiteral("flip done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }
    po6log(QStringLiteral("unknown mode %1").arg(mode));
}
