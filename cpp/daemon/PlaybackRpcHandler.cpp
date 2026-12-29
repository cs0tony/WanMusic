// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
#include "PlaybackRpcHandler.h"

#include "QueueModel.h"
#include "audio/AudioEngine.h"
#include "audio/AudioSpectrumSink.h"
#include "ipc/IpcProtocol.h"
#include "ipc/IpcServer.h"
#include "ipc/SpectrumShm.h"
#include "module/CoverHelper.h"
#include "playback/Playback.h"
#include "playback/PlaybackHistory.h"

#include <QCborArray>
#include <QCborValue>
#include <QDebug>
#include <QLocalSocket>
#include <QMetaObject>
#include <QScopedValueRollback>
#include <QVariantMap>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <vector>

namespace {

constexpr int kPositionTickIntervalMs = 250;
constexpr qint64 kPositionJumpThresholdMs = 450;
constexpr int kMaxSpectrumChunkFrames = 8192;

QCborMap historyRowToCbor(const PlaybackHistory *history, int row)
{
    if (!history || row < 0 || row >= history->rowCount())
        return {};
    const QVariantMap item = history->get(row);
    return {
        {QStringLiteral("title"), item.value(QStringLiteral("title")).toString()},
        {QStringLiteral("artist"), item.value(QStringLiteral("artist")).toString()},
        {QStringLiteral("path"), item.value(QStringLiteral("path")).toString()},
        {QStringLiteral("cover"), item.value(QStringLiteral("cover")).toString()},
        {QStringLiteral("source"), item.value(QStringLiteral("source"), -1).toInt()},
        {QStringLiteral("duration"), item.value(QStringLiteral("duration"), 0).toInt()},
        {QStringLiteral("time"), item.value(QStringLiteral("time")).toLongLong()}
    };
}

} // namespace

// Daemon 侧共享内存频谱接收器：在实时音频回调线程中将多声道 PCM 降混为单声道并无锁写入 SpectrumShm
class ShmSpectrumSink final : public QObject, public AudioSpectrumSink, public AudioSpectrumSource
{
public:
    explicit ShmSpectrumSink(SpectrumShm *shm, QObject *parent = nullptr)
        : QObject(parent)
        , m_shm(shm)
        , m_handle(std::make_shared<AudioSpectrumSinkHandle>(this))
    {
        m_mix.resize(static_cast<size_t>(kMaxSpectrumChunkFrames));
    }

    ~ShmSpectrumSink() override
    {
        detachHandle();
    }

    void detachHandle()
    {
        if (m_handle)
            m_handle->detach();
    }

    std::shared_ptr<AudioSpectrumSinkHandle> spectrumSinkHandle() override
    {
        return m_handle;
    }

    // 音频回调线程调用：无锁、无内存分配
    void pushSamples(const float *interleaved, int frames, int channels, int sampleRate) override
    {
        if (!m_shm || !m_shm->isAttached() || !interleaved || frames <= 0 || channels <= 0)
            return;

        if (channels == 1) {
            m_shm->writeMono(interleaved, frames, sampleRate);
            return;
        }

        int offset = 0;
        while (offset < frames) {
            const int chunk = std::min(frames - offset, kMaxSpectrumChunkFrames);
            const float *src = interleaved + static_cast<size_t>(offset) * static_cast<size_t>(channels);
            if (channels == 2) {
                for (int i = 0; i < chunk; ++i)
                    m_mix[static_cast<size_t>(i)] = (src[static_cast<size_t>(2 * i)]
                                                     + src[static_cast<size_t>(2 * i + 1)]) * 0.5f;
            } else {
                const float invCh = 1.0f / static_cast<float>(channels);
                for (int i = 0; i < chunk; ++i) {
                    float sum = 0.0f;
                    const size_t base = static_cast<size_t>(i) * static_cast<size_t>(channels);
                    for (int c = 0; c < channels; ++c)
                        sum += src[base + static_cast<size_t>(c)];
                    m_mix[static_cast<size_t>(i)] = sum * invCh;
                }
            }
            m_shm->writeMono(m_mix.data(), chunk, sampleRate);
            offset += chunk;
        }
    }

private:
    SpectrumShm *m_shm = nullptr;
    std::shared_ptr<AudioSpectrumSinkHandle> m_handle;
    std::vector<float> m_mix;
};

PlaybackRpcHandler::PlaybackRpcHandler(Playback *playback,
                                       AudioEngine *engine,
                                       IpcServer *server,
                                       SpectrumShm *shm,
                                       QObject *parent)
    : QObject(parent)
    , m_playback(playback)
    , m_engine(engine)
    , m_queue(playback ? playback->queue() : nullptr)
    , m_history(playback ? playback->history() : nullptr)
    , m_server(server)
    , m_shm(shm)
{
    m_positionTimer.setInterval(kPositionTickIntervalMs);
    m_positionTimer.setTimerType(Qt::CoarseTimer);
    connect(&m_positionTimer, &QTimer::timeout, this, &PlaybackRpcHandler::broadcastPositionTick);

    if (m_server) {
        connect(m_server, &IpcServer::clientDisconnected,
                this, &PlaybackRpcHandler::onClientDisconnected);
        connect(m_server, &IpcServer::requestReceived,
                this, &PlaybackRpcHandler::onRequestReceived);
    }

    wireEngineSignals();
    wirePlaybackSignals();
    wireQueueSignals();
    wireHistorySignals();
    syncPositionTimer();
}

PlaybackRpcHandler::~PlaybackRpcHandler()
{
    shutdown();
}

void PlaybackRpcHandler::shutdown()
{
    if (m_shutdown)
        return;
    m_shutdown = true;
    m_positionTimer.stop();
    resetSpectrumSubscribers();
}

