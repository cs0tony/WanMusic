// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.

#include "MusicApiService.h"
#include "DownloadFiles.h"
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include "MediaIdentity.h"

#include "AppSettings.h"

#include "ApiActions.h"
#include "ApiCommon.h"
#include "ApiResultRouter.h"
#include "LocalMedia.h"
#include "LyricTimeline.h"
#include "MygoConvert.h"
#include "PlaybackCoordinator.h"
#ifdef WANMUSIC_ENABLE_UI_TESTS
#include "SelfCheck.h"
#endif
#include "SourceCatalog.h"
#include "daemon/ProcessMode.h"
#include "ipc/IpcClient.h"
#include "ipc/IpcProtocol.h"
#include "playback/Playback.h"

#include "Config.h"
#include "MediaIdentity.h"

#include <QCborArray>
#include <QCborMap>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QJSEngine>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QVariant>

#include <algorithm>

namespace {
constexpr int kRequestWatchdogMs = 20000;
constexpr int kLyricTickMs = 320;

QString requestPrefix(const QString &action, int source)
{
    return action + QLatin1Char('|') + QString::number(source) + QLatin1Char('|');
}

} // namespace

MusicApiService *MusicApiService::s_instance = nullptr;

MusicApiService *MusicApiService::create(QQmlEngine *qmlEngine, QJSEngine *jsEngine)
{
    Q_UNUSED(qmlEngine)
    Q_UNUSED(jsEngine)

    if (s_instance)
        return s_instance;

    auto *service = new MusicApiService(QCoreApplication::instance());
    QQmlEngine::setObjectOwnership(service, QQmlEngine::CppOwnership);
    s_instance = service;
    Playback::notifyApiReady(service);
    return service;
}

MusicApiService *MusicApiService::instance()
{
    return s_instance;
}

