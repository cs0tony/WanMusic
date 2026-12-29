// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.

#include "PlaybackCoordinator.h"

#include "ApiActions.h"
#include "ApiCommon.h"
#include "LocalLyricsReader.h"

#include <QFutureWatcher>
#include <QtConcurrent>

namespace {
QVariantList placeholderLyrics()
{
    return {QVariantMap{{"time", 0}, {"text", QStringLiteral("暂无歌词")}}};
}

} // namespace

PlaybackCoordinator::PlaybackCoordinator(QObject *parent)
    : QObject(parent)
{
}

QString PlaybackCoordinator::keywordOf(const QString &title, const QString &artist)
{
    return artist.isEmpty() ? title : title + QLatin1Char(' ') + artist;
}

void PlaybackCoordinator::handleLyricInfo(const QVariantMap &data)
{
    const QString lyricHash = data.value("hash").toString();

    const bool failed = data.contains("error");
    const QVariantList onlineLyrics = data.value("info").toList();
    const QVariantList translate = data.value("translate").toList();

    if (failed) {
        emit warned(QStringLiteral("歌词加载失败，请检查网络后重试"), 0);
        if (!lyricHash.isEmpty()) {
            const auto it = m_pendingLocalLyrics.find(lyricHash);
            if (it != m_pendingLocalLyrics.end()) {
                emit localLyricsFailed(it.value().filePath);
                m_pendingLocalLyrics.erase(it);
            }
        }
    } else {
        emit lyricsReady(onlineLyrics.isEmpty() ? placeholderLyrics() : onlineLyrics, translate);

        if (!lyricHash.isEmpty()) {
            const auto it = m_pendingLocalLyrics.find(lyricHash);
            if (it != m_pendingLocalLyrics.end()) {
                const LyricSearch request = it.value();
                m_pendingLocalLyrics.erase(it);
                if (onlineLyrics.isEmpty())
                    emit localLyricsFailed(request.filePath);
                else
                    emit localLyricsReady(request.filePath, onlineLyrics, translate);
            }
        }
    }
}

void PlaybackCoordinator::findLocalLyrics(const QString &filePath, const QString &title,
                                          const QString &artist, int duration, int source)
{
    const QString cleanTitle = title.trimmed();
    if (filePath.trimmed().isEmpty() || cleanTitle.isEmpty()) {
        emit localLyricsFailed(filePath);
        return;
    }

    const int resolved = resolveSource(source);
    if (resolved < 0) { emit localLyricsFailed(filePath); return; }
    LyricSearch request;
    request.filePath = filePath;
    request.title = cleanTitle;
    request.artist = artist.trimmed();
    request.duration = duration;
    m_localLyricSearches.insert(resolved, request);

    emit searchRequested(ApiAction::SearchLyrics,
                         QVariantMap{{ApiArg::Keyword, keywordOf(request.title, request.artist)},
                                     {ApiArg::Type, 0},
                                     {ApiArg::Page, 1},
                                     {ApiArg::PageSize, 10}},
                         resolved);
}

void PlaybackCoordinator::handleLyricSearchResult(const QVariant &info, int source, bool failed)
{
    const auto localIt = m_localLyricSearches.find(source);
    if (localIt == m_localLyricSearches.end())
        return;
    const LyricSearch request = localIt.value();
    m_localLyricSearches.erase(localIt);

    if (failed) {
        if (!request.filePath.isEmpty())
            emit localLyricsFailed(request.filePath);
        return;
    }

    const QVariantList songs = ApiCommon::normalizeList(info);
    QVariantMap best;
    int bestScore = -1;
    for (const QVariant &value : songs) {
        const QVariantMap candidate = value.toMap();
        const QString title = candidate.value(ApiCommon::kTitle).toString();
        const QString artist = candidate.value(ApiCommon::kArtist).toString();
        int score = 0;
        if (title.compare(request.title, Qt::CaseInsensitive) == 0) {
            score += 4;
        } else if (title.contains(request.title, Qt::CaseInsensitive)
                   || request.title.contains(title, Qt::CaseInsensitive)) {
            score += 2;
        }
        if (!request.artist.isEmpty()
            && (artist.contains(request.artist, Qt::CaseInsensitive)
                || request.artist.contains(artist, Qt::CaseInsensitive))) {
            score += 2;
        }
        if (!candidate.value(ApiCommon::kHash).toString().isEmpty())
            score += 1;
        if (score > bestScore) {
            bestScore = score;
            best = candidate;
        }
    }

    const QString hash = best.value(ApiCommon::kHash).toString();
    if (hash.isEmpty()) {
        if (!request.filePath.isEmpty())
            emit localLyricsFailed(request.filePath);
        return;
    }
    if (!request.filePath.isEmpty()) {
        if (m_pendingLocalLyrics.size() > 32)
            m_pendingLocalLyrics.clear();
        m_pendingLocalLyrics.insert(hash, request);
    }
    emit lyricRequested(hash, request.duration, source);
}

void PlaybackCoordinator::readLocalLyricsAsync(const QString &filePath, const QString &title,
                                               const QString &artist, int duration,
                                               bool allowOnlineSearch)
{
    if (filePath.trimmed().isEmpty()) {
        emit localLyricsFailed(filePath);
        return;
    }

    const int generation = ++m_localLyricsGeneration;

    auto *watcher = new QFutureWatcher<QVariantMap>(this);
    connect(watcher, &QFutureWatcher<QVariantMap>::finished, this,
            [this, watcher, generation, filePath, title, artist, duration, allowOnlineSearch]() {
                const QVariantMap result = watcher->result();
                watcher->deleteLater();

                if (generation != m_localLyricsGeneration)
                    return;

                const QVariantList lyrics = result.value("lyrics").toList();
                if (result.value("found").toBool() && !lyrics.isEmpty()) {
                    emit localLyricsReady(filePath, lyrics,
                                          result.value("translate").toList());
                    if (result.value("source").toString()
                        == QLatin1String("embedded-sylt")) {
                        findLocalLyrics(filePath, title, artist, duration);
                    }
                } else if (allowOnlineSearch) {
                    findLocalLyrics(filePath, title, artist, duration);
                }
            });
    watcher->setFuture(QtConcurrent::run(&LocalLyricsReader::read, filePath));
}
