// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
#include "LocalMusicScanner.h"

#include "module/LocalTrackReader.h"
#include "DbService.h"
#include "SearchResultModel.h"
#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <algorithm>

namespace {
// QML 可能传本地路径或 file:// URL，统一成绝对路径再与模型比较
QString toLocalPath(const QString &raw)
{
    if (raw.isEmpty())
        return {};
    const QUrl url(raw);
    if (url.isLocalFile())
        return QDir::cleanPath(url.toLocalFile());
    return QDir::cleanPath(QFileInfo(raw).absoluteFilePath());
}

// 图片缓存不含标题/歌手/时长。按扫描根目录保存一个可丢弃的索引，只有
// 音频或同名 JSON 变更、内嵌封面被清理时才重读标签。目录图每轮另行匹配。
QString indexPath(const QString &cacheDir, const QString &root)
{
    const auto id = QCryptographicHash::hash(root.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QDir(cacheDir).filePath(QStringLiteral("tracks-v1-%1.json").arg(QString::fromLatin1(id)));
}

QHash<QString, QJsonObject> readIndex(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QHash<QString, QJsonObject> rows;
    const auto entries = QJsonDocument::fromJson(file.readAll()).array();
    rows.reserve(entries.size());
    for (const auto &entry : entries) {
        const auto row = entry.toObject();
        rows.insert(row.value("path").toString(), row);
    }
    return rows;
}

bool restoreMetadata(LocalFileEntry &e, const QJsonObject &row, qint64 jsonModified)
{
    const QString cover = row.value("cover").toString();
    const QUrl url(cover);
    if (row.value("size").toInteger(-1) != e.size
        || row.value("modified").toInteger() != e.modified.toMSecsSinceEpoch()
        || row.value("jsonModified").toInteger() != jsonModified
        || row.value("duration").toInt() <= 0 || row.value("title").toString().isEmpty()
        || (url.isLocalFile() && !QFileInfo::exists(url.toLocalFile())))
        return false;
    e.title = row.value("title").toString();
    e.artist = row.value("artist").toString();
    e.album = row.value("album").toString();
    e.duration = row.value("duration").toInt();
    e.coverUrl = cover;
    return true;
}

} // namespace

void LocalScanWorker::runWith(const LocalScanParams &p, quint64 myGen)
{
    // 先查后清：入口先确认自己仍是最新请求（generation 未被更新的 startScan/
    // 析构 bump），才允许接管并清掉 cancel——被取代或被取消的排队任务到此
    // 返回，冲不掉取消标志；随后复查一次，关闭“清 cancel 与新请求落地”之间的竞窗
    if (generation.load() != myGen)
        return;
    cancel.store(false);
    if (generation.load() != myGen)
        return;

    params = p;
    m_index.clear();
    const QString path = params.folder;
    if (path.isEmpty()) {
        emit failed(myGen, QStringLiteral("empty folder"));
        return;
    }
    QDir dir(path);
    if (!dir.exists()) {
        emit failed(myGen, path);
        return;
    }
    QDir::Filters filters = QDir::Files | QDir::NoDotAndDotDot;
    if (params.showDirs)
        filters |= QDir::Dirs;
    QDirIterator::IteratorFlags itFlags = QDirIterator::NoIteratorFlags;
    if (params.recursive)
        itFlags |= QDirIterator::Subdirectories;
    QDirIterator it(dir.absolutePath(), params.nameFilters, filters, itFlags);

    QList<LocalFileEntry> list;
    list.reserve(1024);
    int reported = 0;
    int count = 0;
    while (it.hasNext()) {
        if (cancel.load())
            return;
        it.next();
        const QFileInfo fi = it.fileInfo();
        LocalFileEntry e;
        e.name = fi.fileName();
        e.path = fi.absoluteFilePath();
        e.size = fi.size();
        e.modified = fi.lastModified();
        list.append(e);
        if ((++count - reported) >= 200) {
            reported = count;
            emit progress(myGen, count);
        }
    }
    const bool rev = params.sortReversed;
    switch (params.sortField) {
    case 1:
        std::sort(list.begin(), list.end(), [rev](const LocalFileEntry &a, const LocalFileEntry &b) { return rev ? a.name > b.name : a.name < b.name; });
        break;
    case 2:
        std::sort(list.begin(), list.end(), [rev](const LocalFileEntry &a, const LocalFileEntry &b) { return rev ? a.modified > b.modified : a.modified < b.modified; });
        break;
    case 3:
        std::sort(list.begin(), list.end(), [rev](const LocalFileEntry &a, const LocalFileEntry &b) { return rev ? a.size > b.size : a.size < b.size; });
        break;
    default:
        break;
    }
    const QString index = indexPath(params.cacheDir, dir.absolutePath());
    auto previous = readIndex(index);
    QJsonArray next;
    LocalTrackReader reader;
    const int total = list.size();
    QVector<qint64> jsonModified(total);
    bool dirty = false;
    for (int i = 0; i < total; ++i) {
        if (cancel.load())
            return;
        auto &e = list[i];
        const QFileInfo fi(e.path);
        const QFileInfo json(fi.absoluteDir(), fi.completeBaseName() + QStringLiteral(".json"));
        jsonModified[i] = json.lastModified().toMSecsSinceEpoch();
        const QJsonObject row = previous.take(e.path);
        if (restoreMetadata(e, row, jsonModified[i])) {
            next.append(row);
            if (e.coverUrl.isEmpty())
                e.coverUrl = reader.nearbyCover(fi);
        } else {
            dirty = true;
        }
    }
    emit finished(myGen, list);

    // 先交出文件名与命中的索引，首批尽早刷新，后续每 50 行只通知变动区间。
    int chunkStart = -1;
    for (int i = 0; dirty && i < total; ++i) {
        if (cancel.load())
            return;
        auto &e = list[i];
        if (e.title.isEmpty()) {
            if (chunkStart < 0)
                chunkStart = i;
            bool failed = false;
            const auto meta = reader.read(e.path, params.cacheDir, failed);
            e.title = meta.title;
            e.artist = meta.artist;
            e.album = meta.album;
            e.duration = meta.duration;
            e.coverUrl = meta.cover.isEmpty() ? reader.nearbyCover(QFileInfo(e.path)) : meta.cover;
            if (!failed && meta.duration > 0) {
                next.append(QJsonObject{
                    { "path", e.path }, { "size", e.size },
                    { "modified", e.modified.toMSecsSinceEpoch() }, { "jsonModified", jsonModified[i] },
                    { "title", e.title }, { "artist", e.artist }, { "album", e.album },
                    { "duration", e.duration }, { "cover", meta.cover } });
            }
        }
        if (chunkStart >= 0 && (i == 11 || i - chunkStart == 49 || i == total - 1
                                || !list.at(i + 1).title.isEmpty())) {
            emit enriched(myGen, chunkStart, list.mid(chunkStart, i + 1 - chunkStart));
            chunkStart = -1;
            emit progress(myGen, i + 1);
        }
    }
    if (cancel.load() || generation.load() != myGen)
        return;
    if (dirty || !previous.isEmpty()) {
        QSaveFile file(index);
        if (file.open(QIODevice::WriteOnly)) {
            const auto data = QJsonDocument(next).toJson(QJsonDocument::Compact);
            if (file.write(data) == data.size() && generation.load() == myGen)
                file.commit();
        }
    }
    m_index = std::move(list);
    emit enrichDone(myGen, total);
}

// worker 线程执行；分批 emit 让 UI 边收边显示
void LocalScanWorker::search(const QString &needle, quint64 searchGeneration)
{
    const int total = m_index.size();
    if (needle.isEmpty() || total == 0) {
        emit searchDone(searchGeneration, 0);
        return;
    }

    constexpr int kChunk = 512;
    QList<int> batch;
    batch.reserve(kChunk);
    int hits = 0;
    for (int i = 0; i < total; ++i) {
        const LocalFileEntry &e = m_index.at(i);
        if (!e.name.contains(needle, Qt::CaseInsensitive)
                && !e.title.contains(needle, Qt::CaseInsensitive)
                && !e.artist.contains(needle, Qt::CaseInsensitive)) {
            continue;
        }
        batch.append(i);
        ++hits;
        if (batch.size() >= kChunk) {
            emit searchBatch(searchGeneration, batch);
            batch.clear();
        }
    }
    if (!batch.isEmpty())
        emit searchBatch(searchGeneration, batch);
    emit searchDone(searchGeneration, hits);
}

// 不检查 cancel：删除是用户确认过的操作，中途被取消会出现「删一半」
void LocalScanWorker::deleteFiles(const QStringList &paths)
{
    const int total = paths.size();
    int processed = 0;
    QStringList removed;
    QStringList failed;
    removed.reserve(total);
    for (const QString &raw : paths) {
        const QString local = toLocalPath(raw);
        // 文件已不在磁盘上也算处理完成
        bool ok = false;
        if (!local.isEmpty()) {
            QFile file(local);
            ok = !file.exists() || file.moveToTrash();
        }
        if (ok)
            removed.append(local);
        else
            failed.append(raw);
        ++processed;
        emit deleteProgress(generation.load(), processed, total);
    }

    // 同步收缩索引：UI 侧按同样规则摘行，下标必须继续对齐
    if (!removed.isEmpty()) {
        QSet<QString> targets;
        for (const QString &path : removed)
            targets.insert(path);
        QList<LocalFileEntry> kept;
        kept.reserve(m_index.size());
        for (const LocalFileEntry &entry : m_index) {
            if (!targets.contains(entry.path))
                kept.append(entry);
        }
        m_index = std::move(kept);
    }

    emit deleteFinished(generation.load(), removed, failed);
}

LocalMusicScanner::LocalMusicScanner(QObject *parent)
    : QAbstractListModel(parent)
{
    qRegisterMetaType<QList<LocalFileEntry>>("QList<LocalFileEntry>");
    qRegisterMetaType<QList<int>>("QList<int>");

    // 线程与 worker 均无父对象：析构时只 quit 不等，二者在线程收尾时经
    // finished→deleteLater 自删（DeferredDelete 由 QThreadPrivate::finish
    // 统一冲刷），本对象即刻析构不阻塞主线程
    m_thread = new QThread;
    m_worker = new LocalScanWorker;
    m_worker->moveToThread(m_thread);

    // 0ms 单发定时器合并同一帧内的连环 startScan（一次进页每扫描器只排队一份 run）
    m_scanTimer = new QTimer(this);
    m_scanTimer->setSingleShot(true);
    m_scanTimer->setInterval(0);
    connect(m_scanTimer, &QTimer::timeout, this, &LocalMusicScanner::queueScanRun);

    m_searchResults = new SearchResultModel({SearchResultModel::FileNameRole,
                                             SearchResultModel::FileUrlRole,
                                             SearchResultModel::FileSizeRole,
                                             SearchResultModel::FileModifiedRole,
                                             SearchResultModel::TitleRole,
                                             SearchResultModel::ArtistRole,
                                             SearchResultModel::CoverUrlRole,
                                             SearchResultModel::DurationRole}, this);

    // worker→本对象为自动连接：本对象析构时 Qt 自动断开全部连接，后台
    // 残存回传（worker 在途回调）不会命中已亡对象
    connect(m_worker, &LocalScanWorker::searchBatch, this, &LocalMusicScanner::onWorkerSearchBatch);
    connect(m_worker, &LocalScanWorker::searchDone, this, &LocalMusicScanner::onWorkerSearchDone);
    connect(m_worker, &LocalScanWorker::progress, this, &LocalMusicScanner::onWorkerProgress);
    connect(m_worker, &LocalScanWorker::finished, this, &LocalMusicScanner::onWorkerFinished);
    connect(m_worker, &LocalScanWorker::enriched, this, &LocalMusicScanner::onWorkerEnriched);
    connect(m_worker, &LocalScanWorker::enrichDone, this, &LocalMusicScanner::onWorkerEnrichDone);
    connect(m_worker, &LocalScanWorker::failed, this, &LocalMusicScanner::onWorkerFailed);
    connect(m_worker, &LocalScanWorker::deleteProgress, this, &LocalMusicScanner::onWorkerDeleteProgress);
    connect(m_worker, &LocalScanWorker::deleteFinished, this, &LocalMusicScanner::onWorkerDeleteFinished);

    // 线程收尾自删：finished 由收尾线程发出，worker 同线程直连 deleteLater
    // （DeferredDelete 在线程收尾时冲刷）；线程对象自身回主线程队列删除
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);

