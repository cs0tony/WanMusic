// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "widgets/AppSettings.h"
#include "widgets/Config.h"
#include "widgets/local/FavoritePickerDialog.h"
#include "cpp/audio/AudioEngine.h"
#include "cpp/playback/Playback.h"
#include "cpp/ipc/IpcClient.h"
#include "cpp/ipc/IpcProtocol.h"
#include "StyleChecks.h"
#include "widgets/shell/LyricDialogs.h"
#include "widgets/shell/LyricOverlayWidget.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/PlayQueuePanel.h"
#include "widgets/shell/PlayerOptionsPopup.h"
#include "widgets/shell/ShellWindow.h"

// ─────────────────────────── 滑杆：滑杆/进度条类修复与样式统一 ───────────────────────────
// WANMUSIC_SL19_DRIVER=assert|shots（[:目录]）：
//   assert — 四项数值断言：
//     ① 音量浮窗百分比数字定宽（value 0→100 标签宽度不变、文本随值刷新）
//     ② 时间标签-进度条间距=6（墨迹朝条对齐断言）
//     ③ 手柄两端完整：进度条/横竖统一滑杆 0 与 100% 处 handleRect bbox ⊂ 控件
//       rect（不越界裁切）；点击跳位映射断言（行程让位不错位）
//     ④ 全仓滑杆类型检查：播放器选项三页 23 根 QSlider 全为 QWSlider（样式单源
//       drawSliderChrome）+ 真实例 token 色值日志（深浅两轮在 shots 取证）
//   shots  — 播放条悬停态/音量浮窗/播放器选项 EQ 竖排推子/歌词样式弹窗 × 深浅应用内实拍。
void ShellWindow::runSl19Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_SL19_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-sl19-rig/shots"));
    QDir().mkpath(dir);
    qInfo().noquote() << QStringLiteral("[sl19] driver start %1 -> %2").arg(mode, dir);

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("[sl19] CHECK %1 = %2%3")
            .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                 detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail));
    };
    const auto waitMs = [this](int ms, const std::function<void()> &cont) {
        QTimer::singleShot(ms, this, cont);
    };
