// SPDX-License-Identifier: Apache-2.0
#include "SourceRemote.h"

#include <QCborMap>
#include <QCborValue>
#include <QHash>

#include <algorithm>

namespace SourceRemote {

RemoteState parseState(const QVariant &value)
{
    RemoteState state;
    // 载荷是映射即有效：缺失字段使用默认值
    if (value.userType() != QMetaType::QVariantMap)
        return state;
    const QVariantMap map = value.toMap();
    state.valid = true;
    state.playing = map.value(QStringLiteral("playing")).toBool();
    state.trackId = map.value(QStringLiteral("trackId")).toString();
    state.position = map.value(QStringLiteral("position")).toLongLong();
    state.duration = map.value(QStringLiteral("duration")).toLongLong();
    if (map.contains(QStringLiteral("volume"))) {
        const int volume = map.value(QStringLiteral("volume")).toInt();
        // 负数按未知处理，0..100 之外收紧到两端
        state.volume = volume < 0 ? -1 : qBound(0, volume, 100);
    }
    state.device = map.value(QStringLiteral("device")).toString();
    return state;
}

QVariantList parseDevices(const QVariant &value)
{
    QVariantList devices;
    const QVariantList raw = value.toList();
    devices.reserve(raw.size());
    for (const QVariant &entry : raw) {
        const QVariantMap device = entry.toMap();
        const QString id = device.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            continue;
        devices.append(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), device.value(QStringLiteral("name")).toString()},
            {QStringLiteral("active"), device.value(QStringLiteral("active")).toBool()}
        });
    }
    return devices;
}

QVariantMap snapshotPatch(bool active, const RemoteState &state, const QVariantList &devices)
{
    QVariantMap patch;
    patch.insert(QStringLiteral("remote"), active);
    if (!active)
        return patch;

    QVariantMap remoteState;
    remoteState.insert(QStringLiteral("playing"), state.valid && state.playing);
    // trackId/device 空串也要带上：UI 是逐键合并，缺席会让上一首的值残留
    remoteState.insert(QStringLiteral("trackId"), state.trackId);
    remoteState.insert(QStringLiteral("position"), state.position);
    remoteState.insert(QStringLiteral("duration"), state.duration);
    if (state.volume >= 0)
        remoteState.insert(QStringLiteral("volume"), state.volume);
    remoteState.insert(QStringLiteral("device"), state.device);
    patch.insert(QStringLiteral("remoteState"), remoteState);
    if (!devices.isEmpty())
        patch.insert(QStringLiteral("remoteDevices"), devices);
    return patch;
}

QVariantMap tickPatch(bool active, const RemoteState &state)
{
    QVariantMap patch;
    if (!active)
        return patch;
    patch.insert(QStringLiteral("playing"), state.valid && state.playing);
    patch.insert(QStringLiteral("position"), state.position);
    patch.insert(QStringLiteral("duration"), state.duration);
    if (!state.trackId.isEmpty())
        patch.insert(QStringLiteral("trackId"), state.trackId);
    if (state.volume >= 0)
        patch.insert(QStringLiteral("volume"), state.volume);
    if (!state.device.isEmpty())
        patch.insert(QStringLiteral("device"), state.device);
    return patch;
}

} // namespace SourceRemote

namespace SourceLyrics {

Parsed convert(const QVariant &value, const LrcParser &parseLrc)
{
    Parsed parsed;
    const QVariantMap lyrics = value.toMap();

    // 两份独立 LRC 不能简单拼接，缺少某句译文时也要保留正文下标。
    const QString lrc = lyrics.value(QStringLiteral("lrc")).toString();
    if (!lrc.isEmpty() && parseLrc) {
        auto body = parseLrc(lrc);
        if (!body.lines.isEmpty()) {
            const QString translation = lyrics.value(QStringLiteral("translation")).toString();
            if (translation.isEmpty())
                return body;
            const auto translated = parseLrc(translation);
            QHash<qint64, QString> byTime;
            for (const auto &line : translated.lines) {
                const auto row = line.toMap();
                const auto text = row.value(QStringLiteral("text")).toString();
                if (!text.isEmpty())
                    byTime.insert(row.value(QStringLiteral("time")).toLongLong(), text);
            }
            for (qsizetype i = 0; i < body.lines.size(); ++i) {
                const auto time = body.lines.at(i).toMap().value(QStringLiteral("time")).toLongLong();
                const auto it = byTime.constFind(time);
                if (it == byTime.cend())
                    continue;
                if (body.translate.isEmpty())
                    body.translate.fill(QString(), body.lines.size());
                body.translate[i] = *it;
            }
            return body;
        }
    }

    const QVariantList lines = lyrics.value(QStringLiteral("lines")).toList();
    parsed.lines.reserve(lines.size());
    bool anyTranslation = false;
    QList<QPair<qint64, Parsed>> timed;   // 歌词 lines 不保证有序，先收齐再排
    timed.reserve(lines.size());
    for (const QVariant &entry : lines) {
        const QVariantMap line = entry.toMap();
        const qint64 start = line.value(QStringLiteral("start")).toLongLong();
        QString text = line.value(QStringLiteral("text")).toString();
        const QVariantList words = line.value(QStringLiteral("words")).toList();
        QVariantList info;
        if (!words.isEmpty()) {
            // 逐字：word 时间是绝对 ms，快照中的 offset 相对行首、duration 为时长
            QString joined;
            info.reserve(words.size());
            for (const QVariant &wordEntry : words) {
                const QVariantMap word = wordEntry.toMap();
                const qint64 wordStart = word.value(QStringLiteral("start")).toLongLong();
                const qint64 wordEnd = word.value(QStringLiteral("end")).toLongLong();
                const QString wordText = word.value(QStringLiteral("text")).toString();
                info.append(QVariantMap{
                    {QStringLiteral("offset"), qMax<qint64>(0, wordStart - start)},
                    {QStringLiteral("duration"), qMax<qint64>(0, wordEnd - wordStart)},
                    {QStringLiteral("text"), wordText}
                });
                joined += wordText;
            }
            if (text.isEmpty())
                text = joined;
        }
        const QString translation = line.value(QStringLiteral("translation")).toString();
        anyTranslation = anyTranslation || !translation.isEmpty();
        timed.append({start, Parsed{{QVariantMap{
            {QStringLiteral("time"), start},
            {QStringLiteral("text"), text},
            // 与在线歌词契约一致：无逐字时 info 为 null（整行高亮）
            {QStringLiteral("info"), info.isEmpty() ? QVariant() : QVariant(info)}
        }}, translation.isEmpty() ? QVariantList{} : QVariantList{translation}}});
    }
    if (timed.isEmpty())
        return parsed;
    std::stable_sort(timed.begin(), timed.end(),
                     [](const auto &a, const auto &b) { return a.first < b.first; });
    parsed.lines.reserve(timed.size());
    if (anyTranslation)
        parsed.translate.reserve(timed.size());
    for (const auto &row : timed) {
        parsed.lines.append(row.second.lines);
        if (anyTranslation)
            parsed.translate.append(row.second.translate.isEmpty()
                                        ? QVariant(QString())
                                        : row.second.translate.first());
    }
    return parsed;
}

} // namespace SourceLyrics
