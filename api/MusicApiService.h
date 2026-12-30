// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.

#ifndef MUSICAPISERVICE_H
#define MUSICAPISERVICE_H

#include <QCborMap>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariant>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

#include <memory>
#include <functional>

#include "ApiActions.h"
#include "OnlineListModel.h"
#include "RemotePlaybackBinding.h"
#include "../cpp/DownloadManager.h"

class ApiResultRouter;
class LocalMedia;
class PlaybackCoordinator;
class SourceCatalog;
class QQmlEngine;
class QJSEngine;

class MusicApiService : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(MusicApi)
    QML_SINGLETON

    Q_PROPERTY(int songSource READ songSource WRITE setSongSource NOTIFY songSourceChanged FINAL)
    Q_PROPERTY(QVariantList sources READ sources NOTIFY sourcesChanged FINAL)
    Q_PROPERTY(QStringList sourceNames READ sourceNames NOTIFY sourcesChanged FINAL)
    Q_PROPERTY(QVariantList sourceIds READ sourceIds NOTIFY sourcesChanged FINAL)
    Q_PROPERTY(int soundQuality READ soundQuality WRITE setSoundQuality NOTIFY soundQualityChanged FINAL)

    Q_PROPERTY(OnlineListModel *searchSongsResults READ searchSongsResults CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *newSongs READ newSongs CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *recommendSongs READ recommendSongs CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *musicPlaylists READ musicPlaylists CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *allPlaylistMenu READ allPlaylistMenu CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *playlistSong READ playlistSong CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *hotPlayLists READ hotPlayLists CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *recommendPlaylists READ recommendPlaylists CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *getHotlistMenu READ getHotlistMenu CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *musicToplist READ musicToplist CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *toplistList READ toplistList CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *singerList READ singerList CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *personalFm READ personalFm CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *personalRadar READ personalRadar CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *comments READ comments CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *userPlaylists READ userPlaylists CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *userFavoriteSongs READ userFavoriteSongs CONSTANT FINAL)
    Q_PROPERTY(OnlineListModel *followedArtists READ followedArtists CONSTANT FINAL)
    Q_PROPERTY(bool commentsHasMore READ commentsHasMore NOTIFY commentsHasMoreChanged FINAL)

    Q_PROPERTY(QVariantList lyricsData READ lyricsData WRITE setLyricsData NOTIFY lyricsDataChanged FINAL)
    Q_PROPERTY(QVariantList lyricsTranslate READ lyricsTranslate WRITE setLyricsTranslate NOTIFY lyricsTranslateChanged FINAL)

    Q_PROPERTY(bool lyricFollowActive READ lyricFollowActive WRITE setLyricFollowActive NOTIFY lyricFollowActiveChanged FINAL)
    Q_PROPERTY(qlonglong lyricPositionMs READ lyricPositionMs WRITE setLyricPositionMs NOTIFY lyricPositionMsChanged FINAL)
    Q_PROPERTY(int lyricOffsetMs READ lyricOffsetMs WRITE setLyricOffsetMs NOTIFY lyricOffsetMsChanged FINAL)
    Q_PROPERTY(int lyricIndex READ lyricIndex NOTIFY lyricIndexChanged FINAL)

    Q_PROPERTY(bool loadState READ loadState WRITE setLoadState NOTIFY loadStateChanged FINAL)
    Q_PROPERTY(QVariant globalid READ globalid WRITE setGlobalid NOTIFY globalidChanged FINAL)
    Q_PROPERTY(QVariant globaltagid READ globaltagid WRITE setGlobaltagid NOTIFY globaltagidChanged FINAL)
    Q_PROPERTY(QVariant globalinfo READ globalinfo WRITE setGlobalinfo NOTIFY globalinfoChanged FINAL)
    Q_PROPERTY(int nowIndex READ nowIndex WRITE setNowIndex NOTIFY nowIndexChanged FINAL)
    Q_PROPERTY(int songFilter MEMBER m_songFilter NOTIFY songFilterChanged FINAL)
    Q_PROPERTY(DownloadManager *downloader READ downloader CONSTANT FINAL)
    Q_PROPERTY(QString downloadPath READ downloadPath WRITE setDownloadPath NOTIFY downloadPathChanged FINAL)
    // remote 源回传（playback.snapshot 透传）。
    // 标志按目录源信息推导（RemotePlaybackBinding），remote:true 快照优先。
    Q_PROPERTY(bool playbackRemote READ playbackRemote NOTIFY playbackRemoteChanged FINAL)
    Q_PROPERTY(QVariantList remoteDevices READ remoteDevices NOTIFY remoteDevicesChanged FINAL)
    Q_PROPERTY(QVariantMap remoteState READ remoteState NOTIFY remoteStateChanged FINAL)
    // 远程源播放绑定本体（设备/会话状态与 remote 命令也在其上）
    Q_PROPERTY(RemotePlaybackBinding *remotePlayback READ remotePlayback CONSTANT FINAL)

