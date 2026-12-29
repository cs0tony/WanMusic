// SPDX-License-Identifier: Apache-2.0

#include "MygoConvert.h"

#include "ApiActions.h"
#include "ApiCommon.h"
#include "cpp/sources/SourceRemote.h"

#include <QRegularExpression>

namespace MygoConvert {

namespace {

QString joinArtists(const QVariantList &artists)
{
    QStringList names;
    names.reserve(artists.size());
    for (const QVariant &entry : artists)
        names.append(entry.toMap().value(QStringLiteral("name")).toString());
    return names.join(QStringLiteral(", "));
}

QString firstImageUrl(const QVariantList &candidates)
{
    for (const QVariant &entry : candidates) {
        const QString url = entry.toMap().value(QStringLiteral("imageUrl")).toString();
        if (!url.isEmpty())
            return url;
    }
    return QString();
}

qint64 pageOffset(const QVariantMap &args)
{
    const int page = qMax(1, ApiArg::intValue(args, ApiArg::Page, 1));
    const int pageSize = qMax(1, ApiArg::intValue(args, ApiArg::PageSize, 20));
    return qint64(page - 1) * pageSize;
}

} // namespace

bool mapAction(const QString &action, const QVariantMap &args, SourceCall *out)
{
    if (!out)
        return false;
    SourceCall call;
    if (action == ApiAction::SearchSongs) {
        call.kind = args.value(QStringLiteral("kind")).toString();
        call.method = QStringLiteral("search");
        call.args = {{QStringLiteral("query"), ApiArg::stringValue(args, ApiArg::Keyword)},
                     {QStringLiteral("kind"), call.kind},
                     {QStringLiteral("offset"), args.value(QStringLiteral("offset")).toInt()}};
    } else if (action == ApiAction::PlaylistSongs) {
        call.method = QStringLiteral("playlist");
        call.args = {{QStringLiteral("id"), ApiArg::stringValue(args, ApiArg::ListId)}};
    } else if (action == ApiAction::LyricInfo) {
        call.method = QStringLiteral("lyrics");
        call.args = {{QStringLiteral("id"), ApiArg::stringValue(args, ApiArg::Hash)}};
    } else if (action == ApiAction::Comments) {
        call.method = QStringLiteral("comments");
        call.args = {{QStringLiteral("trackId"), ApiArg::stringValue(args, ApiArg::Hash)},
                     {QStringLiteral("offset"), pageOffset(args)}};
    } else if (action == ApiAction::UserPlaylists) {
        call.method = QStringLiteral("playlists");
    } else if (action == ApiAction::UserFavoriteSongs) {
        call.method = QStringLiteral("liked");
        call.args = {{QStringLiteral("offset"), pageOffset(args)}};
    } else if (action == ApiAction::SingerSongs) {
        call.method = QStringLiteral("artist");
        call.args = {{QStringLiteral("id"), ApiArg::stringValue(args, ApiArg::SingerId)}};
    } else if (action == ApiAction::RecommendSongs) {
        // 每日推荐映射为 recent，音源未导出该方法时返回 unsupported。
        call.method = QStringLiteral("recent");
    } else {
        return false;
    }
    *out = call;
    return true;
}

bool supportsAction(const QVariantMap &sourceInfo, const QString &action)
{
    const QStringList exports = sourceInfo.value(QStringLiteral("exports")).toStringList();
    const bool pending = sourceInfo.value(QStringLiteral("exportsPending")).toBool();

    SourceCall call;
    if (!mapAction(action, {}, &call))
        return false;
    if (ApiAction::isAccountAction(action) && !sourceInfo.value(QStringLiteral("loggedIn")).toBool())
        return false;
    return pending || exports.contains(call.method);
}

QString errorText(const QString &code, const QString &sourceName)
{
    QString base;
    if (code == QLatin1String("signIn"))
        base = QStringLiteral("请先登录");
    else if (code == QLatin1String("setup"))
        base = QStringLiteral("需要先完成设置");
    else if (code == QLatin1String("unavailable"))
        base = QStringLiteral("暂时无法播放");
    else if (code == QLatin1String("unsupported"))
        base = QStringLiteral("该源不支持此操作");
    else
        base = QStringLiteral("操作失败，请稍后重试"); // timeout/interrupt/engine/cancel 及未知码
    return sourceName.isEmpty() ? base : QStringLiteral("%1：%2").arg(sourceName, base);
}

QVariantMap song(const QVariantMap &track)
{
    const QVariantList artists = track.value(QStringLiteral("artists")).toList();
    const QVariantMap albumMap = track.value(QStringLiteral("album")).toMap();
    const QString id = track.value(QStringLiteral("id")).toString();
    QVariantMap item;
    item.insert(ApiCommon::kHash, id);
    item.insert(ApiCommon::kHashHq, id);
    item.insert(ApiCommon::kHashSq, id);
    item.insert(QStringLiteral("id"), id);
    item.insert(ApiCommon::kTitle, track.value(QStringLiteral("name")));
    item.insert(ApiCommon::kArtist, joinArtists(artists));
    item.insert(ApiCommon::kAlbum, albumMap.value(QStringLiteral("name")));
    QString cover = albumMap.value(QStringLiteral("imageUrl")).toString();
    if (cover.isEmpty())
        cover = firstImageUrl(artists);
    item.insert(ApiCommon::kCover, cover);
    item.insert("unavailable", track.value("unavailable").toBool());
    item.insert(ApiCommon::kDuration, track.value(QStringLiteral("duration")).toLongLong());
    item.insert(ApiCommon::kPaytype, ApiCommon::kPaytypeFree);
    item.insert(ApiCommon::kPlaycount, 0);
    // 歌手和专辑的 id 用于打开详情。忽略无名歌手，保留有名但缺 id 的歌手供纯文本展示。
    QVariantList artistRows;
    artistRows.reserve(artists.size());
    for (const QVariant &entry : artists) {
        const QVariantMap artist = entry.toMap();
        const QString name = artist.value(QStringLiteral("name")).toString();
        if (name.isEmpty())
            continue;
        artistRows.append(QVariantMap{{QStringLiteral("id"),
                                       artist.value(QStringLiteral("id")).toString()},
                                      {QStringLiteral("name"), name}});
    }
    item.insert(QStringLiteral("artists"), artistRows);
    item.insert(QStringLiteral("albumId"), albumMap.value(QStringLiteral("id")).toString());
    if (track.contains(QStringLiteral("url")))
        item.insert(QStringLiteral("url"), track.value(QStringLiteral("url")));
    return item;
}

QVariantList songs(const QVariantList &tracks)
{
    QVariantList result;
    result.reserve(tracks.size());
    for (const QVariant &entry : tracks)
        result.append(song(entry.toMap()));
    return result;
}

QVariantMap playlist(const QVariantMap &item)
{
    const QString id = item.value(QStringLiteral("id")).toString();
    return {{ApiCommon::kHash, id},
            {QStringLiteral("id"), id},
            {ApiCommon::kTitle, item.value(QStringLiteral("name"))},
            {ApiCommon::kCover, item.value(QStringLiteral("imageUrl"))},
            {QStringLiteral("count"), item.value(QStringLiteral("trackCount"))},
            {QStringLiteral("mine"), item.value(QStringLiteral("mine"), false)},
            {QStringLiteral("saved"), item.value(QStringLiteral("saved"), false)}};
}

QVariantList playlists(const QVariantList &items)
{
    QVariantList result;
    result.reserve(items.size());
    for (const QVariant &entry : items)
        result.append(playlist(entry.toMap()));
    return result;
}

QVariantMap album(const QVariantMap &item)
{
    const QString id = item.value(QStringLiteral("id")).toString();
    QVariantMap out{{ApiCommon::kHash, id},
                    {QStringLiteral("id"), id},
                    {ApiCommon::kTitle, item.value(QStringLiteral("name"))},
                    {ApiCommon::kCover, item.value(QStringLiteral("imageUrl"))}};
    const QVariantList artistList = item.value(QStringLiteral("artists")).toList();
    if (!artistList.isEmpty())
        out.insert(ApiCommon::kArtist, joinArtists(artistList));
    else if (item.contains(QStringLiteral("artist")))
        out.insert(ApiCommon::kArtist, item.value(QStringLiteral("artist")));
    if (item.contains(QStringLiteral("released")))
        out.insert(QStringLiteral("publishTime"), item.value(QStringLiteral("released")));
    return out;
}

QVariantList albums(const QVariantList &items)
{
    QVariantList result;
    result.reserve(items.size());
    for (const QVariant &entry : items)
        result.append(album(entry.toMap()));
    return result;
}

QVariantMap artist(const QVariantMap &item)
{
    const QString id = item.value(QStringLiteral("id")).toString();
    return {{ApiCommon::kHash, id},
            {QStringLiteral("id"), id},
            {ApiCommon::kTitle, item.value(QStringLiteral("name"))},
            {ApiCommon::kCover, item.value(QStringLiteral("imageUrl"))},
            {QStringLiteral("following"), item.value(QStringLiteral("following"), false)}};
}

QVariantList artists(const QVariantList &items)
{
    QVariantList result;
    result.reserve(items.size());
    for (const QVariant &entry : items)
        result.append(artist(entry.toMap()));
    return result;
}

QVariantMap show(const QVariantMap &item)
{
    const QString id = item.value(QStringLiteral("id")).toString();
    return {{ApiCommon::kHash, id},
            {QStringLiteral("id"), id},
            {ApiCommon::kTitle, item.value(QStringLiteral("name"))},
            {ApiCommon::kCover, item.value(QStringLiteral("imageUrl"))},
            {QStringLiteral("count"), item.value(QStringLiteral("episodeCount"))},
            {QStringLiteral("publisher"), item.value(QStringLiteral("publisher"))},
            {QStringLiteral("description"), item.value(QStringLiteral("description"))},
            {QStringLiteral("subscribed"), item.value(QStringLiteral("subscribed"), false)}};
}

QVariantList shows(const QVariantList &items)
{
    QVariantList result;
    result.reserve(items.size());
    for (const QVariant &entry : items)
        result.append(show(entry.toMap()));
    return result;
}

QVariantMap station(const QVariantMap &item)
{
    const QString id = item.value(QStringLiteral("id")).toString();
    return {{ApiCommon::kHash, id},
            {QStringLiteral("id"), id},
            {ApiCommon::kTitle, item.value(QStringLiteral("name"))},
            {QStringLiteral("description"), item.value(QStringLiteral("description"))}};
}

QVariantList stations(const QVariantList &items)
{
    QVariantList result;
    result.reserve(items.size());
    for (const QVariant &entry : items)
        result.append(station(entry.toMap()));
    return result;
}

QVariantMap comment(const QVariantMap &item)
{
    // 老评论角色见 ApiCommon::comment：user/avatar/content/time/liked/replies。
    return {{QStringLiteral("user"), item.value(QStringLiteral("author"))},
            {QStringLiteral("avatar"), item.value(QStringLiteral("avatarUrl"), item.value(QStringLiteral("avatar")))},
            {QStringLiteral("content"), item.value(QStringLiteral("text"))},
            {QStringLiteral("likedByMe"), item.value(QStringLiteral("liked"), item.value(QStringLiteral("likedByMe")))},
            {QStringLiteral("time"), item.value(QStringLiteral("time")).toLongLong()},
            {QStringLiteral("liked"), item.value(QStringLiteral("likes"))},
            {QStringLiteral("replies"), 0},
            {QStringLiteral("id"), item.value(QStringLiteral("id"))}};
}

QVariantList comments(const QVariantList &items)
{
    QVariantList result;
    result.reserve(items.size());
    for (const QVariant &entry : items)
        result.append(comment(entry.toMap()));
    return result;
}

QVariantList pickList(const QVariant &value, const QStringList &keys)
{
    if (value.typeId() == QMetaType::QVariantList)
        return value.toList();
    const QVariantMap map = value.toMap();
    for (const QString &key : keys) {
        const QVariant entry = map.value(key);
        if (entry.typeId() == QMetaType::QVariantList)
            return entry.toList();
    }
    return {};
}

bool pickMore(const QVariant &value)
{
    return value.toMap().value(QStringLiteral("more")).toBool();
}

QVariantMap searchResult(const QVariant &value, const QString &kind)
{
    const QVariantList items = pickList(value, {kind});
    QVariantList converted;
    if (kind == QLatin1String("playlists"))
        converted = playlists(items);
    else if (kind == QLatin1String("albums"))
        converted = albums(items);
    else if (kind == QLatin1String("artists"))
        converted = artists(items);
    else if (kind == QLatin1String("shows"))
        converted = shows(items);
    else
        converted = songs(items);
    return {{QStringLiteral("info"), converted}, {QStringLiteral("hasMore"), pickMore(value)}};
}

QVariantMap actionReply(const QString &action, const QVariant &value, const QVariantMap &args)
{
    QVariantMap data;
    if (action == ApiAction::LyricInfo) {
        const auto parsed = SourceLyrics::convert(value, [](const QString &text) {
            return SourceLyrics::Parsed{ApiCommon::parseLrc(text), {}};
        });
        data.insert(QStringLiteral("info"), parsed.lines);
        data.insert(QStringLiteral("translate"), parsed.translate);
        return data;
    }
    if (action == ApiAction::SearchSongs) {
        SourceCall call;
        mapAction(action, args, &call);
        return searchResult(value, call.kind.isEmpty() ? QStringLiteral("tracks") : call.kind);
    }
    if (action == ApiAction::Comments) {
        data.insert(QStringLiteral("info"),
                    comments(pickList(value, {QStringLiteral("comments"), QStringLiteral("list"),
                                              QStringLiteral("info")})));
        data.insert(QStringLiteral("hasMore"), pickMore(value));
        return data;
    }
    if (action == ApiAction::UserPlaylists) {
        data.insert(QStringLiteral("info"), playlists(pickList(value, {QStringLiteral("playlists"),
                                                                      QStringLiteral("list"),
                                                                      QStringLiteral("info")})));
        return data;
    }
    // 歌曲类回包：playlist/artist 的正文都叫 tracks；liked/recent 直接是数组。
    data.insert(QStringLiteral("info"),
                songs(pickList(value, {QStringLiteral("tracks"), QStringLiteral("songs"),
                                       QStringLiteral("list"), QStringLiteral("info")})));
    data.insert(QStringLiteral("hasMore"), pickMore(value));
    return data;
}

} // namespace MygoConvert
