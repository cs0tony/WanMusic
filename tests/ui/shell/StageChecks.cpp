// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "StyleChecks.h"
#include "widgets/Style.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/shell/LyricDialogs.h"
#include "widgets/shell/LyricOverlayWidget.h"
#include "widgets/shell/LyricPageHost.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/ShellWindow.h"
#include "widgets/shell/TitleBarWidget.h"
#include "Solid119.inc"
#include "Ux120.inc"

// ─────────────────────────── 验收驱动 ───────────────────────────
// 歌词页验收（WANMUSIC_LYRIC3_DRIVER=shots|geometry|timing|ux120:目录）：
//   shots    — 全态/隐藏态/恢复态/深浅主题/双对话框截图（逐张人工 Read 核）
//   geometry — 终态几何断言（覆盖层铺满 central/舞台 y0/贴底 78px 全宽播放条/
//              隐藏态出屏/滑入滑出终态回位）+ 动画在途采样（INFO 不判 FAIL）
//   timing   — 隐藏时序断言（落定 3s 静止 → hideHeight=76 滑出；合成
//              MouseMove → 500ms OutExpo 恢复；Style.lyricHideGui 关 = 不隐藏）
// 离屏定时器可能延后，中间帧仅采样。看门狗负责收敛到可断言的终态。
void ShellWindow::runLyric3Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_LYRIC3_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-lyric3-shots"));
    qInfo() << "[lyric3] driver start" << mode << dir;

    const auto shot = [this, dir](const QString &name) {
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        if (grab().save(path))
            qInfo() << "[lyric3] shot" << name;
        else
            qWarning() << "[lyric3] shot FAILED" << path;
    };
    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << QStringLiteral("[lyric3] CHECK %1 = %2")
                                 .arg(name, ok ? QStringLiteral("ok")
                                               : QStringLiteral("FAIL"));
    };
    const auto info = [](const QString &name, const QString &value) {
        qInfo().noquote() << QStringLiteral("[lyric3] INFO %1 = %2").arg(name, value);
    };
    if (mode == "ux120") {
        QTimer::singleShot(700, this, [this, dir, check] {
            runUx120(this, m_playBar, m_lyricOverlay, dir, check);
            QApplication::quit();
        });
        return;
    }
    // 程序化模拟窗口内鼠标移动（app 级
    // 过滤器按 QEvent::MouseMove 恢复控件）
    const auto nudgeMouse = [this]() {
        const QPoint probe(40, height() / 2);
        QMouseEvent move(QEvent::MouseMove, QPointF(probe), QPointF(mapToGlobal(probe)),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(m_lyricOverlay, &move);
        QApplication::processEvents();
    };
    const auto dumpOverlay = [=](const QString &tag) {
        auto rectStr = [](const QRect &r) {
            return QStringLiteral("(%1,%2 %3x%4)")
                .arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
        };
        info(tag + QStringLiteral(".overlay"),
             m_lyricOverlay ? rectStr(m_lyricOverlay->geometry())
                            : QStringLiteral("null"));
        info(tag + QStringLiteral(".phase"),
             m_lyricOverlay
                 ? QString::number(int(m_lyricOverlay->phase()))
                 : QStringLiteral("-1"));
        info(tag + QStringLiteral(".hideOffset"),
             m_lyricOverlay ? QString::number(m_lyricOverlay->hideOffset())
                            : QStringLiteral("-1"));
        info(tag + QStringLiteral(".playbar"), rectStr(
             QRect(m_playBar->mapTo(window(), QPoint(0, 0)), m_playBar->size())));
    };

    if (mode == QLatin1String("geometry")) {
        // ── 终态几何断言（开 → 断言 → 关 → 断言回位）──
        QTimer::singleShot(3200, this, [=] {
#ifdef Q_OS_WIN
            const WId before = internalWinId();
            check("empty-quick-widget", m_lyricHost->viewAlive()
                  && m_lyricHost->lyricSource().isEmpty() && !m_lyricHost->stageRootItem());
#endif
            openLyricPage();
            dumpOverlay(QStringLiteral("t0-open-issued"));
            QTimer::singleShot(200, this, [=] {
                // 动画在途采样（INFO：饿死环境下可能已贴终态/未动，均不判 FAIL）
                info(QStringLiteral("slide-in-flight-y"),
                     QString::number(m_lyricOverlay->geometry().y()));
            });
            QTimer::singleShot(1000, this, [=] {
                dumpOverlay(QStringLiteral("t1-open-settled"));
#ifdef Q_OS_WIN
                check("first-open-keeps-native-window", before && internalWinId() == before);
#endif
                check("overlay-open-settled", m_lyricOverlay->isOpen());
                check("overlay-covers-central",
                      m_lyricOverlay->geometry() == centralWidget()->geometry());
                // 舞台 y0（覆盖层铺满 central 含 title 栏带）
                check("stage-y0", m_lyricHost->isVisible()
                      && m_lyricHost->mapTo(window(), QPoint(0, 0)).y() == 0);
                // 覆盖播放条：贴底全宽 78px
                const QRect pbWin(m_playBar->mapTo(window(), QPoint(0, 0)),
                                  m_playBar->size());
                check("playbar-height78", m_playBar->isVisible()
                      && m_playBar->height() == 78);
                check("playbar-fullwidth", pbWin.x() == 0
                      && m_playBar->width() >= window()->width() - 4);
                check("playbar-bottom-aligned", pbWin.y()
                      == window()->height() - 78);
                // 核对顶部按键位置以及 macOS 窗口控件的预留空间。
                const QList<QWidget *> chrome = m_lyricOverlay->chromeButtons();
                check("collapse-btn-pos", chrome.size() == 4
                      && chrome.at(0)->isVisible()
                      && chrome.at(0)->mapTo(window(), QPoint(0, 0))
                         == QPoint(20, chrome.at(0)->y()));
                check("theme-btn-x62", chrome.at(1)->isVisible()
                      && chrome.at(1)->mapTo(window(), QPoint(0, 0)).x() == 62);
                check("style-btn-x104", chrome.at(2)->isVisible()
                      && chrome.at(2)->mapTo(window(), QPoint(0, 0)).x() == 104);
                // 无译文时保留入口、禁用按钮；有译文的显示与收起由歌词插件 follow 覆盖。
                check("translate-btn-pos", chrome.at(3)->isVisible() && !chrome.at(3)->isEnabled()
                      && chrome.at(3)->size() == chrome.at(2)->size()
                      && chrome.at(3)->x() - chrome.at(2)->x() == chrome.at(2)->x() - chrome.at(1)->x()
                      && chrome.at(3)->geometry().center().y() == chrome.at(2)->geometry().center().y());
                // 标签行语义（推翻歌词界面期窗口栏「右行隐/左行留」）：沉浸+舞台
                // = 左行（后退/前进/面包屑）与分割线隐去、右行（全屏/设置）
                // 保留浮于舞台
                check("titlebar-immersive", m_titleBar->immersive()
                      && m_titleBar->stageMode()
                      && !m_titleBar->backButton()->isVisible()
                      && !m_titleBar->breadcrumbLabel()->isVisible()
                      && m_titleBar->fullScreenButton()->isVisible()
                      && m_titleBar->settingsButton()->isVisible());
                closeLyricPage();
                QTimer::singleShot(200, this, [=] {
                    info(QStringLiteral("slide-out-flight-y"),
                         QString::number(m_lyricOverlay->geometry().y()));
                });
                QTimer::singleShot(1000, this, [=] {
                    dumpOverlay(QStringLiteral("t2-closed-settled"));
                    check("overlay-closed", m_lyricOverlay->phase()
                          == LyricOverlayWidget::Phase::Closed);
                    check("playbar-restored-main",
                          m_playBar->parentWidget() != m_lyricOverlay
                          && m_playBar->isVisible()
                          && m_playBar->parentWidget() != nullptr);
                    check("titlebar-immersive-off", !m_titleBar->immersive()
                          && !m_titleBar->stageMode());
                    qInfo() << "[lyric3] geometry sequence done";
                    QTimer::singleShot(400, this, [] { QApplication::quit(); });
                });
            });
        });
        return;
    }

    if (mode == QLatin1String("timing")) {
        // ── 隐藏时序断言（hideDelay.interval=3000 / Behavior 500ms OutExpo）──
        const bool hideGuiBefore = Style::instance()->lyricHideGui();
        QTimer::singleShot(3200, this, [=] {
            Style::instance()->set_lyricHideGui(true);
            m_lyricOverlay->setAutoHideEnabled(true);   // 落定时启动 3s 静止窗
            openLyricPage();
            QTimer::singleShot(1100, this, [=] {
                check("timing-open-settled", m_lyricOverlay->isOpen());
                check("timing-not-hidden-yet", m_lyricOverlay->hideOffset() == 0);
                dumpOverlay(QStringLiteral("t0-settled"));
            });
            // 静止 ~1.7s（未达 3s，距 hideDelay 触发尚余 >1s 余量）：必须未隐藏
            QTimer::singleShot(2800, this, [=] {
                check("timing-still-visible-2p3s", m_lyricOverlay->hideOffset() == 0);
            });
            // 静止 ~4.5s（越过 3s 触发 + 500ms 行为动画 + 余量）：必须已滑出
            QTimer::singleShot(5600, this, [=] {
                check("timing-hidden-after-3s", m_lyricOverlay->hideOffset() == 76);
                const QRect pbWin(m_playBar->mapTo(window(), QPoint(0, 0)),
                                  m_playBar->size());
                check("timing-playbar-offscreen", pbWin.y() >= window()->height() - 4);
                const QList<QWidget *> chrome = m_lyricOverlay->chromeButtons();
                check("timing-collapse-btn-offscreen",
                      chrome.at(0)->mapTo(window(), QPoint(0, 0)).y()
                          + chrome.at(0)->height() <= 0);
                dumpOverlay(QStringLiteral("t1-hidden"));
            });
            // 合成 MouseMove → 恢复
            QTimer::singleShot(5800, this, [=] { nudgeMouse(); });
            QTimer::singleShot(6900, this, [=] {
                check("timing-restored-by-mousemove",
                      m_lyricOverlay->hideOffset() == 0);
                const QRect pbWin(m_playBar->mapTo(window(), QPoint(0, 0)),
                                  m_playBar->size());
                check("timing-playbar-back", pbWin.y()
                      == window()->height() - 78);
                dumpOverlay(QStringLiteral("t2-restored"));
                // lyricHideGui 关 = 永不自动隐藏
                Style::instance()->set_lyricHideGui(false);
                m_lyricOverlay->setAutoHideEnabled(false);
                QTimer::singleShot(3800, this, [=] {
                    check("timing-no-autowithout-hidegui",
                          m_lyricOverlay->hideOffset() == 0);
                    Style::instance()->set_lyricHideGui(hideGuiBefore);
                    m_lyricOverlay->setAutoHideEnabled(hideGuiBefore);
                    closeLyricPage();
                    QTimer::singleShot(1000, this, [=] {
                        check("timing-closed-clean",
                              m_lyricOverlay->phase()
                                  == LyricOverlayWidget::Phase::Closed
                              && m_playBar->parentWidget() != m_lyricOverlay);
                        qInfo() << "[lyric3] timing sequence done";
                        QTimer::singleShot(400, this, [] { QApplication::quit(); });
                    });
                });
            });
        });
        return;
    }

    if (mode == QLatin1String("ink")) {
        QTimer::singleShot(1400, this, [this, check, shot] {
            openLyricPage();
            QTimer::singleShot(1100, this, [this, check, shot] {
                const auto lightInk = [](QWidget *widget) {
                    if (!widget)
                        return false;
                    QImage frame(widget->size(), QImage::Format_ARGB32_Premultiplied);
                    frame.fill(Qt::transparent);
                    widget->render(&frame, {}, {}, QWidget::DrawChildren);
                    for (int y = 0; y < frame.height(); ++y)
                        for (int x = 0; x < frame.width(); ++x) {
                            const QColor ink = frame.pixelColor(x, y);
                            if (ink.alpha() > 200 && qAbs(ink.red() - 238) < 6
                                && qAbs(ink.green() - 238) < 6 && qAbs(ink.blue() - 238) < 6)
                                return true;
                        }
                    return false;
                };
                for (const bool dark : {false, true}) {
                    QWTheme::instance()->setDark(dark);
                    const auto tag = dark ? QStringLiteral("dark-") : QStringLiteral("light-");
                    check(tag + "left", lightInk(m_lyricOverlay->chromeButtons().first()));
                    check(tag + "right", lightInk(m_titleBar->fullScreenButton())
                          && lightInk(m_titleBar->settingsButton()));
                    check(tag + "buttons", lightInk(m_playBar->queueButton())
                          && lightInk(m_playBar->optionsButton())
                          && lightInk(m_playBar->findChild<QWButton *>("playToggle")));
                    const QColor backing = m_playBar->grab().toImage().pixelColor(5, 5);
                    check(tag + "surface", backing.lightness() < 112 && backing.alpha() > 160);
                    int matching = 0;
                    for (auto *label : m_playBar->findChildren<QLabel *>()) {
                        if (label->objectName().startsWith("nowPlaying")
                            && label->palette().color(QPalette::WindowText) == QColor(238, 238, 238))
                            ++matching;
                    }
                    check(tag + "labels", matching == 4);
                    shot(tag + "lyrics");
                }
                closeLyricPage();
                QTimer::singleShot(900, this, [this, check] {
                    QWTheme::instance()->setDark(false);
                    check("normal-buttons", !m_playBar->queueButton()->property("lyricChrome").toBool()
                          && !m_titleBar->settingsButton()->property("lyricChrome").toBool());
                    const auto *title = m_playBar->findChild<QLabel *>("nowPlaying");
                    check("normal-title", title && title->palette().color(QPalette::WindowText)
                          == QWTheme::instance()->color(QWTheme::Role::Ink));
                    QApplication::quit();
                });
            });
        });
        return;
    }

    if (mode == QLatin1String("shots")) {
        // ── 全态截图序列（逐张人工 Read 核验）──
        QTimer::singleShot(3200, this, [=] {
            resize(1140, 760);
            openLyricPage();
            QTimer::singleShot(1100, this, [=] {
                shot(QStringLiteral("lyric3-1-full"));
                check("chrome-visible", !m_lyricOverlay->chromeButtons().isEmpty()
                      && m_lyricOverlay->chromeButtons().at(0)->isVisible());
                // 歌词界面对话框（目录真源）
                m_lyricThemeDialog->refreshRows();
                m_lyricThemeDialog->openInWindow();
                QTimer::singleShot(700, this, [=] {
                    if (m_lyricThemeDialog->isVisible())
                        m_lyricThemeDialog->grab().save(
                            dir + QStringLiteral("/lyric3-2-theme-dialog.png"));
                    else
                        shot(QStringLiteral("lyric3-2-theme-dialog"));
                    qInfo() << "[lyric3] shot theme-dialog";
                    m_lyricThemeDialog->reject();
                });
                QTimer::singleShot(1000, this, [this, shot] {
                    // 播放器样式对话框
                    m_lyricHost->setStyleOpen(true);
                });
                QTimer::singleShot(1700, this, [this, shot] {
                    shot(QStringLiteral("lyric3-3-style-dialog"));
                    qInfo() << "[lyric3] shot style-dialog";
                    m_lyricHost->setStyleOpen(false);
                });
                // 浅色主题（全态；先 nudge 重启 3s 静止窗防自然隐藏抢拍）
                QTimer::singleShot(2000, this, [=] { nudgeMouse(); });
                QTimer::singleShot(2100, this, [this] {
                    QWTheme::instance()->setDark(false);
                });
                QTimer::singleShot(2700, this, [this, shot] {
                    shot(QStringLiteral("lyric3-4-light"));
                    QWTheme::instance()->setDark(true);
                });
                // 隐藏态/恢复态：确定性驱动入口（壳跑在真实桌面会话，宿主
                // 鼠标活动会随机重启 hideDelay——产品语义的 3s 静止链路由
                // timing 模式按 hideDelay 全参验证，shots 只取状态断面）
                QTimer::singleShot(3100, this, [=] {
                    check("shots-open-settled", m_lyricOverlay->isOpen());
                    Style::instance()->set_lyricHideGui(true);
                    m_lyricOverlay->setAutoHideEnabled(true);
                });
                QTimer::singleShot(3400, this, [=] { m_lyricOverlay->forceHideChrome(); });
                QTimer::singleShot(3600, this, [=] {
                    shot(QStringLiteral("lyric3-5-hidden"));
                    check("shots-hidden", m_lyricOverlay->hideOffset() == 76);
                });
                QTimer::singleShot(4500, this, [=] { nudgeMouse(); });
                QTimer::singleShot(6200, this, [=] {
                    shot(QStringLiteral("lyric3-6-restored"));
                    check("shots-restored", m_lyricOverlay->hideOffset() == 0);
                    closeLyricPage();
                });
                QTimer::singleShot(8000, this, [=] {
                    shot(QStringLiteral("lyric3-7-main-return"));
                    check("shots-closed", m_lyricOverlay->phase()
                          == LyricOverlayWidget::Phase::Closed
                          && m_playBar->parentWidget() != m_lyricOverlay
                          && m_playBar->isVisible());
                    qInfo() << "[lyric3] shots sequence done";
                    QTimer::singleShot(400, this, [] { QApplication::quit(); });
                });
            });
        });
        return;
    }
    qWarning() << "[lyric3] unknown driver mode" << mode;
}
// ─────────────────────────── 播放条按钮：播放条图标钮圆形统一 ───────────────────────────
// WANMUSIC_CB23_DRIVER=assert|solid|pills|shots|realhover（[:目录]，默认
// /Users/Shared/wanmusic-cb23-shots）：
//   solid  — 播放控制字形的实心像素、分隔及播放状态切换，覆盖浅色、深色、歌词舞台。
//   assert — 播放条全钮圆形统一验收（裁判窗=bar/弹层窗级 grab 上的钮 bbox
//            裁剪。单独截取按钮会丢失样式表的圆角路径）：
//     ① 数值家族：面板 icon 钮 32x32 / 播放钮 #playToggle 36x36 / 音量浮窗
//        #muteToggle 28x28（按钮尺寸契约）+ 标记在场
//        （10 面 icon 钮 iconCircle=true、muteToggle objectName 在场）+
//        QSS 圆形规则文本在场（iconCircle 半边 16 / muteToggle 半边 14）；
//     ② 圆形像素判定（radius==尺寸/2 的渲染级证明）：合成悬停走「真实
//        光标落位」——Qt 6.12 起 State_MouseOver 由平台光标位置合成
//        （WA_UnderMouse/WA_Hover 旗标合成对 QSS :hover 不生效，已用最小
//        探针实证），QCursor::setPos 钮心+事件轮冲刷 → Enter/HoverEnter
//        真派发 → :hover 垫绘制。逐钮悬停帧 vs 指针离场常态帧差分：
//        四缘中点 |Δ|≥6（垫在圆内）+ 四角 |Δ|≤3（垫不占角=正圆，8px 圆
//        角方残留垫角 |Δ|≈12 即 FAIL）；播放钮 Accent 实心圆常态同判
//        =圆形基准在场；muteToggle 弹层窗同法。
//     ③ 浮窗交互域零触碰旁证：options/queue/desktop/volume 四锚点与弹层访问
//        器在场（语义复跑归浮窗交互五模式回归轮）。
//   shots  — 播放条整条 in-app grab ×{常态(光标离场), 悬停(prev 钮)}×
//            {深,浅} 四张（浅拍后 setDark(true) 还原）。
//   realhover — 逐钮真光标悬停帧落档（取证用；offscreen 亦可跑）。
namespace {
void cb23log(const QString &what) { qInfo().noquote() << "[cb23]" << what; }
} // namespace