    m_thread->start();
}

LocalMusicScanner::~LocalMusicScanner()
{
    // 避免 wait() 长时间阻塞主线程，标记取消并
    // 递增代数后立即返回。在途扫描在下一个文件检查点退出，
    // 排队任务被 quit 丢弃或被代数门禁拦下，切走即停、重进本地重新扫。
    // 生命周期安全：worker 不持有/不回指本对象；本对象析构时自动断开其
    // 全部信号连接；worker 与线程对象经 finished→deleteLater 在线程收尾时
    // 自删（运行中的 run 先于 delete 退出，delete 发生在 worker 线程事件
    // 循环里，无 UAF）。
    if (m_worker) {
        m_worker->cancel.store(true);
        m_worker->generation.fetch_add(1);
    }
    if (m_thread)
        m_thread->quit();
}

int LocalMusicScanner::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_entries.size();
}

QVariant LocalMusicScanner::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    const auto &e = m_entries.at(index.row());
    switch (role) {
    case FileNameRole:     return e.name;
    case FileSizeRole:     return e.size;
    case FileModifiedRole: return e.modified;
    case FileUrlRole:      return QUrl::fromLocalFile(e.path);
    case TitleRole:        return e.title;
    case ArtistRole:       return e.artist;
    case AlbumRole:        return e.album;
    case CoverUrlRole:     return e.coverUrl;
    case DurationRole:     return e.duration;
    default:               return {};
    }
}

