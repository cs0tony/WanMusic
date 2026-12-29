// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
#include "ApiRpcHandler.h"

#include "AppSettings.h"
#include "Config.h"
#include "DownloadManager.h"
#include "MusicApiService.h"
#include "sources/SourceSessionManager.h"
#include "extensions/LyricPluginManager.h"
#include <QPointer>
#include "ipc/IpcProtocol.h"
#include "ipc/IpcServer.h"
#include "platform/media/MediaSession.h"
#include "webdav/WebDavStore.h"

#include <QCborArray>
#include <QCborValue>
#include <QColor>
#include <QList>
#include <QLocalSocket>
#include <QMetaObject>
#include <QMetaType>
#include <QUrl>
#include <QVariantMap>

ApiRpcHandler::ApiRpcHandler(MusicApiService *api,
                             DownloadManager *downloads,
                             WebDavStore *webdav,
                             Config *config,
                             IpcServer *server,
                             MediaSession *mediaSession,
                             SourceSessionManager *sourceManager,
                             LyricPluginManager *extensionManager,
                             QObject *parent)
    : QObject(parent)
    , m_api(api)
    , m_downloads(downloads)
    , m_webdav(webdav)
    , m_config(config)
    , m_server(server)
    , m_mediaSession(mediaSession)
    , m_sources(sourceManager)
    , m_extensions(extensionManager)
{
    if (m_server) {
        connect(m_server, &IpcServer::requestReceived,
                this, &ApiRpcHandler::onRequestReceived);
    }

    wireApiSignals();
    wireDownloadSignals();
    wireWebDavSignals();
    wireConfigSignals();
    wireMediaSessionSignals();
}

void ApiRpcHandler::setMediaSession(MediaSession *mediaSession)
{
    if (m_mediaSession == mediaSession)
        return;
    if (m_mediaSession)
        disconnect(m_mediaSession, nullptr, this, nullptr);
    m_mediaSession = mediaSession;
    wireMediaSessionSignals();
}

void ApiRpcHandler::wireApiSignals()
{
    if (!m_api)
        return;

    connect(m_api, &MusicApiService::lyricsDataChanged,
            this, &ApiRpcHandler::scheduleLyricsBroadcast);
    connect(m_api, &MusicApiService::lyricsTranslateChanged,
            this, &ApiRpcHandler::scheduleLyricsBroadcast);
}

void ApiRpcHandler::wireDownloadSignals()
{
    if (!m_downloads)
        return;

    connect(m_downloads, &DownloadManager::remoteChangeReady, this,
            [this](const QCborMap &payload) {
                if (!m_server || m_server->clientCount() == 0)
                    return;
                m_server->broadcastEvent(IpcEvent::DownloadChanged, payload);
            });
}

void ApiRpcHandler::wireWebDavSignals()
{
    if (!m_webdav)
        return;

    connect(m_webdav, &WebDavStore::syncChanged, this, [this](const QCborMap &payload) {
        if (!m_server || m_server->clientCount() == 0)
            return;
        m_server->broadcastEvent(IpcEvent::WebDavSync, payload);
    });
}

void ApiRpcHandler::wireConfigSignals()
{
    if (!m_config)
        return;

    connect(m_config, &Config::optionChanged, this,
            [this](const QString &key, const QVariant &value) {
                if (!m_server || m_server->clientCount() == 0)
                    return;
                m_server->broadcastEvent(IpcEvent::ConfigChanged, {
                    {QStringLiteral("key"), key},
                    {QStringLiteral("value"), QCborValue::fromVariant(value)}
                });
            });
}

void ApiRpcHandler::wireMediaSessionSignals()
{
    if (!m_mediaSession)
        return;

    connect(m_mediaSession, &MediaSession::availableChanged,
            this, &ApiRpcHandler::broadcastMediaControls);
    connect(m_mediaSession, &MediaSession::enabledChanged,
            this, &ApiRpcHandler::broadcastMediaControls);
}