void ShellWindow::runCb23Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_CB23_DRIVER");
    if (spec.isEmpty() || !m_playBar)
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-cb23-shots"));
    QDir().mkpath(dir);
    cb23log(QStringLiteral("driver start %1 -> %2").arg(mode, dir));

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        cb23log(QStringLiteral("CHECK %1 = %2%3")
                    .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                         detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail)));
    };
    if (mode == "solid") {
        QTimer::singleShot(500, this, [this, dir] {
            runSolid119(this, m_playBar, dir);
            QApplication::quit();
        });
        return;
    }
    if (mode == "pills") {
        QTimer::singleShot(360, this, [this, dir, check] {
            QWidget panel(this);
            panel.setObjectName("centralArea");
            panel.setGeometry(16, 52, 526, 302);
            QList<QPair<QString, QRect>> contours;
            int y = 12;
            for (int h : {24, 31, 38, 52}) {
                auto *play = QWButton::primary("播放", &panel);
                play->setIcon(QWIcon::filledPlayIcon(Qt::white, 18));
                play->setEnabled(h != 24);
                auto *action = QWButton::ghost("重新扫描", &panel);
                if (h == 38) {
                    action->setVariant(QWButton::Variant::Primary);
                    check("pill-primary-switch", action->isPill());
                    action->setVariant(QWButton::Variant::Ghost);
                    action->setDanger(true);
                    action->setText("删除");
                }
                check(QString("pill-default-%1").arg(h), play->isPill() && action->isPill());
                auto *chip = new QWChipButton("喜欢", &panel);
                chip->setCheckable(true);
                chip->setChecked(true);
                int x = 12;
                for (QAbstractButton *b : QList<QAbstractButton *>{play, action, chip}) {
                    b->setGeometry(x, y, 158, h);
                    contours.append({b->text() + QString::number(h), b->geometry()});
                    x += 172;
                }
                y += h + 14;
            }
            QWTabBar tabs(&panel);
            tabs.addTab_("已下载");
            tabs.addTab_("下载任务");
            tabs.setGeometry(12, y, 470, 44);
            tabs.setCurrentIndex(1);
            panel.show();
            const QImage image = panel.grab().toImage();
            check("pill-capture", image.save(dir + "/pills.png"));
            contours.append({"tabs", tabs.tabRect(1).translated(tabs.pos()).adjusted(2, 2, -2, -2)});

            // 从两端逐行扫描第一个异色像素，用像素中心到圆心的距离验证半径。
            // 分数缩放时切线附近半像素的纵向取整，可能放大为多个像素的横向差。
            const auto bg = image.pixelColor(0, 0);
            const qreal dpr = image.devicePixelRatio();
            for (const auto &[name, box] : contours) {
                const QRect pixels = QTransform::fromScale(dpr, dpr).mapRect(box);
                const qreal r = pixels.height() / 2.0;
                qreal error = 0;
                for (int row = 2; row < pixels.height() - 2; ++row) {
                    const qreal dy = row + 0.5 - r;
                    for (bool right : {false, true}) {
                        int x = 0;
                        for (; x <= r; ++x) {
                            const int px = right ? pixels.right() - x : pixels.left() + x;
                            const QColor c = image.pixelColor(px, pixels.top() + row);
                            if (std::max({qAbs(c.red() - bg.red()), qAbs(c.green() - bg.green()),
                                          qAbs(c.blue() - bg.blue())}) >= 5)
                                break;
                        }
                        const qreal measured = std::hypot(r - (x + 0.5), dy);
                        error = qMax(error, x > r ? r : qAbs(measured - r));
                    }
                }
                check("caps-" + name, error < 1.35, QString("max-radius-error=%1px").arg(error, 0, 'f', 2));
            }
            QApplication::quit();
        });
        return;
    }

    const auto waitMs = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    // 真实光标悬停：落位 → 事件轮冲刷（Enter/HoverEnter 合成）→ 返回 frame。
    // 离场点取 (4,60)（窗口左上空白，不在任何播放条钮上）。
    // 定时回调晚于当前栈帧执行，必须按值捕获 waitMs。
    const auto grabAt = [waitMs](QWidget *host, const QPoint &globalPt) -> QImage {
        QCursor::setPos(globalPt);
        QApplication::processEvents();
        waitMs(60);
        QApplication::processEvents();
        return host->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    };

    // 面板本体钮 = 原生窗与播放条宿主相同（弹层内容钮在 QWPopup 独立窗，
    // window() 不同天然排除——播放队列行钮/选项弹层钮不混入）
    QList<QWButton *> inBar;
    const QList<QWButton *> allBtns = m_playBar->findChildren<QWButton *>();
    for (QWButton *b : allBtns)
        if (b && b->window() == m_playBar->window())
            inBar.append(b);
    check("bar-buttons-count", inBar.size() == 12,
          QStringLiteral("count=%1").arg(inBar.size()));

    QTimer::singleShot(1200, this, [this, mode, dir, inBar, check, waitMs, grabAt] {
        struct Subject {
            QWButton *btn;
            QString tag;
            int side;          // 期望边长（按钮 尺寸契约）
            bool filledNormal; // 播放钮 Accent 实心（圆形基准）
            bool inBarHost;    // true=面板本体（bar grab 裁判），false=音量浮窗
        };
        QVector<Subject> subs;
        // 可读 tag：tooltip（钮唯一）→ ASCII 名，fallback icon-N（cycle 钮
        // tooltip 由 refreshCycle 换成 cycleTip 文案，映射可能脱靶）
        const QHash<QString, QString> tipTag = {
            { QStringLiteral("更多"), QStringLiteral("more") },
            { QStringLiteral("平台喜欢"), QStringLiteral("heart") },
            { QStringLiteral("评论"), QStringLiteral("comment") },
            { QStringLiteral("播放循环"), QStringLiteral("cycle") },
            { QStringLiteral("列表循环"), QStringLiteral("cycle") },
            { QStringLiteral("上一首"), QStringLiteral("prev") },
            { QStringLiteral("下一首"), QStringLiteral("next") },
            { QStringLiteral("播放器控制"), QStringLiteral("options") },
            { QStringLiteral("音量"), QStringLiteral("volume") },
            { QStringLiteral("桌面部件"), QStringLiteral("desktop") },
            { QStringLiteral("播放列表"), QStringLiteral("queue") },
            { QStringLiteral("歌曲详情"), QStringLiteral("detail") },
        };
        for (QWButton *b : inBar) {
            const bool isPlay = b->objectName() == QLatin1String("playToggle");
            const QString tag = isPlay ? QStringLiteral("playToggle")
                : tipTag.value(b->toolTip(),
                               QStringLiteral("icon-%1").arg(int(subs.size())));
            subs.append({ b, tag, isPlay ? 36 : 32, isPlay, true });
        }
        QWVolumePopup *vp = m_playBar->volumePopup();
        QWButton *muteBtn = nullptr;
        if (vp) {
            const QList<QWButton *> vBtns = vp->findChildren<QWButton *>();
            for (QWButton *b : vBtns)
                if (b && b->objectName() == QLatin1String("muteToggle"))
                    muteBtn = b;
        }
        check("mute-toggle-present", muteBtn != nullptr, QString());
        if (muteBtn)
            subs.append({ muteBtn, QStringLiteral("muteToggle"), 28, false, false });

        // ① 尺寸家族 + 标记在场 + QSS 圆形规则文本在场
        int sizeOk = 0, markOk = 0;
        for (const Subject &s : subs) {
            const QSize gs = s.btn->size();
            const bool okS = gs.width() == s.side && gs.height() == s.side;
            check(QStringLiteral("size-%1").arg(s.tag), okS,
                  QStringLiteral("%1x%2 expect %3").arg(gs.width()).arg(gs.height()).arg(s.side));
            sizeOk += okS;
            const bool okM = s.filledNormal
                ? s.btn->objectName() == QLatin1String("playToggle")
                : s.btn->objectName() == QLatin1String("muteToggle")
                    || s.btn->property("iconCircle").toBool();
            check(QStringLiteral("circle-mark-%1").arg(s.tag), okM, QString());
            markOk += okM;
        }
        const QString appQss = this->styleSheet();
        check("qss-rule-iconCircle",
              appQss.contains(QLatin1String("iconCircle=\"true\"] { border-radius: 16px; }")),
              QString());
        check("qss-rule-muteToggle",
              appQss.contains(QLatin1String("QPushButton#muteToggle { border-radius: 14px; }")),
              QString());

        // 空队列时不可用的按钮先检查悬停，再临时启用以测量真实轮廓。
        QList<QWButton *> disabled;
        for (const auto &s : subs) {
            if (s.tag != "comment" && s.tag != "more" && s.tag != "heart") continue;
            check(s.tag + "-disabled-empty", !s.btn->isEnabled(), {});
            const auto normal = grabAt(s.btn, QPoint(4, 60));
            const auto hover = grabAt(s.btn, s.btn->mapToGlobal(s.btn->rect().center()));
            check(s.tag + "-disabled-no-hover", !normal.isNull() && normal == hover, {});
            QCursor::setPos(QPoint(4, 60));
            QApplication::processEvents();
            if (!s.btn->isEnabled()) {
                disabled << s.btn;
                s.btn->setEnabled(true);
            }
        }

        // —— 裁判帧 ——
        const QImage barNormal = grabAt(m_playBar, QPoint(4, 60));   // 指针离场
        barNormal.save(QStringLiteral("%1/cb23-assert-bar-normal.png").arg(dir));
        // 滚动页在圆钮下透出的颜色不是常量。用同位置、无子控件的栏底逐角对照。
        QPixmap bareBar(barNormal.size());
        bareBar.setDevicePixelRatio(barNormal.devicePixelRatio());
        m_playBar->render(&bareBar, {}, {}, QWidget::DrawWindowBackground);
        const auto backing = bareBar.toImage();

        // ② 圆形像素判定（样本与阈值见批注：缘内 (1,C) 距心 S/2−1 ∈ 圆内避
        //    字形带；角外 (2,2) 距心 √2(S/2−2) > S/2；垫深 6%白/5%黑 → 缘内
        //    |Δ|≥6、角外 |Δ|≤3；radius 14 误用 32 钮则缘内 |Δ|<6 同 FAIL）
        const auto deltas = [](const QImage &a, const QImage &b, QPoint pt) {
            const QColor ca = a.pixelColor(pt), cb = b.pixelColor(pt);
            return qMax(qMax(qAbs(ca.red() - cb.red()), qAbs(ca.green() - cb.green())),
                        qAbs(ca.blue() - cb.blue()));
        };
        const auto circleCheck = [&](const QImage &normal, const QImage &hover,
                                     const QPoint &origin, int S, bool filledNormal,
                                     const QString &tag) {
            const int C = S / 2;
            const qreal dpr = hover.devicePixelRatio();
            const auto sc = [&dpr](QPoint p) {
                return QPoint(int(p.x() * dpr), int(p.y() * dpr));
            };
            const QPoint mids[4] = { sc(origin + QPoint(1, C)), sc(origin + QPoint(S - 2, C)),
                                     sc(origin + QPoint(C, 1)), sc(origin + QPoint(C, S - 2)) };
            const QPoint cors[4] = { sc(origin + QPoint(2, 2)), sc(origin + QPoint(S - 3, 2)),
                                     sc(origin + QPoint(2, S - 3)), sc(origin + QPoint(S - 3, S - 3)) };
            bool ok = true;
            QString det;
            if (filledNormal) {
                // 播放钮（圆形基准）：常态 Accent 实心——四角=底色、四缘=Accent
                for (int i = 0; i < 4; ++i) {
                    const QColor cm = normal.pixelColor(mids[i]);
                    const QColor cc = normal.pixelColor(cors[i]);
                    const bool midAccent = cm.red() > 150 && cm.green() < 120;
                    const bool corBg = cc == backing.pixelColor(cors[i]);
                    ok = ok && midAccent && corBg;
                    det += QStringLiteral("mid%1=%2,%3,%4 cornerΔ=%5 ").arg(i).arg(cm.red())
                               .arg(cm.green()).arg(cm.blue()).arg(deltas(normal, backing, cors[i]));
                }
            } else {
                // icon 钮：hover−常态差分——缘内垫在、角外垫不占
                for (int i = 0; i < 4; ++i) {
                    const int dm = deltas(normal, hover, mids[i]);
                    const int dc = deltas(normal, hover, cors[i]);
                    ok = ok && dm >= 6 && dc <= 3;
                    det += QStringLiteral("m%1=%2 c%3=%4 ").arg(i).arg(dm).arg(i).arg(dc);
                }
            }
            check(QStringLiteral("circle-pixels-%1").arg(tag), ok, det);
            return ok;
        };

        int circOk = 0, circTotal = 0;
        const QString shotHoverTag =
            QStringLiteral("prev");   // shots 模式的悬停演示钮（<上一首> 运输行）
        for (const Subject &s : subs) {
            if (!s.inBarHost)
                continue;
            ++circTotal;
            const QPoint origin = s.btn->mapTo(m_playBar, QPoint(0, 0));
            const QPoint center = origin + QPoint(s.side / 2, s.side / 2);
            const QImage hover = grabAt(m_playBar, m_playBar->mapToGlobal(center));
            hover.save(QStringLiteral("%1/cb23-hoverbar-%2.png").arg(dir, s.tag));
            const bool ok = circleCheck(barNormal, hover, origin, s.side,
                                        s.filledNormal, s.tag);
            cb23log(QStringLiteral("probe %1 origin=%2,%3 geom=%4,%5 underMouse=%6")
                        .arg(s.tag).arg(origin.x()).arg(origin.y())
                        .arg(s.btn->geometry().x()).arg(s.btn->geometry().y())
                        .arg(s.btn->underMouse()));
            circOk += ok;
            if (mode == QLatin1String("shots") && s.tag == shotHoverTag)
                hover.save(QStringLiteral("%1/cb23-shot-hover-frame.png").arg(dir));
            if (mode == QLatin1String("realhover"))
                continue;
            // 指针离场复原（下一钮落位前回到空白）
            QCursor::setPos(QPoint(4, 60));
            QApplication::processEvents();
        }

        for (auto *button : disabled) button->setEnabled(false);

        // 静音按钮随窗内浮层接收真实悬停，直接判定圆形轮廓。
        if (muteBtn && vp) {
            QCursor::setPos(QPoint(4, 60));
            QApplication::processEvents();
            vp->anchorClicked();   // 开 + 常开
            waitMs(420);           // 入场动画沉降
            const QPoint mOrigin = muteBtn->mapTo(vp, QPoint(0, 0));
            const QPoint mCenter = mOrigin + QPoint(14, 14);
            const QImage popNormal = grabAt(vp, QPoint(4, 60));
            popNormal.save(QStringLiteral("%1/cb23-mute-normal.png").arg(dir));
            QCursor::setPos(vp->mapToGlobal(mCenter));
            QApplication::processEvents();
            waitMs(200);
            QApplication::processEvents();
            const QImage popHover = vp->grab().toImage().convertToFormat(QImage::Format_ARGB32);
            popHover.save(QStringLiteral("%1/cb23-mute-hover.png").arg(dir));
            check("mute-window-child", !vp->isWindow() && !vp->windowHandle()
                  && vp->parentWidget() == this && muteBtn->underMouse(), QString());
            circOk += circleCheck(popNormal, popHover, mOrigin, 28, false,
                                  QStringLiteral("muteToggle"));
            ++circTotal;
            vp->close();
            QCursor::setPos(QPoint(4, 60));
            QApplication::processEvents();
        }

        // ③ 浮窗交互域零触碰旁证（弹层语义复跑归浮窗交互五模式回归轮）
        check("fw14-anchors-present",
              m_playBar->optionsButton() && m_playBar->queueButton()
                  && m_playBar->desktopButton() && m_playBar->volumePopup(),
              QString());

        check("summary",
              sizeOk == subs.size() && markOk == subs.size() && circOk == circTotal,
              QStringLiteral("size=%1/%2 mark=%3/%2 circle=%4/%3")
                  .arg(sizeOk).arg(subs.size()).arg(markOk).arg(circOk));
        waitMs(150);

        if (mode == QLatin1String("shots")) {
            // —— shots：整条 ×{常态(光标离场), 悬停(prev 钮)}×{深,浅} ——
            const auto shotBar = [&](const QString &themeTag) {
                const QString npath = QStringLiteral("%1/cb23-bar-%2-normal.png").arg(dir, themeTag);
                bool okN = m_playBar->grab().save(npath);
                check(QStringLiteral("bar-shot-%1-normal").arg(themeTag), okN, npath);
                for (const QWButton *b : inBar) {
                    if ((b->toolTip() == QStringLiteral("上一首"))) {
                        const QPoint g = b->mapToGlobal(b->rect().center());
                        QCursor::setPos(g);
                        QApplication::processEvents();
                        waitMs(60);
                        QApplication::processEvents();
                        const QString hpath = QStringLiteral("%1/cb23-bar-%2-hover.png").arg(dir, themeTag);
                        const bool okH = m_playBar->grab().save(hpath);
                        check(QStringLiteral("bar-shot-%1-hover").arg(themeTag), okH, hpath);
                        break;
                    }
                }
                QCursor::setPos(QPoint(4, 60));
                QApplication::processEvents();
            };
            shotBar(QStringLiteral("dark"));
            QWTheme::instance()->setDark(false);
            waitMs(220);
            shotBar(QStringLiteral("light"));
            QWTheme::instance()->setDark(true);
            waitMs(150);
            cb23log(QStringLiteral("driver end"));
            QTimer::singleShot(300, this, [] { qApp->quit(); });
            return;
        }

        cb23log(QStringLiteral("driver end"));
        QTimer::singleShot(300, this, [] { qApp->quit(); });
    });
    QTimer::singleShot(mode == QLatin1String("shots") ? 30000 : 60000, this,
                       [] { qApp->quit(); });
}