QHash<int, QByteArray> LocalMusicScanner::roleNames() const
{
    return {
        {FileNameRole,     "fileName"},
        {FileSizeRole,     "fileSize"},
        {FileModifiedRole, "fileModified"},
        {FileUrlRole,      "fileUrl"},
        {TitleRole,        "title"},
        {ArtistRole,       "artist"},
        {AlbumRole,        "album"},
        {CoverUrlRole,     "cover"},
        {DurationRole,     "duration"}
    };
}

QVariant LocalMusicScanner::get(int index, const QString &role) const
{
    if (index < 0 || index >= m_entries.size())
        return {};
    const auto &e = m_entries.at(index);
    const QString r = role;
    if (r == QStringLiteral("fileName") || r == QStringLiteral("name"))
        return e.name;
    if (r == QStringLiteral("fileUrl") || r == QStringLiteral("url"))
        return QUrl::fromLocalFile(e.path);
    if (r == QStringLiteral("fileSize") || r == QStringLiteral("size"))
        return e.size;
    if (r == QStringLiteral("fileModified") || r == QStringLiteral("modified"))
        return e.modified;
    if (r == QStringLiteral("title"))
        return e.title;
    if (r == QStringLiteral("artist"))
        return e.artist;
    if (r == QStringLiteral("album"))
        return e.album;
    if (r == QStringLiteral("cover"))
        return e.coverUrl;
    if (r == QStringLiteral("duration"))
        return e.duration;
    return {};
}

