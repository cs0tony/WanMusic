// SPDX-License-Identifier: Apache-2.0
//
// 将活动音源的 playback:"remote" 标志转换成播放状态和控制命令。
// 远程播放时隐藏本地 DSP、均衡、AB 循环、睡眠定时与音量控件。
//
// 状态流（UI 进程收到的都是既有通道的透传）：
//   - playbackRemote：活动源（播放中的源句柄，未在播时回落 songSource）按
//     SourceCatalog 源信息的 playback 字段推导；daemon 快照带的 remote:true
//     优先（运行时权威）。两路任一为真即为真，翻转时才发信号（换源重渲染）。
//   - remoteDevices / remoteState：playback.snapshot / playback.stateChanged
//     透传 remoteDevices + remoteState{playing,trackId,position,duration,
//     volume,device}；audio.positionTick 透传的 position/duration/playing 在
//     remote 生效时合并进 remoteState。
// 命令流：remotePlay/Pause/Resume/Seek/Volume/UseDevice → playback.remote*
//     notify，守护进程按活动源路由到插件会话（sendCommand 是传输缝隙，单测覆写）。

#ifndef REMOTEPLAYBACKBINDING_H
#define REMOTEPLAYBACKBINDING_H

#include <QCborMap>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

class SourceCatalog;

class RemotePlaybackBinding : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS // 由 MusicApi.remotePlayback 暴露，不在 QML 里直接创建

    // 活动源的播放是 remote → 隐藏本地播放专属控件；翻转即本地↔remote 切换信号。
    Q_PROPERTY(bool playbackRemote READ playbackRemote NOTIFY playbackRemoteChanged FINAL)
    Q_PROPERTY(QVariantList remoteDevices READ remoteDevices NOTIFY remoteDevicesChanged FINAL)
    Q_PROPERTY(QVariantMap remoteState READ remoteState NOTIFY remoteStateChanged FINAL)

public:
    explicit RemotePlaybackBinding(QObject *parent = nullptr);

    bool playbackRemote() const { return m_playbackRemote; }
    QVariantList remoteDevices() const { return m_remoteDevices; }
    QVariantMap remoteState() const { return m_remoteState; }

    // 活动源接线：MediaIdentity 句柄。playingSource >= 0（播放中）优先，
    // -1 表示未知 → 回落 songSource；播放停止时由调用方归 -1。
    Q_INVOKABLE void setSongSource(int source);
    Q_INVOKABLE void setPlayingSource(int source);

    // remote 命令：daemon 端 Playback 按 activeSource 路由到插件会话。
    Q_INVOKABLE void remoteUseDevice(const QString &deviceId);
    Q_INVOKABLE void remotePlay(const QVariantList &ids, int start, qlonglong positionMs);
    Q_INVOKABLE void remotePause();
    Q_INVOKABLE void remoteResume();
    Q_INVOKABLE void remoteSeek(qlonglong positionMs);
    Q_INVOKABLE void remoteVolume(int percent);

    // 接线（MusicApiService 调）：目录与句柄→源 id 映射；目录刷新自动重算标志。
    void setCatalog(SourceCatalog *catalog);
    void setSourceIds(const QHash<int, QString> &ids);

    // playback.snapshot / playback.stateChanged 透传（remote 标志 + 设备 + 会话状态）
    void applySnapshot(const QCborMap &payload);
    // audio.positionTick 透传：remote 生效时把注入字段合并进 remoteState
    void applyPositionTick(const QCborMap &payload);

signals:
    void playbackRemoteChanged(); // 活动源在 local 与 remote 间切换
    void remoteDevicesChanged();
    void remoteStateChanged();

protected:
    // 传输缝隙：默认 playback.remote* notify 走 IpcClient；单测覆写捕获。
    virtual void sendCommand(const QString &method, const QCborMap &payload);

private:
    int activeSource() const; // 播放中的源优先，未在播回落 songSource
    bool catalogRemoteFor(int handle) const;
    // 标志位唯一更新入口：翻转才发信号；翻回本地时清会话状态（设备列表保留）。
    void recomputeRemote();

    SourceCatalog *m_catalog = nullptr;
    QHash<int, QString> m_sourceIds; // 句柄 → 源 id（目录路径）
    int m_songSource = -1;
    int m_playingSource = -1;
    bool m_playbackRemote = false;
    bool m_snapshotRemote = false;   // daemon 快照的 remote 标志（运行时权威）
    QVariantList m_remoteDevices;
    QVariantMap m_remoteState;
};

#endif // REMOTEPLAYBACKBINDING_H