MusicApiService::MusicApiService(QObject *parent)
    : QObject(parent)
{
    m_localMedia = std::make_unique<LocalMedia>(this);
    OnlineModels models;
    models.searchResults = &m_searchSongsResults;
    models.newSongs = &m_newSongs;
    models.recommendSongs = &m_recommendSongs;
    models.musicPlaylists = &m_musicPlaylists;
    models.playlistMenu = &m_allPlaylistMenu;
    models.playlistSongs = &m_playlistSong;
    models.hotPlaylists = &m_hotPlayLists;
    models.recommendPlaylists = &m_recommendPlaylists;
    models.hotlistMenu = &m_getHotlistMenu;
    models.musicToplist = &m_musicToplist;
    models.toplistList = &m_toplistList;
    models.singers = &m_singerList;
    models.personalFm = &m_personalFm;
    models.personalRadar = &m_personalRadar;
    models.comments = &m_comments;
    models.userPlaylists = &m_userPlaylists;
    models.userFavoriteSongs = &m_userFavoriteSongs;
    models.followedArtists = &m_followedArtists;

    m_router = std::make_unique<ApiResultRouter>(models, this);
    m_playback = std::make_unique<PlaybackCoordinator>(this);

    connect(m_router.get(), &ApiResultRouter::commentsHasMoreChanged, this,
            &MusicApiService::setCommentsHasMore);
    connect(m_router.get(), &ApiResultRouter::personalFallbackWarning, this,
            [this](const QString &text) { emit warned(text, 2); });
    connect(m_router.get(), &ApiResultRouter::lyricInfoReady, m_playback.get(),
            &PlaybackCoordinator::handleLyricInfo);
    connect(m_router.get(), &ApiResultRouter::lyricSearchReady, m_playback.get(),
            &PlaybackCoordinator::handleLyricSearchResult);

    connect(m_playback.get(), &PlaybackCoordinator::warned, this, &MusicApiService::warned);
    connect(m_playback.get(), &PlaybackCoordinator::localLyricsReady, this,
            &MusicApiService::localLyricsReady);
    connect(m_playback.get(), &PlaybackCoordinator::localLyricsFailed, this,
            &MusicApiService::localLyricsFailed);
    connect(m_playback.get(), &PlaybackCoordinator::lyricsReady, this,
            [this](const QVariantList &lyrics, const QVariantList &translate) {
                setLyricsData(lyrics);
                setLyricsTranslate(translate);
            });
    connect(m_playback.get(), &PlaybackCoordinator::lyricRequested, this,
            [this](const QString &hash, int duration, int source) {
                send(ApiAction::LyricInfo,
                     QVariantMap{{ApiArg::Hash, hash}, {ApiArg::Duration, duration}},
                     source, false);
            });
    connect(m_playback.get(), &PlaybackCoordinator::searchRequested, this,
            [this](const QString &action, const QVariantMap &args, int source) {
                send(action, args, source, true);
            });
    // 转发远程播放标志、设备和会话状态，切换音源时重新计算 remote 标志。
    connect(&m_remotePlayback, &RemotePlaybackBinding::playbackRemoteChanged,
            this, &MusicApiService::playbackRemoteChanged);
    connect(&m_remotePlayback, &RemotePlaybackBinding::remoteDevicesChanged,
            this, &MusicApiService::remoteDevicesChanged);
    connect(&m_remotePlayback, &RemotePlaybackBinding::remoteStateChanged,
            this, &MusicApiService::remoteStateChanged);
    connect(this, &MusicApiService::songSourceChanged, this,
            [this] { m_remotePlayback.setSongSource(m_source); });
    m_remotePlayback.setSongSource(m_source);
    // 播放中的源由 UiClient 快照的 musicSource 喂给绑定；守护进程可调
    // remotePlayback()->setPlayingSource(源句柄)（Playback.musicSource）覆写。

    connect(m_localMedia.get(), &LocalMedia::metadataReady, this,
            &MusicApiService::localMetadataReady);
    connect(m_localMedia.get(), &LocalMedia::metadataSaved, this,
            &MusicApiService::localMetadataSaved);
    connect(&m_downloader, &DownloadManager::downloadPathChanged, this,
            &MusicApiService::downloadPathChanged);
    connect(this, &MusicApiService::songFilterChanged, this,
            [this] { m_router->setSongFilter(m_songFilter); });

    Config *config = Config::instance();
    m_source = config->mainMusicSource();
    m_soundQuality = qBound(0, config->soundQuality(), 3);
    m_downloader.setDownloadPath(config->downloadFolder());
    if (m_playback)
        m_playback->setDefaultSource(m_source);
    connect(config, &Config::mainMusicSourceChanged, this, [this, config] {
        const int source = config->mainMusicSource();
        if (m_source == source)
            return;
        if (!m_sourceIds.contains(source)) return;
        m_source = source;
        if (m_playback)
            m_playback->setDefaultSource(source);
        emit songSourceChanged();
        // 反向同步：切到音源句柄时让目录的 currentSourceId 跟上。
        if (m_catalog && m_sourcePluginIds.contains(source))
            m_catalog->setCurrentSourceId(m_sourcePluginIds.value(source));
    });
    connect(config, &Config::soundQualityChanged, this, [this, config] {
        const int quality = qBound(0, config->soundQuality(), 3);
        if (m_soundQuality == quality)
            return;
        m_soundQuality = quality;
        emit soundQualityChanged();
    });
    connect(config, &Config::downloadFolderChanged, this, [this, config] {
        m_downloader.setDownloadPath(config->downloadFolder());
    });

    if (isUiClient()) {
        connect(IpcClient::instance(), &IpcClient::eventReceived, this,
                &MusicApiService::onIpcEvent);
        connectSourceCatalog();
    }

    connect(this, &MusicApiService::songSourceChanged, this, [this] {
        ++m_viewGeneration;
        emit listLoadingChanged();
    });

    m_requestWatchdog.setSingleShot(true);
    m_requestWatchdog.setInterval(kRequestWatchdogMs);
    connect(&m_requestWatchdog, &QTimer::timeout, this, [this] {
        if (m_pendingRequests == 0)
            return;
        qWarning() << "[api]" << m_pendingRequests
                   << "个请求超过" << kRequestWatchdogMs / 1000 << "秒没有回结果，强制结束加载态";
        m_pendingRequests = 0;
        m_pendingByAction.clear();
        setLoadState(false);
        emit listLoadingChanged();
    });

    m_lyricTimer.setInterval(kLyricTickMs);
    m_lyricTimer.setTimerType(Qt::CoarseTimer);
    connect(&m_lyricTimer, &QTimer::timeout, this, &MusicApiService::advanceLyricIndex);
}

MusicApiService::~MusicApiService()
{
    if (s_instance == this)
        s_instance = nullptr;
    // 两者持有模型指针，必须先于模型成员析构
    m_router.reset();
    m_playback.reset();
}

void MusicApiService::setSongSource(int source)
{
    if (!m_sourceIds.contains(source))
        return;
    if (m_source != source) {
        m_source = source;
        Config::instance()->set_mainMusicSource(source);
        if (m_playback)
            m_playback->setDefaultSource(source);
        emit songSourceChanged();
    }
}

void MusicApiService::setDownloadPath(const QString &path)
{
    Config::instance()->set_downloadFolder(path);
}

void MusicApiService::setSoundQuality(int quality)
{
    const int bounded = qBound(0, quality, 3);
    if (m_soundQuality != bounded) {
        m_soundQuality = bounded;
        Config::instance()->set_soundQuality(bounded);
        emit soundQualityChanged();
    }
}

int MusicApiService::resolveSource(int source) const
{
    return source < 0 ? m_source : source;
}

