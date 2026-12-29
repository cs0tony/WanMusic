// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
// Daemon 进程顶层宿主：统一托管 IPC 服务端、频谱共享内存、核心播放/API/下载/账号/配置单例、
// 系统托盘与系统媒体控制，并负责 UI 唤醒、客户端看门狗与两阶段优雅退出。
#pragma once

#include "ipc/SpectrumShm.h"

#include <QCborMap>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>

class ApiRpcHandler;
class AudioEngine;
class Config;
class DesktopWidgetsController;
class DownloadManager;
class ExtensionInstaller;
class LyricPluginManager;
class ExtensionStore;
class GlobalShortcutManager;
class IpcServer;
class MediaSession;
class MusicApiService;
class Playback;
class PlaybackRpcHandler;
class QLocalSocket;
class SourceInstaller;
class SourceSessionManager;
class SourceStore;
class SystemTrayManager;
class WebDavStore;

class DaemonHost : public QObject
{
    Q_OBJECT
public:
    explicit DaemonHost(QObject *parent = nullptr);
    ~DaemonHost() override;

    bool start();
    void showUi();
    void quitAll();

    bool isRunning() const { return m_started && !m_quitting; }
    IpcServer *server() const { return m_server; }

private:
    void initTray();
    void initMediaSession();
    void initGlobalShortcuts();
    // 音源插件体系：Store/Installer/SessionManager 各一份，守护进程独占宿主进程；
    // 并把 manager 的信号接到 IPC 广播
    void initSources();
    // 歌词界面插件目录和市场。
    void initExtensions();
    // 轻量程度=高的换血路径：AppUiClosing 时拉起 --ui-prewarm 预热替补
    void spawnPrewarmUi();
    // showUi / spawnPrewarmUi 共用的 startDetached 封装（环境清理 + Windows 前台资格转授）
    void launchUiProcess(const QStringList &extraArgs);
    void saveLastSong();
    void playStartupFile(const QString &startupFile);
    void handleAppHello(QLocalSocket *client, qint64 id, const QCborMap &params);
    enum class UiAction { None, Raise, FavoritePicker };
    void requestUi(UiAction action);
    bool hasActiveUiClient() const;
    void notifyMainWindow(QLatin1StringView event);
    void onClientConnected(QLocalSocket *client);
    void onClientDisconnected(QLocalSocket *client);
    void onRequestReceived(QLocalSocket *client, qint64 id,
                           const QString &method, const QCborMap &params);
    void onHeartbeatTick();

    IpcServer *m_server = nullptr;
    SpectrumShm m_spectrumShm;

    QPointer<Config> m_config;
    QPointer<MusicApiService> m_api;
    QPointer<DownloadManager> m_downloads;
    QPointer<WebDavStore> m_webdav;
    QPointer<Playback> m_playback;
    QPointer<AudioEngine> m_engine;

    MediaSession *m_mediaSession = nullptr;
    SystemTrayManager *m_tray = nullptr;
    GlobalShortcutManager *m_hotkeys = nullptr;
    PlaybackRpcHandler *m_playbackRpc = nullptr;
    ApiRpcHandler *m_apiRpc = nullptr;
    DesktopWidgetsController *m_desktopWidgets = nullptr;

    SourceStore *m_sourceStore = nullptr;
    SourceInstaller *m_sourceInstaller = nullptr;
    SourceSessionManager *m_sourceManager = nullptr;

    ExtensionStore *m_extensionStore = nullptr;
    ExtensionInstaller *m_extensionInstaller = nullptr;
    LyricPluginManager *m_extensionManager = nullptr;

    QTimer m_heartbeatTimer;
    QSet<QLocalSocket *> m_uiClients;
    // 各 UI 客户端 AppHello 握手时上报的进程 PID：Windows 上 showUi 唤起主窗口
    // 前须把托盘点击获得的前台资格转授给 UI 进程（见 showUi 的 Q_OS_WIN 分支）
    QHash<QLocalSocket *, qint64> m_uiClientPids;
    QSet<QLocalSocket *> m_gracefulClosingClients;
    // 已 startDetached UI 进程但尚未等到其 AppHello 握手期间为 valid：
    // 等待期间合并唤起请求，选择收藏夹的操作优先于普通唤起。
    QElapsedTimer m_uiLaunchClock;
    QPointer<QLocalSocket> m_primaryUi;
    UiAction m_actionAfterHello = UiAction::None;
    bool m_started = false;
    bool m_quitting = false;
    bool m_trayTipShown = false;
};
