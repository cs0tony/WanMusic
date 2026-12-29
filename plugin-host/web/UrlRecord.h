// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <QList>
#include <QPair>
#include <QString>

namespace WebApi {
// A URL record of the URL Standard, kept serialized by component: href() and
// the URL getters only join them. parse() is the basic URL parser; with a
// state override it runs a setter's steps on a copy of the record.
struct UrlRecord {
    // The parser's states; the setters override with one of these, and a
    // file: URL's host setters with FileHost.
    enum State { NoOverride = -1, SchemeStart, Scheme, Host, Hostname, Port, PathStart, Query, Fragment, FileHost = 18 };

    QString scheme;
    QString username, password;
    QString host;
    QString port;      // empty when null
    QString path;      // a "/" before every segment, or the opaque path
    QString query, fragment;
    bool hasHost = false;
    bool opaquePath = false;
    bool hasQuery = false;
    bool hasFragment = false;

    static bool parse(const QString &input, const UrlRecord *base, UrlRecord *out, int override = NoOverride);
    static bool isSpecial(const QString &scheme);

    QString href() const;
    QString origin() const;
    QString search() const;  // empty when the query is null or empty
    QString hash() const;    // empty when the fragment is null or empty

    // The setter steps, run on the record in place: what the parser wrote
    // before a failure stays, as when a host setter's port fails. False
    // when nothing was set.
    bool setProtocol(const QString &value);
    void setUsername(const QString &value);
    void setPassword(const QString &value);
    void setHost(const QString &value);
    void setHostname(const QString &value);
    void setPort(const QString &value);
    void setPathname(const QString &value);
    void setSearch(const QString &value);
    void setHash(const QString &value);

    // application/x-www-form-urlencoded
    using FormPair = QPair<QString, QString>;
    static QList<FormPair> parseForm(const QString &query);
    static QString formSerialize(const QList<FormPair> &pairs);
    static QString percentDecode(const QString &text, bool plusAsSpace);
    // UTF-8 decodes bytes as the Encoding Standard's decoder does: each
    // maximal subpart of an ill-formed sequence becomes U+FFFD.
    static QString utf8Decode(const QByteArray &bytes);
};
} // namespace WebApi