int MusicApiService::sourceIdAt(int index) const
{
    return index >= 0 && index < m_sourceIds.size() ? m_sourceIds.at(index).toInt() : m_source;
}

QString MusicApiService::sourceNameOf(int source) const
{
    const int index = m_sourceIds.indexOf(QVariant(source));
    return index >= 0 && index < m_sourceNames.size() ? m_sourceNames.at(index) : QString();
}

#ifdef WANMUSIC_ENABLE_UI_TESTS
QVariantMap MusicApiService::selfCheck() const
{
    SelfCheckContext context;
    context.sources = m_sourceList;
    context.sourceIds = m_sourceIds;
    context.sourceNames = m_sourceNames;
    context.currentSource = m_source;
    context.pendingRequests = m_pendingRequests;
    context.lyricTimesSorted = std::is_sorted(m_lyricTimes.cbegin(), m_lyricTimes.cend());
    return ApiSelfCheck::run(context);
}
#endif

void MusicApiService::rebuildSources()
{
    const QVariantList list = m_sourceList;
    m_sourceNames.clear();
    m_sourceIds.clear();
    m_sourceNames.reserve(list.size());
    m_sourceIds.reserve(list.size());
    for (const QVariant &entry : list) {
        const QVariantMap info = entry.toMap();
        m_sourceNames.append(info.value("name").toString());
        m_sourceIds.append(info.value("id").toInt());
    }

    if (!m_sourceIds.contains(m_source)) {
        m_source = list.isEmpty() ? -1 : m_sourceIds.first().toInt();
        m_playback->setDefaultSource(m_source);
        emit songSourceChanged();
    }
    emit sourcesChanged();
}

bool MusicApiService::supports(const QString &action, int source) const
{
    const int resolved = resolveSource(source);
    const int index = m_sourceIds.indexOf(resolved);
    if (index < 0) return false;
    const auto info = m_sourceList.at(index).toMap();
    return MygoConvert::supportsAction(info, action);
}

// ---- 音源插件请求 ----

void MusicApiService::connectSourceCatalog()
{
    m_catalog = SourceCatalog::instance();
    // 目录接线后 remote 标志按源信息的 playback 字段推导（目录刷新自动重算）。
    m_remotePlayback.setCatalog(m_catalog);
    // 目录变化（装卸/启用/登录态）后更新音源句柄与展示名称。
    connect(m_catalog, &SourceCatalog::changed, this, &MusicApiService::mergeSourceEntries);
    // 目录当前源变化 → 切主音源（mainMusicSource），播放/搜索随之走该源。
    connect(m_catalog, &SourceCatalog::currentSourceIdChanged, this, [this] {
        const QString id = m_catalog->currentSourceId();
        if (id.isEmpty())
            return;
        const int handle = MediaIdentity::handle(id);
        if (handle > 0 && Config::instance()->mainMusicSource() != handle)
            Config::instance()->set_mainMusicSource(handle);
    });
    // 告警走既有 warned 通道；登录请求按老 int 句柄转发。
    connect(m_catalog, &SourceCatalog::prompt, this,
            [this](const QString &text, int type) { emit warned(text, type); });
    connect(m_catalog, &SourceCatalog::loginRequested, this, [this](const QString &id) {
        const int handle = m_sourcePluginIds.key(id, -1);
        if (handle > 0)
            emit sourceLoginRequested(handle);
    });
    // 恢复持久化的当前源（Config.musicSourceId）。
    const QString persisted = Config::instance()->musicSourceId();
    if (!persisted.isEmpty())
        m_catalog->setCurrentSourceId(persisted);
    mergeSourceEntries();
}

void MusicApiService::mergeSourceEntries()
{
    if (!m_catalog)
        return;
    QVariantList merged;
    m_sourcePluginIds.clear();
    for (const QVariant &entry : m_catalog->sources()) {
        const QVariantMap info = entry.toMap();
        if (!info.value(QStringLiteral("enabled")).toBool())
            continue;
        const QString pluginId = info.value(QStringLiteral("id")).toString();
        if (pluginId.isEmpty())
            continue;
        const int handle = MediaIdentity::handle(pluginId);
        if (handle <= 0)
            continue;
        QVariantMap item = info;
        item.insert(QStringLiteral("id"), handle);
        item.insert(QStringLiteral("type"), QStringLiteral("source"));
        item.insert(QStringLiteral("pluginId"), pluginId);
        merged << item;
        m_sourcePluginIds.insert(handle, pluginId);
    }
    m_sourceList = merged;
    rebuildSources();
    // 远程播放绑定：句柄→源 id 映射 + 条目 playback 字段镜像（remote 标志推导）。
    m_remotePlayback.setSourceIds(m_sourcePluginIds);
    // rebuildSources 在目录未就绪时会把 m_source 重置到第一个条目；持久化的
    // mainMusicSource 若已合法则恢复之。
    const int persisted = Config::instance()->mainMusicSource();
    if (persisted >= 0 && m_sourceIds.contains(persisted) && m_source != persisted) {
        m_source = persisted;
        if (m_playback)
            m_playback->setDefaultSource(persisted);
        emit songSourceChanged();
    }
}

