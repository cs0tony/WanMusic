// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QMetaType>
#include <QString>
#include <QVariantMap>

// Why something about a music source failed. kind is what the UI acts on; message
// is the text to show when it has none of its own for that kind.
struct SourceError
{
    enum class Kind {
        None,
        BadInput,       // what the listener wrote or chose isn't a plugin
        BadManifest,    // plugin.json, its entry or its locales are wrong
        NeedsNewerApp,  // minAppVersion is above the compatibility version
        NoRepo,         // no such public repository on GitHub
        Offline,        // no connection, a name that doesn't resolve, TLS or a timeout
        Unauthorized,   // 401
        Forbidden,      // 403 that isn't the rate limit
        RateLimited,    // GitHub's quota for this address or token is spent
        NotFound,       // 404
        Http,           // any other status
        Malformed,      // an answer that isn't the JSON it should be
        TooLarge,       // past maxArchive or maxUnpacked
        UnsafeArchive,  // an entry that would land outside the folder, or a link
        Host,           // the plugin host failed to type-erase a TypeScript entry
        Io,
        Cancelled,
    };

    Kind kind = Kind::None;
    int status = 0;            // the HTTP status, for the kinds that have one
    QString message;
    QString detail;            // the cause behind the message: a path, a plugin id, ...
    qint64 retryAfter = -1;    // seconds until trying again is worth it, when GitHub said

    SourceError() = default;
    SourceError(Kind why, QString text, int http = 0, qint64 retry = -1)
        : kind(why), status(http), message(std::move(text)), retryAfter(retry) { }
    bool ok() const { return kind == Kind::None; }
    explicit operator bool() const { return kind != Kind::None; }

    static const char *kindName(Kind kind);
    QVariantMap toVariant() const;   // kind, status, message, detail, retryAfter
};

// The same error, saying what lay behind the message.
inline SourceError withDetail(SourceError error, QString detail)
{
    error.detail = std::move(detail);
    return error;
}
Q_DECLARE_METATYPE(SourceError)
