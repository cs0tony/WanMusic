// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
#include "DaemonHost.h"

#include "ApiRpcHandler.h"
#include "AppSettings.h"
#include "Config.h"
#include "DownloadManager.h"
#include "MusicApiService.h"
#include "PlaybackRpcHandler.h"
#include "SystemTrayManager.h"
#include "audio/AudioEngine.h"
#include "desktopwidgets/DesktopWidgetsController.h"
#include "ipc/IpcProtocol.h"
#include "ipc/IpcServer.h"
#include "platform/hotkeys/GlobalShortcutManager.h"
#include "platform/media/MediaSession.h"
#include "playback/Playback.h"
#include "sources/SourceSessionManager.h"
#include "extensions/LyricPluginManager.h"
#include "webdav/WebDavCache.h"
#include "webdav/WebDavStore.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QEvent>
#include <QEventLoop>
#include <QFileInfo>
#include <QLocalSocket>
#include <QMetaObject>
#include <QDeadlineTimer>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QUrl>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include "platform/mac/MacAppLifecycle.h"
#endif

namespace {

constexpr int kClientQuitWaitMs = 1500;
constexpr int kHeartbeatIntervalMs = 15000;
// UI 进程从启动到完成 AppHello 握手的等待上限；超时后允许再次唤起
constexpr qint64 kUiLaunchPendingMs = 8000;

const QStringList &audioExtensions()
{
    static const QStringList extensions = {
        QStringLiteral("mp3"), QStringLiteral("flac"), QStringLiteral("wav"),
        QStringLiteral("m4a"), QStringLiteral("aac"), QStringLiteral("ogg"),
        QStringLiteral("oga"), QStringLiteral("opus"), QStringLiteral("ape"),
        QStringLiteral("wma"), QStringLiteral("aiff"), QStringLiteral("aif"),
        QStringLiteral("mka")
    };
    return extensions;
}

} // namespace

DaemonHost::DaemonHost(QObject *parent)
    : QObject(parent)
{
    m_heartbeatTimer.setInterval(kHeartbeatIntervalMs);
    m_heartbeatTimer.setTimerType(Qt::VeryCoarseTimer);
    connect(&m_heartbeatTimer, &QTimer::timeout, this, &DaemonHost::onHeartbeatTick);
}

DaemonHost::~DaemonHost()
{
    m_heartbeatTimer.stop();
    if (m_playbackRpc)
        m_playbackRpc->shutdown();
    if (m_engine && !m_quitting)
        m_engine->stop();
    if (m_mediaSession)
        m_mediaSession->shutdown();
    if (m_hotkeys)
        m_hotkeys->shutdown();
    if (m_tray)
        m_tray->hide();
    if (m_desktopWidgets)
        m_desktopWidgets->shutdownAll();
    if (m_sourceManager)
        m_sourceManager->shutdown();   // 停掉全部音源宿主进程，避免析构期残留子进程
    m_spectrumShm.destroy();
    if (m_server)
        m_server->stop();
}

