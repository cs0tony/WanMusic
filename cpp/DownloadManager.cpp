// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
#include "DownloadManager.h"
#include "MediaIdentity.h"
#include "MediaTypes.h"
#include "webdav/WebDavStore.h"
#include "daemon/ProcessMode.h"
#include "proxy/DownloadManagerRemote.h"

#include <QCborArray>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QDebug>
#include "Config.h"
#include "DownloadFiles.h"
#include "SourceDownloadJob.h"
#include "sources/SourceSessionManager.h"
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QTimer>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QSet>
#include <utility>

namespace {

QCborMap taskToCbor(const DownloadTask &task)
{
    QCborMap map;
    map.insert(QStringLiteral("id"), task.id);
    map.insert(QStringLiteral("quality"), task.quality);
    map.insert(QStringLiteral("type"), task.type);
    map.insert(QStringLiteral("warning"), task.warning);
    if (task.options.isEmpty()) map.insert(QStringLiteral("url"), task.url);
    map.insert(QStringLiteral("fileName"), task.fileName);
    map.insert(QStringLiteral("filePath"), task.filePath);
    map.insert(QStringLiteral("progress"), static_cast<double>(task.progress));
    map.insert(QStringLiteral("status"), static_cast<int>(task.status));
    map.insert(QStringLiteral("errorString"), task.errorString);
    map.insert(QStringLiteral("title"), task.title);
    map.insert(QStringLiteral("artist"), task.artist);
    map.insert(QStringLiteral("cover"), task.cover);
    map.insert(QStringLiteral("duration"), task.duration);
    map.insert(QStringLiteral("hash"), task.hash);
    return map;
}

DownloadTask taskFromCbor(const QCborMap &map)
{
    DownloadTask task;
    task.id = static_cast<int>(map.value(QStringLiteral("id")).toInteger(0));
    task.quality = int(map.value("quality").toInteger(-1));
    task.type = map.value("type").toString();
    task.warning = map.value("warning").toString();
    task.url = map.value(QStringLiteral("url")).toString();
    task.fileName = map.value(QStringLiteral("fileName")).toString();
    task.filePath = map.value(QStringLiteral("filePath")).toString();
    task.progress = map.value(QStringLiteral("progress")).toDouble(0.0);
    const int rawStatus = static_cast<int>(map.value(QStringLiteral("status")).toInteger(0));
    if (rawStatus >= DownloadTask::Queued && rawStatus <= DownloadTask::Error)
        task.status = static_cast<DownloadTask::Status>(rawStatus);
    task.errorString = map.value(QStringLiteral("errorString")).toString();
    task.title = map.value(QStringLiteral("title")).toString();
    task.artist = map.value(QStringLiteral("artist")).toString();
    task.cover = map.value(QStringLiteral("cover")).toString();
    task.duration = static_cast<int>(map.value(QStringLiteral("duration")).toInteger(0));
    task.hash = map.value(QStringLiteral("hash")).toString();
    return task;
}

// 远端标题可能带路径分隔符、Windows 非法字符或超长内容，落盘前统一清洗
QString sanitizeFileName(const QString &raw)
{
    QString name = QFileInfo(raw).fileName().trimmed();
    // Windows 上 QFileInfo 会同时处理两种分隔符，这里再兜一层，确保没有残留目录成分
    name = name.section(QLatin1Char('/'), -1).section(QLatin1Char('\\'), -1);
    static const QRegularExpression illegal(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1F]"));
    name.replace(illegal, QStringLiteral("_"));
    // Windows 不允许文件名以点或空格结尾
    while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
        name.chop(1);
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String(".."))
        return QStringLiteral("unknown");

    constexpr int kMaxNameLength = 120;
    if (name.size() > kMaxNameLength) {
        const QFileInfo fi(name);
        const QString suffix = fi.suffix();
        const int keep = qMax(1, kMaxNameLength - (suffix.isEmpty() ? 0 : suffix.size() + 1));
        const QString base = fi.completeBaseName().left(keep);
        name = suffix.isEmpty() ? base : base + QLatin1Char('.') + suffix;
    }
    return name;
}

} // namespace

