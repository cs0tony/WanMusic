// SPDX-License-Identifier: Apache-2.0
#include "SourceDownloads.h"

#include "Config.h"
#include "QWWidgets.h"
#include "QWDialogs.h"
#include "SourceDownloadJob.h"
#include "api/MusicApiService.h"

#include <QCache>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>

namespace {
// Playback's compact queue does not retain album or duration. Remember only
// metadata for explicitly queued rows and never retain resolved stream URLs.
struct Details {
    QString album;
    int duration;
    bool unavailable;
};
QCache<QPair<int, QString>, Details> details(2048);
}

void SourceDownloads::remember(int source, const QVariantMap &song)
{
    const auto id = song.value("hash").toString();
    if (source <= 0 || id.isEmpty()) return;
    const auto album = song.value("album").toString();
    const auto duration = song.value("duration").toInt();
    const bool unavailable = song.value("unavailable").toBool();
    if (!album.isEmpty() || duration || unavailable)
        details.insert({source, id}, new Details{album, duration, unavailable});
}

QVariantMap SourceDownloads::enrich(QVariantMap song)
{
    if (auto *entry = details.object({song.value("source").toInt(), song.value("hash").toString()})) {
        if (song.value("album").toString().isEmpty()) song["album"] = entry->album;
        if (song.value("duration").toInt() <= 0) song["duration"] = entry->duration;
        if (!song.contains("unavailable")) song["unavailable"] = entry->unavailable;
    }
    return song;
}

bool SourceDownloads::available(const QVariantMap &song)
{
    return !song.value("hash").toString().isEmpty() && !song.value("unavailable").toBool()
        && MusicApiService::instance()->canDownload(song.value("source", -1).toInt());
}

void SourceDownloads::enqueue(QWidget *parent, const QVariantList &songs, bool saveAs)
{
    auto *api = MusicApiService::instance();
    const auto *cfg = Config::instance();
    QString directory, name;
    if (songs.isEmpty()) return;
    if (saveAs || cfg->downloadAskPath()) {
        const auto root = api->downloader()->effectiveDownloadDir();
        if (songs.size() > 1) {
            directory = QFileDialog::getExistingDirectory(parent, "选择本次下载目录", root);
            if (directory.isEmpty()) return;
        } else {
            const auto base = SourceDownloadJob::baseName(enrich(songs.first().toMap()), cfg->downloadNamePattern());
            const auto file = QFileDialog::getSaveFileName(parent, "另存为（自动使用原音频格式）",
                                                           QDir(root).filePath(base), {}, nullptr,
                                                           QFileDialog::DontConfirmOverwrite);
            if (file.isEmpty()) return;
            const QFileInfo info(file);
            directory = info.absolutePath();
            name = info.fileName();
        }
    }
    int count = 0;
    for (const auto &item : songs) {
        const auto song = enrich(item.toMap());
        if (available(song) && api->downloadSongTo(song, song.value("source").toInt(), directory, name))
            ++count;
    }
    if (!count) QWTip::show("歌曲或音源不可下载", 1);
    else if (songs.size() == 1) QWTip::show("已加入下载队列");
    else QWTip::show(QStringLiteral("已加入下载队列 %1 首，跳过 %2 首").arg(count).arg(songs.size() - count));
}