public:
    explicit MusicApiService(QObject *parent);
    ~MusicApiService() override;

    static MusicApiService *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
    static MusicApiService *instance();


    int songSource() const { return m_source; }
    void setSongSource(int source);

    int soundQuality() const { return m_soundQuality; }
    void setSoundQuality(int quality);

    QVariantList sources() const { return m_sourceList; }
    QStringList sourceNames() const { return m_sourceNames; }
    QVariantList sourceIds() const { return m_sourceIds; }
    Q_INVOKABLE int sourceIdAt(int index) const;
    Q_INVOKABLE QString sourceNameOf(int source) const;
#ifdef WANMUSIC_ENABLE_UI_TESTS
    Q_INVOKABLE QVariantMap selfCheck() const;
#endif
    Q_INVOKABLE bool supports(const QString &action, int source = -1) const;

    OnlineListModel *searchSongsResults() { return &m_searchSongsResults; }

    OnlineListModel *newSongs() { return &m_newSongs; }
    OnlineListModel *recommendSongs() { return &m_recommendSongs; }
    OnlineListModel *musicPlaylists() { return &m_musicPlaylists; }
    OnlineListModel *playlistSong() { return &m_playlistSong; }
    OnlineListModel *hotPlayLists() { return &m_hotPlayLists; }
    OnlineListModel *recommendPlaylists() { return &m_recommendPlaylists; }
    OnlineListModel *getHotlistMenu() { return &m_getHotlistMenu; }
    OnlineListModel *musicToplist() { return &m_musicToplist; }
    OnlineListModel *toplistList() { return &m_toplistList; }
    OnlineListModel *singerList() { return &m_singerList; }
    OnlineListModel *personalFm() { return &m_personalFm; }
    OnlineListModel *personalRadar() { return &m_personalRadar; }
    OnlineListModel *comments() { return &m_comments; }
    OnlineListModel *userPlaylists() { return &m_userPlaylists; }
    OnlineListModel *userFavoriteSongs() { return &m_userFavoriteSongs; }
    OnlineListModel *followedArtists() { return &m_followedArtists; }
    bool commentsHasMore() const { return m_commentsHasMore; }
    void setCommentsHasMore(bool hasMore);

    OnlineListModel *allPlaylistMenu() { return &m_allPlaylistMenu; }
    QVariantList lyricsData() const { return m_lyricsData; }
    void setLyricsData(const QVariantList &data);
    QVariantList lyricsTranslate() const { return m_lyricsTranslate; }
    void setLyricsTranslate(const QVariantList &translate);

    bool lyricFollowActive() const { return m_lyricFollowActive; }
    void setLyricFollowActive(bool active);
    qlonglong lyricPositionMs() const { return m_lyricPositionMs; }
    void setLyricPositionMs(qlonglong ms);
    int lyricOffsetMs() const { return m_lyricOffsetMs; }
    void setLyricOffsetMs(int ms);
    int lyricIndex() const { return m_lyricIndex; }

    bool loadState() const { return m_loadState; }
    // 仅当前源、仍可写入列表的请求。播放、评论等不占用页面加载指示。
    bool listLoading(const QString &action) const;
    void setLoadState(bool state);
    QVariant globalid() const { return m_globalid; }
    void setGlobalid(const QVariant &value);
    QVariant globaltagid() const { return m_globaltagid; }
    void setGlobaltagid(const QVariant &value);
    QVariant globalinfo() const { return m_globalinfo; }
    void setGlobalinfo(const QVariant &value);
    int nowIndex() const { return m_nowIndex; }
    void setNowIndex(int index);

    DownloadManager *downloader() { return &m_downloader; }
    QString downloadPath() const { return m_downloader.downloadPath(); }
    void setDownloadPath(const QString &path);

    // remote 源播放状态/命令面：逻辑在 RemotePlaybackBinding，
    // 这里通过 MusicApi.playbackRemote 等属性转发。
    RemotePlaybackBinding *remotePlayback() { return &m_remotePlayback; }
    bool playbackRemote() const { return m_remotePlayback.playbackRemote(); }
    QVariantList remoteDevices() const { return m_remotePlayback.remoteDevices(); }
    QVariantMap remoteState() const { return m_remotePlayback.remoteState(); }
    // remote 源控制命令：转发 playback.remote* 通知给守护进程。
    Q_INVOKABLE void remoteSeek(qlonglong positionMs);
    Q_INVOKABLE void remoteVolume(int percent);
    Q_INVOKABLE void remotePlay(const QVariantList &ids, int start, qlonglong positionMs);
    Q_INVOKABLE void remotePause();
    Q_INVOKABLE void remoteResume();
    Q_INVOKABLE void remoteUse(const QString &deviceId);
    Q_INVOKABLE void remoteUseDevice(const QString &deviceId);

    Q_INVOKABLE void searchPage(const QString &keyword, const QString &kind, int offset);
    void clearSearch();
    Q_INVOKABLE void getPlaylistMenu(int type, int source = -1);
    Q_INVOKABLE void getMusicPlaylists(const QString &tagid, int page = 1, int pageSize = 20,
                                       int source = -1);
    Q_INVOKABLE void getCategoryPlaylists(const QString &id, int page = 1, int pageSize = 20,
                                          int source = -1);
    Q_INVOKABLE void getPlaylistSongs(const QString &listid, int page = 1, int pageSize = 20,
                                      int source = -1);
    Q_INVOKABLE void getRecommendSongs(int page = 1, int pageSize = 20, int source = -1);
    Q_INVOKABLE void getHotPlaylistMenu(int type, int source = -1);
    Q_INVOKABLE void getHotPlaylists(int page = 1, int pageSize = 20, int source = -1);
    Q_INVOKABLE void getRecommendPlaylists(int page = 1, int pageSize = 20, int source = -1);
    Q_INVOKABLE void getNewSongs(int type, int page = 1, int pageSize = 20, int source = -1);
    Q_INVOKABLE void getAllToplist(int source = -1);
    Q_INVOKABLE void getMusicToplist(int page, int pageSize, int rankid, int source = -1);
    Q_INVOKABLE void getHotSingers(int page = 1, int pageSize = 20, int source = -1);
    Q_INVOKABLE void getSingerCategory(int area, int page = 1, int pageSize = 30,
                                       int source = -1);
    Q_INVOKABLE void getSingerSongs(const QString &singerid, int page = 1, int pageSize = 20,
                                    int source = -1);
    // 在系统文件管理器中打开本地目录；文件则打开其所在目录。接受绝对路径或 file:/// URL
    Q_INVOKABLE void revealInFileManager(const QString &path);
    Q_INVOKABLE void getLyricInfo(const QString &hash, int duration, int source = -1);
    Q_INVOKABLE void getPersonalFm(int page = 1, int pageSize = 20, int source = -1);
    Q_INVOKABLE void getPersonalRadar(int page = 1, int pageSize = 20, int source = -1);
    Q_INVOKABLE void getComments(const QString &hash, int page = 1, int pageSize = 30,
                                 int source = -1);
    Q_INVOKABLE void getUserPlaylists(int page = 1, int pageSize = 20, int source = -1);
    Q_INVOKABLE void getUserFavoriteSongs(int page = 1, int pageSize = 20, int source = -1);
    Q_INVOKABLE void getFollowedArtists(int page = 1, int pageSize = 20, int source = -1);

    Q_INVOKABLE bool playSong(const QVariantMap &song, int source = -1);
    bool canDownload(int source) const;
    bool downloadSongTo(const QVariantMap &song, int source, const QString &directory,
                        const QString &name);
    Q_INVOKABLE bool downloadSong(const QVariantMap &song, int source = -1);

    void downloadOnlineFromRemote(const QString &hash, int source, const QVariantMap &song);
    QCborMap buildLyricsPayload() const;

    Q_INVOKABLE void setLocalLyrics();
    Q_INVOKABLE void readLocalMetadataAsync(const QString &filePath);
    Q_INVOKABLE QString readLocalCoverHint(const QString &filePath);
    Q_INVOKABLE QVariantMap readLocalAudioInfo(const QString &filePath);
    Q_INVOKABLE QString readLocalLyricsText(const QString &filePath);
    Q_INVOKABLE void writeLocalMetadata(const QString &filePath, const QVariantMap &meta);
    Q_INVOKABLE void readLocalLyricsAsync(const QString &filePath, const QString &title,
                                          const QString &artist, int duration = 0,
                                          bool allowOnlineSearch = true);
    Q_INVOKABLE void findLocalLyrics(const QString &filePath, const QString &title,
                                     const QString &artist, int duration = 0,
                                     int source = -1);

