// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QHash>
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>
#include <QUrl>
#include <QVariantMap>

#include <functional>
#include <memory>

#include "SourceError.h"

// A plugin someone published: a public repository with the topic.
struct SourceListing
{
    QString repo;         // owner/repo, to install it from
    QString name;         // the repository's name, without the app's in front
    QString owner;
    QString avatar;       // the owner's picture
    QString description;
    QString url;          // its page on GitHub
    QString pushedAt;     // the last push, ISO 8601, as the community page says
    int stars = 0;
    QVariantMap toVariant() const;
};

struct SourceCommunityPage
{
    QList<SourceListing> listings;
    bool more = false;    // a page follows this one
    int total = 0;
    QVariantMap toVariant() const;
};

// What a repository offers to install: its latest release, or else the latest
// commit of its default branch.
struct SourceRelease
{
    QString repo;
    QString version;   // the tag, or the first 12 characters of the commit
    QString url;       // the archive, as GitHub names it: under api.github.com or github.com
    QVariantMap toVariant() const;
    static SourceRelease fromVariant(const QVariantMap &map);
};

namespace SourceDetail {
struct Sink;
}

// GitHub for music sources, over QNetworkAccessManager: the repository search
// that lists plugins, what a repository offers, and downloads.
//
// Every call is an asynchronous request chain answered on this object's thread,
// and answers once: a callback, or nothing if this object is gone first. All
// methods are for the thread this object lives in.
class SourceGitHub : public QObject
{
    Q_OBJECT
public:
    // apiBase stands for https://api.github.com at the start of every API URL,
    // and downloadBase for https://github.com at the start of what a release says
    // to download. A mirror of the prefix-proxy kind goes in with the origin it
    // stands for after it: https://gh-proxy.example/https://api.github.com.
    // The token is a GitHub token, sent as Bearer to API URLs alone, and only over
    // TLS or to this machine.
    struct Config
    {
        QString apiBase;       // default https://api.github.com
        QString downloadBase;  // default https://github.com
        QString token;
    };

    static constexpr int perPage = 30;                    // a page of the community lists
    static constexpr int searchLimit = 1000;              // how far GitHub's search goes
    static constexpr qint64 maxArchive = 1LL << 30;       // what a download may hold
    static constexpr int communityFreshMs = 60 * 60 * 1000;

    static QString defaultApiBase();
    static QString defaultDownloadBase();
    static QString topic();

    explicit SourceGitHub(QObject *parent = nullptr);
    ~SourceGitHub() override;

    void setConfig(const Config &config);
    Config config() const;
    // Whether GitHub turned the token down in this session, as it does an expired
    // one: requests go on without it until the token is set again.
    bool tokenRefused() const { return m_tokenRefused; }

    // URL building, for the installer and tests. path starts with a slash.
    QUrl apiUrl(const QString &pathAndQuery) const;
    // A URL as GitHub names it, through the configured bases; one of another host
    // stays as it is.
    QUrl mapUrl(const QString &original) const;

    // query as the search is asked for it: trimmed, with the topic and archived:false after it.
    static QString searchQuery(const QString &query);
    // Strip the optional community repository prefix for display only.
    static QString shortName(const QString &name);
    static QString platformOs();     // darwin, linux or windows, as Go names them
    static QString platformArch();   // amd64, arm64, 386 or arm, as Go names them
    // The zip a release offers for a platform: the one named for it, or else one
    // named for none, or -1, which leaves its source.
    static int pickAsset(const QStringList &names, const QString &os, const QString &arch);

    using SearchDone = std::function<void(const SourceError &, const SourceCommunityPage &)>;
    using ReleaseDone = std::function<void(const SourceError &, const SourceRelease &)>;
    using Done = std::function<void(const SourceError &)>;

    // GitHub's search for repositories with the topic, by stars, a page from 1.
    void search(const QString &query, int page, SearchDone done);
    // What repo offers now; NoRepo when it has neither a release nor commits.
    void latestRelease(const QString &repo, ReleaseDone done);
    // Downloads the archive at url, as GitHub names it, to dest: refusing more
    // than maxArchive, following redirects without the token.
    void download(const QString &url, const QString &dest, Done done);
    // Ends what's in flight; each of its callbacks gets Cancelled.
    void cancelAll();

signals:
    void downloadProgress(qint64 received, qint64 total);   // total is -1 until known
    void tokenRefusedChanged();

private:
    void get(const QUrl &url, const QString &accept, bool mayAuthorize, int redirects,
             const std::shared_ptr<SourceDetail::Sink> &sink, int inactivityMs, int deadlineMs);
    SourceError httpError(QNetworkReply *reply, int status) const;
    // What repo's default branch offers now, when releases/latest said 404.
    void latestCommit(const QString &repo, ReleaseDone done);

    QNetworkAccessManager m_network;
    QSet<QNetworkReply *> m_replies;
    QHash<QNetworkReply *, SourceError> m_aborted;   // why this reply was stopped early
    QSet<QNetworkReply *> m_cancelled;               // stopped by cancelAll
    Config m_config;
    bool m_tokenRefused = false;
};