DownloadManager::DownloadManager(QObject *parent)
    : QAbstractListModel(parent)
    , m_manager(isUiClient() ? nullptr : new QNetworkAccessManager(this))
{
    if (isUiClient())
        m_remote = new DownloadManagerRemote(this);
}

DownloadManager::~DownloadManager()
{
    for (auto *job : std::as_const(m_jobs)) job->cancel();
    abortCurrentDownload();
}

void DownloadManager::setDownloadPath(const QString &path)
{
    if (m_downloadPath == path)
        return;
    m_downloadPath = path;
    emit downloadPathChanged();
    if (isUiClient()) {
        if (m_remote && !m_applyingRemote)
            m_remote->setDownloadPath(path);
        return;
    }
    emitRemoteDownloadPath();
}

QString DownloadManager::effectiveDownloadDir() const
{
    return m_downloadPath.isEmpty()
        ? QDir(QStandardPaths::writableLocation(QStandardPaths::MusicLocation)).filePath("WanMusic")
        : QDir::cleanPath(m_downloadPath);
}

int DownloadManager::currentTaskId() const
{
    return m_currentTaskId >= 0 || m_jobs.isEmpty() ? m_currentTaskId : m_jobs.cbegin().key();
}

int DownloadManager::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_tasks.size());
}

QVariant DownloadManager::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_tasks.size())
        return {};

    const DownloadTask &task = m_tasks.at(index.row());

    switch (role) {
    case IdRole:          return task.id;
    case UrlRole:         return task.url;
    case FileNameRole:    return task.fileName;
    case FilePathRole:    return task.filePath;
    case ProgressRole:    return task.progress;
    case StatusRole:      return static_cast<int>(task.status);
    case ErrorStringRole: return task.errorString;
    // 优先用真实元数据，缺失时才退回文件名
    case TitleRole:       return task.title.isEmpty() ? task.fileName : task.title;
    case ArtistRole:      return task.artist;
    case CoverRole:       return task.cover;
    case DurationRole:    return task.duration;
    case HashRole:        return task.hash;
    case QualityRole:     return task.quality;
    case TypeRole:        return task.type;
    case WarningRole:     return task.warning;
    default:              return {};
    }
}

QHash<int, QByteArray> DownloadManager::roleNames() const
{
    return {
        { IdRole,          "taskId" },
        { UrlRole,         "url" },
        { FileNameRole,    "fileName" },
        { FilePathRole,    "filePath" },
        { ProgressRole,    "progress" },
        { StatusRole,      "status" },
        { ErrorStringRole, "errorString" },
        { TitleRole,       "title" },
        { ArtistRole,      "artist" },
        { CoverRole,       "cover" },
        { DurationRole,    "duration" },
        { HashRole,        "hash" },
        { QualityRole,     "quality" },
        { TypeRole,        "type" },
        { WarningRole,     "warning" }
    };
}

QString DownloadManager::addWebDav(const QString &serverId, const QString &url,
                                   const QString &title, const QString &artist, const QString &saveAs)
{
    auto *store = WebDavStore::instance();
    const QUrl target(url);
    if (isUiClient() || !store || serverId.isEmpty() || !store->ownsUrl(serverId, target)
        || !MediaTypes::isAudioName(target.fileName()))
        return tr("请重新打开服务器并选择音频文件");
    QString name = target.fileName();
    QString directory = effectiveDownloadDir();
    if (!saveAs.isEmpty()) {
        const QFileInfo chosen(saveAs);
        if (!chosen.isAbsolute() || chosen.fileName().isEmpty() || !chosen.absoluteDir().exists())
            return tr("请选择有效的保存位置");
        directory = chosen.absolutePath();
        const auto suffix = QFileInfo(name).suffix();
        const auto stem = MediaTypes::isAudioName(chosen.fileName())
            ? chosen.completeBaseName() : chosen.fileName();
        // The extension is always taken from the validated WebDAV URL.
        name = sanitizeFileName(stem) + "." + suffix;
    }
    name = sanitizeFileName(name);
    for (const auto &t : std::as_const(m_tasks)) {
        if (t.url == url && t.fileName == name && t.destination == directory &&
            (t.status == DownloadTask::Queued || t.status == DownloadTask::Downloading))
            return tr("该文件已在下载队列中");
    }

    DownloadTask task;
    task.id = nextTaskId();
    task.url = url;
    task.fileName = name;
    task.webDavServerId = serverId;
    task.destination = directory;
    task.source = MediaIdentity::WebDav;
    task.title = title;
    task.artist = artist;

    int row = m_tasks.size();
    beginInsertRows(QModelIndex(), row, row);
    m_tasks.append(task);
    endInsertRows();

    emit taskCountChanged();
    emitRemoteTaskChange(QStringLiteral("added"), task);

    startNextTask();
    return {};
}

