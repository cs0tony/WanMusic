// SPDX-License-Identifier: Apache-2.0

#include "RemotePlaybackBinding.h"

#include "SourceCatalog.h"
#include "ipc/IpcClient.h"

#include <QCborArray>
#include <QLatin1StringView>

// 远程播放命令与 PlaybackRpcHandler 共用 playback.remote* 方法名。
namespace {
constexpr auto kRemotePlay = QLatin1String("playback.remotePlay");
constexpr auto kRemotePause = QLatin1String("playback.remotePause");
constexpr auto kRemoteResume = QLatin1String("playback.remoteResume");
constexpr auto kRemoteSeek = QLatin1String("playback.remoteSeek");
constexpr auto kRemoteVolume = QLatin1String("playback.remoteVolume");
constexpr auto kRemoteUse = QLatin1String("playback.remoteUse");
} // namespace

RemotePlaybackBinding::RemotePlaybackBinding(QObject *parent)
    : QObject(parent)
{
}

void RemotePlaybackBinding::setSongSource(int source)
{
    if (m_songSource == source)
        return;
    m_songSource = source;
    recomputeRemote();
}

void RemotePlaybackBinding::setPlayingSource(int source)
{
    if (m_playingSource == source)
        return;
    m_playingSource = source;
    recomputeRemote();
}

void RemotePlaybackBinding::remoteUseDevice(const QString &deviceId)
{
    sendCommand(kRemoteUse, {{QStringLiteral("device"), deviceId}});
}

void RemotePlaybackBinding::remotePlay(const QVariantList &ids, int start, qlonglong positionMs)
{
    sendCommand(kRemotePlay, {{QStringLiteral("ids"), QCborArray::fromVariantList(ids)},
                              {QStringLiteral("start"), start},
                              {QStringLiteral("position"), positionMs}});
}

void RemotePlaybackBinding::remotePause()
{
    sendCommand(kRemotePause, {});
}

void RemotePlaybackBinding::remoteResume()
{
    sendCommand(kRemoteResume, {});
}

void RemotePlaybackBinding::remoteSeek(qlonglong positionMs)
{
    sendCommand(kRemoteSeek, {{QStringLiteral("position"), positionMs}});
}

void RemotePlaybackBinding::remoteVolume(int percent)
{
    sendCommand(kRemoteVolume, {{QStringLiteral("percent"), percent}});
}

void RemotePlaybackBinding::setCatalog(SourceCatalog *catalog)
{
    if (m_catalog == catalog)
        return;
    if (m_catalog)
        disconnect(m_catalog, &SourceCatalog::changed, this,
                   &RemotePlaybackBinding::recomputeRemote);
    m_catalog = catalog;
    if (m_catalog)
        connect(m_catalog, &SourceCatalog::changed, this, &RemotePlaybackBinding::recomputeRemote);
    recomputeRemote();
}

void RemotePlaybackBinding::setSourceIds(const QHash<int, QString> &ids)
{
    m_sourceIds = ids;
    recomputeRemote();
}

void RemotePlaybackBinding::applySnapshot(const QCborMap &payload)
{
    // 快照中的 remote 缺省为 false。设备来自 remoteDevices，会话字段可嵌入 remoteState 或平铺。
    bool flagDirty = false;
    bool devicesDirty = false;
    bool stateDirty = false;

    const bool snapshotRemote = payload.value(QStringLiteral("remote")).toBool(false);
    if (snapshotRemote != m_snapshotRemote) {
        m_snapshotRemote = snapshotRemote;
        flagDirty = true;
    }

    // 快照带的当前曲目源（playback.snapshot 既有 musicSource 字段）→ 播放中的源
    if (payload.contains(QStringLiteral("musicSource"))) {
        const int source = int(payload.value(QStringLiteral("musicSource")).toInteger(-1));
        if (source != m_playingSource) {
            m_playingSource = source;
            flagDirty = true;
        }
    }

    if (payload.contains(QStringLiteral("remoteDevices"))) {
        const QVariantList devices =
            payload.value(QStringLiteral("remoteDevices")).toArray().toVariantList();
        if (devices != m_remoteDevices) {
            m_remoteDevices = devices;
            devicesDirty = true;
        }
    }

    QVariantMap state = payload.value(QStringLiteral("remoteState")).toVariant().toMap();
    if (state.isEmpty() && snapshotRemote) {
        for (const char *key : {"playing", "trackId", "position", "duration", "volume", "device"}) {
            if (payload.contains(QLatin1String(key)))
                state.insert(QLatin1String(key), payload.value(QLatin1String(key)).toVariant());
        }
    }
    if (!state.isEmpty()) {
        for (auto it = state.cbegin(); it != state.cend(); ++it)
            m_remoteState.insert(it.key(), it.value());
        stateDirty = true;
    }

    if (flagDirty)
        recomputeRemote();
    if (devicesDirty)
        emit remoteDevicesChanged();
    if (stateDirty)
        emit remoteStateChanged();
}

void RemotePlaybackBinding::applyPositionTick(const QCborMap &payload)
{
    // 契约：daemon 轮询 remoteState 后把会话状态注入既有 positionTick 通道。
    // 仅 remote 生效时合并，避免本地 tick 污染；引擎位置镜像归 AudioEngineRemote。
    if (!m_playbackRemote)
        return;
    bool dirty = false;
    for (const char *key : {"playing", "trackId", "position", "duration", "volume", "device"}) {
        if (payload.contains(QLatin1String(key))) {
            m_remoteState.insert(QLatin1String(key), payload.value(QLatin1String(key)).toVariant());
            dirty = true;
        }
    }
    if (dirty)
        emit remoteStateChanged();
}

void RemotePlaybackBinding::sendCommand(const QString &method, const QCborMap &payload)
{
    // 默认传输：playback.remote* notify 走既有 IpcClient；daemon 端按活动源路由。
    IpcClient::instance()->notify(method, payload);
}

int RemotePlaybackBinding::activeSource() const
{
    return m_playingSource >= 0 ? m_playingSource : m_songSource;
}

bool RemotePlaybackBinding::catalogRemoteFor(int handle) const
{
    if (handle <= 0)
        return false;
    const QString id = m_sourceIds.value(handle);
    if (m_catalog && !id.isEmpty()) {
        const QVariantMap info = m_catalog->sourceInfo(id);
        if (!info.isEmpty())
            return info.value(QStringLiteral("playback")).toString() == QLatin1String("remote");
    }
    return false;
}

void RemotePlaybackBinding::recomputeRemote()
{
    const bool remote = m_snapshotRemote || catalogRemoteFor(activeSource());
    if (remote == m_playbackRemote)
        return;
    m_playbackRemote = remote;
    emit playbackRemoteChanged();
    // 翻回本地：会话状态随曲清空（设备列表属源而非本次会话，保留）。
    if (!remote && !m_remoteState.isEmpty()) {
        m_remoteState.clear();
        emit remoteStateChanged();
    }
}