void ApiRpcHandler::sendSnapshots(QLocalSocket *client)
{
    if (!m_server || !client)
        return;

    if (m_config)
        m_server->sendEvent(client, IpcEvent::ConfigSnapshot, m_config->buildSnapshot());
    if (m_downloads)
        m_server->sendEvent(client, IpcEvent::DownloadSnapshot, m_downloads->buildSnapshot());
    if (m_api) {
        m_server->sendEvent(client, IpcEvent::ApiLyricsChanged,
                            m_api->buildLyricsPayload());
    }
    if (m_webdav)
        m_server->sendEvent(client, IpcEvent::WebDavSync, m_webdav->buildSyncPayload());
    if (m_mediaSession)
        m_server->sendEvent(client, IpcEvent::AppMediaControlsChanged, buildMediaControlsPayload());
}

void ApiRpcHandler::onRequestReceived(QLocalSocket *client, qint64 id,
                                      const QString &method, const QCborMap &params)
{
    if (method.startsWith(QLatin1String("api."))) {
        handleApiRequest(client, id, method, params);
        return;
    }
    if (method.startsWith(QLatin1String("download."))) {
        handleDownloadRequest(client, id, method, params);
        return;
    }
    if (method.startsWith(QLatin1String("config."))) {
        handleConfigRequest(client, id, method, params);
        return;
    }
    if (method == IpcMethod::WebDavSync) {
        if (!m_webdav) {
            respondError(client, id, QStringLiteral("WebDavStore unavailable"));
            return;
        }
        m_webdav->applySyncPayload(params);
        respondOk(client, id);
        return;
    }
    if (method == IpcMethod::AppSetMediaControlsEnabled) {
        handleMediaControlsRequest(client, id, params);
        return;
    }
}

void ApiRpcHandler::handleApiRequest(QLocalSocket *client, qint64 id,
                                     const QString &method, const QCborMap &params)
{
    // 音源插件体系（api.source*）不依赖 MusicApiService，先于其空指针检查分发
    if (method.startsWith(QLatin1String("api.source"))) {
        handleSourceRequest(client, id, method, params);
        return;
    }
    // 扩展体系（api.extension*）同理独立分发
    if (method.startsWith(QLatin1String("api.extension"))) {
        handleExtensionRequest(client, id, method, params);
        return;
    }

    if (!m_api) {
        respondError(client, id, QStringLiteral("MusicApiService unavailable"));
        return;
    }

    if (method == IpcMethod::ApiDownloadOnline) {
        m_api->downloadOnlineFromRemote(params.value(QStringLiteral("baseHash")).toString(),
                                        int(params.value(QStringLiteral("source")).toInteger(-1)),
                                        params.value(QStringLiteral("song")).toMap().toVariantMap());
        respondOk(client, id);
        return;
    }

    if (method == IpcMethod::ApiFindLocalLyrics) {
        const QString filePath = params.value(QStringLiteral("filePath")).toString();
        const QString title = params.value(QStringLiteral("title")).toString();
        const QString artist = params.value(QStringLiteral("artist")).toString();
        const int duration = int(params.value(QStringLiteral("duration")).toInteger(0));
        const int source = int(params.value(QStringLiteral("source")).toInteger(-1));

        if (params.value(QStringLiteral("readLocal")).toBool(false)) {
            const bool allowOnlineSearch = params.value(QStringLiteral("allowOnlineSearch")).toBool(true);
            m_api->readLocalLyricsAsync(filePath, title, artist, duration, allowOnlineSearch);
        } else {
            m_api->findLocalLyrics(filePath, title, artist, duration, source);
        }
        respondOk(client, id);
        return;
    }

    respondError(client, id, QStringLiteral("Unknown api method: ") + method);
}