signals:
    void loaded();
    void finished();
    void warned(const QString &text, int type);
    void songSourceChanged();
    // 音源要求登录（错误码 signIn / 登录提示），对应 Options.loginRequested 的 C++ 侧信号。
    void sourceLoginRequested(int source);
    void playbackRemoteChanged();
    void remoteDevicesChanged();
    void remoteStateChanged();
    void soundQualityChanged();
    void sourcesChanged();
    void lyricsDataChanged();
    void lyricsTranslateChanged();
    void lyricFollowActiveChanged();
    void lyricPositionMsChanged();
    void lyricOffsetMsChanged();
    void lyricIndexChanged();
    void loadStateChanged();
    void listLoadingChanged();
    void searchPageFinished(bool more, bool failed);
    void globalidChanged();
    void globaltagidChanged();
    void globalinfoChanged();
    void nowIndexChanged();
    void songFilterChanged();
    void commentsHasMoreChanged();
    void downloadPathChanged();
    void localLyricsReady(const QString &filePath, const QVariantList &lyrics,
                          const QVariantList &translate);
    void localLyricsFailed(const QString &filePath);
    void localMetadataReady(const QString &filePath, const QVariantMap &meta);
    void localMetadataSaved(const QString &filePath, bool ok);
    void lyricFuncted();