bool DaemonHost::start()
{
    if (m_started)
        return true;

    m_server = new IpcServer(this);
    if (!m_server->start(ipcServerName())) {
        qInfo() << "[DaemonHost] Another daemon instance already owns IPC socket:" << ipcServerName();
        delete m_server;
        m_server = nullptr;
        return false;
    }

    if (!m_spectrumShm.create(spectrumShmKey())) {
        qWarning() << "[DaemonHost] Failed to initialize spectrum shared memory:" << spectrumShmKey();
    }

    // 按服务依赖顺序初始化守护进程单例
    m_config = Config::instance();
    m_api = MusicApiService::create(nullptr, nullptr);
    m_webdav = WebDavStore::create(nullptr, nullptr);
    WebDavCache::create(nullptr, nullptr);
    m_playback = Playback::create(nullptr, nullptr);
    m_engine = m_playback ? m_playback->player() : nullptr;
    m_downloads = m_api ? m_api->downloader() : nullptr;

    initMediaSession();
    initTray();
    initGlobalShortcuts();
    initSources();
    initExtensions();

    m_playbackRpc = new PlaybackRpcHandler(m_playback, m_engine, m_server, &m_spectrumShm, this);
    m_apiRpc = new ApiRpcHandler(m_api, m_downloads, m_webdav, m_config,
                                 m_server, m_mediaSession, m_sourceManager,
                                 m_extensionManager, this);

    // 守护进程启动即拉起全部已启用音源的宿主进程（闲置自动停，见 SourceSession）
    if (m_sourceManager)
        m_sourceManager->ensureStarted();

    m_desktopWidgets = new DesktopWidgetsController(this);
    connect(m_apiRpc, &ApiRpcHandler::styleOptionChanged,
            m_desktopWidgets, [this](const QString &) {
                if (m_desktopWidgets)
                    m_desktopWidgets->reloadStyle();
            });

    connect(m_server, &IpcServer::clientConnected, this, &DaemonHost::onClientConnected);
    connect(m_server, &IpcServer::clientDisconnected, this, &DaemonHost::onClientDisconnected);
    connect(m_server, &IpcServer::requestReceived, this, &DaemonHost::onRequestReceived);

    m_started = true;
    qInfo() << "[DaemonHost] Started on" << m_server->serverName();
    return true;
}

void DaemonHost::initMediaSession()
{
    m_mediaSession = new MediaSession(this);
    connect(m_mediaSession, &MediaSession::raiseRequested, this, &DaemonHost::showUi);
    connect(m_mediaSession, &MediaSession::quitRequested, this, &DaemonHost::quitAll);
}

void DaemonHost::initTray()
{
    m_tray = new SystemTrayManager(this);
    connect(m_tray, &SystemTrayManager::showWindowRequested, this, &DaemonHost::showUi);
    connect(m_tray, &SystemTrayManager::quitRequested, this, &DaemonHost::quitAll);

    if (!m_playback)
        return;

    connect(m_tray, &SystemTrayManager::playPauseRequested, m_playback, &Playback::togglePlay);
    connect(m_tray, &SystemTrayManager::previousRequested, m_playback, &Playback::previous);
    connect(m_tray, &SystemTrayManager::nextRequested, m_playback, [this]() {
        if (m_playback)
            m_playback->next(false);
    });

    const auto updateTray = [this]() {
        if (!m_tray || !m_playback)
            return;
        const bool hasTrack = !m_playback->musicHash().isEmpty();
        m_tray->setNowPlaying(hasTrack ? m_playback->musicTitle() : QString(),
                              hasTrack ? m_playback->musicArtist() : QString());
        m_tray->setPlaying(m_playback->inplay());
    };
    connect(m_playback, &Playback::musicTitleChanged, this, updateTray);
    connect(m_playback, &Playback::musicArtistChanged, this, updateTray);
    connect(m_playback, &Playback::musicHashChanged, this, updateTray);
    connect(m_playback, &Playback::inplayChanged, this, updateTray);
    updateTray();
}

void DaemonHost::initGlobalShortcuts()
{
    // 全局快捷键由 daemon 注册，主窗口关闭时仍可控制播放和请求收藏。
    m_hotkeys = new GlobalShortcutManager(this);
    connect(m_hotkeys, &GlobalShortcutManager::favoritePickerRequested, this, [this] {
        requestUi(UiAction::FavoritePicker);
    });
    // 主窗口显隐切换：daemon 不知道窗口真实可见状态，有活跃 UI 客户端时转交其自行判断
    // （隐藏复用 UI 的 requestClose 关窗逻辑，显示走 showMainWindow）；无客户端则直接
    // showUi 拉起 UI 进程
    connect(m_hotkeys, &GlobalShortcutManager::mainWindowToggleRequested, this, [this] {
        if (!m_server || m_quitting)
            return;
        if (!hasActiveUiClient()) {
            showUi();
            return;
        }
        notifyMainWindow(IpcEvent::AppToggleMainWindow);
    });
}