void PlaybackRpcHandler::resetSpectrumSubscribers()
{
    m_spectrumSubs.clear();
    if (m_engine)
        m_engine->setSpectrumSink(nullptr);
    if (m_shmSink) {
        m_shmSink->detachHandle();
        m_shmSink.reset();
    }
    if (m_shm)
        m_shm->resetSubscribers();
}

void PlaybackRpcHandler::wireEngineSignals()
{
    if (!m_engine)
        return;

    const auto markState = [this]() { scheduleAudioBroadcast(AudioStateDirty); };
    const auto markMeta = [this]() { scheduleAudioBroadcast(AudioMetadataDirty); };
    const auto markDevices = [this]() { scheduleAudioBroadcast(AudioDevicesDirty); };
    const auto markDsp = [this]() { scheduleAudioBroadcast(AudioDspDirty); };

    connect(m_engine, &AudioEngine::sourceChanged, this, markState);
    connect(m_engine, &AudioEngine::durationChanged, this, markState);
    connect(m_engine, &AudioEngine::volumeChanged, this, markState);
    connect(m_engine, &AudioEngine::mediaStatusChanged, this, markState);
    connect(m_engine, &AudioEngine::loadedChanged, this, markState);
    connect(m_engine, &AudioEngine::playbackRateChanged, this, markState);
    connect(m_engine, &AudioEngine::pitchCompensationChanged, this, markState);
    connect(m_engine, &AudioEngine::pitchChanged, this, markState);

    connect(m_engine, &AudioEngine::playingChanged, this, [this]() {
        syncPositionTimer();
        scheduleAudioBroadcast(AudioStateDirty);
    });
    connect(m_engine, &AudioEngine::playbackStateChanged, this, [this]() {
        syncPositionTimer();
        scheduleAudioBroadcast(AudioStateDirty);
    });

    connect(m_engine, &AudioEngine::positionChanged,
            this, &PlaybackRpcHandler::onEnginePositionChanged);

    connect(m_engine, &AudioEngine::metaDataChanged, this, markMeta);
    connect(m_engine, &AudioEngine::urlStrChanged, this, markMeta);
    connect(m_engine, &AudioEngine::noTitleChanged, this, markMeta);
    connect(m_engine, &AudioEngine::albumChanged, this, markMeta);

    connect(m_engine, &AudioEngine::deviceIdChanged, this, markDevices);
    connect(m_engine, &AudioEngine::audioDevicesChanged, this, markDevices);
    connect(m_engine, &AudioEngine::deviceIndexChanged, this, markDevices);
    connect(m_engine, &AudioEngine::followSystemDeviceChanged, this, markDevices);
    connect(m_engine, &AudioEngine::outputFormatChanged, this, [this]() {
        scheduleAudioBroadcast(AudioDevicesDirty | AudioStateDirty);
    });

    connect(m_engine, &AudioEngine::eqChanged, this, markDsp);
    connect(m_engine, &AudioEngine::dspChanged, this, markDsp);
    connect(m_engine, &AudioEngine::replayGainChanged, this, markDsp);
    connect(m_engine, &AudioEngine::limiterChanged, this, markDsp);
}

void PlaybackRpcHandler::wirePlaybackSignals()
{
    if (!m_playback)
        return;

    const auto mark = [this]() { schedulePlaybackBroadcast(); };

    connect(m_playback, &Playback::inplayChanged, this, mark);
    connect(m_playback, &Playback::isLoadedChanged, this, mark);
    connect(m_playback, &Playback::cycleIndexChanged, this, mark);
    connect(m_playback, &Playback::volumeChanged, this, mark);
    connect(m_playback, &Playback::volumeStepChanged, this, mark);
    connect(m_playback, &Playback::mutedChanged, this, mark);
    connect(m_playback, &Playback::sleepChanged, this, mark);
    connect(m_playback, &Playback::abChanged, this, mark);
    connect(m_playback, &Playback::localLyricsRequestPathChanged, this, mark);
    connect(m_playback, &Playback::musicTitleChanged, this, mark);
    connect(m_playback, &Playback::musicArtistChanged, this, mark);
    connect(m_playback, &Playback::musicHashChanged, this, mark);
    connect(m_playback, &Playback::musicSourceChanged, this, mark);
    // remote 轮询有新状态：刷新快照并让 tick 节拍跟上（positionTick 内容在
    // broadcastPositionTick 按 remoteActive 分流；节流仍由 m_positionTimer 统一）
    connect(m_playback, &Playback::remoteStateChanged, this, [this] {
        syncPositionTimer();
        schedulePlaybackBroadcast();
    });

    connect(m_playback, &Playback::warned, this, [this](const QString &text, int type) {
        if (!m_server || m_shutdown)
            return;
        m_server->broadcastEvent(IpcEvent::PlaybackWarned, {
            {QStringLiteral("text"), text},
            {QStringLiteral("type"), type}
        });
    });

    // 插件源行播放失败的上报通道：UI 据此触发登录流程
    // （code=signIn，载荷带 source/providerId）、打开源设置（setup）或仅提示
    // （unsupported）；unavailable 已由守护进程侧 failover 跳曲，此处一并广播供展示
    connect(m_playback, &Playback::sourceStreamError, this,
            [this](int source, const QString &sourceId, const QString &code,
                   const QString &message) {
        if (!m_server || m_shutdown)
            return;
        m_server->broadcastEvent(QStringLiteral("playback.sourceStreamError"), {
            {QStringLiteral("source"), source},
            {QStringLiteral("providerId"), sourceId},
            {QStringLiteral("code"), code},
            {QStringLiteral("message"), message}
        });
    });
}