bool MusicApiService::isSourceEntry(int source) const
{
    return m_catalog && m_sourcePluginIds.contains(source);
}

void MusicApiService::sendSourceRpc(const QString &action, const QVariantMap &args,
                                    int resolvedSource, std::function<void(QVariantMap)> reply)
{
    MygoConvert::SourceCall call;
    if (!MygoConvert::mapAction(action, args, &call)) {
        reply(QVariantMap{{QStringLiteral("error"), 1},
                          {QStringLiteral("message"),
                           MygoConvert::errorText(QStringLiteral("unsupported"),
                                                  sourceNameOf(resolvedSource))}});
        return;
    }

    const QString pluginId = m_sourcePluginIds.value(resolvedSource);
    m_catalog->request(pluginId, call.method, call.args, 0,
                       [this, action, args, resolvedSource, reply](const SourceCatalog::Reply &r) {
        QVariantMap data;
        if (!r.ok) {
            data.insert(QStringLiteral("error"), 1);
            data.insert(QStringLiteral("message"),
                        action == ApiAction::SearchSongs && r.code == "unavailable"
                            ? tr("搜索暂不可用，请稍后重试")
                            : MygoConvert::errorText(r.code, sourceNameOf(resolvedSource)));
            if (r.code == QLatin1String("signIn"))
                emit sourceLoginRequested(resolvedSource);
        } else {
            data = MygoConvert::actionReply(action, r.value, args);
        }
        reply(data);
    });
}

void MusicApiService::remoteSeek(qlonglong positionMs)
{
    m_remotePlayback.remoteSeek(positionMs);
}

void MusicApiService::remoteVolume(int percent)
{
    m_remotePlayback.remoteVolume(percent);
}

void MusicApiService::remotePlay(const QVariantList &ids, int start, qlonglong positionMs)
{
    m_remotePlayback.remotePlay(ids, start, positionMs);
}

void MusicApiService::remotePause()
{
    m_remotePlayback.remotePause();
}

void MusicApiService::remoteResume()
{
    m_remotePlayback.remoteResume();
}

void MusicApiService::remoteUse(const QString &deviceId)
{
    m_remotePlayback.remoteUseDevice(deviceId);
}

void MusicApiService::remoteUseDevice(const QString &deviceId)
{
    m_remotePlayback.remoteUseDevice(deviceId);
}

void MusicApiService::send(const QString &action, const QVariantMap &args, int source,
                           bool tracked)
{
    sendResolved(action, args, resolveSource(source), tracked);
}

void MusicApiService::sendResolved(const QString &action, const QVariantMap &args,
                                   int resolvedSource, bool tracked)
{
    if (tracked)
        beginRequest(action);

    if (!supports(action, resolvedSource)) {
        if (tracked) endRequest(action);
        QString sourceLabel = QStringLiteral("平台未启用或需要登录");
        if (isSourceEntry(resolvedSource)) {
            const QVariantMap info =
                m_sourceList.at(m_sourceIds.indexOf(resolvedSource)).toMap();
            const QString code =
                ApiAction::isAccountAction(action)
                        && !info.value(QStringLiteral("loggedIn")).toBool()
                    ? QStringLiteral("signIn")
                    : QStringLiteral("unsupported");
            sourceLabel = MygoConvert::errorText(code, sourceNameOf(resolvedSource));
        }
        emit warned(sourceLabel, 2);
        if (action == ApiAction::SearchSongs)
            emit searchPageFinished(false, true);
        if (action == ApiAction::SearchLyrics || action == ApiAction::LyricInfo)
            m_router->route(action, QVariantMap{{"error",1},{"hash",args.value("hash")}}, resolvedSource);
        return;
    }

    // 同一请求在途时丢弃重复（页面反复进出、滚动抖动）
    const QString prefix = requestPrefix(action, resolvedSource);
    QStringList argParts;
    for (auto it = args.cbegin(); it != args.cend(); ++it)
        argParts << it.key() + QLatin1Char('=') + it.value().toString();
    argParts.sort();
    QString key = prefix + QString::number(m_viewGeneration) + "/" + QString::number(qHash(argParts.join(QLatin1Char('&'))));
    // A → B → A：旧 A 仍在途，不能吞掉重查，也不能把旧 A 当作新回包。
    if (action == ApiAction::SearchSongs)
        key += QLatin1Char('/') + QString::number(m_searchGeneration);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_inflight.value(key, 0) > now - 3000) {
        if (tracked)
            endRequest(action);
        return;
    }
    if (m_inflight.size() > 64)
        m_inflight.clear();
    m_inflight.insert(key, now);
    const bool view = ApiAction::isListAction(action) && action != ApiAction::SearchLyrics;
    const auto generation = m_viewGeneration;
    const auto latestKey = prefix + QString::number(args.value("page",1).toInt());
    if (view) {
        if (args.value("page",1).toInt() == 1) {
            for (auto it = m_latest.begin();it != m_latest.end();)
                if (it.key().startsWith(prefix)) it = m_latest.erase(it); else ++it;
        }
        m_latest.insert(latestKey,key);
        emit listLoadingChanged();
    }
    auto reply = [=, this](QVariantMap data) {
        m_inflight.remove(key);
        if (view) {
            const bool latest = m_latest.value(latestKey) == key;
            if (latest) {
                m_latest.remove(latestKey);
                emit listLoadingChanged();
            }
            if (!latest || !m_sourceIds.contains(resolvedSource) || generation != m_viewGeneration) {
                if (tracked) endRequest(action);
                return;
            }
        }
        if (action == ApiAction::LyricInfo)
            data["hash"] = args.value("hash");
        if (action == ApiAction::SearchSongs && !data.contains("hasMore"))
            data["hasMore"] = data.value("info").toList().size() == args.value(ApiArg::PageSize, 20).toInt();
        handleResult(action,data,resolvedSource);
    };
    sendSourceRpc(action, args, resolvedSource, std::move(reply));
}