void DaemonHost::initSources()
{
    // ApiRpcHandler 处理音源请求，管理器信号在此转发为 IPC 事件。
    // 网页登录询问事件为 api.sourceWebSignInAsk，应答方法为 api.sourceWebSignIn。
    m_sourceStore = new SourceStore(this);
    m_sourceInstaller = new SourceInstaller(m_sourceStore, this);
    m_sourceManager = new SourceSessionManager(m_sourceStore, m_sourceInstaller, this);
    if (m_downloads) m_downloads->setSourceManager(m_sourceManager);

    // 装卸/启用/设置/登录态变化 → UI 重拉 catalog
    connect(m_sourceManager, &SourceSessionManager::changed, this, [this] {
        if (!m_server || m_server->clientCount() == 0)
            return;
        m_server->broadcastEvent(QStringLiteral("api.sourceChanged"),
            QCborMap::fromVariantMap({{QStringLiteral("revision"), m_sourceManager->revision()}}));
    });
    // {id, prompt:{qr?,text?}}：qr 字段由 UI 用现成 qrcode.js 渲染
    connect(m_sourceManager, &SourceSessionManager::signInPrompt, this,
            [this](const QString &id, const QVariantMap &prompt) {
        if (!m_server || m_server->clientCount() == 0)
            return;
        m_server->broadcastEvent(QStringLiteral("api.sourceSignInPrompt"),
            QCborMap::fromVariantMap({{QStringLiteral("id"), id},
                                      {QStringLiteral("prompt"), prompt}}));
    });
    // {id, loggedIn, nickname, avatar}
    connect(m_sourceManager, &SourceSessionManager::stateChanged, this,
            [this](const QString &id, bool loggedIn, const QString &nickname,
                   const QString &avatar) {
        if (!m_server || m_server->clientCount() == 0)
            return;
        m_server->broadcastEvent(QStringLiteral("api.sourceStateChanged"),
            QCborMap::fromVariantMap({{QStringLiteral("id"), id},
                                      {QStringLiteral("loggedIn"), loggedIn},
                                      {QStringLiteral("nickname"), nickname},
                                      {QStringLiteral("avatar"), avatar}}));
    });
    // {id, stage, done, total}：安装/更新的 fetch、download 与宿主 start 各阶段
    connect(m_sourceManager, &SourceSessionManager::progress, this,
            [this](const QVariantMap &payload) {
        if (!m_server || m_server->clientCount() == 0)
            return;
        m_server->broadcastEvent(QStringLiteral("api.sourceProgress"),
                                 QCborMap::fromVariantMap(payload));
    });
    // manager 发的是 {source, requestId, url, cookies, until, userAgent}；契约事件载荷
    // 用 id 作源名键，此处重映射后再广播
    connect(m_sourceManager, &SourceSessionManager::webSignInNeeded, this,
            [this](const QVariantMap &ask) {
        if (!m_server || m_server->clientCount() == 0)
            return;
        m_server->broadcastEvent(QStringLiteral("api.sourceWebSignInAsk"),
            QCborMap::fromVariantMap({{QStringLiteral("id"),
                                       ask.value(QStringLiteral("source")).toString()},
                                      {QStringLiteral("requestId"),
                                       ask.value(QStringLiteral("requestId")).toString()},
                                      {QStringLiteral("url"), ask.value(QStringLiteral("url")).toString()},
                                      {QStringLiteral("cookies"),
                                       ask.value(QStringLiteral("cookies")).toString()},
                                      {QStringLiteral("userAgent"),
                                       ask.value(QStringLiteral("userAgent")).toString()},
                                      {QStringLiteral("until"), ask.value(QStringLiteral("until"))}}));
    });
    // 契约没有对应事件：源连续失败被暂停仅记日志，UI 之后靠 catalog 看到一致状态
    connect(m_sourceManager, &SourceSessionManager::failure, this,
            [](const QString &id, const QString &message) {
        qWarning().noquote() << "[DaemonHost] source" << id << "failed:" << message;
    });

    // 根据队列中的音源句柄查找会话，调用 request("stream") 获取播放地址。
    if (m_playback)
        m_playback->setSourceManager(m_sourceManager);
}