void LocalMusicScanner::clearEntries()
{
    if (m_entries.isEmpty())
        return;
    beginResetModel();
    m_entries.clear();
    endResetModel();
    emit countChanged();
}

void LocalMusicScanner::setFolder(const QUrl &folder)
{
    if (m_folder == folder)
        return;
    m_folder = folder;
    emit folderChanged();
    startScan();
}

void LocalMusicScanner::setNameFilters(const QStringList &filters)
{
    if (m_nameFilters == filters)
        return;
    m_nameFilters = filters;
    emit nameFiltersChanged();
    if (!m_folder.isEmpty())
        startScan();
}

void LocalMusicScanner::setShowDirs(bool v)
{
    if (m_showDirs == v)
        return;
    m_showDirs = v;
    emit showDirsChanged();
    if (!m_folder.isEmpty())
        startScan();
}

void LocalMusicScanner::setSortField(int v)
{
    if (m_sortField == v)
        return;
    m_sortField = v;
    emit sortFieldChanged();
    if (!m_entries.isEmpty() && !m_folder.isEmpty())
        startScan();
}

void LocalMusicScanner::setSortReversed(bool v)
{
    if (m_sortReversed == v)
        return;
    m_sortReversed = v;
    emit sortReversedChanged();
    if (!m_entries.isEmpty() && !m_folder.isEmpty())
        startScan();
}