void MusicApiService::clearSearch()
{
    ++m_searchGeneration;
    const auto prefix = ApiAction::SearchSongs + QLatin1Char('|');
    m_latest.removeIf([&](auto it) { return it.key().startsWith(prefix); });
    m_searchSongsResults.clear();
    emit listLoadingChanged();
}

void MusicApiService::searchPage(const QString &keyword, const QString &kind, int offset)
{
    if (!isSourceEntry(m_source)) {
        const int type = kind == "playlists" ? 1 : kind == "lyrics" ? 3 : 0;
        send(ApiAction::SearchSongs, {{ApiArg::Keyword, keyword}, {ApiArg::Type, type},
                                      {ApiArg::Page, offset / 20 + 1}, {ApiArg::PageSize, 20}}, m_source);
        return;
    }
    send(ApiAction::SearchSongs, {{ApiArg::Keyword, keyword}, {"kind", kind},
                                  {"offset", offset}}, m_source);
}

void MusicApiService::getPlaylistMenu(int type, int source)
{
    m_allPlaylistMenu.clear();
    m_musicPlaylists.clear();
    send(ApiAction::PlaylistMenu, QVariantMap{{ApiArg::Type, type}}, source);
}

void MusicApiService::getMusicPlaylists(const QString &tagid, int page, int pageSize, int source)
{
    send(ApiAction::MusicPlaylists, {{ApiArg::TagId, tagid}, {ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getCategoryPlaylists(const QString &id, int page, int pageSize, int source)
{
    send(ApiAction::CategoryPlaylists, {{ApiArg::Id, id}, {ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getPlaylistSongs(const QString &listid, int page, int pageSize, int source)
{
    send(ApiAction::PlaylistSongs, {{ApiArg::ListId, listid}, {ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getRecommendSongs(int page, int pageSize, int source)
{
    send(ApiAction::RecommendSongs, {{ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getUserPlaylists(int page, int pageSize, int source)
{
    send(ApiAction::UserPlaylists, {{ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getUserFavoriteSongs(int page, int pageSize, int source)
{
    send(ApiAction::UserFavoriteSongs, {{ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getFollowedArtists(int page, int pageSize, int source)
{
    send(ApiAction::FollowedArtists, {{ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getHotPlaylistMenu(int type, int source)
{
    send(ApiAction::HotPlaylistMenu, QVariantMap{{ApiArg::Type, type}}, source);
}

void MusicApiService::getHotPlaylists(int page, int pageSize, int source)
{
    send(ApiAction::HotPlaylists, {{ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getRecommendPlaylists(int page, int pageSize, int source)
{
    send(ApiAction::RecommendPlaylists, {{ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getNewSongs(int type, int page, int pageSize, int source)
{
    send(ApiAction::NewSongs, {{ApiArg::Type, type}, {ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getAllToplist(int source)
{
    m_toplistList.clear();
    send(ApiAction::AllToplist, {}, source);
}

void MusicApiService::getMusicToplist(int page, int pageSize, int rankid, int source)
{
    send(ApiAction::MusicToplist, {{ApiArg::Page, page}, {ApiArg::PageSize, pageSize}, {ApiArg::RankId, rankid}}, source);
}

void MusicApiService::getHotSingers(int page, int pageSize, int source)
{
    send(ApiAction::HotSingers, {{ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getSingerCategory(int area, int page, int pageSize, int source)
{
    send(ApiAction::SingerCategory, {{ApiArg::Area, area}, {ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getSingerSongs(const QString &singerid, int page, int pageSize, int source)
{
    send(ApiAction::SingerSongs, {{ApiArg::SingerId, singerid}, {ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::revealInFileManager(const QString &path)
{
    const QUrl url(path);
    const QString local = url.isLocalFile() ? url.toLocalFile() : path;
    if (local.isEmpty())
        return;
    const QFileInfo info(local);
    // 文件路径打开其所在目录，目录路径直接打开
    const QString dir = info.isDir() ? local : info.absolutePath();
    if (!dir.isEmpty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void MusicApiService::getLyricInfo(const QString &hash, int duration, int source)
{
    send(ApiAction::LyricInfo, {{ApiArg::Hash, hash}, {ApiArg::Duration, duration}}, source, false);
}

void MusicApiService::getPersonalFm(int page, int pageSize, int source)
{
    send(ApiAction::PersonalFm, {{ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getPersonalRadar(int page, int pageSize, int source)
{
    send(ApiAction::PersonalRadar, {{ApiArg::Page, page}, {ApiArg::PageSize, pageSize}}, source);
}

void MusicApiService::getComments(const QString &hash, int page, int pageSize, int source)
{
    if (hash.isEmpty()) return;
    send(ApiAction::Comments, {{ApiArg::Hash, hash}, {ApiArg::Page, qMax(1, page)}, {ApiArg::PageSize, qBound(1, pageSize, 50)}}, source);
}

QString MusicApiService::qualityHashFor(const QVariantMap &song) const
{
    QString base = song.value(ApiCommon::kHash).toString();
    if (base.isEmpty()) base = song.value("songId").toString();
    if (base.isEmpty()) base = song.value("id").toString();
    return base;
}

bool MusicApiService::playSong(const QVariantMap &song, int source)
{
    const QVariant itemSource = song.value("source");
    int resolved = source >= 0 ? source : itemSource.isValid() ? itemSource.toInt() : m_source;
    if (resolved < 0) resolved = m_source;

    const QString hash = qualityHashFor(song);
    if (!isUiClient() || !isSourceEntry(resolved) || hash.isEmpty())
        return false;
    IpcClient::instance()->notify(IpcMethod::PlaybackPlayItem, {
        {QStringLiteral("name"), ApiCommon::firstNonEmpty(song, {"title", "name", "songName"})},
        {QStringLiteral("path"), hash},
        {QStringLiteral("songer"), song.value(QStringLiteral("artist")).toString()},
        {QStringLiteral("source"), resolved},
        {QStringLiteral("cover"), song.value(ApiCommon::kCover).toString()}});
    return true;
}

bool MusicApiService::canDownload(int source) const
{
    if (source <= 0 || !m_sourceIds.contains(source)) return false;
    if (!isSourceEntry(source)) return false;
    const auto info = m_catalog->sourceInfo(m_sourcePluginIds.value(source));
    const auto exports = info.value("exports").toStringList();
    return info.value("enabled").toBool() && info.value("playback").toString() != "remote"
        && (info.value("exportsPending").toBool() || exports.contains("stream"));
}

bool MusicApiService::downloadSong(const QVariantMap &song, int source)
{
    return downloadSongTo(song, source, {}, {});
}

bool MusicApiService::downloadSongTo(const QVariantMap &song, int source, const QString &directory,
                                     const QString &name)
{
    const QVariant itemSource = song.value("source");
    int resolved = source >= 0 ? source : itemSource.isValid() ? itemSource.toInt() : m_source;
    if (resolved < 0) resolved = m_source;

    const QString hash = qualityHashFor(song);
    if (!canDownload(resolved) || hash.isEmpty() || song.value("unavailable").toBool())
        return false;
    QCborMap data;
    for (const auto key : {"title", "artist", "album", "cover", "duration", "name"})
        if (song.contains(key))
            data.insert(QString::fromLatin1(key), QCborValue::fromVariant(song.value(key)));
    if (!directory.isEmpty()) data.insert(QStringLiteral("saveDirectory"), directory);
    if (!name.isEmpty()) data.insert(QStringLiteral("saveName"), name);
    IpcClient::instance()->notify(IpcMethod::ApiDownloadOnline,
        {{"baseHash", hash}, {"source", resolved}, {"song", data}});
    return true;
}

void MusicApiService::downloadOnlineFromRemote(const QString &hash, int source, const QVariantMap &song)
{
    if (!m_downloader.addSource(source, hash, song))
        emit warned(tr("无法下载，请检查音源是否可用"), 2);
}

QCborMap MusicApiService::buildLyricsPayload() const
{
    QCborMap map;
    map.insert(QStringLiteral("lyrics"), QCborArray::fromVariantList(m_lyricsData));
    map.insert(QStringLiteral("translate"), QCborArray::fromVariantList(m_lyricsTranslate));
    return map;
}

void MusicApiService::onIpcEvent(const QString &event, const QCborMap &payload)
{
    if (event == IpcEvent::ApiLyricsChanged) {
        const QVariantList lyrics = payload.value(QStringLiteral("lyrics")).toArray().toVariantList();
        const QVariantList translate = payload.value(QStringLiteral("translate")).toArray().toVariantList();
        setLyricsData(lyrics);
        setLyricsTranslate(translate);
    } else if (event == IpcEvent::PlaybackSnapshot
               || event == IpcEvent::PlaybackStateChanged) {
        // remote 源透传（remote 标志 + 设备列表 + 会话状态 + musicSource）：
        // 标志翻转即 local↔remote 切换信号，QML 绑定 MusicApi.playbackRemote。
        m_remotePlayback.applySnapshot(payload);
    } else if (event == IpcEvent::AudioPositionTick) {
        // 契约：daemon 把 remote 会话状态注入既有 positionTick 通道；绑定仅在
        // remote 生效时合并，本地 tick 不污染 remoteState。
        m_remotePlayback.applyPositionTick(payload);
    }
}

void MusicApiService::handleResult(const QString &action, const QVariant &data, int source)
{
    const QVariantMap message = data.toMap();
    endRequest(action);

    if (message.contains("error") && message.value("error").toInt() != 0) {
        qWarning() << "[api] 请求失败:" << action
                   << "error:" << message.value("error").toInt()
                   << "source:" << source;
        const QString text = message.value("message").toString();
        if (!text.isEmpty()) emit warned(text, 2);
        if (action == ApiAction::SearchSongs) {
            emit searchPageFinished(false, true);
            return;
        }
    }

    if (!m_router->route(action, data, source))
        qWarning() << "MusicApiService: 未知消息类型:" << action;
    if (action == ApiAction::SearchSongs)
        emit searchPageFinished(message.value("hasMore").toBool()
                                    && !message.value("info").toList().isEmpty(), false);
}

void MusicApiService::setLocalLyrics()
{
    setLyricsData({QVariantMap{{"time", 0},
                               {"text", QStringLiteral("纯音乐，请欣赏")}}});
    setLyricsTranslate({});
}

void MusicApiService::readLocalMetadataAsync(const QString &filePath)
{
    m_localMedia->readMetadataAsync(filePath);
}

QString MusicApiService::readLocalCoverHint(const QString &filePath)
{
    return m_localMedia->coverHint(filePath);
}

QVariantMap MusicApiService::readLocalAudioInfo(const QString &filePath)
{
    return LocalMedia::readAudioInfo(filePath);
}

QString MusicApiService::readLocalLyricsText(const QString &filePath)
{
    return LocalMedia::readLyricsText(filePath);
}

void MusicApiService::writeLocalMetadata(const QString &filePath, const QVariantMap &meta)
{
    auto *watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, filePath] {
        watcher->deleteLater();
        emit localMetadataSaved(filePath, watcher->result());
    });
    watcher->setFuture(QtConcurrent::run([filePath, meta] {
        if (!LocalMedia::writeMetadata(filePath, meta)) return false;
        const QUrl url(filePath);
        const auto path = url.isLocalFile() ? url.toLocalFile() : filePath;
        DownloadFiles::syncMetadata(path, {{"title",meta.value("title")}, {"artist",meta.value("artist")},
                                          {"album",meta.value("album")}});
        return true;
    }));
}

void MusicApiService::readLocalLyricsAsync(const QString &filePath, const QString &title,
                                           const QString &artist, int duration,
                                           bool allowOnlineSearch)
{
    if (isUiClient()) {
        QCborMap params;
        params.insert(QStringLiteral("filePath"), filePath);
        params.insert(QStringLiteral("title"), title);
        params.insert(QStringLiteral("artist"), artist);
        params.insert(QStringLiteral("duration"), duration);
        params.insert(QStringLiteral("source"), m_source);
        params.insert(QStringLiteral("readLocal"), true);
        params.insert(QStringLiteral("allowOnlineSearch"), allowOnlineSearch);
        IpcClient::instance()->notify(IpcMethod::ApiFindLocalLyrics, params);
        return;
    }
    m_playback->readLocalLyricsAsync(filePath, title, artist, duration, allowOnlineSearch);
}

void MusicApiService::findLocalLyrics(const QString &filePath, const QString &title,
                                      const QString &artist, int duration, int source)
{
    if (isUiClient()) {
        QCborMap params;
        params.insert(QStringLiteral("filePath"), filePath);
        params.insert(QStringLiteral("title"), title);
        params.insert(QStringLiteral("artist"), artist);
        params.insert(QStringLiteral("duration"), duration);
        params.insert(QStringLiteral("source"), resolveSource(source));
        IpcClient::instance()->notify(IpcMethod::ApiFindLocalLyrics, params);
        return;
    }
    m_playback->findLocalLyrics(filePath, title, artist, duration, source);
}

void MusicApiService::setLyricsData(const QVariantList &data)
{
    if (m_lyricsData == data)
        return;
    m_lyricsData = data;
    rebuildLyricTimes(data);
    setLyricIndex(0);
    emit lyricsDataChanged();
}

void MusicApiService::setLyricsTranslate(const QVariantList &translate)
{
    if (m_lyricsTranslate == translate)
        return;
    m_lyricsTranslate = translate;
    emit lyricsTranslateChanged();
}

void MusicApiService::rebuildLyricTimes(const QVariantList &list)
{
    m_lyricTimes.clear();
    m_lyricTimes.reserve(list.size());
    for (const QVariant &item : list)
        m_lyricTimes.append(item.toMap().value("time").toLongLong());
}

void MusicApiService::setLyricIndex(int index)
{
    if (m_lyricIndex != index) {
        m_lyricIndex = index;
        emit lyricIndexChanged();
    }
    emit lyricFuncted();
}

void MusicApiService::setCommentsHasMore(bool hasMore)
{
    if (m_commentsHasMore != hasMore) {
        m_commentsHasMore = hasMore;
        emit commentsHasMoreChanged();
    }
}

void MusicApiService::advanceLyricIndex()
{
    if (m_lyricTimes.isEmpty()) {
        setLyricIndex(0);
        return;
    }

    const qlonglong position = m_lyricPositionMs + m_lyricOffsetMs + kLyricTickMs;
    setLyricIndex(LyricTimeline::indexAt(m_lyricTimes, position));
}

void MusicApiService::setLyricFollowActive(bool active)
{
    if (m_lyricFollowActive == active)
        return;
    m_lyricFollowActive = active;
    if (active) {
        m_lyricTimer.start();
        advanceLyricIndex();
    } else {
        m_lyricTimer.stop();
    }
    emit lyricFollowActiveChanged();
}

void MusicApiService::setLyricPositionMs(qlonglong ms)
{
    if (m_lyricPositionMs == ms)
        return;
    m_lyricPositionMs = ms;
    emit lyricPositionMsChanged();
}

void MusicApiService::setLyricOffsetMs(int ms)
{
    if (m_lyricOffsetMs == ms)
        return;
    m_lyricOffsetMs = ms;
    emit lyricOffsetMsChanged();
}

bool MusicApiService::listLoading(const QString &action) const
{
    if (!m_pendingByAction.contains(action))
        return false;
    // 与 sendResolved 的列表去重键一致。新一轮查询替换旧分页后，不等旧回包。
    const QString prefix = requestPrefix(action, m_source)
        + QString::number(m_viewGeneration) + QLatin1Char('/');
    return std::any_of(m_latest.cbegin(), m_latest.cend(), [&prefix](const QString &key) {
        return key.startsWith(prefix);
    });
}

void MusicApiService::setLoadState(bool state)
{
    if (m_loadState == state)
        return;
    m_loadState = state;
    emit loadStateChanged();
    if (state)
        emit loaded();
    else
        emit finished();
}

void MusicApiService::beginRequest(const QString &action)
{
    ++m_pendingRequests;
    ++m_pendingByAction[action];
    m_requestWatchdog.start();
    setLoadState(true);
}

void MusicApiService::endRequest(const QString &action)
{
    auto it = m_pendingByAction.find(action);
    if (it == m_pendingByAction.end())
        return;
    if (--it.value() <= 0)
        m_pendingByAction.erase(it);

    if (m_pendingRequests > 0)
        --m_pendingRequests;
    if (m_pendingRequests == 0) {
        m_requestWatchdog.stop();
        setLoadState(false);
    } else {
        m_requestWatchdog.start();
    }
}

void MusicApiService::setGlobalid(const QVariant &value)
{
    if (m_globalid == value)
        return;
    m_globalid = value;
    emit globalidChanged();
}

void MusicApiService::setGlobaltagid(const QVariant &value)
{
    if (m_globaltagid == value)
        return;
    m_globaltagid = value;
    emit globaltagidChanged();
}

void MusicApiService::setGlobalinfo(const QVariant &value)
{
    if (m_globalinfo == value)
        return;
    m_globalinfo = value;
    emit globalinfoChanged();
}

void MusicApiService::setNowIndex(int index)
{
    if (m_nowIndex == index)
        return;
    m_nowIndex = index;
    emit nowIndexChanged();
}
