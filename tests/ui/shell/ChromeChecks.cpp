// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "StyleChecks.h"
#include "widgets/shell/LyricOverlayWidget.h"
#include "widgets/shell/ShellChromeProbe.h"
#include "widgets/Style.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWElidedLabel.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/pages/settings/SettingsPage.h"
#include "widgets/shell/LyricDialogs.h"
#include "widgets/shell/LyricPageHost.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/ShellWindow.h"
#include "widgets/shell/TitleBarWidget.h"
#include <QWKWidgets/widgetwindowagent.h>

// ─────────────────────────── 验收驱动 ───────────────────────────

void ShellWindow::runB9Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_B9_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-b9-shots"));
    qInfo() << "[b9] driver start" << mode << dir;
    const auto shot = [this, dir](const QString &name) {
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        if (grab().save(path))
            qInfo() << "[b9] shot" << name;
        else
            qWarning() << "[b9] shot FAILED" << path;
    };
    // QWDialog 是窗内浮层：优先抓弹窗本体（E2E login 驱动同款）
    const auto shotModal = [this, dir, shot](const QString &name) {
        if (QWidget *modal = QWDialogHost::instance()->top())
            modal->grab().save(dir + QStringLiteral("/%1.png").arg(name));
        else
            shot(name);
    };
    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << QStringLiteral("[b9] CHECK %1 = %2")
                                 .arg(name, ok ? QStringLiteral("ok")
                                               : QStringLiteral("FAIL"));
    };
    if (mode != QLatin1String("shots")) {
        qWarning() << "[b9] unknown mode" << mode;
        return;
    }
    QTimer::singleShot(3000, this, [=] {
        shot(QStringLiteral("b9-1-main-dark"));
        openPage(PageAccount);
        QTimer::singleShot(700, this, [=] {
            shot(QStringLiteral("b9-2-account"));
            if (!m_localMode)
                toggleLibraryMode();
            QTimer::singleShot(400, this, [=] {
                openPage(PageLocalHome);
                QTimer::singleShot(700, this, [=] {
                    shot(QStringLiteral("b9-3-local-home"));
                    openPage(PageFavorites);
                    QTimer::singleShot(700, this, [=] {
                        shot(QStringLiteral("b9-4-favorites"));
                        QWDialog::confirm(QStringLiteral("验收确认"),
                            QStringLiteral("破坏性确认钮取证（ghost+danger 自绘框）。"),
                            [] {}, QStringLiteral("清空收藏夹"), true);
                        QTimer::singleShot(700, this, [=] {
                            shotModal(QStringLiteral("b9-5-danger-dialog"));
                            check("danger-dialog-shown",
                                  QWDialogHost::instance()->top() && !QWDialogHost::instance()->top()->isWindow());
                            if (auto *d = QWDialogHost::instance()->top())
                                d->reject();
                            openSettingsView();
                            QTimer::singleShot(800, this, [=] {
                                shot(QStringLiteral("b9-6-settings"));
                                QWTheme::instance()->setDark(false);
                                QTimer::singleShot(600, this, [=] {
                                    shot(QStringLiteral("b9-7-settings-light"));
                                    QWTheme::instance()->setDark(true);
                                    QTimer::singleShot(400, this, [=] {
                                        closeSettingsView();
                                        qInfo() << "[b9] shots sequence done";
                                        QTimer::singleShot(400, this, [] {
                                            QApplication::quit();
                                        });
                                    });
                                });
                            });
                        });
                    });
                });
            });
        });
    });
}


// 标题栏顶部命中区域与窗口几何。


