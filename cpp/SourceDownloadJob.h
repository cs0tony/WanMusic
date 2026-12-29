// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "sources/SourceStream.h"
#include <QElapsedTimer>
#include <QFile>
#include <QPointer>
#include <QSharedPointer>
#include <QUrl>
#include <QVariantMap>

class QNetworkAccessManager;
class QNetworkReply;
class SourceSessionManager;
class SourceSession;

// One daemon-side job. Only the public task summary crosses IPC. Keep the
// temporary file alive until any in-flight copy or tag writer has returned.
class SourceDownloadJob final : public QObject
{
    Q_OBJECT
public:
    SourceDownloadJob(SourceSessionManager *sources, QNetworkAccessManager *network,
                      const QVariantMap &options, QObject *parent);
    ~SourceDownloadJob() override;
    static QString baseName(const QVariantMap &song, const QString &pattern);
    static QVariantMap options(int source, const QString &id, const QVariantMap &song,
                               const QString &directory);
    void start();
    void cancel();
    bool published() const { return m_published; }

signals:
    void progress(double fraction);
    void resolved(int quality, const QString &type, const QString &path);
    void done(const QString &error, const QString &warning);

private:
    struct Stage;
    SourceSession *session() const;
    void fail(const QString &reason);
    void resolve(int quality);
    void requestLevel(int quality);
    void receiveStream(const SourceStream::Descriptor &stream, int actual);
    void fetch(QUrl url, QVariantMap headers, bool cover, int hops = 0);
    void audioReady();
    void requestLyrics();
    void prepare();
    void publish();
    QString availablePath() const;
    void warn(const QString &warning);

    QPointer<SourceSessionManager> m_sources;
    QNetworkAccessManager *m_network;
    QPointer<QNetworkReply> m_reply;
    QVariantMap m_meta;
    const int m_source;
    const QString m_id;
    const int m_requested;
    int m_level = -1;
    SourceStream::Descriptor m_offer;
    int m_offerLevel = -1;
    bool m_stopped = false;
    bool m_published = false;
    QSharedPointer<Stage> m_stage;
    QFile m_file;
    QByteArray m_cover;
    QString m_path;
    QStringList m_warnings;
    QElapsedTimer m_clock;
    qint64 m_expected = 0;
};
