// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
// 本地歌词读取和音源搜词。

#ifndef PLAYBACKCOORDINATOR_H
#define PLAYBACKCOORDINATOR_H

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>


class PlaybackCoordinator : public QObject
{
    Q_OBJECT

public:
    explicit PlaybackCoordinator(QObject *parent = nullptr);
    ~PlaybackCoordinator() override = default;

    void setDefaultSource(int source) { m_defaultSource = source; }
    void handleLyricInfo(const QVariantMap &data);
    void handleLyricSearchResult(const QVariant &info, int source, bool failed);

    void findLocalLyrics(const QString &filePath, const QString &title, const QString &artist,
                         int duration, int source = -1);
    void readLocalLyricsAsync(const QString &filePath, const QString &title,
                              const QString &artist, int duration, bool allowOnlineSearch);

signals:
    void warned(const QString &text, int type);

    void lyricsReady(const QVariantList &lyrics, const QVariantList &translate);
    void localLyricsReady(const QString &filePath, const QVariantList &lyrics,
                          const QVariantList &translate);
    void localLyricsFailed(const QString &filePath);

    // 请求宿主代为发送（宿主统一计加载态 / 走音源注册表）。
    void lyricRequested(const QString &hash, int duration, int source);
    void searchRequested(const QString &action, const QVariantMap &args, int source);

private:
    struct LyricSearch
    {
        QString filePath;
        QString title;
        QString artist;
        int duration = 0;
    };

    int resolveSource(int source) const { return source < 0 ? m_defaultSource : source; }
    static QString keywordOf(const QString &title, const QString &artist);

    int m_defaultSource = 0;

    int m_localLyricsGeneration = 0;
    QHash<int, LyricSearch> m_localLyricSearches;   // 本地文件搜词（结果回填文件）
    QHash<QString, LyricSearch> m_pendingLocalLyrics;
};

#endif // PLAYBACKCOORDINATOR_H