void DaemonHost::initExtensions()
{
    // 只管理歌词界面的目录与安装，QML 由 UI 进程加载。
    m_extensionStore = new ExtensionStore(this);
    m_extensionInstaller = new ExtensionInstaller(m_extensionStore, this);
    m_extensionManager = new LyricPluginManager(m_extensionStore, m_extensionInstaller, this);

    // 安装/卸载/歌词选择/服务器变化 → UI 重拉 catalog
    connect(m_extensionManager, &LyricPluginManager::changed, this, [this] {
        if (!m_server || m_server->clientCount() == 0)
            return;
        m_server->broadcastEvent(QStringLiteral("api.extensionChanged"),
            QCborMap::fromVariantMap({{QStringLiteral("revision"),
                                       m_extensionManager->revision()}}));
    });
    // {id, stage, done, total}：市场下载进度
    connect(m_extensionManager, &LyricPluginManager::progress, this,
            [this](const QVariantMap &payload) {
        if (!m_server || m_server->clientCount() == 0)
            return;
        m_server->broadcastEvent(QStringLiteral("api.extensionProgress"),
                                 QCborMap::fromVariantMap(payload));
    });
}

bool DaemonHost::hasActiveUiClient() const
{
    return m_primaryUi && !m_gracefulClosingClients.contains(m_primaryUi);
}

void DaemonHost::notifyMainWindow(QLatin1StringView event)
{
#if defined(Q_OS_WIN)
    // 托盘或热键将前台资格交给拥有窗口的进程。
    const qint64 clientPid = m_uiClientPids.value(m_primaryUi);
    if (clientPid > 0)
        AllowSetForegroundWindow(static_cast<DWORD>(clientPid));
#endif
    m_server->sendEvent(m_primaryUi, event);
}

void DaemonHost::showUi()
{
    requestUi(UiAction::Raise);
}

void DaemonHost::requestUi(UiAction action)
{
    if (m_quitting)
        return;
    if (m_server && hasActiveUiClient()) {
        notifyMainWindow(action == UiAction::FavoritePicker
                         ? IpcEvent::AppFavoritePicker : IpcEvent::AppRaise);
        return;
    }

    // 预热 UI 也可能仍在握手。把此时的唤起交给同一进程，避免丢请求或重复开窗。
    if (m_uiLaunchClock.isValid() && m_uiLaunchClock.elapsed() < kUiLaunchPendingMs) {
        if (m_actionAfterHello != UiAction::FavoritePicker)
            m_actionAfterHello = action;
        return;
    }
    m_actionAfterHello = action;
    m_uiLaunchClock.start();

    launchUiProcess({QStringLiteral("--ui")});
}

// 拉起预热替补 UI 进程（轻量程度=高的换血路径）：旧 UI 进程 AppUiClosing 退出时，
// 立即 startDetached 一个 --ui-prewarm 替补在后台完成冷启动链（QApplication/QQmlEngine/
// 单例/IPC 握手），此后托盘唤起走 AppRaise 热重建。与 showUi 共用 m_uiLaunchClock 防抖：
// 替补 AppHello 握手成功即解除，期间的唤起在握手响应中交给替补。
void DaemonHost::spawnPrewarmUi()
{
    if (m_quitting)
        return;
    if (m_uiLaunchClock.isValid() && m_uiLaunchClock.elapsed() < kUiLaunchPendingMs)
        return;
    m_actionAfterHello = UiAction::None;
    m_uiLaunchClock.start();
    launchUiProcess({QStringLiteral("--ui"), QStringLiteral("--ui-prewarm")});
}