void DownloadManager::pauseSource(int source)
{
    for (int row=0;row<m_tasks.size();++row) {
        auto &task = m_tasks[row];
        if (task.options.isEmpty() || task.source != source || task.status == DownloadTask::Completed) continue;
        if (auto *job = m_jobs.value(task.id); job && job->published()) continue;
        stopSource(task.id);
        task.status = DownloadTask::Error;
        task.errorString = tr("音源已停用，重新启用后可重试");
        const auto mi = index(row);
        emit dataChanged(mi,mi,{StatusRole,ErrorStringRole});
        emitRemoteTaskChange("updated",task);
    }
    startNextTask();
}

void DownloadManager::retryTask(int taskId)
{
    if (isUiClient()) {
        if (m_remote)
            m_remote->retryTask(taskId);
        return;
    }

    int idx = findTaskById(taskId);
    if (idx < 0) return;

    DownloadTask &task = m_tasks[idx];
    if (task.status != DownloadTask::Error)
        return;

    task.progress = 0.0;
    task.errorString.clear();
    task.warning.clear();
    task.type.clear();
    task.quality = -1;
    task.status = DownloadTask::Queued;
    task.filePath.clear();

    QModelIndex mi = index(idx);
    emit dataChanged(mi, mi, { ProgressRole, StatusRole, ErrorStringRole, FilePathRole });
    emitRemoteTaskChange(QStringLiteral("updated"), task);

    startNextTask();
}

void DownloadManager::removeTask(int taskId)
{
    if (isUiClient()) {
        if (m_remote)
            m_remote->removeTask(taskId);
        return;
    }

    int idx = findTaskById(taskId);
    if (idx < 0) return;

    if (auto *job = m_jobs.value(taskId); job && job->published()) return;
    stopSource(taskId);
    const bool wasCurrent = (taskId == m_currentTaskId);
    if (wasCurrent)
        abortCurrentDownload();

    beginRemoveRows(QModelIndex(), idx, idx);
    m_tasks.removeAt(idx);
    endRemoveRows();

    emit taskCountChanged();
    emit completedCountChanged();

    if (wasCurrent) {
        m_currentTaskId = -1;
        emit currentTaskIdChanged();
        emit hasActiveTasksChanged();
    }
    emitRemoteTaskRemoved(taskId);
    startNextTask();
}