void ApiRpcHandler::handleSourceRequest(QLocalSocket *client, qint64 id,
                                        const QString &method, const QCborMap &params)
{
    if (!m_sources) {
        respondError(client, id, QStringLiteral("SourceSessionManager unavailable"));
        return;
    }

    // 异步请求共用的应答：Done 结果 {ok, value?/error?, source, method} 的 ok
    // 抬进信封，payload 原样带上。只捕 QPointer 的
    // server/client 而不捕 this：Done 存活在会话里，可能晚于本对象析构才回调
    const auto respondResult =
        [server = QPointer<IpcServer>(m_server), client = QPointer<QLocalSocket>(client), id]
        (const QVariantMap &result) {
            if (client && server && client->state() == QLocalSocket::ConnectedState)
                server->sendResponse(client, id,
                                     result.value(QStringLiteral("ok")).toBool(),
                                     QCborMap::fromVariantMap(result));
        };

    if (method == QStringLiteral("api.sourceCatalog")) {
        // → {sources:[SourceInfo], revision}
        respondOk(client, id, QCborMap::fromVariantMap(m_sources->catalog()));
        return;
    }
    if (method == QStringLiteral("api.sourceRequest")) {
        // {id, method, args(object), timeoutMs?} → {ok, value?/error?, source, method}
        // 无此源时 Done 也会带 unavailable 错误应答一次
        m_sources->request(params.value(QStringLiteral("id")).toString(),
                           params.value(QStringLiteral("method")).toString(),
                           params.value(QStringLiteral("args")).toVariant(),
                           int(params.value(QStringLiteral("timeoutMs")).toInteger(0)),
                           respondResult);
        return;
    }
    if (method == QStringLiteral("api.sourceSignIn")
        || method == QStringLiteral("api.sourceSignOut")) {
        const QString sourceId = params.value(QStringLiteral("id")).toString();
        if (method == QStringLiteral("api.sourceSignIn"))
            m_sources->signIn(sourceId, respondResult, params.value(QStringLiteral("call")).toString());
        else
            m_sources->signOut(sourceId, respondResult);
        return;
    }
    if (method == QStringLiteral("api.sourceAbortSignIn")) {
        // {id,signInCall} → {ok}，幂等：没有未完成的登录（乃至没有这个源）也 ok；真有
        // 登录在等时，那次 api.sourceSignIn 的调用会以 error code=cancel 收场
        m_sources->abortSignIn(params.value(QStringLiteral("id")).toString(),
                               params.value(QStringLiteral("signInCall")).toString());
        respondOk(client, id);
        return;
    }
    if (method == QStringLiteral("api.sourceSetSetting")) {
        const bool ok = m_sources->setSetting(params.value(QStringLiteral("id")).toString(),
                                              params.value(QStringLiteral("key")).toString(),
                                              params.value(QStringLiteral("value")).toString());
        if (ok)
            respondOk(client, id);
        else
            respondError(client, id, QStringLiteral("no such source"));
        return;
    }
    if (method == QStringLiteral("api.sourceSetEnabled")) {
        // 禁用/启用总可执行；变更后 manager 发 changed → api.sourceChanged
        m_sources->setEnabled(params.value(QStringLiteral("id")).toString(),
                              params.value(QStringLiteral("enabled")).toBool(true));
        respondOk(client, id);
        return;
    }
    if (method == QStringLiteral("api.sourceSetGranted")) {
        const bool ok = m_sources->setGranted(params.value(QStringLiteral("id")).toString(),
                                              params.value(QStringLiteral("granted")).toBool(true));
        if (ok)
            respondOk(client, id);
        else
            respondError(client, id, QStringLiteral("could not change program permission"));
        return;
    }
    if (method == QStringLiteral("api.sourceSetCommunity")) {
        m_sources->setCommunity(params.value(QStringLiteral("apiBase")).toString(),
                                params.value(QStringLiteral("downloadBase")).toString(),
                                params.value(QStringLiteral("token")).toString());
        respondOk(client, id);
        return;
    }
    if (method == QStringLiteral("api.sourceCommunity")) {
        // → {ok, listings:[...], more, error?}（1h 缓存，配额错误在 error 里）
        m_sources->community(params.value(QStringLiteral("query")).toString(),
                             int(params.value(QStringLiteral("page")).toInteger(1)),
                             respondResult);
        return;
    }
    if (method == QStringLiteral("api.sourceInstall")) {
        // 流式 api.sourceProgress 事件；终值 {ok, id, handle, permissions, error?}，
        // UI 弹权限确认后拿 handle 调 api.sourceConfirmInstall
        m_sources->install(params.value(QStringLiteral("input")).toString(), respondResult);
        return;
    }
    if (method == QStringLiteral("api.sourceConfirmInstall")) {
        m_sources->confirmInstall(int(params.value(QStringLiteral("handle")).toInteger(0)),
                                  respondResult);
        return;
    }
    if (method == QStringLiteral("api.sourceDiscardInstall")) {
        m_sources->discardInstall(int(params.value(QStringLiteral("handle")).toInteger(0)));
        respondOk(client, id);
        return;
    }
    if (method == QStringLiteral("api.sourceCheckUpdates")) {
        // → {ok, updates:[{id,name,version,repo} 与 {id,new} 或 {id,error,message}]}
        m_sources->checkUpdates(respondResult);
        return;
    }
    if (method == QStringLiteral("api.sourceUpdate")) {
        // 无需确认时直接装好；需确认时终值带 handle/permissions/needsConfirm
        m_sources->update(params.value(QStringLiteral("id")).toString(), respondResult);
        return;
    }
    if (method == QStringLiteral("api.sourceUninstall")) {
        m_sources->uninstall(params.value(QStringLiteral("id")).toString(), respondResult);
        return;
    }
    if (method == QStringLiteral("api.sourceOpenDataDir")) {
        if (m_sources->openDataDir(params.value(QStringLiteral("id")).toString()))
            respondOk(client, id);
        else
            respondError(client, id, QStringLiteral("no data directory for this source"));
        return;
    }
    if (method == QStringLiteral("api.sourceWebSignIn")) {
        // UI 对 api.sourceWebSignInAsk 的代答：{id, requestId, cookie, error}
        const bool ok = m_sources->resolveWebSignIn(
            params.value(QStringLiteral("id")).toString(),
            params.value(QStringLiteral("requestId")).toString(),
            params.value(QStringLiteral("cookie")).toString(),
            params.value(QStringLiteral("error")).toString());
        if (ok)
            respondOk(client, id);
        else
            respondError(client, id, QStringLiteral("no such web sign-in request"));
        return;
    }

    respondError(client, id, QStringLiteral("Unknown api method: ") + method);
}

