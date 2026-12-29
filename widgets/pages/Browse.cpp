// SPDX-License-Identifier: Apache-2.0

#include "Browse.h"
#include "SourceDownloads.h"

#include "CachedPage.h"
#include "api/SourceCatalog.h"
#include "cpp/MediaIdentity.h"
#include "cpp/playback/Playback.h"
#include "cpp/QueueModel.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWToolTip.h"

#include <QJsonArray>

namespace Browse {

namespace {

// IPC 回包可能包含多种 Qt 容器，统一转换为 QVariantList。
QVariantList asList(const QVariant &v)
{
    if (v.typeId() == QMetaType::QVariantList)
        return v.toList();
    if (v.typeId() == QMetaType::QJsonArray) {
        QVariantList out;
        const QJsonArray arr = v.toJsonArray();
        out.reserve(arr.size());
        for (const auto &e : arr)
            out.append(e.toVariant());
        return out;
    }
    return {};
}

QString firstImage(const QVariantList &list)
{
    for (const QVariant &e : list) {
        const QString url = e.toMap().value(QStringLiteral("imageUrl")).toString();
        if (!url.isEmpty())
            return url;
    }
    return QString();
}

QString joinArtistNames(const QVariantList &artists)
{
    QStringList names;
    for (const QVariant &e : artists) {
        const QString n = e.toMap().value(QStringLiteral("name")).toString();
        if (!n.isEmpty())
            names.append(n);
    }
    return names.join(QStringLiteral(", "));
}

// 将插件曲目转为播放队列所需的字段。
QVariantMap convertTrack(const QVariantMap &t, int sourceHandle)
{
    const QVariantList artists = asList(t.value(QStringLiteral("artists")));
    const QVariantMap album = t.value(QStringLiteral("album")).toMap();
    const QString id = t.value(QStringLiteral("id")).toString();
    QVariantMap row;
    row.insert(QStringLiteral("hash"), id);
    row.insert(QStringLiteral("id"), id);
    row.insert(QStringLiteral("title"), t.value(QStringLiteral("name")));
    row.insert(QStringLiteral("artist"), joinArtistNames(artists));
    row.insert(QStringLiteral("album"), album.value(QStringLiteral("name")));
    QString cover = album.value(QStringLiteral("imageUrl")).toString();
    if (cover.isEmpty())
        cover = firstImage(artists);
    row.insert(QStringLiteral("cover"), cover);
    row.insert(QStringLiteral("duration"), t.value(QStringLiteral("duration")).toLongLong());
    row.insert(QStringLiteral("source"), sourceHandle);
    row.insert("unavailable", t.value("unavailable").toBool());
    // 节目分集保留音源提供的发布日期字符串。
    const auto published = t.value("published").toString().trimmed();
    if (!published.isEmpty() && published != "0000-00-00")
        row.insert("published", published);
    // 无 ID 的歌手只显示文字。
    QVariantList artistRows;
    for (const QVariant &e : artists) {
        const QVariantMap a = e.toMap();
        const QString name = a.value(QStringLiteral("name")).toString();
        if (name.isEmpty())
            continue;
        QVariantMap ar;
        ar.insert(QStringLiteral("id"), a.value(QStringLiteral("id")).toString());
        ar.insert(QStringLiteral("name"), name);
        artistRows.append(ar);
    }
    row.insert(QStringLiteral("artists"), artistRows);
    row.insert(QStringLiteral("albumId"), album.value(QStringLiteral("id")).toString());
    return row;
}

// 有效数量大于零时才在副标题中显示曲目数或集数。
QVariantMap convertCard(const QVariantMap &item, const QString &kind)
{
    const QVariantList artists = asList(item.value(QStringLiteral("artists")));
    const QStringList artistNames = [&] {
        QStringList out;
        for (const QVariant &e : artists) {
            const QString n = e.toMap().value(QStringLiteral("name")).toString();
            if (!n.isEmpty())
                out.append(n);
        }
        return out;
    }();
    // 曲目数取可用字段的最大值。除 trackCount、episodeCount、count 外，
    // 守护进程返回的首页推荐歌单也可能将数量放在 duration 中。
    const bool hasCount = item.contains(QStringLiteral("trackCount"))
        || item.contains(QStringLiteral("episodeCount"))
        || item.contains(QStringLiteral("count"))
        || item.contains(QStringLiteral("duration"));
    const qint64 count = hasCount ? qMax(item.value(QStringLiteral("trackCount")).toLongLong(),
                                         qMax(item.value(QStringLiteral("episodeCount")).toLongLong(),
                                              qMax(item.value(QStringLiteral("count")).toLongLong(),
                                                   item.value(QStringLiteral("duration")).toLongLong())))
                                  : 0;
    const QString owner = item.value(QStringLiteral("owner")).toString().isEmpty()
        ? item.value(QStringLiteral("publisher")).toString()
        : item.value(QStringLiteral("owner")).toString();
    const QString released = item.value(QStringLiteral("released")).toString();
    QString subtitle = item.value(QStringLiteral("description")).toString();
    if (subtitle.isEmpty())
        subtitle = item.value(QStringLiteral("subtitle")).toString();
    QStringList parts;
    if (kind == QLatin1String("playlists")) {
        if (count > 0)
            parts.append(QStringLiteral("%1 首").arg(count));
        if (!owner.isEmpty())
            parts.append(owner);
        subtitle = parts.join(QStringLiteral(" · "));
    } else if (kind == QLatin1String("albums")) {
        if (!artistNames.isEmpty())
            parts.append(artistNames.join(QStringLiteral(", ")));
        if (released.length() >= 4)
            parts.append(released.left(4));
        subtitle = parts.join(QStringLiteral(" · "));
    } else if (kind == QLatin1String("shows")) {
        if (count > 0)
            parts.append(QStringLiteral("%1 集").arg(count));
        if (!owner.isEmpty())
            parts.append(owner);
        subtitle = parts.join(QStringLiteral(" · "));
    }
    QVariantMap card;
    card.insert(QStringLiteral("kind"), kind);
    card.insert(QStringLiteral("hash"), item.value(QStringLiteral("id")).toString());
    card.insert(QStringLiteral("title"), item.value(QStringLiteral("name")).toString());
    card.insert(QStringLiteral("cover"), item.value(QStringLiteral("imageUrl")).toString());
    card.insert(QStringLiteral("count"), count);
    QString artistFallback = artistNames.isEmpty()
        ? item.value(QStringLiteral("artist")).toString() : QString();
    if (artistFallback.isEmpty())
        artistFallback = owner;
    card.insert(QStringLiteral("artist"),
                artistNames.isEmpty() ? artistFallback
                                      : artistNames.join(QStringLiteral(", ")));
    card.insert(QStringLiteral("subtitle"), subtitle);
    card.insert(QStringLiteral("released"), released);
    return card;
}

// 根据数组元素的字段识别媒体类别。
QString classifyArray(const QVariantList &list)
{
    if (list.isEmpty())
        return QStringLiteral("tracks");
    const QVariantMap item = list.first().toMap();
    if (item.contains(QStringLiteral("duration"))
        || item.contains(QStringLiteral("album")) || item.contains(QStringLiteral("artists")))
        return QStringLiteral("tracks");
    if (item.contains(QStringLiteral("trackCount")))
        return QStringLiteral("playlists");
    if (item.contains(QStringLiteral("episodeCount"))
        || item.contains(QStringLiteral("publisher")))
        return QStringLiteral("shows");
    if (item.contains(QStringLiteral("released")))
        return QStringLiteral("albums");
    if (item.contains(QStringLiteral("following")))
        return QStringLiteral("artists");
    return QStringLiteral("stations");
}

Section normalizeSection(const QVariantMap &map)
{
    Section s;
    s.title = map.value(QStringLiteral("title")).toString();
    s.morePage = map.value(QStringLiteral("morePage")).toString();
    s.empty = map.value(QStringLiteral("empty")).toString();
    s.subtitle = map.value(QStringLiteral("subtitle")).toString();
    // 曲目行的 source 句柄在归一阶段没有页面上下文——统一按 -1 占位；
    // 播放入口（playTrack/enqueue/queueRows）按页面 sourceId 现算句柄。
    const QList<QPair<const char *, QString>> keys = {
        { "tracks", QStringLiteral("tracks") },
        { "albums", QStringLiteral("albums") },
        { "artists", QStringLiteral("artists") },
        { "playlists", QStringLiteral("playlists") },
        { "shows", QStringLiteral("shows") },
        { "stations", QStringLiteral("stations") },
    };
    for (const auto &k : keys) {
        const QVariantList list = asList(map.value(QLatin1String(k.first)));
        if (list.isEmpty())
            continue;
        const QString kind = k.second;
        QVariantList converted;
        converted.reserve(list.size());
        for (const QVariant &e : list) {
            if (kind == QLatin1String("tracks"))
                converted.append(convertTrack(e.toMap(), -1));
            else if (kind == QLatin1String("stations"))
                converted.append(e.toMap());
            else
                converted.append(convertCard(e.toMap(), kind));
        }
        if (kind == QLatin1String("tracks"))
            s.tracks = converted;
        else if (kind == QLatin1String("albums"))
            s.albums = converted;
        else if (kind == QLatin1String("artists"))
            s.artists = converted;
        else if (kind == QLatin1String("playlists"))
            s.playlists = converted;
        else if (kind == QLatin1String("shows"))
            s.shows = converted;
        else if (kind == QLatin1String("stations"))
            s.stations = converted;
    }
    // ShowPage 的剧集列表叫 episodes（同为曲目）
    if (s.tracks.isEmpty()) {
        const QVariantList episodes = asList(map.value(QStringLiteral("episodes")));
        for (const QVariant &e : episodes)
            s.tracks.append(convertTrack(e.toMap(), -1));
    }
    s.links = asList(map.value(QStringLiteral("links")));
    s.hasContent = !s.tracks.isEmpty() || !s.albums.isEmpty() || !s.artists.isEmpty()
        || !s.playlists.isEmpty() || !s.shows.isEmpty() || !s.stations.isEmpty()
        || !s.links.isEmpty();
    return s;
}

QString nested(const QVariantMap &map, const QString &key, const QString &field)
{
    const QVariantMap inner = map.value(key).toMap();
    return inner.value(field).toString();
}

} // namespace

BrowseData normalize(const QVariant &value, const QString &page)
{
    BrowseData out;
    const QVariantMap map = value.toMap();

    // 详情页 meta 行（owner·歌手·年份·N 首，逐层兜底）
    QStringList metaParts;
    QString owner = map.value(QStringLiteral("owner")).toString();
    if (owner.isEmpty())
        owner = nested(map, QStringLiteral("show"), QStringLiteral("publisher"));
    if (owner.isEmpty())
        owner = map.value(QStringLiteral("publisher")).toString();
    if (!owner.isEmpty())
        metaParts.append(owner);
    QVariantList artistSrc = map.value(QStringLiteral("artists")).toList();
    if (artistSrc.isEmpty())
        artistSrc = map.value(QStringLiteral("album")).toMap()
                        .value(QStringLiteral("artists")).toList();
    const QString artistLine = joinArtistNames(artistSrc);
    if (!artistLine.isEmpty())
        metaParts.append(artistLine);
    const QString released = nested(map, QStringLiteral("album"), QStringLiteral("released"));
    if (!released.isEmpty())
        metaParts.append(released.left(4));
    const bool hasCount = map.contains(QStringLiteral("trackCount"))
        || map.contains(QStringLiteral("episodeCount"));
    const qint64 count = hasCount ? qMax(map.value(QStringLiteral("trackCount")).toLongLong(),
                                         map.value(QStringLiteral("episodeCount")).toLongLong())
                                  : 0;
    if (count > 0)
        metaParts.append(QStringLiteral("%1 首").arg(count));
    out.meta = metaParts.join(QStringLiteral(" · "));

    const QVariantList sections = asList(map.value(QStringLiteral("sections")));
    const QVariantList bare = asList(value);   // 裸数组（tracks 顶层数组等）
    if (!sections.isEmpty()) {
        for (const QVariant &e : sections)
            out.sections.append(normalizeSection(e.toMap()));
    } else if (!bare.isEmpty()) {
        QVariantMap kinded;
        kinded.insert(classifyArray(bare), bare);
        out.sections.append(normalizeSection(kinded));
    } else {
        out.sections.append(normalizeSection(map));
    }

    out.title = map.value(QStringLiteral("title")).toString();
    if (out.title.isEmpty())
        out.title = nested(map, QStringLiteral("artist"), QStringLiteral("name"));
    if (out.title.isEmpty())
        out.title = nested(map, QStringLiteral("album"), QStringLiteral("name"));
    if (out.title.isEmpty())
        out.title = nested(map, QStringLiteral("show"), QStringLiteral("name"));
    if (out.title.isEmpty())
        out.title = map.value(QStringLiteral("name")).toString();

    out.subtitle = map.value(QStringLiteral("subtitle")).toString();
    if (out.subtitle.isEmpty())
        out.subtitle = map.value(QStringLiteral("description")).toString();
    out.description = map.value(QStringLiteral("description")).toString();
    if (out.description.isEmpty())
        out.description = nested(map, QStringLiteral("album"), QStringLiteral("description"));
    if (out.description.isEmpty())
        out.description = nested(map, QStringLiteral("artist"), QStringLiteral("description"));
    if (out.description.isEmpty())
        out.description = nested(map, QStringLiteral("show"), QStringLiteral("description"));
    out.imageUrl = map.value(QStringLiteral("imageUrl")).toString();
    if (out.imageUrl.isEmpty())
        out.imageUrl = nested(map, QStringLiteral("artist"), QStringLiteral("imageUrl"));
    if (out.imageUrl.isEmpty())
        out.imageUrl = nested(map, QStringLiteral("album"), QStringLiteral("imageUrl"));
    if (out.imageUrl.isEmpty())
        out.imageUrl = nested(map, QStringLiteral("show"), QStringLiteral("imageUrl"));

    // A signed-in source may put supplementary picks before the section
    // named by the page. The heading and its actions must address that section.
    if (!page.isEmpty() && !out.title.isEmpty() && sections.size() > 1) {
        int primary = -1;
        for (int i = 0; i < sections.size(); ++i) {
            const auto &section = out.sections.at(i);
            if (section.title != out.title)
                continue;
            const auto raw = sections.at(i).toMap();
            if (!raw.contains("tracks") && !raw.contains("episodes") && section.empty.isEmpty())
                continue;
            if (primary >= 0) {
                primary = -1; // Ambiguous headings: keep the original order.
                break;
            }
            primary = i;
        }
        if (primary >= 0) {
            out.sections[primary].primary = true;
            out.sections.move(primary, 0);
        }
    }
    // 详情回包没带 count 时按归一曲量兜底
    if (out.meta.isEmpty()) {
        const auto tracks = firstTrackRows(out);
        if (!tracks.isEmpty())
            out.meta = QStringLiteral("%1 首").arg(tracks.size());
    }
    return out;
}

QVariantList firstTrackRows(const BrowseData &data)
{
    for (const Section &s : data.sections) {
        if (s.primary || !s.tracks.isEmpty())
            return s.tracks;
    }
    return {};
}

QString navigationIcon(const QVariantMap &item, const QString &fallback)
{
    static const QHash<QString, QString> kNavIcons = {
        { QStringLiteral("home"), QStringLiteral("home") },
        { QStringLiteral("cloud"), QStringLiteral("cloud") },
        { QStringLiteral("liked"), QStringLiteral("heart") },
        { QStringLiteral("heart"), QStringLiteral("heart") },
        { QStringLiteral("savedAlbums"), QStringLiteral("disc") },
        { QStringLiteral("album"), QStringLiteral("disc") },
        { QStringLiteral("stations"), QStringLiteral("radio") },
        { QStringLiteral("radio"), QStringLiteral("radio") },
        { QStringLiteral("shows"), QStringLiteral("podcast") },
        { QStringLiteral("podcast"), QStringLiteral("podcast") },
        { QStringLiteral("search"), QStringLiteral("search") },
        { QStringLiteral("playlist"), QStringLiteral("list-music") },
        { QStringLiteral("star"), QStringLiteral("star") },
        { QStringLiteral("calendar"), QStringLiteral("calendar") },
        { QStringLiteral("chart"), QStringLiteral("chart-bar") },
        { QStringLiteral("headphones"), QStringLiteral("headphones") },
        { QStringLiteral("artist"), QStringLiteral("user") },
        { QStringLiteral("user"), QStringLiteral("user") },
        { QStringLiteral("note"), QStringLiteral("music") },
        { QStringLiteral("disc"), QStringLiteral("disc") },
    };

    const auto icon = item.value("icon").toString();
    const auto builtin = item.value("builtin").toString();
    const auto page = item.value("page").toString().section(':', 0, 0);
    // Some manifests use a generic playlist glyph for cloud storage.
    if (page == "cloud" && (icon.isEmpty() || icon == "playlist"))
        return QStringLiteral("cloud");
    if (const auto it = kNavIcons.constFind(icon); it != kNavIcons.cend())
        return it.value();
    if (const auto it = kNavIcons.constFind(builtin); it != kNavIcons.cend())
        return it.value();

    // Older links may only include a route and a label. These hints never
    // change the route or decide which plugin operation to invoke.
    static const QHash<QString, QString> hints = {
        {"charts", "chart-bar"}, {"fm", "radio"}, {"audiobooks", "podcast"},
        {"scene", "headphones"}, {"theme", "list-music"}, {"singers", "user"},
        {"hot", "search"},
    };
    return hints.value(page, fallback);
}

QString detailKind(const QString &cardKind)
{
    static const QHash<QString, QString> table = {
        { QStringLiteral("playlists"), QStringLiteral("playlist") },
        { QStringLiteral("albums"), QStringLiteral("album") },
        { QStringLiteral("artists"), QStringLiteral("artist") },
        { QStringLiteral("shows"), QStringLiteral("show") },
        { QStringLiteral("stations"), QStringLiteral("stationNext") },
    };
    return table.value(cardKind, cardKind);
}

void playTrack(const QVariantMap &trackRow, const QString &sourceId)
{
    const QString hash = trackRow.value(QStringLiteral("hash")).toString();
    if (hash.isEmpty())
        return;
    const int handle = MediaIdentity::handle(sourceId);
    if (handle < 0) {
        QWTip::show(SourceCatalog::instance()->sourceName(sourceId)
                        + QStringLiteral(" 目录未就绪，稍后再试"), 2);
        return;
    }
    SourceDownloads::remember(handle, trackRow);
    Playback::create(nullptr, nullptr)
        ->playItem(trackRow.value(QStringLiteral("title")).toString(), hash,
                   trackRow.value(QStringLiteral("artist")).toString(), handle,
                   trackRow.value("cover").toString());
}

void enqueueTrack(const QVariantMap &trackRow, const QString &sourceId, bool next)
{
    const QString hash = trackRow.value(QStringLiteral("hash")).toString();
    if (hash.isEmpty())
        return;
    const int handle = MediaIdentity::handle(sourceId);
    if (handle < 0)
        return;
    SourceDownloads::remember(handle, trackRow);
    Playback *pb = Playback::create(nullptr, nullptr);
    const QString title = trackRow.value(QStringLiteral("title")).toString();
    const QString artist = trackRow.value(QStringLiteral("artist")).toString();
    if (next)
        pb->playNext(title, hash, artist, handle, trackRow.value("cover").toString());
    else
        pb->enqueue(title, hash, artist, handle, trackRow.value("cover").toString());
}

int queueRows(const QVariantList &trackRows, const QString &sourceId, bool play)
{
    if (trackRows.isEmpty())
        return 0;
    const int handle = MediaIdentity::handle(sourceId);
    if (handle < 0) {
        QWTip::show(SourceCatalog::instance()->sourceName(sourceId)
                        + QStringLiteral(" 目录未就绪，稍后再试"), 2);
        return 0;
    }
    // Bound individual IPC messages, not the number of loaded tracks.
    constexpr int kBatchSize = 200;
    QueueModel *queue = Playback::create(nullptr, nullptr)->queue();
    int added = 0;
    QString first;
    QVariantList batch;
    batch.reserve(qMin<int>(trackRows.size(), kBatchSize));
    for (const auto &track : trackRows) {
        const QVariantMap r = track.toMap();
        const QString hash = r.value(QStringLiteral("hash")).toString();
        if (hash.isEmpty())
            continue;
        QVariantMap row;
        SourceDownloads::remember(handle, r);
        row.insert(QStringLiteral("name"), r.value(QStringLiteral("title")).toString());
        row.insert(QStringLiteral("path"), hash);
        row.insert(QStringLiteral("artist"), r.value(QStringLiteral("artist")).toString());
        row.insert(QStringLiteral("source"), handle);
        row.insert(QStringLiteral("cover"), r.value(QStringLiteral("cover")));
        if (first.isEmpty())
            first = hash;
        batch.append(row);
        if (batch.size() == kBatchSize) {
            added += queue->appendBatch(batch);
            batch.clear();
        }
    }
    if (first.isEmpty())
        return 0;
    if (!batch.isEmpty())
        added += queue->appendBatch(batch);
    if (play) {
        // A previous card play may already have enqueued the first page.
        const int start = queue->indexOfPath(first, handle);
        if (start >= 0)
            Playback::create(nullptr, nullptr)->playIndex(start);
    }
    if (added)
        QWTip::show(QStringLiteral("已加入播放列表 %1 首").arg(added), 1);
    else if (!play)
        QWTip::show(QStringLiteral("都已在播放列表中"), 1);
    return added;
}

void playCard(const QVariantMap &card, const QString &sourceId)
{
    const QString hash = card.value(QStringLiteral("hash")).toString();
    if (hash.isEmpty())
        return;
    const QString kind = detailKind(card.value(QStringLiteral("kind")).toString());
    if (kind == "show") {
        PageCache::instance()->forPlayback(sourceId, hash, [sourceId](const PageCache::Entry &e) {
            if (e.revision)
                queueRows(e.value.toList(), sourceId, true);
            else
                QWTip::show(e.error, 2);
        });
        return;
    }
    SourceCatalog::instance()->request(
        sourceId, kind, {{QStringLiteral("id"), hash}}, 20000,
        [sourceId](const SourceCatalog::Reply &r) {
            if (!r.ok) {
                QWTip::show(r.message.isEmpty()
                                ? SourceCatalog::instance()->errorText(r.code, sourceId)
                                : r.message, 2);
                return;
            }
            queueRows(firstTrackRows(normalize(r.value)), sourceId, true);
        });
}

void playLink(const QString &page, const QString &sourceId)
{
    if (page.isEmpty())
        return;
    SourceCatalog::instance()->request(
        sourceId, QStringLiteral("browse"), {{QStringLiteral("page"), page}}, 20000,
        [sourceId, page](const SourceCatalog::Reply &r) {
            if (!r.ok) {
                QWTip::show(r.message.isEmpty()
                                ? SourceCatalog::instance()->errorText(r.code, sourceId)
                                : r.message, 2);
                return;
            }
            queueRows(firstTrackRows(normalize(r.value, page)), sourceId, true);
        });
}

} // namespace Browse