private slots:
    void handleResult(const QString &action, const QVariant &data, int source);

private:
    int resolveSource(int source) const;
    void send(const QString &action, const QVariantMap &args, int source, bool tracked = true);
    void sendResolved(const QString &action, const QVariantMap &args, int resolvedSource,
                      bool tracked);
    QString qualityHashFor(const QVariantMap &song) const;

    // 音源插件：目录合并、应用动作 → api.sourceRequest 路由与回包整形。
    void connectSourceCatalog();
    void restoreSourceSelection();
    void mergeSourceEntries();
    bool isSourceEntry(int source) const;
    void sendSourceRpc(const QString &action, const QVariantMap &args, int resolvedSource,
                       std::function<void(QVariantMap)> reply);

    void rebuildSources();
    void onIpcEvent(const QString &event, const QCborMap &payload);
    void beginRequest(const QString &action);
    void endRequest(const QString &action);

    void setLyricIndex(int index);
    void rebuildLyricTimes(const QVariantList &list);
    void advanceLyricIndex();

    static MusicApiService *s_instance;

    int m_source = -1;
    int m_soundQuality = 1;
    int m_songFilter = 0;

    std::unique_ptr<LocalMedia> m_localMedia;
    std::unique_ptr<ApiResultRouter> m_router;
    std::unique_ptr<PlaybackCoordinator> m_playback;

    SourceCatalog *m_catalog = nullptr;
    QHash<int, QString> m_sourcePluginIds;   // 音源句柄 → 插件 id
    QHash<QString,QString> m_latest;
    int m_viewGeneration = 0;
    quint64 m_searchGeneration = 0;

    RemotePlaybackBinding m_remotePlayback; // 远程源播放状态/命令

    QVariantList m_sourceList;
    QStringList m_sourceNames;
    QVariantList m_sourceIds;
    OnlineListModel m_allPlaylistMenu;
    QVariantList m_lyricsData;
    QVariantList m_lyricsTranslate;

    OnlineListModel m_searchSongsResults;

    // URL 头校验/重定向代理（播放/流缓存/预取/下载共用，非 MV 专属）

    OnlineListModel m_newSongs;
    OnlineListModel m_recommendSongs;
    OnlineListModel m_musicPlaylists;
    OnlineListModel m_playlistSong;
    OnlineListModel m_hotPlayLists;
    OnlineListModel m_recommendPlaylists;
    OnlineListModel m_getHotlistMenu;
    OnlineListModel m_musicToplist;
    OnlineListModel m_toplistList;
    OnlineListModel m_singerList;
    OnlineListModel m_personalFm;
    OnlineListModel m_personalRadar;
    OnlineListModel m_comments;
    OnlineListModel m_userPlaylists;
    OnlineListModel m_userFavoriteSongs;
    OnlineListModel m_followedArtists;
    bool m_commentsHasMore = false;

    bool m_loadState = false;
    QHash<QString, int> m_pendingByAction;
    int m_pendingRequests = 0;
    QHash<QString, qint64> m_inflight;
    QTimer m_requestWatchdog;

    QTimer m_lyricTimer;
    QList<qlonglong> m_lyricTimes;
    qlonglong m_lyricPositionMs = 0;
    int m_lyricOffsetMs = 0;
    int m_lyricIndex = 0;
    bool m_lyricFollowActive = false;

    QVariant m_globalid;
    QVariant m_globaltagid;
    QVariant m_globalinfo;
    int m_nowIndex = 0;

    DownloadManager m_downloader;
};

#endif // MUSICAPISERVICE_H