void ApiRpcHandler::handleExtensionRequest(QLocalSocket *client, qint64 id,
                                           const QString &method, const QCborMap &params)
{
    if (!m_extensions) {
        respondError(client, id, QStringLiteral("LyricPluginManager unavailable"));
        return;
    }

    // 异步请求共用的应答：Done 结果 {ok, value?/error?, id, method} 的 ok 抬进
    // 信封，payload 原样带上（与 handleSourceRequest 的 respondResult 同型）
    const auto respondResult =
        [server = QPointer<IpcServer>(m_server), client = QPointer<QLocalSocket>(client), id]
        (const QVariantMap &result) {
            if (client && server && client->state() == QLocalSocket::ConnectedState)
                server->sendResponse(client, id,
                                     result.value(QStringLiteral("ok")).toBool(),
                                     QCborMap::fromVariantMap(result));
        };

    if (method == QStringLiteral("api.extensionCatalog")) {
        // → {lyrics, lyricsId, revision, server, defaultServer}
        respondOk(client, id, QCborMap::fromVariantMap(m_extensions->catalog()));
        return;
    }
    if (method == QStringLiteral("api.extensionSelectLyrics")) {
        // {id} → {ok}；接受已装歌词扩展 id 或 builtin.default
        if (m_extensions->selectLyrics(params.value(QStringLiteral("id")).toString()))
            respondOk(client, id);
        else
            respondError(client, id, QStringLiteral("no such lyrics extension"));
        return;
    }
    if (method == QStringLiteral("api.extensionInstall")) {
        // {input}（zip 路径/文件夹路径/file://）→ {ok, id?, error?}；
        m_extensions->install(params.value(QStringLiteral("input")).toString(), respondResult);
        return;
    }
    if (method == QStringLiteral("api.extensionUninstall")) {
        // 卸载当前歌词界面时回退内置。
        m_extensions->uninstall(params.value(QStringLiteral("id")).toString(), respondResult);
        return;
    }
    if (method == QStringLiteral("api.extensionMarketList")) {
        // → {ok, items:[...], server, defaultServer, error?}
        m_extensions->marketList(respondResult);
        return;
    }
    if (method == QStringLiteral("api.extensionMarketInstall")) {
        // {id} → 流式 api.extensionProgress {id, stage, done, total} + 终值 {ok, id?, error?}
        m_extensions->marketInstall(params.value(QStringLiteral("id")).toString(), respondResult);
        return;
    }
    if (method == QStringLiteral("api.extensionSetServer")) {
        // {url} → {ok}；空串恢复默认 8.133.18.144
        m_extensions->setServer(params.value(QStringLiteral("url")).toString());
        respondOk(client, id);
        return;
    }
    if (method == QStringLiteral("api.extensionRescan")) {
        m_extensions->store()->rescan();
        respondOk(client, id);
        return;
    }

    respondError(client, id, QStringLiteral("Unknown api method: ") + method);
}

