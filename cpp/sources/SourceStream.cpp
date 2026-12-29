// SPDX-License-Identifier: Apache-2.0
#include "SourceStream.h"

#include "MediaIdentity.h"

#include <QFileInfo>
#include <QUrl>

namespace SourceStream {

QString qualityName(int configValue)
{
    static const QString names[] = {
        QStringLiteral("standard"), QStringLiteral("high"),
        QStringLiteral("lossless"), QStringLiteral("lossless")
    };
    return names[qBound(0, configValue, 3)];
}

Descriptor parse(const QVariant &value)
{
    Descriptor out;
    const QVariantMap map = value.toMap();
    if (map.isEmpty())
        return out;
    out.url = map.value(QStringLiteral("url")).toString();
    out.type = map.value(QStringLiteral("type")).toString();
    out.quality = map.value(QStringLiteral("quality")).toString();
    out.bitRate = map.value(QStringLiteral("bitRate")).toLongLong();
    if (map.contains(QStringLiteral("size"))) {
        const qint64 bytes = map.value(QStringLiteral("size")).toLongLong();
        if (bytes > 0) {
            out.size = bytes;
            out.hasSize = true;
        }
    }
    if (map.contains(QStringLiteral("peak"))) {
        const QVariant peak = map.value(QStringLiteral("peak"));
        bool ok = false;
        const double number = peak.toDouble(&ok);
        if (ok && number > 0.0) {
            out.peak = number;
            out.hasPeak = true;
        }
    }
    if (map.contains(QStringLiteral("gain"))) {
        const QVariant gain = map.value(QStringLiteral("gain"));
        bool ok = false;
        const double number = gain.toDouble(&ok);
        if (ok) {
            out.gain = number;
            out.hasGain = true;
        }
    }
    out.headers = map.value(QStringLiteral("headers")).toMap();
    return out;
}

int actualQuality(const Descriptor &stream, int requestedQuality)
{
    const QString quality = stream.quality.trimmed().toLower();
    for (int value = 0; value <= 2; ++value)
        if (quality == qualityName(value))
            return value;

    const int requested = qBound(0, requestedQuality, 2);
    const QString type = stream.type.isEmpty() ? QFileInfo(QUrl(stream.url).path()).suffix().toLower()
                                              : stream.type.toLower();
    if (requested == 2 && (type == "mp3" || type == "ogg" || type == "aac" || type == "opus")) {
        const qint64 kbps = stream.bitRate > 10000 ? stream.bitRate / 1000 : stream.bitRate;
        return kbps >= 300 ? 1 : 0;
    }
    return requested;
}

ErrorAction actionFor(const QString &code)
{
    if (code == QLatin1String("signIn"))
        return ErrorAction::SignIn;
    if (code == QLatin1String("setup"))
        return ErrorAction::Setup;
    if (code == QLatin1String("unsupported"))
        return ErrorAction::Unsupported;
    return ErrorAction::Failover;
}

QString cacheKey(int sourceHandle, const QString &trackId, int qualityValue)
{
    const QString source = MediaIdentity::providerId(sourceHandle);
    if (source.isEmpty() || trackId.isEmpty())
        return {};
    // 一次替换，避免曲目 ID 里的 %1、%2 等被后续 .arg() 改写。
    return QStringLiteral("src:%1:%2:%3").arg(source, trackId, QString::number(qualityValue));
}

} // namespace SourceStream
