// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
#ifndef DOWNLOADMANAGER_H
#define DOWNLOADMANAGER_H

#include <QObject>
#include <QAbstractListModel>
#include <QCborMap>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <functional>
#include <QUrl>
#include <QList>
#include <QString>
#include <QVariant>
#include <QElapsedTimer>
#include <QtQmlIntegration/qqmlintegration.h>

class QTemporaryFile;
class DownloadManagerRemote;
class SourceDownloadJob;
class SourceSessionManager;

struct DownloadTask {
    enum Status { Queued, Downloading, Completed, Error };
    int id = 0;
    int source = -1;
    QString destination;
    QString webDavServerId; // 仅守护端；真正出队时才读取凭据，重试也重新校验
    QString url;
    QString fileName;
    QString filePath;
    qreal progress = 0.0;
    Status status = Queued;
    QString errorString;
    QVariantMap options; // daemon only, no resolved stream URL or secrets
    int quality = -1;
    QString type;
    QString warning;
    QString title;
    QString artist;
    QString cover;
    int duration = 0;
    QString hash;
};

class DownloadManager : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int currentTaskId READ currentTaskId NOTIFY currentTaskIdChanged FINAL)
    Q_PROPERTY(bool hasActiveTasks READ hasActiveTasks NOTIFY hasActiveTasksChanged FINAL)
    Q_PROPERTY(int completedCount READ completedCount NOTIFY completedCountChanged FINAL)
    Q_PROPERTY(int taskCount READ taskCount NOTIFY taskCountChanged FINAL)
    Q_PROPERTY(QString downloadPath READ downloadPath WRITE setDownloadPath NOTIFY downloadPathChanged FINAL)

public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        UrlRole,
        FileNameRole,
        FilePathRole,
        ProgressRole,
        StatusRole,
        ErrorStringRole,
        TitleRole,
        ArtistRole,
        CoverRole,
        DurationRole,
        HashRole, QualityRole, TypeRole, WarningRole
    };

    explicit DownloadManager(QObject *parent = nullptr);
    ~DownloadManager() override;

    // QAbstractListModel interface
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Public API
    QString addWebDav(const QString &serverId, const QString &url,
                      const QString &title, const QString &artist, const QString &saveAs = {});
    void setSourceManager(SourceSessionManager *manager);
    bool addSource(int source, const QString &id, const QVariantMap &song);
    void pauseSource(int source);
    Q_INVOKABLE void retryTask(int taskId);
    Q_INVOKABLE void removeTask(int taskId);
    Q_INVOKABLE QString effectiveDownloadDir() const;

    int currentTaskId() const;
    bool hasActiveTasks() const { return currentTaskId() >= 0; }
    int completedCount() const;
    int taskCount() const { return m_tasks.size(); }
    QString downloadPath() const { return m_downloadPath; }
    void setDownloadPath(const QString &path);

    // 多进程 IPC 快照构建（Daemon 侧）与远端状态镜像（UI 客户端侧）
    QCborMap buildSnapshot() const;
    void applyRemoteSnapshot(const QCborMap &payload);
    void applyRemoteChange(const QCborMap &payload);

signals:
    void currentTaskIdChanged();
    void hasActiveTasksChanged();
    void completedCountChanged();
    void downloadedFilesChanged();
    void taskCountChanged();
    void downloadPathChanged();
    void remoteChangeReady(const QCborMap &payload);

private slots:
    void onReadyRead();
    void onFinished();
    void onDownloadProgress(qint64 bytesReceived, qint64 bytesTotal);
    void onErrorOccurred(QNetworkReply::NetworkError code);

private:
    void startSource(int row);
    void recordFileTransfer(const DownloadTask &task);
    void stopSource(int id);
    void updateTask(int id, const std::function<void(DownloadTask &)> &change);
    void failCurrentTask(const QString &message);
    void startNextTask();
    void abortCurrentDownload();
    int findTaskById(int id) const;
    int nextTaskId();
    void emitRemoteTaskChange(const QString &op, const DownloadTask &task);
    void emitRemoteTaskRemoved(int taskId);
    void emitRemoteDownloadPath();

    QNetworkAccessManager *m_manager = nullptr;
    QNetworkReply *m_reply = nullptr;
    QTemporaryFile *m_file = nullptr;
    DownloadManagerRemote *m_remote = nullptr;
    bool m_applyingRemote = false;

    SourceSessionManager *m_sources = nullptr;
    QHash<int, SourceDownloadJob *> m_jobs;
    QList<DownloadTask> m_tasks;
    int m_currentTaskId = -1;
    int m_nextId = 1;
    QString m_downloadPath;
    QElapsedTimer m_progressClock; // 进度信号 10Hz 合并
};

#endif // DOWNLOADMANAGER_H