void PlaybackRpcHandler::wireQueueSignals()
{
    if (!m_queue)
        return;

    connect(m_queue, &QAbstractItemModel::dataChanged, this, [this](const QModelIndex &idx) {
        if (!m_server || m_shutdown)
            return;
        const auto track = m_queue->trackAt(idx.row());
        m_server->broadcastEvent(IpcEvent::QueueChanged, {
            {"rev", ++m_queueRev}, {"op", "cover"}, {"index", idx.row()},
            {"path", track.path}, {"source", track.source}, {"cover", track.cover}
        });
    });
    connect(m_queue, &QAbstractItemModel::rowsInserted,
            this, &PlaybackRpcHandler::onQueueRowsInserted);
    connect(m_queue, &QAbstractItemModel::rowsMoved,
            this, &PlaybackRpcHandler::onQueueRowsMoved);
    connect(m_queue, &QAbstractItemModel::rowsRemoved,
            this, &PlaybackRpcHandler::onQueueRowsRemoved);
    connect(m_queue, &QAbstractItemModel::modelReset,
            this, &PlaybackRpcHandler::onQueueModelReset);
    connect(m_queue, &QueueModel::playListIndexChanged,
            this, &PlaybackRpcHandler::onQueuePlayListIndexChanged);

    if (m_queue->savedPlaylists()) {
        connect(m_queue->savedPlaylists(), &SavedPlaylistsModel::loaded,
                this, &PlaybackRpcHandler::onSavedPlaylistsLoaded);
    }
    if (m_queue->playlistPreview()) {
        connect(m_queue->playlistPreview(), &PlaylistPreviewModel::loaded,
                this, &PlaybackRpcHandler::onPlaylistPreviewLoaded);
    }

    connect(m_queue, &QueueModel::playlistSaved, this,
            [this](int id, const QString &name, int count) {
                if (!m_server || m_shutdown)
                    return;
                m_server->broadcastEvent(IpcEvent::QueuePlaylistResult, {
                    {QStringLiteral("action"), QStringLiteral("saved")},
                    {QStringLiteral("id"), id},
                    {QStringLiteral("name"), name},
                    {QStringLiteral("count"), count}
                });
            });
    connect(m_queue, &QueueModel::playlistLoaded, this,
            [this](int id, const QString &name, int count) {
                if (!m_server || m_shutdown || !m_queue)
                    return;
                QCborArray items;
                const QVector<QueueTrack> tracks = m_queue->tracks();
                for (const QueueTrack &track : tracks)
                    items.append(QueueModel::itemToCbor(track));
                m_server->broadcastEvent(IpcEvent::QueuePlaylistResult, {
                    {QStringLiteral("action"), QStringLiteral("loaded")},
                    {QStringLiteral("id"), id},
                    {QStringLiteral("name"), name},
                    {QStringLiteral("count"), count},
                    {QStringLiteral("items"), items}
                });
            });
    connect(m_queue, &QueueModel::playlistRenamed, this,
            [this](int id, const QString &name) {
                if (!m_server || m_shutdown)
                    return;
                m_server->broadcastEvent(IpcEvent::QueuePlaylistResult, {
                    {QStringLiteral("action"), QStringLiteral("renamed")},
                    {QStringLiteral("id"), id},
                    {QStringLiteral("name"), name}
                });
            });
    connect(m_queue, &QueueModel::playlistRemoved, this, [this](int id) {
        if (!m_server || m_shutdown)
            return;
        m_server->broadcastEvent(IpcEvent::QueuePlaylistResult, {
            {QStringLiteral("action"), QStringLiteral("removed")},
            {QStringLiteral("id"), id}
        });
    });
    connect(m_queue, &QueueModel::playlistError, this, [this](const QString &message) {
        if (!m_server || m_shutdown)
            return;
        m_server->broadcastEvent(IpcEvent::QueuePlaylistResult, {
            {QStringLiteral("action"), QStringLiteral("error")},
            {QStringLiteral("message"), message}
        });
    });
}

void PlaybackRpcHandler::wireHistorySignals()
{
    if (!m_history)
        return;

    connect(m_history, &QAbstractItemModel::rowsInserted,
            this, &PlaybackRpcHandler::onHistoryRowsInserted);
    connect(m_history, &QAbstractItemModel::rowsRemoved,
            this, &PlaybackRpcHandler::onHistoryRowsRemoved);
    connect(m_history, &QAbstractItemModel::dataChanged,
            this, &PlaybackRpcHandler::onHistoryDataChanged);
    connect(m_history, &QAbstractItemModel::modelReset,
            this, &PlaybackRpcHandler::onHistoryModelReset);
}

void PlaybackRpcHandler::sendSnapshots(QLocalSocket *client)
{
    if (!m_server || !client || m_shutdown)
        return;

    if (m_queue) {
        QCborMap snap = m_queue->buildSnapshot();
        snap.insert(QStringLiteral("rev"), m_queueRev);
        m_server->sendEvent(client, IpcEvent::QueueSnapshot, snap);
    }
    if (m_history) {
        QCborMap snap = m_history->buildSnapshot();
        snap.insert(QStringLiteral("rev"), m_historyRev);
        m_server->sendEvent(client, IpcEvent::HistorySnapshot, snap);
    }
    if (m_engine)
        m_server->sendEvent(client, IpcEvent::AudioSnapshot, m_engine->buildSnapshot());
    if (m_playback)
        m_server->sendEvent(client, IpcEvent::PlaybackSnapshot, m_playback->buildSnapshot());
}

void PlaybackRpcHandler::onClientDisconnected(QLocalSocket *client)
{
    if (m_spectrumSubs.remove(client) > 0)
        syncSpectrumSink();
}

void PlaybackRpcHandler::onRequestReceived(QLocalSocket *client, qint64 id,
                                           const QString &method, const QCborMap &params)
{
    if (m_shutdown)
        return;

    if (method.startsWith(QLatin1String("playback."))) {
        handlePlaybackRequest(client, id, method, params);
    } else if (method.startsWith(QLatin1String("audio."))) {
        handleAudioRequest(client, id, method, params);
    } else if (method.startsWith(QLatin1String("queue."))) {
        handleQueueRequest(client, id, method, params);
    } else if (method.startsWith(QLatin1String("history."))) {
        handleHistoryRequest(client, id, method, params);
    } else if (method.startsWith(QLatin1String("spectrum."))) {
        handleSpectrumRequest(client, id, method, params);
    }
}

