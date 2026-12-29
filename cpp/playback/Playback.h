// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.

#pragma once

#include "module/CoverHelper.h"
#include "module/StreamCacheManager.h"
#include "PlaybackCursor.h"
#include "PlaybackHistory.h"
#include "audio/AudioEngine.h"
#include "sources/SourceRemote.h"

#include <QCborMap>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

#include <atomic>
#include <functional>

class MusicApiService;
class PlaybackRemote;
class QQmlEngine;
class QJSEngine;
class SourceSession;
class SourceSessionManager;
namespace SourceStream { struct Descriptor; }

class Playback : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(AudioEngine *player READ player CONSTANT FINAL)
    Q_PROPERTY(QueueModel *queue READ queue CONSTANT FINAL)
    Q_PROPERTY(PlaybackHistory *history READ history CONSTANT FINAL)
    Q_PROPERTY(CoverHelper *coverHelper READ coverHelper CONSTANT FINAL)
    Q_PROPERTY(bool inplay READ inplay NOTIFY inplayChanged FINAL)
    Q_PROPERTY(bool isLoaded READ isLoaded NOTIFY isLoadedChanged FINAL)
    Q_PROPERTY(bool isLoading READ isLoading NOTIFY isLoadedChanged FINAL)
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
    Q_PROPERTY(int cycleIndex READ cycleIndex WRITE setCycleIndex NOTIFY cycleIndexChanged FINAL)
    Q_PROPERTY(QString cycleIcon READ cycleIcon NOTIFY cycleIndexChanged FINAL)
    Q_PROPERTY(QString cycleTip READ cycleTip NOTIFY cycleIndexChanged FINAL)
    Q_PROPERTY(qreal volume READ volume WRITE setVolume NOTIFY volumeChanged FINAL)
    Q_PROPERTY(qreal outVolume READ outVolume NOTIFY volumeChanged FINAL)
    Q_PROPERTY(qreal volumeStep READ volumeStep NOTIFY volumeStepChanged FINAL)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY mutedChanged FINAL)
    Q_PROPERTY(int sleepMode READ sleepMode NOTIFY sleepChanged FINAL)
    Q_PROPERTY(int sleepRemain READ sleepRemain NOTIFY sleepChanged FINAL)
    Q_PROPERTY(QString sleepLabel READ sleepLabel NOTIFY sleepChanged FINAL)
    Q_PROPERTY(int abA READ abA NOTIFY abChanged FINAL)
    Q_PROPERTY(int abB READ abB NOTIFY abChanged FINAL)
    Q_PROPERTY(bool abArmed READ abArmed NOTIFY abChanged FINAL)
    Q_PROPERTY(QString localLyricsRequestPath READ localLyricsRequestPath NOTIFY localLyricsRequestPathChanged FINAL)
    Q_PROPERTY(QString musicTitle READ musicTitle NOTIFY musicTitleChanged FINAL)
    Q_PROPERTY(QString musicArtist READ musicArtist NOTIFY musicArtistChanged FINAL)
    Q_PROPERTY(QString musicHash READ musicHash NOTIFY musicHashChanged FINAL)
    Q_PROPERTY(int musicSource READ musicSource NOTIFY musicSourceChanged FINAL)
    Q_PROPERTY(int kSourceWebDav READ kSourceWebDav CONSTANT FINAL)