void LocalMusicScanner::startScan()
{
    clearSearch();
    // 打断在途扫描 + 代数递增：在途/排队的旧 run 一律被门禁拦下或中途退出；
    // 取消标志由最新那份 run 在入口（gen 门禁通过后）接管清零
    m_worker->cancel.store(true);
    const quint64 gen = m_generation.fetch_add(1) + 1;
    m_worker->generation.store(gen);

    if (m_folder.isEmpty()) {
        m_scanTimer->stop();
        clearEntries();
        if (m_scanning) {
            m_scanning = false;
            emit scanningChanged();
        }
        emit scanFinished(0);
        return;
    }

    if (!m_scanning) {
        m_scanning = true;
        emit scanningChanged();
    }
    // 0ms 单发定时器合并：同一帧内 folder/recursive/nameFilters 等多个 setter
    // 连环 startScan 只排队一份 run，参数以定时器到点时的最终值为准
    m_scanTimer->start();
}

void LocalMusicScanner::queueScanRun()
{
    if (!m_worker)
        return;
    const quint64 myGen = m_generation.load();
    if (m_folder.isEmpty())
        return; // 空目录路径已在 startScan 里同步清空并广播 scanFinished(0)

    LocalScanParams p;
    p.folder = m_folder.toLocalFile();
    p.nameFilters = m_nameFilters;
    p.showDirs = m_showDirs;
    p.recursive = m_recursive;
    p.sortField = m_sortField;
    p.sortReversed = m_sortReversed;
    // 与库里其它封面同目录（DbService 回退时也一致）
    p.cacheDir = DbService::cacheDir();

    LocalScanWorker *w = m_worker;
    // 参数快照整体进 worker 线程，主线程后续写 setter 不再与在途扫描共享可变成员
    QMetaObject::invokeMethod(w, [w, p, myGen] { w->runWith(p, myGen); }, Qt::QueuedConnection);
}

void LocalMusicScanner::rescan()
{
    if (!m_folder.isEmpty())
        startScan();
}

void LocalMusicScanner::deleteFiles(const QVariantList &paths)
{
    QStringList list;
    list.reserve(paths.size());
    for (const QVariant &value : paths) {
        const QString path = value.toString();
        if (!path.isEmpty())
            list.append(path);
    }
    if (list.isEmpty()) {
        // 空列表也要回信号：QML 的模态进度框靠它关闭，否则整个窗口卡死
        emit deleteFinished(0, 0);
        return;
    }

    if (!m_deleting) {
        m_deleting = true;
        emit deletingChanged();
    }
    emit deleteProgress(0, list.size()); // 立刻让进度条显示 0 / N
    QMetaObject::invokeMethod(m_worker, "deleteFiles", Qt::QueuedConnection,
                              Q_ARG(QStringList, list));
}

void LocalMusicScanner::startSearch(const QString &text)
{
    m_searchText = text.trimmed();
    m_searchResults->clearRows();

    if (m_searchText.isEmpty()) {
        m_searchGeneration.fetch_add(1);
        if (m_searchActive) {
            m_searchActive = false;
            emit searchActiveChanged();
        }
        emit searchFinished(0);
        return;
    }

    if (!m_searchActive) {
        m_searchActive = true;
        emit searchActiveChanged();
    }

    const quint64 searchGeneration = m_searchGeneration.fetch_add(1) + 1;
    const QString needle = m_searchText;
    LocalScanWorker *worker = m_worker;
    // 匹配丢给扫描线程；旧结果靠 generation 失效
    QMetaObject::invokeMethod(worker, [worker, needle, searchGeneration] {
        worker->search(needle, searchGeneration);
    }, Qt::QueuedConnection);
}

void LocalMusicScanner::clearSearch()
{
    m_searchGeneration.fetch_add(1);
    m_searchText.clear();
    m_searchResults->clearRows();
    if (m_searchActive) {
        m_searchActive = false;
        emit searchActiveChanged();
    }
}