void ApiRpcHandler::handleDownloadRequest(QLocalSocket *client, qint64 id,
                                          const QString &method, const QCborMap &params)
{
    if (!m_downloads) {
        respondError(client, id, QStringLiteral("DownloadManager unavailable"));
        return;
    }

    if (method == IpcMethod::DownloadWebDav) {
        const QString error = m_downloads->addWebDav(params.value("serverId").toString(),
                                                    params.value("url").toString(),
                                                    params.value("title").toString(),
                                                    params.value("artist").toString(),
                                                    params.value("saveAs").toString());
        if (error.isEmpty())
            respondOk(client, id);
        else
            respondError(client, id, error);
        return;
    }
    if (method == IpcMethod::DownloadRetryTask) {
        m_downloads->retryTask(int(params.value(QStringLiteral("taskId")).toInteger(-1)));
        respondOk(client, id);
        return;
    }
    if (method == IpcMethod::DownloadRemoveTask) {
        m_downloads->removeTask(int(params.value(QStringLiteral("taskId")).toInteger(-1)));
        respondOk(client, id);
        return;
    }
    if (method == IpcMethod::DownloadSetDownloadPath) {
        m_downloads->setDownloadPath(params.value(QStringLiteral("path")).toString());
        respondOk(client, id);
        return;
    }

    respondError(client, id, QStringLiteral("Unknown download method: ") + method);
}