// ─────────────────────────── 封面：播放条封面悬停展开/收起覆盖层 ───────────────────────────
// （悬停封面浮半透明 scrim+居中切换图标，点击走既有
// toggleLyricsRequested；实现=QWCoverBox 内聚 CoverHoverOverlay，与内置
// loading 弧线互斥——loading 在播悬停层不抢）
// WANMUSIC_CV24_DRIVER=assert|shots（[:目录]，默认 /Users/Shared/wanmusic-cv24-shots）：
//   assert — 七面断言（真实光标落位驱动 Enter——播放条按钮同法：Qt 6.12 起
//     State_MouseOver 由平台光标位置合成，offscreen 普通窗 Enter 可达）：
//     ① 探针在场+初始图标=maximize-2（展开语义）+悬停前覆盖层隐藏；
//     ② 光标落位封面 → 淡入终态（>140ms 沉降）：可见+opacity=1+bbox=封面
//        （覆盖层 rect==封面 rect 且全局中心同点）+图标居中（墨迹紧盒中心
//        ==覆盖层中心，与 paint 同源计算）+scrim 像素差分（scrim 内缘点
//        悬停 vs 离场 |Δ|≥8；圆角外角点 |Δ|≤3——scrim 同形裁切的渲染证明）；
//     ③ 点击覆盖层 → clicked+toggleLyricsRequested 双捕获 +1 → 歌词页真开
//        （420ms 滑入沉降后 isOpen）→图标语义翻 minimize-2（收起）→歌词
//        覆盖态内二次悬停可见+点击 →真关（沉降后 !active）→图标还原；
//     ④ 光标离场 → 淡出终态隐藏（opacity=0）；
//     ⑤ loading 互斥模拟：setLoading(true) → 悬停被压制（隐藏不抢）；
//        setLoading(false) 光标未动 → 自动浮现（生命周期闭环）；
//     ⑥ 覆盖层隐藏态点击封面本体（原 mousePressEvent 路径回归锚）→
//        toggle 同链两次（开/关）捕获计数对账。
//   shots — 悬停态 in-app grab ×{深,浅}（整条+封面特写；合成渐变位图当
//     封面素材，不依赖音源；浅拍后 setDark(true) 还原）。
namespace {
void cv24log(const QString &what) { qInfo().noquote() << "[cv24]" << what; }
} // namespace

