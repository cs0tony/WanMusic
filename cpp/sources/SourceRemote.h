// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QVariant>
#include <QVariantList>

#include <functional>

// 将音源的远程播放状态、设备和歌词转换为快照与 positionTick 字段。
// 纯函数不访问宿主或磁盘，供守护进程和无头测试共用。
namespace SourceRemote {

// request("remoteState") 的应答形状（playing, trackId, position,
// duration, volume, device）。字段缺失都要容忍；valid = 载荷是映射（至少应答过一次）。
struct RemoteState
{
    bool valid = false;
    bool playing = false;
    QString trackId;
    qint64 position = 0;   // ms
    qint64 duration = 0;   // ms
    int volume = -1;       // 0..100；缺席 = 未知（注入时省略该键）
    QString device;
};

RemoteState parseState(const QVariant &value);

// request("remoteDevices") 的应答 → [{id,name,active}]；缺 id 的条目丢弃。
QVariantList parseDevices(const QVariant &value);

// remote 活动状态补上快照字段（playback.snapshot / playback.stateChanged 共用，
// UI 的 RemotePlaybackBinding::applySnapshot 按这些键读取）：活动时
// {remote:true, remoteDevices:[...], remoteState:{...}}；非活动只带 {remote:false}
// ——设备/状态缺席即 UI 保留旧值（设备列表属源而非本次会话）。
QVariantMap snapshotPatch(bool active, const RemoteState &state, const QVariantList &devices);

// positionTick（audio.positionTick）的字段注入：remote 活动时 UI 的
// RemotePlaybackBinding::applyPositionTick 逐键合并 playing/trackId/position/
// duration/volume/device；playing/position/duration 同时是 AudioEngineRemote 的
// 引擎镜像键（remote 模式下进度条吃 remote 位置）。
QVariantMap tickPatch(bool active, const RemoteState &state);

} // namespace SourceRemote

// 歌词：request("lyrics",{id}) 的应答
// {lrc, translation, lines:[{start,end,text,translation,words:[{start,end,text}]}]}
// → 既有歌词快照形状（行 {time,text,info:[{offset,duration,text}]}，翻译列表）。
namespace SourceLyrics {

struct Parsed
{
    QVariantList lines;      // {time, text, info}；无逐字时 info 为 null
    QVariantList translate;  // 与 lines 同下标的翻译文本；无翻译时为空表
};

// lrc 分支的解析器注入点：守护进程传 LocalLyricsReader::parseLrcWithTranslation
// （含翻译配对），无头测试传桩解析器——避免把 TagLib 拖进 cpp/sources 的独立测试。
using LrcParser = std::function<Parsed(const QString &)>;

// 独立 LRC 按时间对齐，缺译文的行补空字符串。没有可用 LRC 时解析 lines。
Parsed convert(const QVariant &value, const LrcParser &parseLrc);

} // namespace SourceLyrics