public:
    explicit Playback(QObject *parent);
    ~Playback() override;

    static Playback *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
    static void notifyApiReady(MusicApiService *api);
    // 音源插件宿主会话（由 daemon 创建并注入）
    void setSourceManager(SourceSessionManager *manager);

    AudioEngine *player() { return &m_engine; }
    QueueModel *queue() { return &m_queue; }
    PlaybackHistory *history() { return &m_history; }
    CoverHelper *coverHelper() { return m_cover; }
    // 在线流缓存管理器（仅 daemon 创建；UiClient 为空），供 RPC 查占用/清缓存用
    StreamCacheManager *streamCacheManager() const { return m_streamCache; }

    int count() const { return m_queue.count(); }
    bool inplay() const { return m_inplay; }
    // remote 模式的加载态落在会话轮询上：首个 remoteState 应答到来即算 loaded
    bool isLoaded() const
    {
        if (m_pluginRemoteActive)
            return m_remoteState.valid;
        return m_remote ? m_remoteLoaded : m_engine.loaded();
    }
    bool isLoading() const
    {
        if (m_pluginRemoteActive)
            return m_inplay && !m_remoteState.valid;
        return m_remote ? m_remoteLoading : (m_inplay && !m_engine.loaded());
    }
    int cycleIndex() const { return m_cycle; }
    void setCycleIndex(int index);
    QString cycleIcon() const;
    QString cycleTip() const;

    qreal volume() const { return m_volume; }
    Q_INVOKABLE void setVolume(qreal value);
    qreal outVolume() const { return m_muted ? 0.0 : m_volume; }
    qreal volumeStep() const { return m_volumeStepPercent / 100.0; }
    bool muted() const { return m_muted; }
    void setMuted(bool muted);

    int sleepMode() const { return m_sleepMode; }
    int sleepRemain() const { return m_sleepRemain; }
    QString sleepLabel() const;
    int abA() const { return m_abA; }
    int abB() const { return m_abB; }
    bool abArmed() const { return m_abA >= 0 && m_abB > m_abA; }

    QString localLyricsRequestPath() const { return m_localLyricsRequestPath; }
    QString musicTitle() const { return m_title; }
    QString musicArtist() const { return m_artist; }
    QString musicHash() const { return m_hash; }
    int musicSource() const { return m_source; }
    // WebDAV 保留自己的来源标识，在线音源使用正整数句柄。
    int kSourceWebDav() const { return 0; }

    Q_INVOKABLE void playIndex(int index);
    Q_INVOKABLE void next(bool random = false);
    Q_INVOKABLE void previous();
    Q_INVOKABLE bool enqueue(const QString &name, const QString &path,
                             const QString &songer, int source, const QString &cover = QString());
    Q_INVOKABLE void playNext(const QString &name, const QString &path,
                              const QString &songer, int source, const QString &cover = QString());
    Q_INVOKABLE void playItem(const QString &name, const QString &path,
                              const QString &songer, int source, const QString &cover = QString());
    Q_INVOKABLE void playLocalSong(const QString &path, const QString &name);
    Q_INVOKABLE void togglePlay();
    Q_INVOKABLE void stepVolume(qreal delta);
    Q_INVOKABLE void toggleMute();
    Q_INVOKABLE void seekBy(qint64 ms);
    Q_INVOKABLE void seekBack();
    Q_INVOKABLE void seekForward();
    Q_INVOKABLE void setAbPoint(int which);
    Q_INVOKABLE void clearAb();
    Q_INVOKABLE void armSleep(int mode, int minutes);
    Q_INVOKABLE void stopSleep();
    Q_INVOKABLE void saveQueue();
    Q_INVOKABLE void clearHistory();
    Q_INVOKABLE void flush();
    Q_INVOKABLE QString sourceText(int source) const;
    Q_INVOKABLE QString fmt(qint64 ms) const;

    // 序列化与远程状态同步接口（供 Daemon RPC 与 UiClient Proxy 使用）
    QCborMap buildSnapshot() const;
    void applyRemoteState(const QCborMap &state);

    // —— 插件 remote 源后端（仅 daemon 侧有意义） ——
    // 当前曲目行由 playback=="remote" 的会话接管：起播/控制命令直达会话不经
    // AudioEngine，状态靠会话轮询注入快照与 positionTick 既有通道
    bool remoteActive() const { return m_pluginRemoteActive; }
    SourceRemote::RemoteState remoteState() const { return m_remoteState; }
    // positionTick 的 remote 注入载荷（UI 的 RemotePlaybackBinding 与引擎镜像共用）
    QCborMap buildRemoteTickPayload() const;
    // UI 侧 playback.remote* 命令的落点：按活动 remote 源路由进会话
    void remotePlay(const QVariantList &ids, int start, qint64 position);
    void remotePause();
    void remoteResume();
    void remoteSeek(qint64 position);
    void remoteVolume(int percent);
    void remoteUseDevice(const QString &device);