void DaemonHost::launchUiProcess(const QStringList &extraArgs)
{
    const QString exe = QCoreApplication::applicationFilePath();
    // daemon 可能运行在无头环境（CI offscreen / 后台服务）下，QT_QPA_PLATFORM 若随之
    // 传给 UI 进程，QWK 的 CocoaWindowContext 会拿到 offscreen 平台的合成 winId，
    // 在 ensureWindowProxy 里 [NSView* 1 class] 直接段错误；UI 进程必须以默认平台插件启动
    QProcess uiProcess;
    uiProcess.setProgram(exe);
    uiProcess.setArguments(extraArgs);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (!QStandardPaths::isTestModeEnabled())
        env.remove(QStringLiteral("QT_QPA_PLATFORM"));
    uiProcess.setProcessEnvironment(env);
    qint64 pid = 0;
    if (!uiProcess.startDetached(&pid)) {
        qWarning() << "[DaemonHost] Failed to launch UI client:" << exe << extraArgs;
        m_uiLaunchClock.invalidate();
        return;
    }
#if defined(Q_OS_WIN)
    if (pid > 0)
        AllowSetForegroundWindow(static_cast<DWORD>(pid));
#endif
}

void DaemonHost::quitAll()
{
    if (m_quitting)
        return;
    m_quitting = true;
    m_heartbeatTimer.stop();

    // 阶段一：通知仍在运行的 UI 客户端退出，并限时等待其断开（提前断开则立即结束等待）
    if (m_server && hasActiveUiClient()) {
        for (QLocalSocket *client : std::as_const(m_uiClients)) {
            if (client && !m_gracefulClosingClients.contains(client))
                m_server->sendEvent(client, IpcEvent::AppQuit);
        }

        QEventLoop waitLoop;
        QTimer timeout;
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, &waitLoop, &QEventLoop::quit);
        const QMetaObject::Connection conn = connect(
            m_server, &IpcServer::clientDisconnected, &waitLoop,
            [this, &waitLoop]() {
                if (!hasActiveUiClient())
                    waitLoop.quit();
            });
        timeout.start(kClientQuitWaitMs);
        waitLoop.exec(QEventLoop::ExcludeUserInputEvents);
        disconnect(conn);
    }

    // 阶段二：先卸频谱与停音频，再保存队列/历史与关闭外围服务，避免析构期死锁
    saveLastSong();

    if (m_playbackRpc)
        m_playbackRpc->shutdown();
    if (m_engine)
        m_engine->stop();
    if (m_playback) {
        m_playback->saveQueue();
        m_playback->flush();
    }
    AppSettings::sync();

    if (m_mediaSession)
        m_mediaSession->shutdown();
    if (m_hotkeys)
        m_hotkeys->shutdown();
    if (m_tray)
        m_tray->hide();
    if (m_desktopWidgets)
        m_desktopWidgets->shutdownAll();
    // 关闭音源宿主时共用一次限时，避免 DeferredDelete 提前销毁仍在运行的子进程。
    QList<QPointer<QProcess>> hosts;
    if (m_sourceManager) {
        for (auto *process : m_sourceManager->findChildren<QProcess *>())
            hosts.append(process);
        m_sourceManager->shutdown();
    }
    QDeadlineTimer deadline(1200);
    for (const auto &host : std::as_const(hosts)) {
        if (host && host->state() != QProcess::NotRunning)
            host->waitForFinished(int(deadline.remainingTime()));
    }

    m_spectrumShm.destroy();
    if (m_server)
        m_server->stop();

    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::exit(0);
#if defined(Q_OS_MACOS)
    MacAppLifecycle::wakeEventLoop();
#endif
}

