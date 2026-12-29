// SPDX-License-Identifier: Apache-2.0
// 跨主窗销毁和重建的验收需由整个 UI 进程持有，不能挂在 ShellWindow 上。
#include "widgets/shell/ShellWindow.h"
#include "cpp/QueueModel.h"
#include "Close122.inc"

static void runLifecycleChecks(App *app, bool prewarm)
{
    if (!QStandardPaths::isTestModeEnabled() || QGuiApplication::platformName() != "offscreen"
        || qEnvironmentVariableIsEmpty("WANMUSIC_DATA_DIR")
        || qEnvironmentVariableIsEmpty("WANMUSIC_LIFE116_DRIVER"))
        return;
    QTimer::singleShot(0, app, [app, prewarm] {
        const auto check = [](const char *what, bool pass) {
            qInfo().noquote() << "CHECK life116" << what << (pass ? "= ok" : "= FAIL");
        };
        const auto shells = [] {
            QList<ShellWindow *> windows;
            for (auto *widget : QApplication::topLevelWidgets())
                if (auto *window = qobject_cast<ShellWindow *>(widget))
                    windows.append(window);
            return windows;
        };
        const auto waitFor = [](auto ready) {
            QElapsedTimer clock;
            clock.start();
            while (!ready() && clock.elapsed() < 3500) {
                QEventLoop loop;
                QTimer::singleShot(15, &loop, &QEventLoop::quit);
                loop.exec();
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            }
            return ready();
        };
        auto *ipc = IpcClient::instance();
        auto *cfg = Config::instance();
        const auto mode = qEnvironmentVariable("WANMUSIC_LIFE116_DRIVER").section(':', 0, 0);
        if (mode == "close122") {
            checkClose122(app, shells, waitFor, check);
            app->quit();
            return;
        }
        if (mode == "ux121") {
            runUx121ShortcutChecks(app, prewarm, shells, waitFor);
            app->quit();
            return;
        }
        if (mode == "expire") {
            check("prewarm-idle", prewarm && shells().isEmpty() && ipc->isConnected());
            cfg->set_lightweightLevel(LightweightLevel::High);
            cfg->set_escalationDelaySec(1);
            cfg->set_escalationTargetLevel(LightweightLevel::Ultra);
            cfg->set_escalationEnabled(true);
            QObject::connect(qApp, &QCoreApplication::aboutToQuit, app, [ipc, shells, check] {
                check("idle-expired", shells().isEmpty() && !ipc->isConnected());
            });
            QTimer::singleShot(5000, app, [app, check] {
                check("idle-timeout", false);
                app->quit();
            });
            return;
        }
        const auto raise = [&] {
            return ipc->call(IpcMethod::AppShowMainWindow).ok && waitFor([&] {
                const auto windows = shells();
                return windows.size() == 1 && windows.first()->isVisible() && !windows.first()->isMinimized();
            });
        };
        check("initial", prewarm ? shells().isEmpty() : shells().size() == 1 && shells().first()->isVisible());
        check("ipc-raise", raise());
        QPointer<ShellWindow> window = shells().value(0);
        if (!window) {
            app->quit();
            return;
        }
        check("single-window", raise() && raise() && shells().value(0) == window);
        bool otherMain = false;
        for (auto *top : QGuiApplication::topLevelWindows())
            otherMain |= top->isVisible() && qobject_cast<QQuickWindow *>(top);
        check("widgets-only", !otherMain);
        window->showMinimized();
        check("restore", window->isMinimized() && raise() && shells().value(0) == window);

        // offscreen 没有系统托盘，模拟握手的托盘可用标记。唤起仍经真实 daemon。
        app->applyHelloPayload({{QStringLiteral("trayAvailable"), true}});
        cfg->set_closeToManage(true);
        cfg->set_escalationEnabled(false);
        cfg->set_lightweightLevel(LightweightLevel::None);
        auto *queue = Playback::create(nullptr, nullptr)->queue();
        const auto fixture = qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE");
        Playback::create(nullptr, nullptr)->enqueue("test", fixture, "test", -1);
        window->close();
        app->showMainWindow();
        QCoreApplication::processEvents();
        check("cancel-pending-close", window && window->isVisible());
        window->close();
        check("hide-only", waitFor([&] { return window && !window->isVisible(); }));
        check("restore-hidden", raise() && shells().value(0) == window);
        cfg->set_lightweightLevel(LightweightLevel::Low);
        window->close();
        check("release", waitFor([&] { return !window && shells().isEmpty(); }));
        check("rebuild", raise() && queue->indexOfPath(fixture, -1) >= 0);
        window = shells().value(0);
        if (!window) {
            app->quit();
            return;
        }
        ipc->eventReceived(QString(IpcEvent::AppToggleMainWindow), {});
        check("hotkey-close", waitFor([&] { return !window && shells().isEmpty(); }));
        ipc->eventReceived(QString(IpcEvent::AppToggleMainWindow), {});
        check("hotkey-open", waitFor([&] { return shells().size() == 1 && shells().first()->isVisible(); }));
        window = shells().value(0);
        if (!window) {
            app->quit();
            return;
        }
        cfg->set_lightweightLevel(LightweightLevel::None);
        cfg->set_escalationTargetLevel(LightweightLevel::Low);
        cfg->set_escalationDelaySec(1);
        cfg->set_escalationEnabled(true);
        window->close();
        check("escalate", waitFor([&] { return !window && shells().isEmpty(); }));
        check("after-escalation", raise() && queue->indexOfPath(fixture, -1) >= 0);
        cfg->set_closeToManage(false);
        window = shells().value(0);
        QObject::connect(qApp, &QCoreApplication::aboutToQuit, app, [window, ipc, check] {
            check("quit-all", (!window || !window->isVisible()) && !ipc->isConnected());
        });
        if (window)
            window->close();
        else
            app->quit();
    });
}