void ApiRpcHandler::handleConfigRequest(QLocalSocket *client, qint64 id,
                                        const QString &method, const QCborMap &params)
{
    if (!m_config) {
        respondError(client, id, QStringLiteral("Config unavailable"));
        return;
    }

    if (method == IpcMethod::ConfigSet) {
        const QString group = params.value(QStringLiteral("group")).toString();
        const QString key = params.value(QStringLiteral("key")).toString();
        if (key.isEmpty()) {
            respondError(client, id, QStringLiteral("Empty config key"));
            return;
        }
        // 非 Options 分组（如 Style / Plugins）：由 Daemon 独占写 WanMusic.ini，避免多进程写冲突
        if (!group.isEmpty() && group != QLatin1String("Options")) {
            if (params.value(QStringLiteral("remove")).toBool(false)) {
                AppSettings::remove(group, key);
                AppSettings::sync();
                if (group == QLatin1String("Style"))
                    emit styleOptionChanged(key);
                respondOk(client, id);
                return;
            }
            if (group == QLatin1String("Style") && key == QLatin1String("colorList")) {
                qRegisterMetaType<QList<QColor>>("QList<QColor>");
                QList<QColor> colors;
                const QCborArray arr = params.value(QStringLiteral("value")).toArray();
                colors.reserve(arr.size());
                for (const QCborValue &entry : arr) {
                    const QColor color(entry.toString());
                    if (color.isValid())
                        colors.append(color);
                }
                AppSettings::setValue(group, key, QVariant::fromValue(colors));
                AppSettings::sync();
                emit styleOptionChanged(key);
                respondOk(client, id);
                return;
            }
            AppSettings::setValue(group, key, params.value(QStringLiteral("value")).toVariant());
            AppSettings::sync();
            if (group == QLatin1String("Style"))
                emit styleOptionChanged(key);
            respondOk(client, id);
            return;
        }
        const bool applied = m_config->applyRemoteValue(key, params.value(QStringLiteral("value")).toVariant());
        if (!applied) {
            respondError(client, id, QStringLiteral("Unknown config key: ") + key);
            return;
        }
        respondOk(client, id);
        return;
    }

    if (method == IpcMethod::ConfigBatchSet) {
        const QCborMap values = params.value(QStringLiteral("values")).toMap();
        for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
            const QString key = it.key().toString();
            if (!key.isEmpty())
                m_config->applyRemoteValue(key, it.value().toVariant());
        }
        respondOk(client, id);
        return;
    }

    respondError(client, id, QStringLiteral("Unknown config method: ") + method);
}

void ApiRpcHandler::handleMediaControlsRequest(QLocalSocket *client, qint64 id, const QCborMap &params)
{
    if (!m_mediaSession) {
        respondError(client, id, QStringLiteral("MediaSession unavailable"));
        return;
    }

    const auto enabled = params.value(QStringLiteral("enabled"));
    if (!enabled.isBool()) {
        respondError(client, id, QStringLiteral("Expected enabled flag"));
        return;
    }
    m_mediaSession->setEnabled(enabled.toBool());
    respondOk(client, id, buildMediaControlsPayload());
}

void ApiRpcHandler::scheduleLyricsBroadcast()
{
    if (!m_server || !m_api || m_lyricsDirty)
        return;
    m_lyricsDirty = true;
    QMetaObject::invokeMethod(this, &ApiRpcHandler::flushLyricsBroadcast, Qt::QueuedConnection);
}

void ApiRpcHandler::flushLyricsBroadcast()
{
    m_lyricsDirty = false;
    if (!m_server || !m_api || m_server->clientCount() == 0)
        return;
    m_server->broadcastEvent(IpcEvent::ApiLyricsChanged, m_api->buildLyricsPayload());
}

QCborMap ApiRpcHandler::buildMediaControlsPayload() const
{
    if (!m_mediaSession)
        return {};
    return {
        {QStringLiteral("available"), m_mediaSession->available()},
        {QStringLiteral("enabled"), m_mediaSession->enabled()},
        {QStringLiteral("backendName"), m_mediaSession->backendName()}
    };
}

void ApiRpcHandler::broadcastMediaControls()
{
    if (!m_server || !m_mediaSession || m_server->clientCount() == 0)
        return;
    m_server->broadcastEvent(IpcEvent::AppMediaControlsChanged, buildMediaControlsPayload());
}

void ApiRpcHandler::respondOk(QLocalSocket *client, qint64 id, const QCborMap &payload)
{
    if (m_server && id != 0)
        m_server->sendResponse(client, id, true, payload);
}

void ApiRpcHandler::respondError(QLocalSocket *client, qint64 id, const QString &error)
{
    if (m_server && id != 0)
        m_server->sendResponse(client, id, false, {}, error);
}