void DownloadManager::startNextTask()
{
    const int limit = qBound(1, Config::instance()->downloadConcurrency(), 6);
    int nextIdx = -1;
    for (int i = 0; i < m_tasks.size(); ++i) {
        if (m_jobs.size() + int(m_currentTaskId >= 0 || nextIdx >= 0) >= limit) break;
        const auto &task = m_tasks.at(i);
        if (task.status != DownloadTask::Queued) continue;
        if (!task.options.isEmpty()) startSource(i);
        else if (m_currentTaskId < 0 && nextIdx < 0) nextIdx = i;
    }
    if (nextIdx < 0)
        return;

    DownloadTask &task = m_tasks[nextIdx];
    task.status = DownloadTask::Downloading;
    m_currentTaskId = task.id;

    const QModelIndex mi = index(nextIdx);

    // 只有 WebDAV 使用此传输槽。先填好保存路径再通知界面。
    const QString downloadDir = task.destination.isEmpty() ? effectiveDownloadDir() : task.destination;
    QDir().mkpath(downloadDir);
    const QString rootDir = QDir(downloadDir).absolutePath();

    const QString basePath = rootDir + QLatin1Char('/') + task.fileName;
    const QFileInfo baseInfo(basePath);
    const QString baseName = baseInfo.completeBaseName();
    const QString suffix = baseInfo.suffix();
    QString savePath = basePath;
    auto occupied = [&] {
        const QFileInfo file(savePath);
        const QString stem = rootDir + '/' + file.completeBaseName();
        return file.exists() || file.isSymLink() || QFileInfo::exists(stem + ".json")
               || QFileInfo::exists(stem + ".lrc");
    };
    if (occupied() && Config::instance()->downloadConflict() == 1) {
        task.status = DownloadTask::Error;
        task.errorString = tr("同名文件已存在，已跳过");
        m_currentTaskId = -1;
        emit dataChanged(mi, mi, { StatusRole, ErrorStringRole });
        emitRemoteTaskChange("updated", task);
        QTimer::singleShot(0, this, &DownloadManager::startNextTask);
        return;
    }
    for (int counter = 1; occupied(); ++counter) {
        savePath = rootDir + QLatin1Char('/') + baseName
                   + QStringLiteral("(%1)").arg(counter);
        if (!suffix.isEmpty())
            savePath += QLatin1Char('.') + suffix;
    }

    const auto failTask = [&](const QString &message) {
        task.status = DownloadTask::Error;
        task.errorString = message;
        emit dataChanged(mi, mi, { StatusRole, ErrorStringRole });
        if (m_file) {
            m_file->deleteLater();
            m_file = nullptr;
        }
        m_currentTaskId = -1;
        emit currentTaskIdChanged();
        emit hasActiveTasksChanged();
        emitRemoteTaskChange(QStringLiteral("updated"), task);
        startNextTask();
    };

    // 文件名已在 addWebDav() 清洗；这里再校验最终路径仍在下载目录内
    if (!QFileInfo(savePath).absoluteFilePath().startsWith(rootDir + QLatin1Char('/'))) {
        failTask(tr("Invalid file name: %1").arg(task.fileName));
        return;
    }
    auto *store = WebDavStore::instance();
    if (!store || !store->ownsUrl(task.webDavServerId, QUrl(task.url))) {
        failTask(tr("服务器已移除或地址已更改"));
        return;
    }
    task.filePath = savePath;

    emit dataChanged(mi, mi, { StatusRole, FilePathRole });
    emit currentTaskIdChanged();
    emit hasActiveTasksChanged();
    emitRemoteTaskChange(QStringLiteral("updated"), task);

    // 网盘文件下载完再原子发布，避免下载页扫描到半个音频；取消/退出由临时文件清理。
    m_file = new QTemporaryFile(rootDir + "/.wanmusic-XXXXXX.part", this);
    if (!m_file->open()) {
        failTask(tr("Cannot open file: %1").arg(m_file->errorString()));
        return;
    }

    QNetworkRequest request;
    request.setUrl(QUrl(task.url));
    const auto auth = store->authHeader(task.webDavServerId);
    if (!auth.isEmpty())
        request.setRawHeader("Authorization", auth.toUtf8());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::UserVerifiedRedirectPolicy);
    // WebDAV 共用单个传输槽，超时后继续后续任务。
    request.setTransferTimeout(15000);
    m_reply = m_manager->get(request);
    connect(m_reply, &QNetworkReply::redirected, this,
            [reply = m_reply, id = task.webDavServerId](const QUrl &target) {
                auto *store = WebDavStore::instance();
                if (store && store->ownsUrl(id, target))
                    reply->redirectAllowed();
                else
                    reply->abort();
            });

    connect(m_reply, &QNetworkReply::readyRead, this, &DownloadManager::onReadyRead);
    connect(m_reply, &QNetworkReply::finished, this, &DownloadManager::onFinished);
    connect(m_reply, &QNetworkReply::downloadProgress, this, &DownloadManager::onDownloadProgress);
    connect(m_reply, &QNetworkReply::errorOccurred, this, &DownloadManager::onErrorOccurred);
}

