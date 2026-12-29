// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QVariant>
#include <QVariantMap>

// 播放集成的纯函数层：质量映射、stream 描述符解析、
// 错误码分流与流缓存键。全部无 I/O、无宿主依赖，守护进程主线程与无头测试共用。
namespace SourceStream {

// Config.soundQuality 0..3 → 插件的质量词（越界收紧到两端；2/3 都给 lossless）
QString qualityName(int configValue);

// request("stream",{id,quality}) 的应答载荷。字段缺失都要容忍：url 缺失即
// unusable()（按 unavailable 分流），其余缺失保持零值且 has* 为 false。
struct Descriptor
{
    QString url;
    QString type;
    QString quality;
    qint64 bitRate = 0;
    qint64 size = 0;      // 完整文件字节数，0 = 未知
    double peak = 0.0;    // 线性峰值，0 = 未知
    double gain = 0.0;    // dB
    QVariantMap headers;  // 透传给引擎与流缓存的 HTTP 头
    bool hasGain = false;
    bool hasPeak = false;
    bool hasSize = false;

    bool usable() const { return !url.isEmpty(); }
};

Descriptor parse(const QVariant &value);

// 优先取插件实际返回档位。缺失时回退请求档，避免把明确有损的降级响应记成无损。
int actualQuality(const Descriptor &stream, int requestedQuality);

// stream 错误码 → 播放侧动作。signIn/setup 交 UI 引导、
// unsupported 只上报不跳曲；unavailable 与未知码按既有"播放失败自动跳过"
// 语义归 Failover。
enum class ErrorAction { Failover, SignIn, Setup, Unsupported };
ErrorAction actionFor(const QString &code);

// 流缓存键：source + 曲目 id + quality。
QString cacheKey(int sourceHandle, const QString &trackId, int qualityValue);

} // namespace SourceStream