void DaemonHost::saveLastSong()
{
    if (!m_playback || !m_config || m_playback->musicHash().isEmpty())
        return;

    m_config->set_lastSongName(m_playback->musicTitle());
    m_config->set_lastSongArtist(m_playback->musicArtist());
    if (m_engine)
        m_config->set_lastSongCover(m_engine->urlStr());
    m_config->set_lastSongHash(m_playback->musicHash());
    m_config->set_lastSongSource(m_playback->musicSource());
}

void DaemonHost::playStartupFile(const QString &startupFile)
{
    if (startupFile.isEmpty() || !m_playback)
        return;

    const QFileInfo fi(startupFile);
    const QString suffix = fi.suffix().toLower();
    if (!audioExtensions().contains(suffix))
        return;

    const QString name = QUrl::fromPercentEncoding(fi.fileName().toUtf8());
    m_playback->playLocalSong(startupFile, name);
}

void DaemonHost::handleAppHello(QLocalSocket *client, qint64 id, const QCborMap &params)
{
    if (!m_server || !client)
        return;

    // 冷启动并发或手动 --ui 也只允许一个主窗口。其他 IPC 订阅者不占主窗。
    const bool primary = params.value(QStringLiteral("primary")).toBool();
    if (primary && hasActiveUiClient() && m_primaryUi != client) {
        const auto file = params.value(QStringLiteral("startupFile")).toString();
        if (!file.isEmpty())
            playStartupFile(file);
        if (!params.value(QStringLiteral("prewarm")).toBool())
            showUi();
        if (id != 0)
            m_server->sendResponse(client, id, true, {{QStringLiteral("forwarded"), true}});
        return;
    }
    const auto action = primary && m_uiLaunchClock.isValid()
        && m_uiLaunchClock.elapsed() < kUiLaunchPendingMs ? m_actionAfterHello : UiAction::None;
    if (primary) {
        m_primaryUi = client;
        m_actionAfterHello = UiAction::None;
        m_uiLaunchClock.invalidate();
    }

    m_uiClients.insert(client);
    // 记录客户端 PID：Windows 上 showUi 唤起主窗口前需向前台资格转授提供目标进程
    const qint64 clientPid = params.value(QStringLiteral("pid")).toInteger(0);
    if (clientPid > 0)
        m_uiClientPids.insert(client, clientPid);
    else
        m_uiClientPids.remove(client);
    m_gracefulClosingClients.remove(client);
    if (!m_heartbeatTimer.isActive())
        m_heartbeatTimer.start();

    qInfo() << "[DaemonHost] UI client completed AppHello; active UI clients:" << m_uiClients.size();

    // 先于 AppHello 响应推送全部初始快照：保证 UI 在 call(AppHello) 返回时快照帧均已到达并排队
    if (m_apiRpc)
        m_apiRpc->sendSnapshots(client);
    if (m_playbackRpc)
        m_playbackRpc->sendSnapshots(client);
    if (action == UiAction::FavoritePicker)
        m_server->sendEvent(client, IpcEvent::AppFavoritePicker);

    if (id != 0) {
        m_server->sendResponse(client, id, true, {
            {QStringLiteral("raise"), action != UiAction::None},
            {QStringLiteral("protocolVersion"), kProtocolVersion},
            {QStringLiteral("pid"), QCoreApplication::applicationPid()},
            {QStringLiteral("mode"), QStringLiteral("daemon")},
            {QStringLiteral("trayAvailable"), m_tray && m_tray->available()},
            {QStringLiteral("mediaControlsAvailable"), m_mediaSession && m_mediaSession->available()},
            {QStringLiteral("mediaControlsEnabled"), m_mediaSession && m_mediaSession->enabled()},
            {QStringLiteral("mediaControlsName"), m_mediaSession ? m_mediaSession->backendName() : QString()}
        });
    }
}

void DaemonHost::onClientConnected(QLocalSocket *client)
{
    m_gracefulClosingClients.remove(client);
}