void DownloadManager::abortCurrentDownload()
{
    // abort() 会同步触发 finished：先断开回调并清空成员，
    // 否则 onFinished() 会顺手启动下一个任务，回来后这里又把新任务的 reply/file 删一遍
    QNetworkReply *reply = m_reply;
    auto *file = m_file;
    m_reply = nullptr;
    m_file = nullptr;

    if (reply) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (file) {
        file->close(); // 临时文件在析构时自动清理
        file->deleteLater();
    }
}

int DownloadManager::findTaskById(int id) const
{
    for (int i = 0; i < m_tasks.size(); ++i) {
        if (m_tasks[i].id == id)
            return i;
    }
    return -1;
}

int DownloadManager::nextTaskId()
{
    return m_nextId++;
}

int DownloadManager::completedCount() const
{
    int count = 0;
    for (const auto &t : m_tasks)
        if (t.status == DownloadTask::Completed)
            count++;
    return count;
}

void DownloadManager::recordFileTransfer(const DownloadTask &task)
{
    // Preserve WebDAV bytes exactly. Store the display metadata in the shared
    // download index and notify the UI only after the record is readable.
    const QVariantMap meta{{"title",task.title}, {"artist",task.artist}, {"cover",task.cover},
        {"duration",task.duration}, {"hash",task.hash}, {"source",task.source},
        {"providerId",MediaIdentity::providerId(task.source)}, {"type",QFileInfo(task.filePath).suffix()},
        {"downloadAutoImport",Config::instance()->downloadAutoImport()}};
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, id = task.id] {
        watcher->deleteLater();
        if (m_currentTaskId != id) return;
        m_currentTaskId = -1;
        updateTask(id, [watcher](DownloadTask &t) {
            t.status = DownloadTask::Completed;
            t.progress = 1.;
            t.warning = watcher->result();
        });
        emit currentTaskIdChanged();
        emit hasActiveTasksChanged();
        emit completedCountChanged();
        startNextTask();
    });
    watcher->setFuture(QtConcurrent::run([path = task.filePath, meta] {
        return DownloadFiles::record(path, meta);
    }));
}

void DownloadManager::failCurrentTask(const QString &message)
{
    const int idx = findTaskById(m_currentTaskId);
    if (idx < 0)
        return;

    DownloadTask &task = m_tasks[idx];
    task.status = DownloadTask::Error;
    task.errorString = message;

    const QModelIndex mi = index(idx);
    emit dataChanged(mi, mi, { StatusRole, ErrorStringRole });
    emit completedCountChanged();
    emitRemoteTaskChange(QStringLiteral("updated"), task);

    if (m_file) {
        m_file->close();
        m_file->remove();
        m_file->deleteLater();
        m_file = nullptr;
    }
}

void DownloadManager::onReadyRead()
{
    // 只认当前 reply：旧 reply 的延迟回调不能写进新任务的文件
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply || reply != m_reply || !m_file)
        return;

    const QByteArray chunk = reply->readAll();
    if (chunk.isEmpty())
        return;
    // 短写（磁盘满 / 权限 / 设备被拔出）必须让任务失败，否则会留下截断文件还标记完成
    if (m_file->write(chunk) != chunk.size()) {
        failCurrentTask(tr("写入失败：%1").arg(m_file->errorString()));
        reply->abort();
    }
}

