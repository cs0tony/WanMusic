// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.

#include "SelfCheck.h"

#include "ApiActions.h"
#include "ApiCommon.h"
#include "ApiResultRouter.h"
#include "LyricTimeline.h"
#include "sources/SourceManifest.h"
#include "OnlineListModel.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QModelIndex>
#include <QSet>

namespace {

class Report
{
public:
    void check(bool ok, const QString &name, const QString &detail = QString())
    {
        if (ok) {
            ++passed;
            return;
        }
        ++failed;
        issues.append(detail.isEmpty() ? name : name + ": " + detail);
    }

    int passed = 0;
    int failed = 0;
    QStringList issues;
};

void checkSourceList(const SelfCheckContext &context, Report &report)
{
    report.check(!context.sources.isEmpty() || context.currentSource < 0, "empty catalog has selected source");
    report.check(context.sourceIds.size() == context.sources.size(),
                 "sourceIds size mismatch");
    report.check(context.sourceNames.size() == context.sources.size(),
                 "sourceNames size mismatch");

    QSet<int> ids;
    QSet<int> declaredIds;
    for (const QVariant &value : context.sourceIds)
        declaredIds.insert(value.toInt());
    report.check(declaredIds.size() == context.sourceIds.size(),
                 "duplicate sourceIds");
    for (int i = 0; i < context.sources.size(); ++i) {
        const QVariantMap source = context.sources.at(i).toMap();
        const int id = source.value("id").toInt();
        const QString name = source.value("name").toString();
        report.check(id >= 0, "negative source id");
        report.check(!ids.contains(id), "duplicate source id", QString::number(id));
        report.check(!name.isEmpty(), "empty source name", QString::number(id));
        if (i < context.sourceNames.size())
            report.check(context.sourceNames.at(i) == name,
                         "source name mismatch", QString::number(id));
        ids.insert(id);
        report.check(declaredIds.contains(id), "sourceIds missing source",
                     QString::number(id));
    }
    report.check(ids == declaredIds, "sourceIds/source list mismatch");
    report.check(context.currentSource < 0 || ids.contains(context.currentSource),
                 "unknown current source");
    report.check(context.pendingRequests >= 0, "negative pending request count");
    report.check(context.lyricTimesSorted, "lyric timeline is not sorted");
}

void checkNormalization(Report &report)
{
    const QVariantMap item = ApiCommon::normalizeItem(
        QVariantMap{{"name", "title"},
                    {"singer", "artist"},
                    {"pic", "cover"},
                    {"id", "hash"}});
    report.check(item.value(ApiCommon::kTitle).toString() == "title",
                 "normalize title");
    report.check(item.value(ApiCommon::kArtist).toString() == "artist",
                 "normalize artist");
    report.check(item.value(ApiCommon::kCover).toString() == "cover",
                 "normalize cover");
    report.check(item.value(ApiCommon::kHash).toString() == "hash",
                 "normalize hash");
    report.check(item.value(ApiCommon::kHashHq).toString() == "hash",
                 "normalize hashhq fallback");
}

void checkModel(Report &report)
{
    OnlineListModel model;
    model.append(QVariantList{
        QVariantMap{{"title", "a"},
                    {"hash", "h1"},
                    {"extra", "x"}},
        QVariantMap{{"title", "b"},
                    {"artist", "c"}}
    });
    report.check(model.rowCount() == 2, "model append count");
    const auto roles = model.roleNames();
    const int titleRole = roles.key(QByteArrayLiteral("title"));
    report.check(titleRole > 0, "model title role missing");
    report.check(model.data(model.index(1), titleRole).toString() == "b",
                 "model data lookup");
    report.check(model.get(0).value("extra").toString() == "x",
                 "model dynamic column");
    model.remove(0, 1);
    report.check(model.rowCount() == 1, "model remove count");
    model.clear();
    report.check(model.rowCount() == 0, "model clear count");
}

void checkRouter(const SelfCheckContext &context, Report &report)
{
    OnlineListModel songs;
    OnlineListModel menu;
    OnlineListModel comments;
    OnlineModels models;
    models.playlistSongs = &songs;
    models.playlistMenu = &menu;
    models.comments = &comments;

    ApiResultRouter router(models);
    router.setSongFilter(1);

    bool hasMore = false;
    QObject::connect(&router, &ApiResultRouter::commentsHasMoreChanged,
                     [&hasMore](bool value) { hasMore = value; });

    const QVariantList tracks{
        QVariantMap{{"title", "free"},
                    {"hash", "free-hash"},
                    {"paytype", ApiCommon::kPaytypeFree}},
        QVariantMap{{"title", "vip"},
                    {"hash", "vip-hash"},
                    {"paytype", ApiCommon::kPaytypePaid}}
    };
    report.check(router.route(ApiAction::PlaylistSongs,
                              QVariantMap{{"info", tracks}}, 0),
                 "router playlist route");
    report.check(songs.rowCount() == 1, "router paytype filter",
                 QString::number(songs.rowCount()));

    router.route(ApiAction::PlaylistMenu,
                 QVariantMap{{"info", QVariantList{
                     QVariantMap{{"title", "menu"},
                                 {"category", "cat"},
                                 {"id", 7}}}}},
                 0);
    report.check(menu.rowCount() == 1, "router menu size");
    report.check(menu.rowCount() == 0
                     || menu.get(0).value("id").toInt() == 7,
                 "router menu id");

    router.route(ApiAction::Comments,
                 QVariantMap{{"info", QVariantList{
                     QVariantMap{{"user", "u"},
                                 {"content", "c"}}}},
                             {"hasMore", true}},
                 0);
    report.check(comments.rowCount() == 1, "router comments count");
    report.check(hasMore, "router comments hasMore");
    report.check(!router.route("unknownAction", {}, 0),
                 "router unknown action should fail");
}

void checkProtocol(Report &report)
{
    report.check(ApiAction::isListAction(ApiAction::SearchSongs), "search list capability");
    report.check(!ApiAction::isListAction("unknownAction"), "unsupported list action");
    report.check(ApiAction::isAccountAction(ApiAction::UserFavoriteSongs), "private library capability");
    report.check(SourceManifest::isValidId("example.test"), "valid provider id");
    report.check(!SourceManifest::isValidId("../example"), "unsafe provider id");
    report.check(SourceManifest::reservedId() == QStringLiteral("local"), "reserved local source id");
}

void checkLyrics(Report &report)
{
    report.check(LyricTimeline::indexAt({}, 0) == 0, "lyric empty");
    const QList<qlonglong> times{100, 200, 300};
    report.check(LyricTimeline::indexAt(times, -1) == 0, "lyric before first");
    report.check(LyricTimeline::indexAt(times, 100) == 0, "lyric first");
    report.check(LyricTimeline::indexAt(times, 150) == 0, "lyric between");
    report.check(LyricTimeline::indexAt(times, 200) == 1, "lyric second");
    report.check(LyricTimeline::indexAt(times, 999) == 2, "lyric last");
}

} // namespace

QVariantMap ApiSelfCheck::run(const SelfCheckContext &context)
{
    QElapsedTimer timer;
    timer.start();

    Report report;
    checkSourceList(context, report);
    checkNormalization(report);
    checkModel(report);
    checkRouter(context, report);
    checkProtocol(report);
    checkLyrics(report);

    QVariantMap result;
    result.insert("ok", report.failed == 0);
    result.insert("passed", report.passed);
    result.insert("failed", report.failed);
    result.insert("issues", report.issues);
    result.insert("elapsedMs", int(timer.elapsed()));
    return result;
}