void DaemonHost::onClientDisconnected(QLocalSocket *client)
{
    if (m_primaryUi == client)
        m_primaryUi.clear();
    const bool wasUi = m_uiClients.remove(client);
    m_uiClientPids.remove(client);
    const bool graceful = m_quitting || m_gracefulClosingClients.remove(client);

    if (wasUi && !graceful) {
        qWarning() << "[DaemonHost] UI client disconnected unexpectedly; keeping playback running";
        if (m_uiClients.isEmpty()) {
            if (m_playbackRpc)
                m_playbackRpc->resetSpectrumSubscribers();
            else
                m_spectrumShm.resetSubscribers();
        }
    }

    if (m_uiClients.isEmpty())
        m_heartbeatTimer.stop();
}

void DaemonHost::onRequestReceived(QLocalSocket *client, qint64 id,
                                   const QString &method, const QCborMap &params)
{
    if (!m_server)
        return;

    if (method == IpcMethod::AppHello) {
        handleAppHello(client, id, params);
        return;
    }

    if (method == IpcMethod::AppPing) {
        if (id != 0) {
            m_server->sendResponse(client, id, true, {
                {QStringLiteral("pong"), true},
                {QStringLiteral("timestampMs"), QDateTime::currentMSecsSinceEpoch()}
            });
        }
        return;
    }

    if (method == IpcMethod::AppShowMainWindow) {
        const QString startupFile = params.value(QStringLiteral("startupFile")).toString().trimmed();
        if (!startupFile.isEmpty())
            playStartupFile(startupFile);
        showUi();
        if (id != 0)
            m_server->sendResponse(client, id, true);
        return;
    }

    if (method == IpcMethod::AppUiClosing) {
        m_gracefulClosingClients.insert(client);
        AppSettings::sync();
        // 托盘提示每个安装周期只弹一次：标记持久化在 AppSettings（每个用户配置环境一次，
        // 重装/升级不重置，清配置才会重弹）；m_trayTipShown 仅作会话内缓存，避免重复读盘。
        if (!m_trayTipShown && m_tray && m_tray->available()) {
            m_trayTipShown = true;
            if (!AppSettings::get<bool>(QStringLiteral("App"), "trayTipShown", false)) {
                AppSettings::setValue(QStringLiteral("App"), QStringLiteral("trayTipShown"), true);
                AppSettings::sync(); // 立即落盘，daemon 被强杀也不丢标记
                m_tray->showMessage(QStringLiteral("WanMusic"),
                                    QStringLiteral("已最小化到系统托盘，点击托盘图标可恢复"));
            }
        }
        if (id != 0)
            m_server->sendResponse(client, id, true);
        // UI 按本次实际收起档位决定是否预热。预热待命到期不能再拉起后继。
        if (client == m_primaryUi && params.value(QStringLiteral("respawn")).toBool())
            spawnPrewarmUi();
        return;
    }

    if (method == IpcMethod::AppQuitAll) {
        m_gracefulClosingClients.insert(client);
        if (id != 0)
            m_server->sendResponse(client, id, true);
        QMetaObject::invokeMethod(this, &DaemonHost::quitAll, Qt::QueuedConnection);
        return;
    }
}

void DaemonHost::onHeartbeatTick()
{
    if (m_quitting || !m_server || m_uiClients.isEmpty()) {
        m_heartbeatTimer.stop();
        return;
    }

    // 发送轻量保活帧以尽早发现僵死或半关闭的本地套接字；UI 客户端忽略未知事件名
    const QCborMap payload{{QStringLiteral("timestampMs"), QDateTime::currentMSecsSinceEpoch()}};
    for (QLocalSocket *client : std::as_const(m_uiClients)) {
        if (client && !m_gracefulClosingClients.contains(client))
            m_server->sendEvent(client, QStringLiteral("app.heartbeat"), payload);
    }
}