void DownloadManager::onFinished()
{
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply || reply != m_reply)
        return;

    int taskId = m_currentTaskId;
    int idx = findTaskById(taskId);

    if (m_file && idx >= 0 && reply->error() == QNetworkReply::NoError) {
        if (!m_file->flush() || !m_file->rename(m_tasks.at(idx).filePath))
            failCurrentTask(tr("保存下载文件失败，请检查下载目录和剩余空间"));
        else
            m_file->setAutoRemove(false);
    }
    if (m_file) {
        m_file->flush();
        m_file->close();
        m_file->deleteLater();
        m_file = nullptr;
    }

    if (idx >= 0) {
        DownloadTask &task = m_tasks[idx];
        if (reply->error() == QNetworkReply::NoError && task.status != DownloadTask::Error) {
            m_reply = nullptr;
            reply->deleteLater();
            recordFileTransfer(task);
            return;
        }
        // 错误已在 onErrorOccurred 里处理

        QModelIndex mi = index(idx);
        emit dataChanged(mi, mi, { StatusRole, ProgressRole });
        emit completedCountChanged();
    }

    m_reply = nullptr;
    reply->deleteLater();

    m_currentTaskId = -1;
    emit currentTaskIdChanged();
    emit hasActiveTasksChanged();

    if (idx >= 0 && idx < m_tasks.size())
        emitRemoteTaskChange(QStringLiteral("updated"), m_tasks.at(idx));

    startNextTask();
}

void DownloadManager::onDownloadProgress(qint64 bytesReceived, qint64 bytesTotal)
{
    int idx = findTaskById(m_currentTaskId);
    if (idx < 0) return;

    qreal progress = (bytesTotal > 0)
        ? static_cast<qreal>(bytesReceived) / bytesTotal
        : 0.0;

    DownloadTask &task = m_tasks[idx];
    if (qFuzzyCompare(task.progress, progress))
        return;

    task.progress = progress;

    if (progress < 1.0 && m_progressClock.isValid() && m_progressClock.elapsed() < 100)
        return;
    m_progressClock.restart();

    QModelIndex mi = index(idx);
    emit dataChanged(mi, mi, { ProgressRole });
    emitRemoteTaskChange(QStringLiteral("updated"), task);
}

void DownloadManager::onErrorOccurred(QNetworkReply::NetworkError code)
{
    Q_UNUSED(code)
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply || reply != m_reply) return;

    // m_currentTaskId 会在 onFinished 中被清除
    failCurrentTask(reply->errorString());
}

QCborMap DownloadManager::buildSnapshot() const
{
    QCborArray tasks;
    for (const DownloadTask &task : m_tasks)
        tasks.append(taskToCbor(task));

    QCborMap map;
    map.insert(QStringLiteral("tasks"), tasks);
    map.insert(QStringLiteral("currentTaskId"), currentTaskId());
    map.insert(QStringLiteral("hasActiveTasks"), hasActiveTasks());
    map.insert(QStringLiteral("completedCount"), completedCount());
    map.insert(QStringLiteral("taskCount"), m_tasks.size());
    map.insert(QStringLiteral("downloadPath"), m_downloadPath);
    return map;
}

void DownloadManager::applyRemoteSnapshot(const QCborMap &payload)
{
    const int prevCurrentTaskId = m_currentTaskId;
    const bool prevHasActive = hasActiveTasks();
    const int prevCompleted = completedCount();
    const int prevTaskCount = m_tasks.size();

    QList<DownloadTask> nextTasks;
    const QCborArray arr = payload.value(QStringLiteral("tasks")).toArray();
    nextTasks.reserve(arr.size());
    for (const QCborValue &v : arr)
        nextTasks.append(taskFromCbor(v.toMap()));

    beginResetModel();
    m_tasks = std::move(nextTasks);
    m_currentTaskId = static_cast<int>(payload.value(QStringLiteral("currentTaskId")).toInteger(-1));
    endResetModel();

    if (payload.contains(QStringLiteral("downloadPath"))) {
        const QScopedValueRollback<bool> guard(m_applyingRemote, true);
        const QString nextPath = payload.value(QStringLiteral("downloadPath")).toString();
        if (m_downloadPath != nextPath) {
            m_downloadPath = nextPath;
            emit downloadPathChanged();
        }
    }

    if (m_currentTaskId != prevCurrentTaskId)
        emit currentTaskIdChanged();
    if (hasActiveTasks() != prevHasActive)
        emit hasActiveTasksChanged();
    if (completedCount() != prevCompleted)
        emit completedCountChanged();
    if (m_tasks.size() != prevTaskCount)
        emit taskCountChanged();
}