void LocalMusicScanner::onWorkerSearchBatch(quint64 searchGeneration, const QList<int> &rows)
{
    if (searchGeneration != m_searchGeneration.load())
        return;

    QList<SearchResultModel::Row> batch;
    batch.reserve(rows.size());
    for (int i : rows) {
        if (i < 0 || i >= m_entries.size())
            continue;
        const LocalFileEntry &e = m_entries.at(i);
        SearchResultModel::Row row;
        row.name = e.name;
        row.path = e.path;
        row.fileUrl = QUrl::fromLocalFile(e.path);
        row.size = e.size;
        row.modified = e.modified;
        row.title = e.title;
        row.artist = e.artist;
        row.coverUrl = e.coverUrl;
        row.duration = e.duration;
        batch.append(row);
    }
    if (!batch.isEmpty())
        m_searchResults->appendBatch(batch);
}

void LocalMusicScanner::onWorkerSearchDone(quint64 searchGeneration, int total)
{
    if (searchGeneration != m_searchGeneration.load())
        return;
    emit searchFinished(total);
}

void LocalMusicScanner::onWorkerProgress(quint64 gen, int count)
{
    if (gen != m_generation.load())
        return;
    emit scanProgress(count);
}

void LocalMusicScanner::onWorkerFinished(quint64 gen, QList<LocalFileEntry> entries)
{
    if (gen != m_generation.load())
        return;
    beginResetModel();
    m_entries = std::move(entries);
    endResetModel();
    emit countChanged();
    emit scanFinished(m_entries.size());
}

void LocalMusicScanner::onWorkerEnriched(quint64 gen, int startIndex, QList<LocalFileEntry> chunk)
{
    if (gen != m_generation.load())
        return;
    const int last = qMin(startIndex + chunk.size(), m_entries.size()) - 1;
    if (startIndex < 0 || last < startIndex)
        return;
    for (int i = 0; i < chunk.size() && startIndex + i < m_entries.size(); ++i) {
        LocalFileEntry &dst = m_entries[startIndex + i];
        dst.title = chunk[i].title;
        dst.artist = chunk[i].artist;
        dst.album = chunk[i].album;
        dst.coverUrl = chunk[i].coverUrl;
        dst.duration = chunk[i].duration;
    }
    emit dataChanged(index(startIndex), index(last),
                     {TitleRole, ArtistRole, AlbumRole, CoverUrlRole, DurationRole});
}

void LocalMusicScanner::onWorkerEnrichDone(quint64 gen, int count)
{
    if (gen != m_generation.load())
        return;
    if (m_scanning) {
        m_scanning = false;
        emit scanningChanged();
    }
    emit metadataReady(count);
}

void LocalMusicScanner::onWorkerFailed(quint64 gen, const QString &message)
{
    if (gen != m_generation.load())
        return;
    if (m_scanning) {
        m_scanning = false;
        emit scanningChanged();
    }
    clearEntries();
    qWarning() << "LocalMusicScanner: scan failed:" << message;
}

// 不参与 generation 过期判断：用户主动发起的删除，结果必须处理
void LocalMusicScanner::onWorkerDeleteProgress(quint64 gen, int processed, int total)
{
    Q_UNUSED(gen);
    emit deleteProgress(processed, total);
}

void LocalMusicScanner::onWorkerDeleteFinished(quint64 gen, const QStringList &removed,
                                               const QStringList &failed)
{
    Q_UNUSED(gen);
    if (m_deleting) {
        m_deleting = false;
        emit deletingChanged();
    }
    removeEntriesByPath(removed);
    emit deleteFinished(removed.size(), failed.size());
}

// 只摘掉被删行，不重扫目录、不重跑 TAG
void LocalMusicScanner::removeEntriesByPath(const QStringList &paths)
{
    if (paths.isEmpty() || m_entries.isEmpty())
        return;

    QSet<QString> targets;
    for (const QString &path : paths)
        targets.insert(toLocalPath(path));

    QList<LocalFileEntry> kept;
    kept.reserve(m_entries.size());
    for (const LocalFileEntry &entry : m_entries) {
        if (!targets.contains(entry.path))
            kept.append(entry);
    }
    if (kept.size() == m_entries.size())
        return; // 未命中（列表已刷新），跳过重绘

    beginResetModel();
    m_entries = std::move(kept);
    endResetModel();
    emit countChanged();
}

void LocalMusicScanner::setRecursive(bool v)
{
    if (m_recursive == v)
        return;
    m_recursive = v;
    emit recursiveChanged();
    if (!m_folder.isEmpty())
        startScan();
}