void ShellWindow::runCv24Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_CV24_DRIVER");
    if (spec.isEmpty() || !m_playBar || !m_playBar->coverProbe())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-cv24-shots"));
    QDir().mkpath(dir);
    cv24log(QStringLiteral("driver start %1 -> %2").arg(mode, dir));

    // 在回调内创建工具函数，避免捕获已经销毁的局部变量。
    QTimer::singleShot(1200, this, [this, mode, dir] {
        const auto check = [](const QString &name, bool ok,
                              const QString &detail = QString()) {
            cv24log(QStringLiteral("CHECK %1 = %2%3")
                        .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                             detail.isEmpty() ? QString()
                                              : QStringLiteral(" (%1)").arg(detail)));
        };
        const auto waitMs = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        // 真实光标落位 → 事件轮冲刷（Enter/HoverEnter 合成——播放条按钮 grabAt 同法）
        const auto settleAt = [&waitMs](const QPoint &globalPt) {
            QCursor::setPos(globalPt);
            QApplication::processEvents();
            waitMs(60);
            QApplication::processEvents();
        };
        const auto leaveBar = [&waitMs, &settleAt] {
            settleAt(QPoint(4, 60));   // 窗口左上空白（不在封面/任何钮上）
            waitMs(240);               // > 140ms 淡出 + 沉降
        };

        QWCoverBox *cover = m_playBar->coverProbe();
        // 素材：合成渐变位图当封面（不依赖真实音源加载；setCoverPixmap 与
        // 真实封面同函数同路径）
        QPixmap art(80, 80);
        {
            QPainter pa(&art);
            QLinearGradient g(0, 0, 80, 80);
            g.setColorAt(0, QColor(0x30, 0x6b, 0x8f));
            g.setColorAt(1, QColor(0x8f, 0x4a, 0x30));
            pa.fillRect(0, 0, 80, 80, g);
        }
        cover->setCoverPixmap(art);
        leaveBar();   // 基线：光标离场

        // 信号捕获（驱动段内；两信号各一计数——覆盖层转发链与壳消费链对账）
        int clickedCount = 0, toggleCount = 0;
        connect(cover, &QWCoverBox::clicked, this,
                [&clickedCount] { ++clickedCount; }, Qt::DirectConnection);
        connect(m_playBar, &PlayBarWidget::toggleLyricsRequested, this,
                [&toggleCount] { ++toggleCount; }, Qt::DirectConnection);

        // ① 探针在场 + 初始语义 + 悬停前隐藏
        check("probe-present", cover->hoverOverlayProbe() != nullptr, QString());
        check("icon-initial-expand",
              cover->hoverIconName() == QLatin1String("maximize-2"),
              cover->hoverIconName());
        check("hidden-before-hover",
              !cover->isHoverOverlayShown()
                  && qFuzzyIsNull(static_cast<float>(cover->hoverOpacity())),
              QString());

        // ② 光标落位 → 淡入终态 + bbox/居中/scrim 像素
        const QPoint coverCenterG = cover->mapToGlobal(cover->rect().center());
        settleAt(coverCenterG);
        waitMs(260);   // > 140ms 浮现动画 + 沉降
        QApplication::processEvents();
        check("visible-after-hover", cover->isHoverOverlayShown(),
              QStringLiteral("opacity=%1").arg(cover->hoverOpacity()));
        check("fadein-terminal", qFuzzyCompare(cover->hoverOpacity(), 1.0),
              QStringLiteral("opacity=%1").arg(cover->hoverOpacity()));
        QWidget *ov = cover->hoverOverlayProbe();
        const bool bboxOk = ov
            && ov->geometry() == QRect(0, 0, cover->width(), cover->height())
            && ov->mapToGlobal(ov->rect().center())
                == cover->mapToGlobal(cover->rect().center());
        check("bbox-equals-cover", bboxOk,
              ov ? QStringLiteral("geom=%1,%2,%3x%4")
                       .arg(ov->geometry().x()).arg(ov->geometry().y())
                       .arg(ov->geometry().width()).arg(ov->geometry().height())
                 : QString());
        const QRectF gr = cover->hoverGlyphRect();
        const QPointF oc(QRectF(ov ? ov->rect() : QRect()).center());
        check("glyph-centered",
              gr.isValid() && (gr.center() - oc).manhattanLength() <= 0.5,
              QStringLiteral("glyphCenter=%1,%2 overlayCenter=%3,%4")
                  .arg(gr.center().x()).arg(gr.center().y()).arg(oc.x()).arg(oc.y()));
        // scrim 像素差分（悬停帧 vs 离场帧）：scrim 内缘点在（圆角路径内、
        // 字形带外）|Δ|≥8；圆角外角点 |Δ|≤3（同形裁切=无方角溢出）
        const QImage hoverFrame =
            m_playBar->grab().toImage().convertToFormat(QImage::Format_ARGB32);
        hoverFrame.save(QStringLiteral("%1/cv24-assert-hover-frame.png").arg(dir));
        leaveBar();
        const QImage normalFrame =
            m_playBar->grab().toImage().convertToFormat(QImage::Format_ARGB32);
        normalFrame.save(QStringLiteral("%1/cv24-assert-normal-frame.png").arg(dir));
        if (!hoverFrame.isNull() && !normalFrame.isNull()) {
            const qreal dpr = hoverFrame.devicePixelRatio();
            const auto at = [dpr](const QPoint &p) {
                return QPoint(int(p.x() * dpr), int(p.y() * dpr));
            };
            const auto delta = [&](const QPoint &playBarPt) {
                const QColor a = hoverFrame.pixelColor(at(playBarPt));
                const QColor b = normalFrame.pixelColor(at(playBarPt));
                return qMax(qMax(qAbs(a.red() - b.red()), qAbs(a.green() - b.green())),
                            qAbs(a.blue() - b.blue()));
            };
            const QPoint inScrim = cover->mapTo(m_playBar, QPoint(2, 20));
            const QPoint outCorner = cover->mapTo(m_playBar, QPoint(1, 1));
            const int dIn = delta(inScrim), dOut = delta(outCorner);
            check("scrim-pixels", dIn >= 8 && dOut <= 3,
                  QStringLiteral("in=%1 out=%2").arg(dIn).arg(dOut));
        } else {
            check("scrim-pixels", false, QStringLiteral("grab null"));
        }

        // ③ 点击覆盖层 → 信号捕获 + 歌词页真开 + 语义翻面
        settleAt(coverCenterG);
        waitMs(220);   // 浮现沉降（覆盖层可见期点击 = 真实接收者即覆盖层）
        QApplication::processEvents();
        const auto sendClick = [](QWidget *w, const QPointF &pos) {
            QMouseEvent press(QEvent::MouseButtonPress, pos,
                              w->mapToGlobal(pos.toPoint()), Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(w, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, pos,
                                w->mapToGlobal(pos.toPoint()), Qt::LeftButton,
                                Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(w, &release);
            QApplication::processEvents();
        };
        if (ov && ov->isVisible())
            sendClick(ov, QPointF(ov->width() / 2.0, ov->height() / 2.0));
        check("overlay-click-captured",
              clickedCount >= 1 && toggleCount >= 1,
              QStringLiteral("clicked=%1 toggle=%2").arg(clickedCount).arg(toggleCount));
        waitMs(900);   // 420ms 滑入 + 沉降
        check("lyric-page-open", m_lyricOverlay && m_lyricOverlay->isOpen(), QString());
        check("icon-collapse-in-lyric",
              cover->hoverIconName() == QLatin1String("minimize-2"),
              cover->hoverIconName());
        // 歌词覆盖态内：播放条封面同层可见，悬停语义不变
        settleAt(cover->mapToGlobal(cover->rect().center()));
        waitMs(260);
        QApplication::processEvents();
        check("visible-in-overlay-mode", cover->isHoverOverlayShown(),
              QStringLiteral("opacity=%1").arg(cover->hoverOpacity()));
        QWidget *ov2 = cover->hoverOverlayProbe();
        if (ov2 && ov2->isVisible())
            sendClick(ov2, QPointF(ov2->width() / 2.0, ov2->height() / 2.0));
        waitMs(900);   // 420ms 滑出 + 沉降（播放条回位）
        check("lyric-page-closed", m_lyricOverlay && !m_lyricOverlay->active(),
              QStringLiteral("phase=%1").arg(m_lyricOverlay
                  ? int(m_lyricOverlay->phase()) : -1));
        check("icon-expand-restored",
              cover->hoverIconName() == QLatin1String("maximize-2"),
              cover->hoverIconName());

        // ④ 光标离场 → 淡出终态隐藏
        leaveBar();
        check("hidden-after-leave",
              !cover->isHoverOverlayShown()
                  && qFuzzyIsNull(static_cast<float>(cover->hoverOpacity())),
              QString());

        // ⑤ loading 互斥模拟（setLoading 即加载态生命周期注入点）
        cover->setLoading(true);
        settleAt(cover->mapToGlobal(cover->rect().center()));
        waitMs(260);
        QApplication::processEvents();
        check("suppressed-while-loading",
              !cover->isHoverOverlayShown()
                  && qFuzzyIsNull(static_cast<float>(cover->hoverOpacity())),
              QStringLiteral("loading=%1").arg(cover->isLoading()));
        cover->setLoading(false);
        waitMs(260);   // 光标未动（仍在封面）→ 自动浮现
        QApplication::processEvents();
        check("resumes-after-loading", cover->isHoverOverlayShown(),
              QStringLiteral("cursorInside loading=%1 opacity=%2")
                  .arg(cover->isLoading()).arg(cover->hoverOpacity()));
        leaveBar();

        // ⑥ 覆盖层隐藏态点击封面本体（原 mousePressEvent 路径回归锚，
        //    开/关两拍，捕获计数与 ③ 对账）
        sendClick(cover, QPointF(cover->width() / 2.0, cover->height() / 2.0));
        waitMs(900);
        check("body-click-open", m_lyricOverlay && m_lyricOverlay->isOpen(),
              QStringLiteral("clicked=%1 toggle=%2").arg(clickedCount).arg(toggleCount));
        sendClick(cover, QPointF(cover->width() / 2.0, cover->height() / 2.0));
        waitMs(900);
        check("body-click-close", m_lyricOverlay && !m_lyricOverlay->active(), QString());
        check("signal-ledger",
              clickedCount == 4 && toggleCount == 4,
              QStringLiteral("clicked=%1 toggle=%2").arg(clickedCount).arg(toggleCount));

        if (mode == QLatin1String("shots")) {
            // —— shots：悬停态整条 + 封面特写 ×{深,浅}（浅拍后还原深色）——
            const auto shotHover = [&](const QString &themeTag) {
                settleAt(cover->mapToGlobal(cover->rect().center()));
                waitMs(260);
                QApplication::processEvents();
                const QImage bar =
                    m_playBar->grab().toImage().convertToFormat(QImage::Format_ARGB32);
                const bool okBar = bar.save(
                    QStringLiteral("%1/cv24-hover-%2-bar.png").arg(dir, themeTag));
                check(QStringLiteral("shot-%1-bar").arg(themeTag), okBar, QString());
                // 封面特写（外扩 12px，DPR 映射裁剪）
                const qreal dpr = bar.devicePixelRatio();
                const QRect g = cover->geometry()
                                    .adjusted(-12, -12, 12, 12)
                                    .intersected(m_playBar->rect());
                const bool okCrop = bar
                    .copy(int(g.x() * dpr), int(g.y() * dpr),
                          int(g.width() * dpr), int(g.height() * dpr))
                    .save(QStringLiteral("%1/cv24-hover-%2-cover.png").arg(dir, themeTag));
                check(QStringLiteral("shot-%1-cover").arg(themeTag), okCrop, QString());
                leaveBar();
            };
            shotHover(QStringLiteral("dark"));
            QWTheme::instance()->setDark(false);
            waitMs(220);
            shotHover(QStringLiteral("light"));
            QWTheme::instance()->setDark(true);
            waitMs(150);
        }

        cv24log(QStringLiteral("driver end"));
        QTimer::singleShot(300, this, [] { qApp->quit(); });
    });
    QTimer::singleShot(60000, this, [] { qApp->quit(); });
}