void DownloadManager::applyRemoteChange(const QCborMap &payload)
{
    const QString op = payload.value(QStringLiteral("op")).toString();
    if (op == QLatin1String("downloadPath")) {
        const QScopedValueRollback<bool> guard(m_applyingRemote, true);
        const QString nextPath = payload.value(QStringLiteral("downloadPath")).toString();
        if (m_downloadPath != nextPath) {
            m_downloadPath = nextPath;
            emit downloadPathChanged();
        }
        return;
    }

    const int prevCurrentTaskId = m_currentTaskId;
    const bool prevHasActive = hasActiveTasks();
    const int prevCompleted = completedCount();
    const int prevTaskCount = m_tasks.size();

    if (op == QLatin1String("added") || op == QLatin1String("updated")) {
        const DownloadTask incoming = taskFromCbor(payload.value(QStringLiteral("task")).toMap());
        const int idx = findTaskById(incoming.id);
        if (idx >= 0) {
            m_tasks[idx] = incoming;
            const QModelIndex mi = index(idx);
            emit dataChanged(mi, mi, { UrlRole, FileNameRole, FilePathRole, ProgressRole,
                                       StatusRole, ErrorStringRole, TitleRole, ArtistRole,
                                       QualityRole, TypeRole, WarningRole });
        } else {
            const int row = m_tasks.size();
            beginInsertRows(QModelIndex(), row, row);
            m_tasks.append(incoming);
            endInsertRows();
        }
    } else if (op == QLatin1String("removed")) {
        const int taskId = static_cast<int>(payload.value(QStringLiteral("taskId")).toInteger(-1));
        const int idx = findTaskById(taskId);
        if (idx >= 0) {
            beginRemoveRows(QModelIndex(), idx, idx);
            m_tasks.removeAt(idx);
            endRemoveRows();
        }
    } else {
        return;
    }

    if (payload.contains(QStringLiteral("currentTaskId")))
        m_currentTaskId = static_cast<int>(payload.value(QStringLiteral("currentTaskId")).toInteger(-1));

    if (m_currentTaskId != prevCurrentTaskId)
        emit currentTaskIdChanged();
    if (hasActiveTasks() != prevHasActive)
        emit hasActiveTasksChanged();
    if (completedCount() != prevCompleted)
        emit completedCountChanged();
    if (m_tasks.size() != prevTaskCount)
        emit taskCountChanged();
}

void DownloadManager::emitRemoteTaskChange(const QString &op, const DownloadTask &task)
{
    if (!isDaemon())
        return;
    QCborMap payload;
    payload.insert(QStringLiteral("op"), op);
    payload.insert(QStringLiteral("task"), taskToCbor(task));
    payload.insert(QStringLiteral("currentTaskId"), currentTaskId());
    payload.insert(QStringLiteral("hasActiveTasks"), hasActiveTasks());
    payload.insert(QStringLiteral("completedCount"), completedCount());
    payload.insert(QStringLiteral("taskCount"), m_tasks.size());
    emit remoteChangeReady(payload);
}

void DownloadManager::emitRemoteTaskRemoved(int taskId)
{
    if (!isDaemon())
        return;
    QCborMap payload;
    payload.insert(QStringLiteral("op"), QStringLiteral("removed"));
    payload.insert(QStringLiteral("taskId"), taskId);
    payload.insert(QStringLiteral("currentTaskId"), currentTaskId());
    payload.insert(QStringLiteral("hasActiveTasks"), hasActiveTasks());
    payload.insert(QStringLiteral("completedCount"), completedCount());
    payload.insert(QStringLiteral("taskCount"), m_tasks.size());
    emit remoteChangeReady(payload);
}

