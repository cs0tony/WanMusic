// SPDX-License-Identifier: Apache-2.0
#include "api/LocalFavoritesStore.h"
#include "cpp/Favorites.h"
#include "cpp/ipc/IpcServer.h"
#include "cpp/platform/hotkeys/GlobalShortcutBackend.h"
#include "widgets/local/FavoritePickerDialog.h"
#include "widgets/shell/ShellWindow.h"

// 仅在隔离的 offscreen 驱动中模拟后端信号，走真实 daemon 分发与主窗 IPC。
static void installUx121ShortcutFixture(DaemonHost &host)
{
    if (!QStandardPaths::isTestModeEnabled() || QGuiApplication::platformName() != "offscreen"
        || qEnvironmentVariableIsEmpty("WANMUSIC_DATA_DIR")
        || qEnvironmentVariable("WANMUSIC_LIFE116_DRIVER").section(':', 0, 0) != "ux121")
        return;
    auto *server = host.server();
    auto *backend = host.findChild<GlobalShortcutBackend *>();
    QObject::connect(server, &IpcServer::requestReceived, &host,
        [server, backend](QLocalSocket *client, qint64 id, const QString &method, const QCborMap &) {
            if (method != "test.ux121Favorite")
                return;
            if (backend)
                backend->shortcutTriggered(QStringLiteral("favorite"));
            server->sendResponse(client, id, backend && !backend->parent()->findChild<FavoritesModel *>());
        });
}

static void runUx121ShortcutChecks(App *app, bool prewarm, const auto &shells, const auto &waitFor)
{
    const auto check = [](const char *name, bool ok) {
        qInfo().noquote() << "CHECK ux121" << name << (ok ? "= ok" : "= FAIL");
    };
    auto *ipc = IpcClient::instance();
    auto *pb = Playback::create(nullptr, nullptr);
    auto *dialogs = QWDialogHost::instance();
    int requests = 0;
    QObject observer;
    QObject::connect(ipc, &IpcClient::eventReceived, &observer, [&](const QString &event) {
        if (event == IpcEvent::AppFavoritePicker)
            ++requests;
    });
    const auto press = [&] {
        const auto result = ipc->call(QStringLiteral("test.ux121Favorite"));
        QCoreApplication::sendPostedEvents(ipc, QEvent::MetaCall);
        return result.ok;
    };
    const auto picker = [&] {
        auto *d = qobject_cast<FavoritePickerDialog *>(dialogs->top());
        return d && d->isVisible() && !d->isWindow() && dialogs->totalDepth() == 1 ? d : nullptr;
    };
    const auto pick = [&] {
        const int before = requests;
        return press() && waitFor([&] {
            const auto windows = shells();
            return requests == before + 1 && windows.size() == 1 && picker()
                && picker()->window() == windows.first() && !windows.first()->isMinimized();
        });
    };
    const auto cancel = [&] {
        if (auto *d = picker())
            d->reject();
        return waitFor([&] { return !dialogs->totalDepth(); });
    };
    QPointer<ShellWindow> window = shells().value(0);
    check("empty-no-wake", pb->musicHash().isEmpty() && press() && !requests && !picker()
          && (prewarm ? shells().isEmpty() : window && shells().size() == 1));
    const auto fixture = qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE");
    pb->setMuted(true);
    pb->playLocalSong(fixture, QStringLiteral("UX121"));
    check("local-track", !fixture.isEmpty() && waitFor([&] { return pb->musicHash() == fixture; })
          && (!prewarm || shells().isEmpty()));
    check("shortcut-picker", pick() && (prewarm || window == shells().first()));
    window = shells().value(0);
    if (!window || !picker())
        return;
    const auto out = qEnvironmentVariable("WANMUSIC_LIFE116_DRIVER").section(':', 1);
    if (!out.isEmpty())
        window->grab().save(out + "/shortcut.png");
    QPointer<FavoritePickerDialog> first = picker();
    check("repeat-same-layer", pick() && first && first == picker() && window == shells().first());
    check("cancel-no-write", cancel() && !LocalFavoritesStore::instance()->isLocalFavorite(fixture));
    app->applyHelloPayload({{QStringLiteral("trayAvailable"), true}});
    auto *cfg = Config::instance();
    cfg->set_closeToManage(true);
    cfg->set_escalationEnabled(false);
    cfg->set_lightweightLevel(LightweightLevel::None);
    window->close();
    check("hidden", waitFor([&] { return window && !window->isVisible(); }));
    if (!window)
        return;
    window->windowHandle()->destroy();
    Style::instance()->globalFontChanged();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    check("reuse-owner", window && pick() && window == shells().first() && cancel());
    if (!window)
        return;
    cfg->set_lightweightLevel(LightweightLevel::Low);
    window->close();
    check("release", waitFor([&] { return !window && shells().isEmpty(); }));
    check("rebuild-once", pick() && cancel() && shells().size() == 1);
}