signals:
    void countChanged();
    void inplayChanged();
    void isLoadedChanged();
    void cycleIndexChanged();
    void volumeChanged();
    void volumeStepChanged();
    void mutedChanged();
    void sleepChanged();
    void abChanged();
    void localLyricsRequestPathChanged();
    void musicTitleChanged();
    void musicArtistChanged();
    void musicHashChanged();
    void musicSourceChanged();
    void warned(const QString &text, int type);
    // 插件源行的播放请求失败（契约错误映射的上报通道）：UI 据此触发登录（signIn）、
    // 打开源设置（setup）或仅提示（unsupported）；unavailable 走 failover 不上报此信号也发
    void sourceStreamError(int source, const QString &sourceId,
                           const QString &code, const QString &message);
    // remote 轮询有新状态（换曲/播完/设备列表/暂停恢复）：RPC 侧据此刷新快照与 tick
    void remoteStateChanged();

private:
    friend class PlaybackRemote;

    struct Ready {
        int index = -1;
        QueueTrack track;
        QUrl url;
    };

    void bindApi();
    void bindWebDav();
    // 该来源行是否由音源插件会话接管（daemon 且该句柄有宿主会话）
    bool hasSourceSession(int source) const;
    // 该来源行是否由 remote 会话接管（会话 hello 自报 playback=="remote"）
    bool isRemoteSource(int source) const;
    // UI 的 remote 命令按"活动源"路由：当前 remote 行优先，其次记住的句柄，
    // 最后恰有一个 remote 源时兜底；都没有返回空
    SourceSession *remoteSession() const;
    void openLocal(const QueueTrack &track, const QString &localPath);
    void openWebDav(const QueueTrack &track);
    // 音源插件会话的播放路径：request("stream") → 描述符落地
    void openSourceStream(const QueueTrack &track, bool retryOnline = false);
    // 音源插件 remote 会话的播放路径：remotePlay 会话命令 + 轮询
    void openSourceRemote(const QueueTrack &track);
    // 退出 remote 模式：停轮询、清状态，快照的 remote 标志翻回 false
    void exitSourceRemote();
    void adoptSourceStream(const QueueTrack &track, const SourceStream::Descriptor &descriptor,
                           const CachedSong *song);
    void onSourceStreamError(const QueueTrack &track, const QString &code, const QString &message);
    // remote 会话轮询（沿用 positionTick 的节流节奏，单一并行定时器）：remoteState
    // → 快照/ tick 注入；设备列表低频随行刷新
    void startRemotePolling();
    void pollRemoteState();
    void applyRemoteState(const SourceRemote::RemoteState &state);
    // remote 列表播完：走既有游标切下一行，队列到头则按本地播完语义收尾
    void advanceAfterRemoteFinish();
    // remote 端自行连播换曲（列表行进）：在队列里收编对应行并同步歌词/历史
    void adoptRemoteTrackId(const QString &trackId);
    void requestRemoteDevices();
    // 会话歌词：request("lyrics",{id}) → 转换成歌词快照；
    // 失败/缺失维持空歌词，不报错不打断播放
    void requestSessionLyrics(const QueueTrack &track);
    using StartSourceFn = std::function<void(const QUrl &source, const QVariantMap &headers)>;
    // 在线音乐缓存是否参与起播（daemon 侧且有 manager 且开关已开）
    bool streamCacheActive() const;
    // 归还当前曲目的流缓存会话并清引擎提示（每次切歌的统一清理点）
    void releaseStreamSession();
    // 经流缓存起播一个在线地址：会话就绪后 start(本地缓存文件, {})；失败或迟迟不就绪则
    // start(原地址, 原 headers) 回退直连。start 是真正起播的动作，由调用方按现场状态定义
    void openStreamSession(const QUrl &remoteUrl, const QVariantMap &headers, const QString &cacheKey,
                           const StartSourceFn &start, const CachedSong *song = nullptr);
    // WebDAV 音频落地到 WebDavCache：audioPath 非空 = 流缓存已下完，直接收编；为空 = 直连播放，后台下载
    void adoptWebDavAudio(const QString &url, const QString &audioPath, const QString &auth,
                          const QString &lyricsUrl, const QString &coverUrl);
    // 回调仍属于当前曲目的会话？（切歌后会话对象可能被复用，靠代数 + 当前指针 + 曲目 hash 三重甄别）
    bool isCurrentStreamSession(int gen, const QString &hash,
                                const QPointer<StreamCacheSession> &guard) const;
    // 放弃当前会话改走直连：未起播从头播，已起播则从当前位置续播
    void fallbackFromStreamSession(bool discardCache = false);
    void prepareNext();
    void onTrackAdvanced();
    void adoptAuto(int index, const QString &path);
    void recordHistory();
    void loadQueue();
    void restoreLastSong();
    void sleepEnd();
    int rowFor(int index, const QString &path) const;
    void setMusicHash(const QString &hash);
    void setMusicSource(int source);
    void setLocalLyricsRequestPath(const QString &path);
    void setMusicTitle(const QString &title);
    void setMusicArtist(const QString &artist);
    void setInplay(bool inplay);
    void updateVolume();
    void onQueueChanged();
    void onEngineMediaStatusChanged();
    void onEnginePositionChanged();
    void onEngineError(int code, const QString &message);
    void onEngineMetaDataChanged();
    void onLocalMetadataReady(const QString &filePath, const QVariantMap &meta);
    void onLocalLyricsReady(const QString &filePath, const QVariantList &lyrics,
                            const QVariantList &translate);
    void onLocalLyricsFailed(const QString &filePath);
    void onLocalCoverReady(const QString &filePath, const QString &coverUrl);
    void onWebDavCached(const QString &url, const QString &localPath);

    AudioEngine m_engine;
    QueueModel m_queue;
    PlaybackHistory m_history;
    PlaybackCursor m_cursor;
    CoverHelper *m_cover = nullptr;
    QPointer<MusicApiService> m_api;
    // 音源插件会话（daemon 注入）
    QPointer<SourceSessionManager> m_sourceManager;
    // stream 请求的代数：应答到达时已切歌则丢弃
    int m_sourceStreamGen = 0;
    // 在线流缓存（daemon 侧）
    StreamCacheManager *m_streamCache = nullptr;
    struct StreamStart {
        QUrl remoteUrl;
        QVariantMap headers;
        StartSourceFn start;
    };
    // 当前曲目的会话：QPointer 防悬挂；代数每次新会话递增，供回调丢弃切歌竞态下的过期事件
    QPointer<StreamCacheSession> m_streamSession;
    int m_streamSessionGen = 0;
    bool m_streamSessionStarted = false;   // 新歌已经通过本地缓存文件起播
    StreamStart m_streamStart;             // 回退直连所需的原始地址 / 头 / 起播动作
    QTimer m_streamStartTimer;             // 起播看门狗：迟迟不就绪就回退直连
    // 插件 remote 源后端状态：当前行由 remote 会话接管时命令
    // 直达会话不经引擎；状态靠会话轮询注入快照与 positionTick 既有通道
    bool m_pluginRemoteActive = false;
    int m_pluginRemoteSource = -1;
    SourceRemote::RemoteState m_remoteState;
    QVariantList m_remoteDevices;
    int m_remoteGen = 0;          // remote 请求/轮询代数：切歌或退出后过期应答丢弃
    int m_remoteDeviceTick = 0;   // 轮询计数：设备列表低频随行刷新
    QString m_lastRemoteTrackId;  // remote 端自行连播的换曲检测
    QTimer m_remotePollTimer;
    int m_lyricsGen = 0;          // 会话歌词请求代数：应答到达时已切歌则丢弃
    inline static Playback *s_instance = nullptr;

    QTimer m_sleepTimer;
    QTimer m_pauseTimer;
    QTimer m_saveTimer;

    QueueTrack m_current;
    Ready m_next;
    std::atomic<int> m_audioIndex{-1};
    bool m_webDavBound = false;
    bool m_queueLoaded = false;

    QString m_title = QStringLiteral("WanMusic");
    QString m_artist;
    QString m_hash;
    int m_source = -1;
    QString m_localLyricsRequestPath;
    QString m_jsonCover;
    int m_autoSkipCount = 0;

    int m_cycle = 0;
    bool m_inplay = false;
    bool m_muted = false;
    qreal m_volume = 0.6;
    int m_volumeStepPercent = 5;
    bool m_fadeEnabled = true;
    int m_fadeMs = 200;
    int m_shuffleAvoid = 2;
    int m_historyLimit = 200;

    int m_sleepMode = 0;
    int m_sleepRemain = 0;
    int m_abA = -1;
    int m_abB = -1;

    PlaybackRemote *m_remote = nullptr;
    bool m_remoteLoaded = false;
    bool m_remoteLoading = false;
    QString m_remoteSleepLabel;
};