void ShellWindow::runTb2Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_TB2_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-tb2-shots"));
    qInfo() << "[tb2] driver start" << mode << dir;

    const auto shot = [this, dir](const QString &name) {
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        if (grab().save(path))
            qInfo() << "[tb2] shot" << name;
        else
            qWarning() << "[tb2] shot FAILED" << path;
    };
    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << QStringLiteral("[tb2] CHECK %1 = %2")
                                 .arg(name, ok ? QStringLiteral("ok")
                                               : QStringLiteral("FAIL"));
    };

    if (mode == QLatin1String("title")) {
        QTimer::singleShot(500, this, [this, check, dir] {
            auto *label = m_titleBar->findChild<QWElidedLabel *>("breadcrumb");
            if (!label) {
                check("has-title", false);
                QApplication::quit();
                return;
            }
            // Measure the painted glyphs in title-bar coordinates, including layout rounding.
            const auto measure = [this, label, check, dir](QString name, QString text, bool forward) {
                m_titleBar->setForwardAvailable(forward);
                label->setText(text);
                m_titleBar->layout()->activate();
                const auto shot = m_titleBar->grab();
                const auto pixels = shot.toImage();
                const auto scale = shot.devicePixelRatio();
                const QRect box = label->geometry();
                const auto background = pixels.pixelColor(qRound((box.right() + 2) * scale), pixels.height() / 2);
                int first = pixels.height(), last = -1;
                for (int y = 0; y < pixels.height(); ++y) {
                    for (int x = qRound(box.left() * scale); x < qRound((box.right() + 1) * scale); ++x) {
                        if (qAbs(qGray(pixels.pixel(x, y)) - qGray(background.rgb())) < 72)
                            continue;
                        first = qMin(first, y);
                        last = qMax(last, y);
                        break;
                    }
                }
                const qreal center = (first + last + 1) / (2 * scale);
                const qreal mid = m_titleBar->height() / 2.;
                qInfo() << "[tb2] title" << name << "scale" << scale << box
                        << "ink" << first << last << "center" << center << "expected" << mid;
                check(name + "-ink", first <= last && qAbs(center - mid) <= .5 / scale + .01);
                check(name + "-icons", QRectF(m_backBtn->geometry()).center().y() == mid
                      && (!forward || QRectF(m_titleBar->forwardButton()->geometry()).center().y() == mid));
                check(name + "-shot", shot.save(dir + "/" + name + ".png"));
            };
            measure("local", "本地库 · 歌曲", false);
            measure("home", "首页", true);
            measure("search", "搜索 · 歌手 123", false);
            measure("web", "WebDAV", true);
            measure("long", QStringLiteral("首页 · 歌手与专辑").repeated(30), true);
            check("elided", label->isElided());
            QApplication::quit();
        });
        return;
    }

    if (mode == QLatin1String("geometry")) {
#ifdef Q_OS_MAC
        // macOS：纯几何可离屏验证。QWK 仅使用区域中心作为原生中键中心。
        check("lights-center", macTrafficLightsArea({54, 14}, 48, 32).center() == QPoint(43, 24));
        check("lights-dynamic-size",
              macTrafficLightsArea({60, 16}, 40, 32).center() == QPoint(46, 20));
        check("lights-short-native-bar",
              macTrafficLightsArea({54, 14}, 48, 28).center() == QPoint(43, 21));
#else
        // 用未显示的窗口切换状态，离屏后端同样能验证系统按钮布局与显隐。
        QWidget frame;
        TitleBarWidget bar(&frame);
        bar.resize(900, 48);
        auto *min = bar.minimizeButton();
        auto *max = bar.maximizeButton();
        auto *close = bar.closeButton();
        check("native-frame-no-duplicates", min->isHidden() && max->isHidden() && close->isHidden());
        bar.setNativeFrame(false);
        bar.layout()->setGeometry(bar.rect());
        check("caption-flush", min->y() == 0 && min->height() == bar.height()
              && max->geometry() == min->geometry().translated(min->width(), 0)
              && close->geometry() == max->geometry().translated(max->width(), 0)
              && close->geometry().right() == bar.rect().right());
#ifdef Q_OS_WIN
        check("caption-windows-size", close->size() == QSize(46, 48));
#endif
        bar.setImmersive(true, true);
        bar.setStageButtonsOpacity(0.0);
        frame.setWindowState(Qt::WindowMaximized);
        bar.syncWindowState();
        check("caption-maximized-visible", !min->isHidden() && !max->isHidden() && !close->isHidden());
        frame.setWindowState(Qt::WindowFullScreen);
        bar.syncWindowState();
        check("caption-immersive-hidden", min->isHidden() && max->isHidden() && close->isHidden());
        bar.setStageButtonsOpacity(0.5);
        check("caption-fading", min->graphicsEffect() && max->graphicsEffect() && close->graphicsEffect());
        bar.setStageButtonsOpacity(1.0);
        check("caption-mouse-restored", !min->isHidden() && !max->isHidden() && !close->isHidden()
              && !close->graphicsEffect());
        bar.setStageButtonsOpacity(0.0);
        frame.setWindowState(Qt::WindowNoState);
        bar.syncWindowState();
        check("caption-leave-fullscreen", !close->isHidden() && bar.settingsButton()->isHidden());

        QWNavList list;
        list.addNav("首页", 0, "home");
        check("nav-row-height", list.sizeHintForRow(0) == 36);
#endif
        // 窗口栏 geometry = 原生窗取证（Cocoa contentView 覆盖/QWK 命中/最大化）：
        // offscreen/minimal 无 NSWindow，tb2ProbeChrome 拿合成 winId 直接崩
        // （13R offscreen 回归实证：driver start 后 ~7s 无 CHECK 静默退）。
        // 非原生平台跳过窗口系统检查，保留纯几何断言。
        if (!nativeWindowPlatform()) {
            qInfo() << "[tb2] CHECK tb2-geometry = SKIP (non-native platform:"
                    << QGuiApplication::platformName()
                    << "—native-only probe)";
            QTimer::singleShot(200, this, [] { QApplication::quit(); });
            return;
        }
        // ① Qt 侧 titleBar scene rect ② Cocoa 侧 contentView 覆盖关系取证
        // （正常态 + 最大化态）③ QWK 命中采样（死区样本点走拖拽、交互子项不受
        // 影响）。几何断言逐条对应任务验收项。
        QTimer::singleShot(3000, this, [=] {
            auto dumpAndCheck = [=](const QString &tag) {
                auto rectStr = [](const QRect &r) {
                    return QStringLiteral("(%1,%2 %3x%4)")
                        .arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
                };
                auto *w = window();
                const QRect tbScene(m_titleBar->mapTo(w, QPoint(0, 0)), m_titleBar->size());
#ifdef Q_OS_MAC
                const auto probe = tb2ProbeChrome(w->effectiveWinId());
                qInfo().noquote() << QStringLiteral(
                    "[tb2] %1 qt-geometry=%2 titlebar-scene=%3 central=%4 native=%5")
                    .arg(tag, rectStr(w->geometry()), rectStr(tbScene),
                         rectStr(centralWidget()->geometry()), probe.toString());
#endif

                check(QStringLiteral("titlebar-y0-%1").arg(tag), tbScene.y() == 0);
                check(QStringLiteral("titlebar-height48-%1").arg(tag), tbScene.height() == 48);
                check(QStringLiteral("titlebar-fullwidth-%1").arg(tag),
                      tbScene.x() == 0 && tbScene.width() == w->width());
#ifdef Q_OS_MAC
                // fullSizeContentView 生效 ⇔ contentView（QNSView）原点贴窗口
                // 底边（Cocoa 左下原点 y==0）且尺寸覆盖整个窗口 frame
                check(QStringLiteral("contentview-covers-window-%1").arg(tag),
                      probe.hasNativeWindow && probe.styleFullSizeContent
                          && probe.contentViewY == 0
                          && probe.contentViewW == probe.frameW
                          && probe.contentViewH == probe.frameH);
                // Qt widget 内容尺寸与原生 frame 一致（无 Qt 侧缩小/位移）
                check(QStringLiteral("widget-matches-native-%1").arg(tag),
                      probe.hasNativeWindow
                          && std::abs(probe.frameW - w->width()) < 0.5
                          && std::abs(probe.frameH - w->height()) < 0.5);
                const QRectF lights = probe.trafficLights;
                qInfo() << "[tb2]" << tag << "native lights" << lights;
                check(QStringLiteral("native-lights-%1").arg(tag),
                      lights.isValid() && std::abs(lights.left() - 16) <= 1 && lights.right() < 210
                      && std::abs(lights.center().y() - qMin(tbScene.height() / 2.0,
                                                           probe.titlebarH - lights.height() / 2)) <= 1);
#endif
            };

            dumpAndCheck(QStringLiteral("normal"));

            // QWK 命中采样（AbstractWindowContext::isInTitleBarDraggableArea
            // titleBar scene rect + hit-test-visible 子项排除；macOS
            // 红绿灯走 AppKit 原生命中，不在该表内）。样本点取原死区高度带
            //（y=15 < 原生 title 栏 ~28）：左侧栏色柱（避红绿灯 x<90）/中部/右部。
            const auto draggableAt = [this](const QPoint &pos) {
                auto *w = window();
                const QRect titleBarRect(m_titleBar->mapTo(w, QPoint(0, 0)), m_titleBar->size());
                if (!titleBarRect.contains(pos))
                    return false;
                for (auto *item : m_titleBar->interactiveChildren()) {
                    if (item && item->isVisible()
                        && QRect(item->mapTo(w, QPoint(0, 0)), item->size()).contains(pos))
                        return false;
                }
                return true;
            };
            const int wd = window()->width();
            check("deadzone-sample-left-drag", draggableAt(QPoint(120, 15)));
            check("deadzone-sample-mid-drag", draggableAt(QPoint(wd / 2, 15)));
            const auto controls = m_titleBar->fullScreenButton()->mapTo(window(), QPoint());
            check("deadzone-sample-right-drag", draggableAt(QPoint(controls.x() - 16, 15)));
            check("deadzone-below-strip-drag", draggableAt(QPoint(wd / 2, 45)));
            // 交互子项命中不受影响（钮中心不走拖拽区 + QWK hit-test 标记在册）
            const auto center = [this](QWidget *c) {
                return c->mapTo(window(), c->rect().center());
            };
            check("back-button-not-drag", !draggableAt(center(m_backBtn)));
            check("settings-button-not-drag", !draggableAt(center(m_settingsBtn)));
            check("breadcrumb-still-drag", draggableAt(center(m_breadcrumb)));
            check("qwk-attached",
                  m_windowAgent && m_windowAgent->titleBar() == m_titleBar);
            check("qwk-back-hit-test-visible",
                  m_windowAgent && m_windowAgent->isHitTestVisible(m_titleBar->backButton()));
            check("qwk-settings-hit-test-visible",
                  m_windowAgent && m_windowAgent->isHitTestVisible(m_titleBar->settingsButton()));
#ifndef Q_OS_MAC
            check("qwk-system-buttons", m_windowAgent
                  && m_windowAgent->systemButton(QWK::WindowAgentBase::Minimize) == m_titleBar->minimizeButton()
                  && m_windowAgent->systemButton(QWK::WindowAgentBase::Maximize) == m_titleBar->maximizeButton()
                  && m_windowAgent->systemButton(QWK::WindowAgentBase::Close) == m_titleBar->closeButton()
                  && !draggableAt(QPoint(wd - 1, 15)));
#endif

            // 最大化态复测（Qt/QWK 状态切换后几何漂移
            // 是死区疑似来源之一）
            m_titleBar->toggleMaximizeRestore();
            QTimer::singleShot(900, this, [=] {
                dumpAndCheck(QStringLiteral("maximized"));
                m_titleBar->toggleMaximizeRestore();
                QTimer::singleShot(700, this, [=] {
                    dumpAndCheck(QStringLiteral("restored"));
                    // 标签行：沉浸两态（设置/歌词）命中采样——左行隐藏后其原占
                    // 位（226 起）回归拖拽区，右行钮照旧交互（新语义断言）
                    const auto immersiveSample = [=](const char *tag) {
                        check(QStringLiteral("immersive-%1-left-slot-drag").arg(tag),
                              draggableAt(QPoint(240, 15)));
                        check(QStringLiteral("immersive-%1-breadcrumb-slot-drag").arg(tag),
                              draggableAt(QPoint(320, 15)));
                        check(QStringLiteral("immersive-%1-gear-not-drag").arg(tag),
                              !draggableAt(center(m_titleBar->settingsButton())));
                        check(QStringLiteral("immersive-%1-fullscreen-not-drag").arg(tag),
                              !draggableAt(center(m_titleBar->fullScreenButton())));
                    };
                    openSettingsView();
                    QTimer::singleShot(500, this, [=] {
                        check("immersive-settings-on",
                              m_titleBar->immersive() && !m_titleBar->stageMode()
                              && !m_titleBar->backButton()->isVisible());
                        immersiveSample("settings");
                        closeSettingsView();
                        QTimer::singleShot(300, this, [=] {
                            openLyricPage();
                            QTimer::singleShot(1500, this, [=] {
                                check("immersive-lyric-on",
                                      m_titleBar->immersive() && m_titleBar->stageMode()
                                      && !m_titleBar->backButton()->isVisible()
                                      && m_titleBar->settingsButton()->isVisible());
                                immersiveSample("lyric");
                                closeLyricPage();
                                QTimer::singleShot(700, this, [=] {
                                    check("immersive-off-back-to-main",
                                          !m_titleBar->immersive()
                                          && !m_titleBar->stageMode()
                                          && m_titleBar->backButton()->isVisible());
                                    qInfo() << "[tb2] geometry sequence done";
                                    QTimer::singleShot(400, this, [] {
                                        QApplication::quit();
                                    });
                                });
                            });
                        });
                    });
                });
            });
        });
        return;
    }

    if (mode == QLatin1String("shots")) {
        // 深浅主题 + 设置视图 + 歌词沉浸四态（与窗口栏 shots 同链路，核验双色
        // 底/侧栏色柱延续与红绿灯区视觉在修复后保持）
        QTimer::singleShot(3000, this, [=] {
            resize(1140, 760);
            shot(QStringLiteral("tb2-1-titlebar-dark"));
            QWTheme::instance()->setDark(false);
            QTimer::singleShot(600, this, [=] {
                shot(QStringLiteral("tb2-2-titlebar-light"));
                QWTheme::instance()->setDark(true);
                QTimer::singleShot(400, this, [=] {
                    openSettingsView();
                    QTimer::singleShot(900, this, [=] {
                        shot(QStringLiteral("tb2-3-settings-view"));
                        closeSettingsView();
                        QTimer::singleShot(400, this, [=] {
                            openLyricPage();
                            QTimer::singleShot(1800, this, [=] {
                                shot(QStringLiteral("tb2-4-lyric-immersive"));
                                closeLyricPage();
                                QTimer::singleShot(600, this, [=] {
                                    qInfo() << "[tb2] shots sequence done";
                                    QTimer::singleShot(400, this, [] {
                                        QApplication::quit();
                                    });
                                });
                            });
                        });
                    });
                });
            });
        });
        return;
    }
    qWarning() << "[tb2] unknown driver mode" << mode;
}

