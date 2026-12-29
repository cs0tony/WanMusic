// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
// Daemon 侧在线 API / 下载 / 账号 / WebDAV / 配置 / 媒体控制 RPC 分发与事件广播处理器。
#pragma once

#include <QCborMap>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariant>

class Config;
class DownloadManager;
class LyricPluginManager;
class IpcServer;
class MediaSession;
class MusicApiService;
class QLocalSocket;
class SourceSessionManager;
class WebDavStore;

class ApiRpcHandler : public QObject
{
    Q_OBJECT
public:
    explicit ApiRpcHandler(MusicApiService *api,
                           DownloadManager *downloads,
                           WebDavStore *webdav,
                           Config *config,
                           IpcServer *server,
                           MediaSession *mediaSession = nullptr,
                           SourceSessionManager *sourceManager = nullptr,
                           LyricPluginManager *extensionManager = nullptr,
                           QObject *parent = nullptr);
    ~ApiRpcHandler() override = default;

    void setMediaSession(MediaSession *mediaSession);
    // 收到 AppHello 握手后向指定 UI 客户端推送配置/下载/音源/歌词/WebDAV/媒体控制快照
    void sendSnapshots(QLocalSocket *client);

signals:
    void styleOptionChanged(const QString &key);

private:
    void wireApiSignals();
    void wireDownloadSignals();
    void wireWebDavSignals();
    void wireConfigSignals();
    void wireMediaSessionSignals();

    void onRequestReceived(QLocalSocket *client, qint64 id,
                           const QString &method, const QCborMap &params);

    void handleApiRequest(QLocalSocket *client, qint64 id,
                          const QString &method, const QCborMap &params);
    // 音源插件 RPC（api.source*）：
    // 全部走 SourceSessionManager
    void handleSourceRequest(QLocalSocket *client, qint64 id,
                             const QString &method, const QCborMap &params);
    // 歌词界面插件目录、选用和市场 RPC。
    void handleExtensionRequest(QLocalSocket *client, qint64 id,
                                const QString &method, const QCborMap &params);
    void handleDownloadRequest(QLocalSocket *client, qint64 id,
                               const QString &method, const QCborMap &params);
    void handleConfigRequest(QLocalSocket *client, qint64 id,
                             const QString &method, const QCborMap &params);
    void handleMediaControlsRequest(QLocalSocket *client, qint64 id, const QCborMap &params);

    void scheduleLyricsBroadcast();
    void flushLyricsBroadcast();
    QCborMap buildMediaControlsPayload() const;
    void broadcastMediaControls();

    void respondOk(QLocalSocket *client, qint64 id, const QCborMap &payload = {});
    void respondError(QLocalSocket *client, qint64 id, const QString &error);

    QPointer<MusicApiService> m_api;
    QPointer<DownloadManager> m_downloads;
    QPointer<WebDavStore> m_webdav;
    QPointer<Config> m_config;
    QPointer<IpcServer> m_server;
    QPointer<MediaSession> m_mediaSession;
    QPointer<SourceSessionManager> m_sources;
    QPointer<LyricPluginManager> m_extensions;

    bool m_lyricsDirty = false;
};