#include "Seek123.inc"
#include "AppKeys124.inc"
    const auto tokenLine = [] {
        const QWTheme *t = QWTheme::instance();
        return QStringLiteral("dark=%1 accent=%2 side=%3 line=%4")
            .arg(t->dark() ? QStringLiteral("1") : QStringLiteral("0"),
                 t->colorName(QWTheme::Role::Accent), t->colorName(QWTheme::Role::SideBg),
                 t->colorName(QWTheme::Role::Line));
    };

    if (mode == "volume" && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1) {
        QTimer::singleShot(600, this, [this, check, dir] {
            auto *popup = m_playBar->volumePopup();
            auto *slider = popup ? popup->findChild<QWVolumeSlider *>() : nullptr;
            check("volume-controls", slider && popup->anchor());
            if (!slider || !popup->anchor())
                return QApplication::quit();
            auto *button = popup->anchor();
            const auto wait = [](int ms) {
                QEventLoop loop;
                QTimer::singleShot(ms, &loop, &QEventLoop::quit);
                loop.exec();
            };
            const auto positioned = [this, popup, button, slider]() {
                const auto bubble = popup->bubbleRect().translated(popup->pos());
                const QRect anchor(button->mapTo(this, QPoint()), button->size());
                return popup->isVisible() && !popup->isWindow() && !popup->windowHandle()
                       && popup->parentWidget() == this && popup->window() == this
                       && rect().contains(popup->geometry())
                       && qAbs(bubble.center().x() - anchor.center().x()) <= 1
                       && bubble.bottom() == anchor.top() - popup->contentMargin() - 1
                       && !popup->geometry().intersects(anchor)
                       && childAt(slider->mapTo(this, slider->rect().center())) == slider;
            };
            const auto drag = [slider](QEvent::Type type, QPoint pos) {
                QMouseEvent e(type, pos, slider->mapToGlobal(pos),
                              type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                              Qt::NoModifier);
                QApplication::sendEvent(slider, &e);
            };
            QCursor::setPos(mapToGlobal(QPoint(5, 65)));
            auto *focus = QApplication::focusWidget();
            popup->anchorHovered();
            wait(90);
            popup->anchorLeft();
            wait(380);
            check("cancel-hover", !popup->isVisible());
            popup->anchorHovered();
            wait(380);
            check("hover", positioned() && !popup->pinned() && QApplication::focusWidget() == focus);
            popup->anchorLeft();
            wait(65);
            QEnterEvent enter(QPointF(30, 30), QPointF(30, 30), popup->mapToGlobal(QPoint(30, 30)));
            QApplication::sendEvent(popup, &enter);
            wait(225);
            check("cross-gap", popup->isVisible());
            const auto outside = QPoint(-100, -50);
            drag(QEvent::MouseButtonPress, slider->rect().center());
            drag(QEvent::MouseMove, outside);
            QEvent leave(QEvent::Leave);
            QApplication::sendEvent(popup, &leave);
            wait(255);
            check("drag-keeps-popup", slider->isSliderDown() && popup->isVisible());
            drag(QEvent::MouseButtonRelease, outside);
            check("drag-released", !slider->isSliderDown() && popup->isVisible());
            wait(255);
            check("close-after-grace", !popup->isVisible());
            popup->anchorClicked();
            wait(60);
            check("pinned", popup->pinned() && positioned());
            resize(900, 620);
            wait(150);
            check("resize", positioned() && grab().save(dir + "/volume.png"));
            drag(QEvent::MouseButtonPress, slider->rect().center());
            wait(40);
            QKeyEvent key(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(this, &key);
            check("esc", !popup->isVisible() && !popup->pinned());
            wait(180);
            check("cancel-drag", !slider->isSliderDown() && qFuzzyCompare(slider->handleScale(), 1.0));
            popup->anchorHovered();
            m_playBar->queueButton()->click();
            wait(510);
            auto *panel = m_playBar->queuePanel();
            check("queue-wins", panel && panel->isVisible() && !popup->isVisible());
            if (panel)
                panel->close();
            wait(280);
            openLyricPage();
            wait(660);
            popup->anchorClicked();
            wait(90);
            auto *translate = m_lyricOverlay->translateButton();
            // Translation now lives in the top-left controls. Both pages center volume on its anchor.
            check("lyrics", positioned() && grab().save(dir + "/lyrics.png"));
            check("translate-clear", translate && !popup->geometry().intersects(
                  QRect(translate->mapTo(this, QPoint()), translate->size())));
            closeLyricPage();
            wait(660);
            check("anchor-reparent", !popup->isVisible() && !popup->pinned());
            popup->anchorClicked();
            openSettingsView();
            wait(140);
            check("anchor-hidden", !popup->isVisible() && !popup->pinned());
            popup->anchorHovered();
            wait(380);
            check("hidden-no-hover", !popup->isVisible());
            QApplication::quit();
        });
        return;
    }

    if (mode == QLatin1String("assert")) {
        QTimer::singleShot(3500, this, [this, check, tokenLine] {
            int pass = 0, fail = 0;
            const auto ck = [&](const QString &name, bool ok, const QString &d = QString()) {
                check(name, ok, d);
                ok ? ++pass : ++fail;
            };

            // —— ③ 手柄两端完整（standalone 探针，几何精确可断）——
            {
                QWProgressSlider ps;
                ps.resize(400, 26);
                ps.setDurationMs(100000);
                ps.setPositionMs(0);
                const QRectF r0 = ps.handleRect();
                ck("progress-thumb-left-full", r0.left() >= 0 && r0.top() >= 0
                       && r0.right() <= 400 && r0.bottom() <= 26,
                   QStringLiteral("bbox=[%1,%2 %3x%4]").arg(r0.left()).arg(r0.top())
                       .arg(r0.width()).arg(r0.height()));
                ps.setPositionMs(100000);
                const QRectF r1 = ps.handleRect();
                ck("progress-thumb-right-full", r1.left() >= 0 && r1.top() >= 0
                       && r1.right() <= 400 && r1.bottom() <= 26,
                   QStringLiteral("bbox=[%1,%2 %3x%4]").arg(r1.left()).arg(r1.top())
                       .arg(r1.width()).arg(r1.height()));

                QWSlider vol(Qt::Horizontal);
                vol.setRange(0, 100);
                vol.resize(200, 24);
                vol.setValue(0);
                const QRectF v0 = vol.handleRect();
                ck("volume-thumb-left-full", v0.left() >= 0 && v0.top() >= 0
                       && v0.right() <= 200 && v0.bottom() <= 24,
                   QStringLiteral("bbox=[%1,%2 %3x%4]").arg(v0.left()).arg(v0.top())
                       .arg(v0.width()).arg(v0.height()));
                vol.setValue(100);
                const QRectF v1 = vol.handleRect();
                ck("volume-thumb-right-full", v1.left() >= 0 && v1.top() >= 0
                       && v1.right() <= 200 && v1.bottom() <= 24,
                   QStringLiteral("bbox=[%1,%2 %3x%4]").arg(v1.left()).arg(v1.top())
                       .arg(v1.width()).arg(v1.height()));

                // 竖排推子（播放器选项同构：invertedAppearance=true，min 在下）
                QWSlider fader(Qt::Vertical);
                fader.setRange(0, 100);
                fader.setInvertedAppearance(true);   // 上正下负
                fader.resize(44, 180);
                fader.setValue(0);
                const QRectF f0 = fader.handleRect();
                ck("fader-thumb-bottom-full", f0.left() >= 0 && f0.top() >= 0
                       && f0.right() <= 44 && f0.bottom() <= 180,
                   QStringLiteral("bbox=[%1,%2 %3x%4]").arg(f0.left()).arg(f0.top())
                       .arg(f0.width()).arg(f0.height()));
                fader.setValue(100);
                const QRectF f1 = fader.handleRect();
                ck("fader-thumb-top-full", f1.left() >= 0 && f1.top() >= 0
                       && f1.right() <= 44 && f1.bottom() <= 180,
                   QStringLiteral("bbox=[%1,%2 %3x%4]").arg(f1.left()).arg(f1.top())
                       .arg(f1.width()).arg(f1.height()));
            }

            // —— ③b 点击跳位映射（行程让位与绘制同源 → 点击不错位）——
            {
                QWSlider vol(Qt::Horizontal);
                vol.setRange(0, 100);
                vol.resize(200, 24);
                int moved = -1, released = 0;
                connect(&vol, &QSlider::sliderMoved, [&moved](int v) { moved = v; });
                connect(&vol, &QSlider::sliderReleased, [&released] { ++released; });
                const QPointF at(150, 12);
                QMouseEvent press(QEvent::MouseButtonPress, at, vol.mapToGlobal(at),
                                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(&vol, &press);
                ck("jump-click-value", vol.value() == 77,
                   QStringLiteral("value=%1 (expect 77 = round((150-8)/184*100))")
                       .arg(vol.value()));
                ck("jump-click-down", vol.isSliderDown());
                ck("jump-click-moved", moved == 77, QStringLiteral("moved=%1").arg(moved));
                QMouseEvent release(QEvent::MouseButtonRelease, at, vol.mapToGlobal(at),
                                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(&vol, &release);
                ck("jump-click-release", released == 1 && !vol.isSliderDown(),
                   QStringLiteral("released=%1 down=%2").arg(released)
                       .arg(vol.isSliderDown()));
                // 端点钳制：越界点击 → 端值
                const QPointF atL(2, 12);
                QMouseEvent pressL(QEvent::MouseButtonPress, atL, vol.mapToGlobal(atL),
                                   Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(&vol, &pressL);
                ck("jump-click-clamp-left", vol.value() == 0,
                   QStringLiteral("value=%1").arg(vol.value()));
                QApplication::sendEvent(&vol, &release);
            }

            // —— ① 音量浮窗百分比数字（真实实例：真实 slider 链）——
            QWVolumePopup *vp = m_playBar ? m_playBar->volumePopup() : nullptr;
            QWVolumeSlider *vs = vp ? vp->findChild<QWVolumeSlider *>() : nullptr;
            QLabel *num = vp ? vp->findChild<QLabel *>(QStringLiteral("volumePercent"))
                             : nullptr;
            ck("volume-popup-present", vp != nullptr && vs != nullptr && num != nullptr);
            if (vp && vs && num) {
                const int w0 = num->width();
                // 内容根 = ctor setFixedSize(208+数字列, 48) 的直系子
                QWidget *content = nullptr;
                const auto kids = vp->findChildren<QWidget *>();
                for (QWidget *k : kids)
                    if (k->maximumHeight() == 48 && k->minimumHeight() == 48)
                        content = k;
                const int cw = content ? content->width() : 0;
                bool widthStable = true, textOk = true;
                const QList<int> samples = { 0, 5, 50, 75, 100 };
                for (int v : samples) {
                    vs->setValue(v);
                    if (num->width() != w0)
                        widthStable = false;
                    if (num->text() != QString::number(v))
                        textOk = false;
                }
                ck("volume-percent-fixed-width", widthStable,
                   QStringLiteral("w=%1 (0→100 不变)").arg(w0));
                ck("volume-percent-text-follows", textOk);
                ck("volume-content-width", cw == w0 + 208,
                   QStringLiteral("content=%1 expect=%2(=数字列%3+208)")
                       .arg(cw).arg(w0 + 208).arg(w0));
                vs->setValue(75);   // 还原演示值（shots 同值）
            }

            // —— ② 时间标签-进度条间距（真实播放条布局）——
            {
                QWProgressSlider *prog = m_playBar
                    ? m_playBar->findChild<QWProgressSlider *>() : nullptr;
                // nowPlayingSub 同名三处（artist+两时间标签）：按"进度行同行 y"
                // 过滤出时间标签对
                QList<QLabel *> subs;
                if (m_playBar && prog) {
                    for (QLabel *l : m_playBar->findChildren<QLabel *>(
                             QStringLiteral("nowPlayingSub")))
                        if (qAbs(l->geometry().y() - prog->geometry().y()) <= 10)
                            subs.append(l);
                }
                const bool present = (prog != nullptr) && subs.size() == 2;
                ck("playbar-progress-present", present,
                   QStringLiteral("prog=%1 labels=%2")
                       .arg(prog != nullptr).arg(subs.size()));
                if (present) {
                    QLabel *elapsed = subs[0]->geometry().x() <= subs[1]->geometry().x()
                        ? subs[0] : subs[1];
                    QLabel *total = elapsed == subs[0] ? subs[1] : subs[0];
                    const int gapL = prog->geometry().x()
                        - (elapsed->geometry().x() + elapsed->geometry().width());
                    const int gapR = total->geometry().x()
                        - (prog->geometry().x() + prog->geometry().width());
                    ck("time-gap-left", gapL == 6,
                       QStringLiteral("gap=%1 (expected 6)").arg(gapL));
                    ck("time-gap-right", gapR == 6,
                       QStringLiteral("gap=%1 (expected 6)").arg(gapR));
                    ck("time-ink-toward-bar",
                       (elapsed->alignment() & Qt::AlignRight)
                           && (total->alignment() & Qt::AlignLeft),
                       QStringLiteral("elapsed=%1 total=%2")
                           .arg(int(elapsed->alignment())).arg(int(total->alignment())));
                }
            }

            // —— ④ 全仓类型检查（播放器选项三页 23 根全 QWSlider）——
            {
                m_playBar->optionsButton()->click();
                QApplication::processEvents();
                PlayerOptionsPopup *po = m_playBar->optionsPopup();
                ck("po6-present", po != nullptr);
                if (po) {
                    int total = 0, unified = 0;
                    for (int p = 0; p < 3; ++p) {
                        const QList<QSlider *> sl = po->pageBody(p)->findChildren<QSlider *>();
                        for (QSlider *s : sl) {
                            ++total;
                            if (qobject_cast<QWSlider *>(s))
                                ++unified;
                        }
                    }
                    ck("po6-sliders-unified", total == 23 && unified == 23,
                       QStringLiteral("%1/%2 QWSlider").arg(unified).arg(total));
                    po->close();
                }
                openLyricPage();
                StyleChecks::settle(600);
                m_lyricHost->setStyleOpen(true);
                StyleChecks::settle();
                const auto *sz = StyleChecks::item(m_lyricHost, "lyricStyleSize");
                const auto *offset = StyleChecks::item(m_lyricHost, "lyricStyleOffset");
                ck("lyricdlg-sliders", sz && offset && sz->property("stepSize").toInt() == 2
                   && offset->property("stepSize").toInt() == 200
                   && !sz->property("wheelEnabled").toBool() && !offset->property("wheelEnabled").toBool(),
                   QStringLiteral("字号、校准两根滑杆"));
                closeLyricPage();
                StyleChecks::settle(550);
                qInfo().noquote() << QStringLiteral("[sl19] tokens %1").arg(tokenLine());
            }

            qInfo().noquote() << QStringLiteral("[sl19] assert done pass=%1 fail=%2")
                .arg(pass).arg(fail);
            QTimer::singleShot(300, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("shots")) {
        QTimer::singleShot(3500, this, [this, dir, tokenLine] {
            const auto grabTo = [](QWidget *w, const QString &path) {
                w->grab().save(path);
                qInfo().noquote() << QStringLiteral("[sl19] shot %1").arg(path);
            };
            // 播放条进度条强制在场（无媒体时隐藏）；每轮快照前重摆进度/悬停态
            //（无媒体引擎会周期性回写 duration/position=0，弹层开合也会触发
            // 合成 leave 清掉 hovered——dark 轮曾因此丢球，实测修正）
            const auto armPlaybar = [this] {
                if (QWProgressSlider *prog =
                        m_playBar->findChild<QWProgressSlider *>()) {
                    prog->setVisible(true);
                    prog->setDurationMs(213000);
                    prog->setPositionMs(65400);
                    QEnterEvent enter(QPointF(200, 13), QPointF(200, 13),
                                      QPointF(200, 13));
                    QApplication::sendEvent(prog, &enter);
                }
            };
            const QString playbarPath = dir + QStringLiteral("/sl19-playbar-%1.png");
            const QString volPath = dir + QStringLiteral("/sl19-volume-%1.png");
            const QString eqPath = dir + QStringLiteral("/sl19-eq-%1.png");
            const QString dlgPath = dir + QStringLiteral("/sl19-lyricdlg-%1.png");
            const bool initialDark = QWTheme::instance()->dark();
            const auto snapshot = [this, dir, grabTo, armPlaybar, playbarPath, volPath,
                                   eqPath, dlgPath, tokenLine](bool dark) {
                const QString tag = dark ? QStringLiteral("dark") : QStringLiteral("light");
                armPlaybar();
                // 播放条整条（时间标签+进度条：间隙/悬停球/气泡同框）
                grabTo(m_playBar, playbarPath.arg(tag));
                // 音量浮窗（真实实例；值 75 → 百分比数字列）
                QWVolumePopup *vp2 = m_playBar->volumePopup();
                if (QWVolumeSlider *vs = vp2->findChild<QWVolumeSlider *>())
                    vs->setValue(75);
                vp2->anchorClicked();
                QApplication::processEvents();
                grabTo(vp2, volPath.arg(tag));
                vp2->close();   // → closed 链状态复位（close_ 私有）
                // 播放器选项 EQ 竖排推子页（page2=DSP/EQ：10 推子+eqQ+preamp 等 13 根）
                // 整弹层实拍（setCurrentPage+全窗 grab，
                // 局部 pageBody grab 丢弹层底色——首轮实测白底伪影）
                m_playBar->optionsButton()->click();
                QApplication::processEvents();
                if (PlayerOptionsPopup *po = m_playBar->optionsPopup()) {
                    po->setCurrentPage(1);
                    QApplication::processEvents();
                    // EQ 十段推子卡在页底：滚到页底再拍（首拍在折叠线以下拍不到）
                    if (QScrollArea *sc = po->pageScroll(1)) {
                        sc->verticalScrollBar()->setValue(
                            sc->verticalScrollBar()->maximum());
                        QApplication::processEvents();
                    }
                    grabTo(po, eqPath.arg(tag));
                    po->close();
                }
                // 歌词样式弹窗（字号/校准两根横排滑杆）
                openLyricPage();
                StyleChecks::settle(600);
                m_lyricHost->setStyleOpen(true);
                StyleChecks::settle();
                grabTo(m_lyricHost, dlgPath.arg(tag));
                closeLyricPage();
                StyleChecks::settle(550);
                qInfo().noquote() << QStringLiteral("[sl19] tokens %1").arg(tokenLine());
            };
            snapshot(initialDark);
            QWTheme::instance()->setDark(!initialDark);
            QTimer::singleShot(700, this, [this, snapshot, initialDark] {   // 按值捕获（外层已亡）
                snapshot(!initialDark);
                QWTheme::instance()->setDark(initialDark);   // 还原
                QApplication::quit();
            });
        });
        return;
    }
    qWarning().noquote() << QStringLiteral("[sl19] unknown mode %1").arg(mode);
}