// ─────────────────────────── 标签行：顶栏残留修复验收驱动 ───────────────────────────
// WANMUSIC_TR15_DRIVER=assert|shots|smoke（[:目录]）：
//   assert  — 沉浸新语义断言（主/设置/歌词三视图 × 左行/右行/舞台态）+
//             歌词双弹窗关闭语义四路（关闭钮/点外/Esc/锚定钮 toggle）+
//             常驻不焚（UAF 回归锚：reject 后 DeferredDelete 清账仍同对象）
//             + 二次点击安全（主窗/歌词页/播放条零波及）+ 弹层内点击豁免
//   shots   — 四视图（主视图/设置页/歌词页/返回后主视图）× 深浅全窗实拍
//             + 双弹窗实拍（关闭钮在场），逐张人工 Read 核验
//   smoke   — 真屏最终取证（同 shots 序列，可见窗口）
void ShellWindow::runTr15Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_TR15_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-tr15-shots"));
    QDir().mkpath(dir);
    qInfo() << "[tr15] driver start" << mode << dir;

    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << QStringLiteral("[tr15] CHECK %1 = %2")
                                 .arg(name, ok ? QStringLiteral("ok")
                                               : QStringLiteral("FAIL"));
    };
    const auto shotWin = [this, dir](const QString &name) {
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        if (grab().save(path))
            qInfo() << "[tr15] shot" << name;
        else
            qWarning() << "[tr15] shot FAILED" << path;
    };
    const auto shotDialog = [this, dir](QWDialog *d, const QString &name) {
        if (!d || !d->isVisible()) {
            qWarning() << "[tr15] dialog shot SKIP (invisible)" << name;
            return;
        }
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        if (d->grab().save(path))
            qInfo() << "[tr15] dialog shot" << name;
    };
    const auto waitMs = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitUntil = [](const std::function<bool()> &cond, int maxMs) {
        QElapsedTimer t;
        t.start();
        while (!cond() && t.elapsed() < maxMs) {
            QEventLoop loop;
            QTimer::singleShot(30, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return cond();
    };
    // 真按钮路径点击（press+release 投目标控件——QWPopup/浮窗交互 outside 同法）
    const auto clickWidget = [](QWidget *w) {
        if (!w)
            return;
        const QPoint c = w->rect().center();
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(c), w->mapToGlobal(c),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(w, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(c),
                            w->mapToGlobal(c), Qt::LeftButton, Qt::NoButton,
                            Qt::NoModifier);
        QApplication::sendEvent(w, &release);
        QApplication::processEvents();
    };
    // 定点点击（点外关闭取证用：中央弹窗盖住舞台中心，须点弹窗外落点）
    const auto clickPoint = [](QWidget *w, const QPoint &local) {
        if (!w)
            return;
        const QPoint g = w->mapToGlobal(local);
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(local), QPointF(g),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(w, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(local), QPointF(g),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w, &release);
        QApplication::processEvents();
    };
    // DeferredDelete 强制清账（QWDialog closeEvent 的 deleteLater 出账点——
    // UAF 回归锚的判定前提：清账后成员指针仍解引用同一活对象）
    const auto flushDeferred = [] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QApplication::processEvents();
    };
    // Esc 投递（轻关闭弹窗 Esc 语义：QWDialogHost 应用级分层直达 reject）
    const auto sendEsc = [](QWidget *w) {
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(w, &press);
        QApplication::sendEvent(w, &release);
        QApplication::processEvents();
    };

    const auto viewChecks = [&](const QString &tag, bool wantImmersive,
                                bool wantStage) {
        check(QStringLiteral("%1-immersive-flag").arg(tag),
              m_titleBar->immersive() == wantImmersive
              && m_titleBar->stageMode() == wantStage);
        check(QStringLiteral("%1-left-row").arg(tag),
              m_titleBar->backButton()->isVisible() == !wantImmersive
              && m_titleBar->breadcrumbLabel()->isVisible() == !wantImmersive);
        check(QStringLiteral("%1-right-row-kept").arg(tag),
              m_titleBar->fullScreenButton()->isVisible()
              && m_titleBar->settingsButton()->isVisible());
    };

    if (mode == QLatin1String("assert")) {
        QTimer::singleShot(3500, this, [=] {
            resize(1140, 760);
            // ── ① 三视图沉浸语义 ──
            viewChecks(QStringLiteral("main"), false, false);
            openSettingsView();
            viewChecks(QStringLiteral("settings"), true, false);
            check("settings-gear-lit", m_settingsBtn->isChecked());
            closeSettingsView();
            viewChecks(QStringLiteral("main-again"), false, false);

            openLyricPage();
            waitUntil([this] { return m_lyricOverlay->isOpen(); }, 3000);
            waitMs(600);   // 420ms 滑入沉降余量
            viewChecks(QStringLiteral("lyric"), true, true);

            // ── ② 歌词双弹窗：关闭语义四路 + UAF 回归锚 + 二次点击安全 ──
            QWidget *themeBtn = m_lyricOverlay->themeButton();
            QWidget *styleBtn = m_lyricOverlay->styleButton();
            QWButton *themeClose = m_lyricThemeDialog->findChild<QWButton *>(
                QStringLiteral("qwDialogClose"));
            // ②-a 关闭钮在场（token 化 QWButton 字形钮）
            check("theme-close-button-present", themeClose != nullptr);
            check("style-lazy", !StyleChecks::item(m_lyricHost, "lyricStylePanel"));
            check("theme-light-dismiss", m_lyricThemeDialog->lightDismiss()
                  && m_lyricThemeDialog->windowModality() == Qt::NonModal);
            // ②-b 关→点锚定钮→开（toggle 开半程）
            clickWidget(themeBtn);
            check("theme-toggle-open", waitUntil(
                [this] { return m_lyricThemeDialog->isVisible(); }, 2000));

            // ②-c 开→点锚定钮→关（toggle 关半程；修前此处无反应[UAF 前]）
            clickWidget(themeBtn);
            check("theme-anchor-toggle-close", waitUntil(
                [this] { return !m_lyricThemeDialog->isVisible(); }, 2000));
            check("theme-toggle-mainwin-unharmed", isVisible()
                  && m_lyricOverlay->isOpen()
                  && m_playBar->parentWidget() == m_lyricOverlay);
            flushDeferred();

            // ②-d Esc 关闭语义保持
            clickWidget(themeBtn);
            waitUntil([this] { return m_lyricThemeDialog->isVisible(); }, 2000);
            sendEsc(m_lyricThemeDialog);
            check("theme-esc-close", waitUntil(
                [this] { return !m_lyricThemeDialog->isVisible(); }, 2000));
            flushDeferred();

            // ②-e 关闭钮（X）路径
            clickWidget(themeBtn);
            waitUntil([this] { return m_lyricThemeDialog->isVisible(); }, 2000);
            clickWidget(themeClose);
            check("theme-x-close", waitUntil(
                [this] { return !m_lyricThemeDialog->isVisible(); }, 2000));
            flushDeferred();

            // ②-f 点外关闭（落点=歌词舞台左带，居中弹窗矩形之外）
            clickWidget(themeBtn);
            waitUntil([this] { return m_lyricThemeDialog->isVisible(); }, 2000);
            clickPoint(m_lyricHost, QPoint(40, 300));
            check("theme-outside-close", waitUntil(
                [this] { return !m_lyricThemeDialog->isVisible(); }, 2000));
            check("theme-outside-close-page-unharmed", m_lyricOverlay->isOpen()
                  && m_playBar->parentWidget() == m_lyricOverlay);
            flushDeferred();

            // ②-g UAF 回归锚：reject → DeferredDelete 清账 → 仍同一活对象
            clickWidget(themeBtn);
            waitUntil([this] { return m_lyricThemeDialog->isVisible(); }, 2000);
            m_lyricThemeDialog->reject();
            flushDeferred();
            flushDeferred();
            QPointer<QWDialog> witness = m_lyricThemeDialog;
            check("theme-persistent-alive-after-close", !witness.isNull()
                  && witness == m_lyricThemeDialog);
            check("theme-esc-depth-drained",
                  QWDialogHost::instance()->escDepth() == 0);

            // ②-h 样式弹窗同构（toggle + X）
            clickWidget(styleBtn);
            check("style-toggle-open", waitUntil(
                [this] { return m_lyricHost->styleActive(); }, 2000));
            clickWidget(styleBtn);
            check("style-anchor-toggle-close", waitUntil(
                [this] { return !m_lyricHost->styleActive(); }, 2000));
            clickWidget(styleBtn);
            waitUntil([this] { return m_lyricHost->styleActive(); }, 2000);
            waitMs(200);
            check("style-close-button-present", StyleChecks::click(m_lyricHost, "lyricStyleClose"));
            check("style-x-close", waitUntil(
                [this] { return !m_lyricHost->styleActive(); }, 2000));
            flushDeferred();

            // ②-i 互斥自然形成：主题开着点样式锚 → 主题点外关 + 样式 toggle 开
            clickWidget(themeBtn);
            waitUntil([this] { return m_lyricThemeDialog->isVisible(); }, 2000);
            clickWidget(styleBtn);
            check("cross-anchor-theme-closed-style-open", waitUntil([this] {
                return !m_lyricThemeDialog->isVisible()
                       && m_lyricHost->styleActive();
            }, 2000));

            // 样式已在歌词页内部，按下标题不会透到歌词，点击遮罩可关闭。
            waitMs(240);
            auto *panel = StyleChecks::item(m_lyricHost, "lyricStylePanel");
            check("style-panel-ready", panel && qFuzzyCompare(panel->width(), 640.0));
            if (panel)
                StyleChecks::click(m_lyricHost, panel->mapToScene(QPointF(42, 24)));
            waitMs(200);
            check("style-inside-keeps-dialog", m_lyricHost->styleActive());
            StyleChecks::click(m_lyricHost, QPointF(12, 150));
            waitUntil([this] { return !m_lyricHost->styleActive(); }, 2000);
            flushDeferred();

            // ②-k 歌词页关闭时弹窗不脱离存活（在场即随页收）
            clickWidget(themeBtn);
            waitUntil([this] { return m_lyricThemeDialog->isVisible(); }, 2000);
            closeLyricPage();
            waitUntil([this] { return !m_lyricOverlay->active(); }, 4000);
            check("lyric-close-collects-open-dialog",
                  !m_lyricThemeDialog->isVisible());
            check("lyric-close-immersive-off", !m_titleBar->immersive()
                  && !m_titleBar->stageMode());

            qInfo() << "[tr15] assert sequence done";
            QTimer::singleShot(400, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("shots") || mode == QLatin1String("smoke")) {
        // 四视图 × 深浅（主视图/设置页/歌词页/返回后主视图）+ 双弹窗实拍
        QTimer::singleShot(3200, this, [=] {
            resize(1140, 760);
            // 主视图（深）
            viewChecks(QStringLiteral("shots-main"), false, false);
            shotWin(QStringLiteral("tr15-1-main-dark"));
            QWTheme::instance()->setDark(false);
            waitMs(600);
            shotWin(QStringLiteral("tr15-2-main-light"));
            // 设置视图（浅→深）
            openSettingsView();
            waitMs(700);
            viewChecks(QStringLiteral("shots-settings"), true, false);
            check("shots-settings-gear-lit", m_settingsBtn->isChecked());
            shotWin(QStringLiteral("tr15-3-settings-light"));
            QWTheme::instance()->setDark(true);
            waitMs(600);
            shotWin(QStringLiteral("tr15-4-settings-dark"));
            closeSettingsView();
            waitMs(300);
            // 歌词页（深）
            const bool hideGuiBefore = Style::instance()->lyricHideGui();
            m_lyricOverlay->setAutoHideEnabled(false);   // 取证期禁自动隐藏
            openLyricPage();
            waitUntil([this] { return m_lyricOverlay->isOpen(); }, 3000);
            waitMs(800);
            m_lyricOverlay->nudgeMouseActivity();
            waitMs(300);
            viewChecks(QStringLiteral("shots-lyric"), true, true);
            shotWin(QStringLiteral("tr15-5-lyric-dark"));
            // 主题弹窗（深）
            clickWidget(m_lyricOverlay->themeButton());
            waitUntil([this] { return m_lyricThemeDialog->isVisible(); }, 2000);
            waitMs(300);
            shotDialog(m_lyricThemeDialog, QStringLiteral("tr15-6-theme-dialog-dark"));
            shotWin(QStringLiteral("tr15-6b-lyric-with-dialog-dark"));
            // 样式弹窗（主题经锚定钮 toggle 关，顺带取证关半程）
            clickWidget(m_lyricOverlay->themeButton());
            waitUntil([this] { return !m_lyricThemeDialog->isVisible(); }, 2000);
            clickWidget(m_lyricOverlay->styleButton());
            waitUntil([this] { return m_lyricHost->styleActive(); }, 2000);
            waitMs(300);
            m_lyricHost->grab().save(dir + "/tr15-7-style-dialog-dark.png");
            m_lyricHost->setStyleOpen(false);
            waitMs(200);
            // 歌词页（浅）
            QWTheme::instance()->setDark(false);
            waitMs(600);
            m_lyricOverlay->nudgeMouseActivity();
            waitMs(300);
            shotWin(QStringLiteral("tr15-8-lyric-light"));
            clickWidget(m_lyricOverlay->themeButton());
            waitUntil([this] { return m_lyricThemeDialog->isVisible(); }, 2000);
            waitMs(300);
            shotDialog(m_lyricThemeDialog, QStringLiteral("tr15-9-theme-dialog-light"));
            m_lyricThemeDialog->reject();
            waitMs(200);
            // 返回后主视图（浅→深；深浅切换在 return-light 取证之后）
            closeLyricPage();
            waitUntil([this] { return !m_lyricOverlay->active(); }, 4000);
            m_lyricOverlay->setAutoHideEnabled(hideGuiBefore);
            viewChecks(QStringLiteral("shots-return"), false, false);
            waitMs(500);
            shotWin(QStringLiteral("tr15-10-return-light"));
            QWTheme::instance()->setDark(true);
            waitMs(600);
            shotWin(QStringLiteral("tr15-11-return-dark"));
            qInfo() << "[tr15] shots sequence done";
            QTimer::singleShot(500, this, [] { QApplication::quit(); });
        });
        return;
    }
    qWarning() << "[tr15] unknown driver mode" << mode;
}