bool PlaybackRpcHandler::handlePlaybackRequest(QLocalSocket *client, qint64 id,
                                               const QString &method, const QCborMap &params)
{
    if (!m_playback) {
        respondError(client, id, QStringLiteral("Playback unavailable"));
        return true;
    }

    if (method == IpcMethod::PlaybackPlayIndex) {
        m_playback->playIndex(int(params.value(QStringLiteral("index")).toInteger(-1)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackNext) {
        m_playback->next(params.value(QStringLiteral("random")).toBool(false));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackPrevious) {
        m_playback->previous();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackEnqueue) {
        const bool added = m_playback->enqueue(
            params.value(QStringLiteral("name")).toString(),
            params.value(QStringLiteral("path")).toString(),
            params.value(QStringLiteral("songer")).toString(),
            int(params.value(QStringLiteral("source")).toInteger(-1)),
            params.value(QStringLiteral("cover")).toString());
        respondOk(client, id, {{QStringLiteral("added"), added}});
        return true;
    }
    if (method == IpcMethod::PlaybackPlayNext) {
        m_playback->playNext(
            params.value(QStringLiteral("name")).toString(),
            params.value(QStringLiteral("path")).toString(),
            params.value(QStringLiteral("songer")).toString(),
            int(params.value(QStringLiteral("source")).toInteger(-1)),
            params.value(QStringLiteral("cover")).toString());
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackPlayItem) {
        m_playback->playItem(
            params.value(QStringLiteral("name")).toString(),
            params.value(QStringLiteral("path")).toString(),
            params.value(QStringLiteral("songer")).toString(),
            int(params.value(QStringLiteral("source")).toInteger(-1)),
            params.value(QStringLiteral("cover")).toString());
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackPlayLocalSong) {
        m_playback->playLocalSong(
            params.value(QStringLiteral("path")).toString(),
            params.value(QStringLiteral("name")).toString());
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackTogglePlay) {
        m_playback->togglePlay();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackSetVolume) {
        const auto volume = params.value(QStringLiteral("volume"));
        if (!volume.isDouble() && !volume.isInteger()) {
            respondError(client, id, QStringLiteral("Expected volume"));
            return true;
        }
        m_playback->setVolume(volume.toDouble());
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackStepVolume) {
        m_playback->stepVolume(params.value(QStringLiteral("delta")).toDouble(0.0));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackToggleMute) {
        if (params.contains(QStringLiteral("muted")))
            m_playback->setMuted(params.value(QStringLiteral("muted")).toBool(false));
        else
            m_playback->toggleMute();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackSetCycleIndex) {
        m_playback->setCycleIndex(int(params.value(QStringLiteral("index")).toInteger(0)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackSeekBack) {
        m_playback->seekBack();
        broadcastPositionTick();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackSeekForward) {
        m_playback->seekForward();
        broadcastPositionTick();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackSetAbPoint) {
        m_playback->setAbPoint(int(params.value(QStringLiteral("which")).toInteger(0)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackClearAb) {
        m_playback->clearAb();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackArmSleep) {
        m_playback->armSleep(
            int(params.value(QStringLiteral("mode")).toInteger(0)),
            int(params.value(QStringLiteral("minutes")).toInteger(0)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackStopSleep) {
        m_playback->stopSleep();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackSaveQueue) {
        m_playback->saveQueue();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackClearHistory) {
        m_playback->clearHistory();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackCoverCacheOp) {
        CoverHelper *cover = m_playback->coverHelper();
        if (!cover) {
            respondError(client, id, QStringLiteral("CoverHelper unavailable"));
            return true;
        }
        const QString op = params.value(QStringLiteral("op")).toString();
        if (op == QLatin1String("clear")) {
            cover->clearCache();
            respondOk(client, id);
        } else if (op == QLatin1String("prune")) {
            cover->pruneCache(int(params.value(QStringLiteral("maxMB")).toInteger(0)));
            respondOk(client, id);
        } else if (op == QLatin1String("setCacheDir")) {
            cover->setCacheDir(params.value(QStringLiteral("path")).toString());
            respondOk(client, id);
        } else {
            respondError(client, id, QStringLiteral("Unknown cover cache op: ") + op);
        }
        return true;
    }
    if (method == IpcMethod::StreamCacheManage) {
        StreamCacheManager *cache = m_playback->streamCacheManager();
        if (!cache) {
            respondError(client, id, QStringLiteral("StreamCacheManager unavailable"));
            return true;
        }
        const QString action = params.value(QStringLiteral("action")).toString();
        if (action == QLatin1String("usage")) {
            // 目录扫描脏读无妨，仅用于设置页展示占用
            respondOk(client, id, {{QStringLiteral("usageBytes"), cache->cacheUsageBytes()}});
        } else if (action == QLatin1String("clear")) {
            const qint64 remaining = cache->clearCache();
            if (remaining < 0)
                respondError(client, id, QStringLiteral("Failed to clear stream cache"));
            else
                respondOk(client, id, {{QStringLiteral("ok"), true},
                                       {QStringLiteral("usageBytes"), remaining}});
        } else {
            respondError(client, id, QStringLiteral("Unknown stream cache action: ") + action);
        }
        return true;
    }

    // RemotePlaybackBinding 通过 notify 发送远程播放命令，按活动音源路由到会话，不经 AudioEngine。
    if (method == IpcMethod::PlaybackRemotePlay) {
        QVariantList ids;
        const QCborArray requested = params.value(QStringLiteral("ids")).toArray();
        ids.reserve(int(requested.size()));
        for (const QCborValue &entry : requested)
            ids.append(entry.toString());
        m_playback->remotePlay(ids,
                               int(params.value(QStringLiteral("start")).toInteger(0)),
                               params.value(QStringLiteral("position")).toInteger(0));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackRemotePause) {
        m_playback->remotePause();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackRemoteResume) {
        m_playback->remoteResume();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackRemoteSeek) {
        m_playback->remoteSeek(params.value(QStringLiteral("position")).toInteger(0));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackRemoteVolume) {
        m_playback->remoteVolume(int(params.value(QStringLiteral("percent")).toInteger(0)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::PlaybackRemoteUse) {
        m_playback->remoteUseDevice(params.value(QStringLiteral("device")).toString());
        respondOk(client, id);
        return true;
    }

    respondError(client, id, QStringLiteral("Unknown playback method: ") + method);
    return true;
}

bool PlaybackRpcHandler::handleAudioRequest(QLocalSocket *client, qint64 id,
                                            const QString &method, const QCborMap &params)
{
    if (!m_engine) {
        respondError(client, id, QStringLiteral("AudioEngine unavailable"));
        return true;
    }

    if (method == IpcMethod::AudioSetPosition) {
        const qint64 pos = params.value(QStringLiteral("position")).toInteger(0);
        if (m_playback && m_playback->remoteActive()) {
            // remote 活动：拖动进度条直达会话，本地引擎不参与
            m_playback->remoteSeek(pos);
        } else {
            m_engine->setPosition(pos);
        }
        broadcastPositionTick();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::AudioSetPlaybackRate) {
        m_engine->setPlaybackRate(params.value(QStringLiteral("rate")).toDouble(1.0));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::AudioSetPitchCompensation) {
        m_engine->setPitchCompensation(params.value(QStringLiteral("enabled")).toBool(false));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::AudioSetPitchSemitones) {
        m_engine->setPitchSemitones(params.value(QStringLiteral("semitones")).toDouble(0.0));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::AudioSetDeviceIndex) {
        m_engine->setDeviceIndex(int(params.value(QStringLiteral("index")).toInteger(-1)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::AudioSetFollowSystemDevice) {
        m_engine->setFollowSystemDevice(params.value(QStringLiteral("enabled")).toBool(true));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::AudioSetOutputSampleRate) {
        m_engine->setOutputSampleRate(int(params.value(QStringLiteral("rate")).toInteger(0)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::AudioSetPeriodFrames) {
        m_engine->setPeriodFrames(int(params.value(QStringLiteral("frames")).toInteger(0)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::AudioSetDspProp) {
        const QString name = params.value(QStringLiteral("name")).toString();
        const QVariant value = params.value(QStringLiteral("value")).toVariant();
        m_engine->applyRemoteDspProperty(name, value);
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::AudioSetEqBand) {
        const int index = int(params.value(QStringLiteral("index")).toInteger(-1));
        const qreal gainDb = params.value(QStringLiteral("gainDb")).toDouble(0.0);
        m_engine->setEqBand(index, gainDb);
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::AudioApplyEqPreset) {
        m_engine->applyEqPreset(params.value(QStringLiteral("name")).toString());
        respondOk(client, id);
        return true;
    }

    respondError(client, id, QStringLiteral("Unknown audio method: ") + method);
    return true;
}

bool PlaybackRpcHandler::handleQueueRequest(QLocalSocket *client, qint64 id,
                                            const QString &method, const QCborMap &params)
{
    if (!m_queue) {
        respondError(client, id, QStringLiteral("QueueModel unavailable"));
        return true;
    }

    if (method == IpcMethod::QueueAppend) {
        const QueueTrack track = QueueModel::itemFromCbor(params.value(QStringLiteral("item")).toMap());
        m_queue->appendTrack(track);
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::QueueAppendBatch) {
        const QCborArray arr = params.value(QStringLiteral("items")).toArray();
        const bool skipExisting = params.value(QStringLiteral("skipExisting")).toBool(true);
        QVector<QueueTrack> tracks;
        tracks.reserve(arr.size());
        for (const QCborValue &v : arr) {
            if (v.isMap())
                tracks.append(QueueModel::itemFromCbor(v.toMap()));
        }
        const QScopedValueRollback<bool> guard(m_inAppendBatch, true);
        const int added = m_queue->appendTracks(tracks, skipExisting);
        respondOk(client, id, {{QStringLiteral("added"), added}});
        return true;
    }
    if (method == IpcMethod::QueueMoveTo) {
        const int from = int(params.value(QStringLiteral("from")).toInteger(-1));
        const int to = int(params.value(QStringLiteral("to")).toInteger(-1));
        m_queue->moveTo(from, to);
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::QueueRemove) {
        const int index = int(params.value(QStringLiteral("index")).toInteger(-1));
        const int count = int(params.value(QStringLiteral("count")).toInteger(1));
        m_queue->remove(index, count);
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::QueueRemoveSelected) {
        const auto selected = params.value(QStringLiteral("rows")).toArray();
        QSet<int> rows;
        for (const auto &entry : selected) {
            const auto item = entry.toArray();
            const qint64 row = item.at(0).toInteger(-1);
            const auto track = m_queue->trackAt(int(row));
            if (row < 0 || row >= m_queue->count() || row == m_queue->playListIndex()
                || !item.at(1).isInteger() || item.at(1).toInteger() != track.source
                || item.at(2).toString() != track.path) {
                const auto message = QStringLiteral("播放列表已变化，请重新选择要移除的歌曲");
                emit m_queue->playlistError(message);
                respondError(client, id, message);
                return true;
            }
            rows.insert(int(row));
        }
        m_queue->removeSelected(rows);
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::QueueClear) {
        m_queue->clear();
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::QueueSetPlayListIndex) {
        m_queue->setPlayListIndex(int(params.value(QStringLiteral("index")).toInteger(-1)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::QueueSavePlaylist) {
        m_queue->savePlaylist(params.value(QStringLiteral("name")).toString());
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::QueueLoadPlaylist) {
        m_queue->loadPlaylist(int(params.value(QStringLiteral("id")).toInteger(-1)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::QueueRenamePlaylist) {
        m_queue->renamePlaylist(
            int(params.value(QStringLiteral("id")).toInteger(-1)),
            params.value(QStringLiteral("name")).toString());
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::QueueDeletePlaylist) {
        m_queue->deletePlaylist(int(params.value(QStringLiteral("id")).toInteger(-1)));
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::QueuePreviewPlaylist) {
        m_queue->previewPlaylist(int(params.value(QStringLiteral("id")).toInteger(-1)));
        respondOk(client, id);
        return true;
    }

    respondError(client, id, QStringLiteral("Unknown queue method: ") + method);
    return true;
}

bool PlaybackRpcHandler::handleHistoryRequest(QLocalSocket *client, qint64 id,
                                              const QString &method, const QCborMap &params)
{
    if (!m_history) {
        respondError(client, id, QStringLiteral("PlaybackHistory unavailable"));
        return true;
    }

    if (method == IpcMethod::HistoryRemove) {
        const int index = int(params.value(QStringLiteral("index")).toInteger(-1));
        const int count = int(params.value(QStringLiteral("count")).toInteger(1));
        m_history->remove(index, count);
        respondOk(client, id);
        return true;
    }
    if (method == IpcMethod::HistoryClear) {
        m_history->clear();
        respondOk(client, id);
        return true;
    }

    respondError(client, id, QStringLiteral("Unknown history method: ") + method);
    return true;
}

bool PlaybackRpcHandler::handleSpectrumRequest(QLocalSocket *client, qint64 id,
                                               const QString &method, const QCborMap &params)
{
    if (method != IpcMethod::SpectrumSubscribe) {
        respondError(client, id, QStringLiteral("Unknown spectrum method: ") + method);
        return true;
    }

    const bool enabled = params.value(QStringLiteral("enabled")).toBool(false);
    if (enabled) {
        m_spectrumSubs[client] += 1;
    } else {
        auto it = m_spectrumSubs.find(client);
        if (it != m_spectrumSubs.end()) {
            it.value() -= 1;
            if (it.value() <= 0)
                m_spectrumSubs.erase(it);
        }
    }

    syncSpectrumSink();
    respondOk(client, id, {{QStringLiteral("active"), m_shmSink != nullptr}});
    return true;
}

void PlaybackRpcHandler::respondOk(QLocalSocket *client, qint64 id, const QCborMap &payload)
{
    if (m_server && id != 0)
        m_server->sendResponse(client, id, true, payload);
}

void PlaybackRpcHandler::respondError(QLocalSocket *client, qint64 id, const QString &error)
{
    if (m_server && id != 0)
        m_server->sendResponse(client, id, false, {}, error);
}

void PlaybackRpcHandler::scheduleAudioBroadcast(int flags)
{
    if (m_shutdown || !m_server || !m_engine)
        return;
    m_audioDirtyFlags |= flags;
    if (m_audioFlushScheduled)
        return;
    m_audioFlushScheduled = true;
    QMetaObject::invokeMethod(this, &PlaybackRpcHandler::flushAudioBroadcast, Qt::QueuedConnection);
}

void PlaybackRpcHandler::flushAudioBroadcast()
{
    m_audioFlushScheduled = false;
    const int flags = m_audioDirtyFlags;
    m_audioDirtyFlags = 0;

    if (m_shutdown || !m_server || !m_engine || m_server->clientCount() == 0)
        return;

    // 元数据/设备/DSP 先于播放状态发出，保证客户端在 loaded/playing 回调中读到最新元数据
    if (flags & AudioMetadataDirty)
        m_server->broadcastEvent(IpcEvent::AudioMetadataChanged, m_engine->buildMetadataPayload());
    if (flags & AudioDevicesDirty)
        m_server->broadcastEvent(IpcEvent::AudioDevicesChanged, m_engine->buildDevicesPayload());
    if (flags & AudioDspDirty)
        m_server->broadcastEvent(IpcEvent::AudioDspChanged, m_engine->buildDspPayload());
    if (flags & AudioStateDirty) {
        m_server->broadcastEvent(IpcEvent::AudioStateChanged, m_engine->buildStatePayload());
        m_lastTickPosMs = m_engine->position();
        m_lastTickClock.restart();
    }
}

void PlaybackRpcHandler::schedulePlaybackBroadcast()
{
    if (m_shutdown || !m_server || !m_playback)
        return;
    if (m_playbackDirty)
        return;
    m_playbackDirty = true;
    QMetaObject::invokeMethod(this, &PlaybackRpcHandler::flushPlaybackBroadcast, Qt::QueuedConnection);
}

void PlaybackRpcHandler::flushPlaybackBroadcast()
{
    m_playbackDirty = false;
    if (m_shutdown || !m_server || !m_playback || m_server->clientCount() == 0)
        return;
    m_server->broadcastEvent(IpcEvent::PlaybackStateChanged, m_playback->buildSnapshot());
}

void PlaybackRpcHandler::syncPositionTimer()
{
    if (m_shutdown || !m_engine) {
        m_positionTimer.stop();
        return;
    }
    // remote 活动：位置来自会话轮询（Playback 的轮询定时器驱动状态更新），tick
    // 沿用同一节奏注入既有通道；remote 暂停期与引擎空闲时不放 tick（状态变化走
    // 快照通道），恢复播放后下个轮询自动带起节拍
    const bool remoteActive = m_playback && m_playback->remoteActive()
        && m_playback->remoteState().valid && m_playback->remoteState().playing;
    if (m_engine->playing() || remoteActive) {
        if (!m_positionTimer.isActive())
            m_positionTimer.start();
    } else {
        if (m_positionTimer.isActive())
            m_positionTimer.stop();
    }
}

void PlaybackRpcHandler::broadcastPositionTick()
{
    if (m_shutdown || !m_server || !m_engine)
        return;
    // remote 活动：tick 从会话轮询到的 remote 状态构造（引擎位置不参与），节奏不变；
    // UI 的引擎镜像与 RemotePlaybackBinding 同吃这批键
    const bool remoteActive = m_playback && m_playback->remoteActive();
    // 播放中等待音频回调确认定位，避免把正在插值的 UI 反复拉回目标值。
    // 暂停会挂起输出回调，守护进程的相对快进/快退必须立即同步新目标。
    // positionChanged 和 RPC 收尾都可能进来，同一暂停位置只发一次。
    if (!remoteActive && m_engine->seekPending()
        && (m_engine->playbackState() != AudioEngine::PausedState || m_engine->position() == m_lastTickPosMs))
        return;
    m_lastTickPosMs = remoteActive ? (m_playback ? m_playback->remoteState().position : 0)
                                   : m_engine->position();
    m_lastTickClock.restart();
    if (m_server->clientCount() == 0)
        return;
    m_server->broadcastEvent(IpcEvent::AudioPositionTick,
                             remoteActive && m_playback ? m_playback->buildRemoteTickPayload()
                                                        : m_engine->buildPositionTickPayload());
}

void PlaybackRpcHandler::onEnginePositionChanged()
{
    if (m_shutdown || !m_server || !m_engine || m_server->clientCount() == 0)
        return;

    const qint64 pos = m_engine->position();
    if (!m_engine->playing()) {
        // 非播放态下的位置变化（如暂停态拖拽进度条、播完归尾）立即同步
        if (pos != m_lastTickPosMs)
            broadcastPositionTick();
        return;
    }

    // 播放态由 250ms 定时器节流推送；仅当检测到非连续跳变（如 A-B 循环或 MediaSession seek）时立即补发
    if (m_lastTickPosMs >= 0 && m_lastTickClock.isValid()) {
        const double elapsed = static_cast<double>(m_lastTickClock.elapsed());
        const double rate = qBound(0.25, static_cast<double>(m_engine->playbackRate()), 4.0);
        const qint64 expected = m_lastTickPosMs + static_cast<qint64>(std::llround(elapsed * rate));
        if (qAbs(pos - expected) > kPositionJumpThresholdMs)
            broadcastPositionTick();
    }
}

void PlaybackRpcHandler::onQueueRowsInserted(const QModelIndex &parent, int first, int last)
{
    if (parent.isValid() || m_shutdown || !m_server || !m_queue || first > last)
        return;

    const qint64 rev = ++m_queueRev;
    if (m_server->clientCount() == 0)
        return;

    if (m_inAppendBatch || last > first) {
        QCborArray items;
        for (int i = first; i <= last; ++i)
            items.append(QueueModel::itemToCbor(m_queue->trackAt(i)));
        m_server->broadcastEvent(IpcEvent::QueueChanged, {
            {QStringLiteral("rev"), rev},
            {QStringLiteral("op"), QStringLiteral("appendBatch")},
            {QStringLiteral("items"), items},
            {QStringLiteral("skipExisting"), false}
        });
        return;
    }

    const QueueTrack track = m_queue->trackAt(first);
    if (first == m_queue->count() - 1) {
        m_server->broadcastEvent(IpcEvent::QueueChanged, {
            {QStringLiteral("rev"), rev},
            {QStringLiteral("op"), QStringLiteral("append")},
            {QStringLiteral("item"), QueueModel::itemToCbor(track)}
        });
    } else {
        m_server->broadcastEvent(IpcEvent::QueueChanged, {
            {QStringLiteral("rev"), rev},
            {QStringLiteral("op"), QStringLiteral("insert")},
            {QStringLiteral("index"), first},
            {QStringLiteral("item"), QueueModel::itemToCbor(track)}
        });
    }
}

void PlaybackRpcHandler::onQueueRowsMoved(const QModelIndex &sourceParent, int sourceStart,
                                          int sourceEnd, const QModelIndex &destinationParent,
                                          int destinationRow)
{
    Q_UNUSED(sourceEnd);
    if (sourceParent.isValid() || destinationParent.isValid() || m_shutdown || !m_server || !m_queue)
        return;

    const qint64 rev = ++m_queueRev;
    if (m_server->clientCount() == 0)
        return;

    m_server->broadcastEvent(IpcEvent::QueueChanged, {
        {QStringLiteral("rev"), rev},
        {QStringLiteral("op"), QStringLiteral("move")},
        {QStringLiteral("from"), sourceStart},
        {QStringLiteral("to"), destinationRow}
    });
}

void PlaybackRpcHandler::onQueueRowsRemoved(const QModelIndex &parent, int first, int last)
{
    if (parent.isValid() || m_shutdown || !m_server || !m_queue || first > last)
        return;

    const qint64 rev = ++m_queueRev;
    if (m_server->clientCount() == 0)
        return;

    m_server->broadcastEvent(IpcEvent::QueueChanged, {
        {QStringLiteral("rev"), rev},
        {QStringLiteral("op"), QStringLiteral("remove")},
        {QStringLiteral("index"), first},
        {QStringLiteral("count"), last - first + 1}
    });
}

void PlaybackRpcHandler::onQueueModelReset()
{
    if (m_shutdown || !m_server || !m_queue)
        return;

    const qint64 rev = ++m_queueRev;
    if (m_server->clientCount() == 0)
        return;

    if (m_queue->count() == 0) {
        m_server->broadcastEvent(IpcEvent::QueueChanged, {
            {QStringLiteral("rev"), rev},
            {QStringLiteral("op"), QStringLiteral("clear")}
        });
        return;
    }

    QCborArray items;
    const QVector<QueueTrack> tracks = m_queue->tracks();
    for (const QueueTrack &track : tracks)
        items.append(QueueModel::itemToCbor(track));
    m_server->broadcastEvent(IpcEvent::QueueChanged, {
        {QStringLiteral("rev"), rev},
        {QStringLiteral("op"), QStringLiteral("reset")},
        {QStringLiteral("items"), items},
        {QStringLiteral("playListIndex"), m_queue->playListIndex()}
    });
}

void PlaybackRpcHandler::onQueuePlayListIndexChanged()
{
    if (m_shutdown || !m_server || !m_queue)
        return;

    const qint64 rev = ++m_queueRev;
    if (m_server->clientCount() == 0)
        return;

    m_server->broadcastEvent(IpcEvent::QueueChanged, {
        {QStringLiteral("rev"), rev},
        {QStringLiteral("op"), QStringLiteral("index")},
        {QStringLiteral("playListIndex"), m_queue->playListIndex()}
    });
}

void PlaybackRpcHandler::onSavedPlaylistsLoaded()
{
    if (m_shutdown || !m_server || !m_queue || !m_queue->savedPlaylists())
        return;

    const qint64 rev = ++m_queueRev;
    if (m_server->clientCount() == 0)
        return;

    m_server->broadcastEvent(IpcEvent::QueueChanged, {
        {QStringLiteral("rev"), rev},
        {QStringLiteral("op"), QStringLiteral("savedPlaylists")},
        {QStringLiteral("savedPlaylists"), m_queue->savedPlaylists()->toCborArray()}
    });
}

void PlaybackRpcHandler::onPlaylistPreviewLoaded()
{
    if (m_shutdown || !m_server || !m_queue || !m_queue->playlistPreview())
        return;

    const qint64 rev = ++m_queueRev;
    if (m_server->clientCount() == 0)
        return;

    m_server->broadcastEvent(IpcEvent::QueueChanged, {
        {QStringLiteral("rev"), rev},
        {QStringLiteral("op"), QStringLiteral("preview")},
        {QStringLiteral("preview"), m_queue->playlistPreview()->buildSnapshot()}
    });
}

void PlaybackRpcHandler::onHistoryRowsInserted(const QModelIndex &parent, int first, int last)
{
    if (parent.isValid() || m_shutdown || !m_server || !m_history || first > last)
        return;

    const qint64 rev = ++m_historyRev;
    if (m_server->clientCount() == 0)
        return;

    if (first == 0 && last == 0) {
        m_server->broadcastEvent(IpcEvent::HistoryChanged, {
            {QStringLiteral("rev"), rev},
            {QStringLiteral("op"), QStringLiteral("add")},
            {QStringLiteral("entry"), historyRowToCbor(m_history, 0)}
        });
        return;
    }

    QCborMap payload = m_history->buildSnapshot();
    payload.insert(QStringLiteral("rev"), rev);
    payload.insert(QStringLiteral("op"), QStringLiteral("reset"));
    m_server->broadcastEvent(IpcEvent::HistoryChanged, payload);
}

void PlaybackRpcHandler::onHistoryRowsRemoved(const QModelIndex &parent, int first, int last)
{
    if (parent.isValid() || m_shutdown || !m_server || !m_history || first > last)
        return;

    const qint64 rev = ++m_historyRev;
    if (m_server->clientCount() == 0)
        return;

    m_server->broadcastEvent(IpcEvent::HistoryChanged, {
        {QStringLiteral("rev"), rev},
        {QStringLiteral("op"), QStringLiteral("remove")},
        {QStringLiteral("index"), first},
        {QStringLiteral("count"), last - first + 1}
    });
}

void PlaybackRpcHandler::onHistoryDataChanged(const QModelIndex &topLeft,
                                              const QModelIndex &bottomRight)
{
    if (m_shutdown || !m_server || !m_history || !topLeft.isValid() || !bottomRight.isValid())
        return;

    if (topLeft.row() == 0 && bottomRight.row() == 0) {
        const qint64 rev = ++m_historyRev;
        if (m_server->clientCount() == 0)
            return;
        m_server->broadcastEvent(IpcEvent::HistoryChanged, {
            {QStringLiteral("rev"), rev},
            {QStringLiteral("op"), QStringLiteral("add")},
            {QStringLiteral("entry"), historyRowToCbor(m_history, 0)}
        });
    }
}

void PlaybackRpcHandler::onHistoryModelReset()
{
    if (m_shutdown || !m_server || !m_history)
        return;

    const qint64 rev = ++m_historyRev;
    if (m_server->clientCount() == 0)
        return;

    if (m_history->rowCount() == 0) {
        m_server->broadcastEvent(IpcEvent::HistoryChanged, {
            {QStringLiteral("rev"), rev},
            {QStringLiteral("op"), QStringLiteral("clear")}
        });
        return;
    }

    QCborMap payload = m_history->buildSnapshot();
    payload.insert(QStringLiteral("rev"), rev);
    payload.insert(QStringLiteral("op"), QStringLiteral("reset"));
    m_server->broadcastEvent(IpcEvent::HistoryChanged, payload);
}

void PlaybackRpcHandler::syncSpectrumSink()
{
    if (m_shutdown || !m_engine)
        return;

    const bool wantActive = !m_spectrumSubs.isEmpty() && m_shm && m_shm->isAttached();
    if (wantActive) {
        if (!m_shmSink) {
            m_shmSink = std::make_unique<ShmSpectrumSink>(m_shm);
            m_engine->setSpectrumSink(m_shmSink.get());
        }
    } else if (m_shmSink) {
        m_engine->setSpectrumSink(nullptr);
        m_shmSink->detachHandle();
        m_shmSink.reset();
        if (m_shm)
            m_shm->resetSubscribers();
    }
}