void DownloadManager::emitRemoteDownloadPath()
{
    if (!isDaemon())
        return;
    QCborMap payload;
    payload.insert(QStringLiteral("op"), QStringLiteral("downloadPath"));
    payload.insert(QStringLiteral("downloadPath"), m_downloadPath);
    emit remoteChangeReady(payload);
}
void DownloadManager::setSourceManager(SourceSessionManager *manager)
{
    m_sources = manager;
    connect(manager, &SourceSessionManager::changed, this, [this] {
        QSet<int> disabled;
        for (const auto &task : std::as_const(m_tasks)) {
            if (!task.options.isEmpty() && !m_sources->isEnabled(task.source)
                && (task.status == DownloadTask::Queued || task.status == DownloadTask::Downloading))
                disabled.insert(task.source);
        }
        for (int source : disabled) pauseSource(source);
    });
    connect(Config::instance(), &Config::downloadConcurrencyChanged, this, &DownloadManager::startNextTask);
}

bool DownloadManager::addSource(int source, const QString &id, const QVariantMap &song)
{
    if (!m_sources || m_sources->idFor(source).isEmpty() || !m_sources->session(source)) return false;
    if (id.isEmpty()) return false;
    auto dir = song.value("saveDirectory").toString();
    if (dir.isEmpty()) dir = effectiveDownloadDir();
    if (!QDir::isAbsolutePath(dir)) return false;
    DownloadTask t;
    t.options = SourceDownloadJob::options(source, id, song, dir);
    for (const auto &other : std::as_const(m_tasks)) {
        if (other.source == source && other.hash == id && other.options == t.options
            && (other.status == DownloadTask::Queued || other.status == DownloadTask::Downloading))
            return true;
    }
    t.id = nextTaskId();
    t.source = source;
    t.hash = id;
    t.title = t.options.value("title").toString();
    t.artist = t.options.value("artist").toString();
    t.cover = t.options.value("cover").toString();
    t.duration = t.options.value("duration").toInt();
    t.fileName = t.options.value("base").toString();
    beginInsertRows({}, m_tasks.size(), m_tasks.size());
    m_tasks.append(t);
    endInsertRows();
    emit taskCountChanged();
    emitRemoteTaskChange("added", t);
    startNextTask();
    return true;
}

void DownloadManager::updateTask(int id, const std::function<void(DownloadTask &)> &change)
{
    const int row = findTaskById(id);
    if (row < 0) return;
    change(m_tasks[row]);
    emit dataChanged(index(row), index(row));
    emitRemoteTaskChange("updated", m_tasks.at(row));
}

void DownloadManager::stopSource(int id)
{
    if (auto *job = m_jobs.take(id)) {
        job->cancel();
        job->deleteLater();
        emit currentTaskIdChanged();
        emit hasActiveTasksChanged();
    }
}

void DownloadManager::startSource(int row)
{
    const int id = m_tasks.at(row).id;
    auto *job = new SourceDownloadJob(m_sources, m_manager, m_tasks.at(row).options, this);
    m_jobs.insert(id, job);
    connect(job, &SourceDownloadJob::progress, this, [this, id](double progress) {
        updateTask(id, [progress](DownloadTask &t) { t.progress = progress; });
    });
    connect(job, &SourceDownloadJob::resolved, this, [this, id](int quality, const QString &type,
                                                              const QString &path) {
        updateTask(id, [&](DownloadTask &t) {
            t.filePath = path;
            t.fileName = QFileInfo(path).fileName();
            t.quality = quality;
            t.type = type;
        });
    });
    connect(job, &SourceDownloadJob::done, this, [this, id](const QString &error, const QString &warning) {
        stopSource(id);
        updateTask(id, [&](DownloadTask &t) {
            t.errorString = error;
            t.warning = warning;
            t.status = error.isEmpty() ? DownloadTask::Completed : DownloadTask::Error;
            if (error.isEmpty()) t.progress = 1.;
            else t.filePath.clear();
        });
        if (error.isEmpty()) emit completedCountChanged();
        startNextTask();
    });
    emit currentTaskIdChanged();
    emit hasActiveTasksChanged();
    updateTask(id, [](DownloadTask &t) { t.status = DownloadTask::Downloading; });
    QTimer::singleShot(0, job, &SourceDownloadJob::start);
}
