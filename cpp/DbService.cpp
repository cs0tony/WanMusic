// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.

#include "DbService.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QMutex>
#include <QMutexLocker>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QThread>

#include <atomic>

namespace {
const QString kConnName = QStringLiteral("wanmusic_db_worker");
constexpr int kSchemaVersion = 1;
}

class DbWorker;

struct DbService::Impl {
    QThread thread;
    DbWorker *worker = nullptr;
};

class DbWorker : public QObject
{
    Q_OBJECT
public:
    QMutex mutex;
    std::deque<DbService::Job> queue;
    QSqlDatabase db;
    bool drainScheduled = false;
    std::atomic_bool writeFailed{false};

public slots:
    void open()
    {
        if (QSqlDatabase::contains(kConnName))
            db = QSqlDatabase::database(kConnName, true);
        else
            db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), kConnName);
        db.setDatabaseName(DbService::dataDir() + QStringLiteral("/player_data.db"));
        db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=8000"));
        if (!db.open()) {
            qWarning() << "[db] 打开失败:" << db.lastError().text();
            return;
        }

        // Multi-process Daemon + UI access player_data.db concurrently;
        // WAL mode with NORMAL synchronous and BUSY_TIMEOUT allows concurrent readers/writers safely.
        QSqlQuery pragma(db);
        pragma.exec(QStringLiteral("PRAGMA journal_mode = WAL"));
        pragma.exec(QStringLiteral("PRAGMA synchronous = NORMAL"));
        pragma.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
        // UI 和 daemon 可能同时打开空库。检查、建表、写格式标记必须原子完成。
        if (!pragma.exec(QStringLiteral("BEGIN IMMEDIATE"))
            || !DbService::ensureSchema(db) || !db.commit()) {
            qWarning() << "[db] 数据库初始化失败:" << db.databaseName()
                       << pragma.lastError().text() << db.lastError().text();
            db.rollback();
            db.close();
        }
    }

    void reopen()
    {
        const QString name = db.connectionName();
        db.close();
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(name);
        open();
    }

    void drain()
    {
        for (;;) {
            DbService::Job job;
            {
                QMutexLocker lock(&mutex);
                if (queue.empty()) {
                    drainScheduled = false;
                    return;
                }
                job = std::move(queue.front());
                queue.pop_front();
            }
            if (!job)
                continue;
            job(db);
            if (writeFailed.exchange(false)) {
                qWarning() << "[db] 写失败，连接已重开，任务重试一次";
                reopen();
                job(db);
            }
        }
    }

    void markWriteFailed(const QSqlError &error)
    {
        const QString text = error.databaseText() + error.driverText();
        if (error.nativeErrorCode() == QLatin1String("8")
            || text.contains(QLatin1String("readonly"), Qt::CaseInsensitive)
            || text.contains(QLatin1String("read-only"), Qt::CaseInsensitive)) {
            writeFailed.store(true, std::memory_order_relaxed);
        }
    }

    void close()
    {
        if (db.isOpen())
            db.close();
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(kConnName);
    }
};

DbService::DbService()
    : m_impl(new Impl)
{
    m_impl->worker = new DbWorker;
    m_impl->worker->moveToThread(&m_impl->thread);
    QObject::connect(&m_impl->thread, &QThread::started, m_impl->worker, &DbWorker::open);
    QObject::connect(&m_impl->thread, &QThread::finished, m_impl->worker, &DbWorker::close);
    m_impl->thread.setObjectName(QStringLiteral("wanmusic-db"));
    m_impl->thread.start();
}

DbService::~DbService()
{
    m_impl->thread.quit();
    m_impl->thread.wait();
    delete m_impl->worker;
    delete m_impl;
}

DbService *DbService::instance()
{
    static DbService *service = new DbService;
    return service;
}

void DbService::submit(Job job)
{
    if (!job)
        return;

    bool schedule = false;
    {
        QMutexLocker lock(&m_impl->worker->mutex);
        m_impl->worker->queue.push_back(std::move(job));
        if (!m_impl->worker->drainScheduled) {
            m_impl->worker->drainScheduled = true;
            schedule = true;
        }
    }
    if (schedule)
        QMetaObject::invokeMethod(m_impl->worker, "drain", Qt::QueuedConnection);
}

void DbService::markWriteFailed(const QSqlError &error)
{
    instance()->m_impl->worker->markWriteFailed(error);
}

QString DbService::dataDir()
{
    static const QString dir = [] {
        QStringList candidates;
        const QString preferred = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        // 显式配置的数据目录优先，其次尝试应用数据目录与程序旁的 WanMusicData。
        const QString overrideDir = qEnvironmentVariable("WANMUSIC_DATA_DIR");
        if (!overrideDir.isEmpty())
            candidates << overrideDir;
        candidates << preferred;
        candidates << QCoreApplication::applicationDirPath() + QStringLiteral("/WanMusicData");

        QString chosen;
        for (const QString &candidate : std::as_const(candidates)) {
            if (candidate.isEmpty() || !QDir().mkpath(candidate))
                continue;
            if (dbWritable(candidate + QStringLiteral("/player_data.db"))) {
                chosen = candidate;
                break;
            }
            qWarning() << "[db] 该目录无法写库:" << candidate;
        }
        if (chosen.isEmpty())
            chosen = preferred;

        qInfo() << "[db] 数据目录:" << chosen;
        return chosen;
    }();
    return dir;
}

bool DbService::dbWritable(const QString &dbPath)
{
    const QString name = QStringLiteral("writable_probe");
    bool ok = false;
    {
        QSqlDatabase probe = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        probe.setDatabaseName(dbPath);
        probe.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=8000"));
        if (probe.open()) {
            QSqlQuery q(probe);
            // 探针只存在于未提交事务内，不影响另一进程对空库的判断。
            ok = probe.transaction()
                 && q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS db_write_probe (x INTEGER)"))
                 && probe.rollback();
        }
        probe.close();
    }
    QSqlDatabase::removeDatabase(name);
    return ok;
}

QString DbService::cacheDir()
{
    static const QString dir = [] {
        const QString path = dataDir() + QStringLiteral("/cache");
        QDir().mkpath(path);
        return path;
    }();
    return dir;
}

bool DbService::ensureSchema(QSqlDatabase &db)
{
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next())
        return false;
    const int version = query.value(0).toInt();
    query.finish();

    const auto ensureFavoriteFolder = [&query] {
        return query.exec(QStringLiteral(
            "INSERT INTO folders (name, type) SELECT '默认收藏夹', 'fav' "
            "WHERE NOT EXISTS (SELECT 1 FROM folders WHERE type = 'fav')"));
    };
    if (version == kSchemaVersion)
        return ensureFavoriteFolder();
    if (version != 0 || !db.tables().isEmpty()) {
        qWarning() << "[db] Unsupported database version:" << version;
        return false;
    }

    const QStringList statements = {
        QStringLiteral(
            "CREATE TABLE download_files ("
            "path TEXT PRIMARY KEY, "
            "metadata TEXT NOT NULL, "
            "imported INTEGER NOT NULL DEFAULT 0)"),
        QStringLiteral(
            "CREATE TABLE folders ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT, "
            "name TEXT NOT NULL, "
            "type TEXT NOT NULL DEFAULT 'my', "
            "path TEXT DEFAULT '', "
            "created_at DATETIME DEFAULT CURRENT_TIMESTAMP, "
            "sort_order INTEGER NOT NULL DEFAULT 0)"),
        QStringLiteral(
            "CREATE TABLE songs ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT, "
            "folder_id INTEGER NOT NULL, "
            "name TEXT NOT NULL, "
            "path TEXT NOT NULL, "
            "singer TEXT DEFAULT '', "
            "duration INTEGER DEFAULT 0, "
            "tag_title TEXT DEFAULT '', "
            "tag_album TEXT DEFAULT '', "
            "tag_artist TEXT DEFAULT '', "
            "tag_cover TEXT DEFAULT '', "
            "tagged INTEGER NOT NULL DEFAULT 0, "
            "FOREIGN KEY (folder_id) REFERENCES folders(id) ON DELETE CASCADE)"),
        QStringLiteral(
            "CREATE TABLE favorites ("
            "id TEXT NOT NULL,"
            "title TEXT NOT NULL,"
            "artist TEXT,"
            "cover TEXT,"
            "source TEXT NOT NULL,"
            "duration INTEGER DEFAULT 0,"
            "type TEXT NOT NULL,"
            "folder_id INTEGER,"
            "created_at DATETIME DEFAULT CURRENT_TIMESTAMP,"
            "PRIMARY KEY (type, source, id))"),
        QStringLiteral(
            "CREATE TABLE playlists ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT, "
            "name TEXT NOT NULL, "
            "created_at DATETIME DEFAULT CURRENT_TIMESTAMP, "
            "updated_at DATETIME DEFAULT CURRENT_TIMESTAMP)"),
        QStringLiteral(
            "CREATE TABLE playlist_songs ("
            "playlist_id INTEGER NOT NULL, "
            "position INTEGER NOT NULL, "
            "name TEXT NOT NULL, "
            "path TEXT NOT NULL, "
            "songer TEXT DEFAULT '', "
            "source TEXT NOT NULL DEFAULT 'local', "
            "cover TEXT DEFAULT '', "
            "PRIMARY KEY (playlist_id, position), "
            "FOREIGN KEY (playlist_id) REFERENCES playlists(id) ON DELETE CASCADE)"),

        QStringLiteral("CREATE INDEX idx_songs_folder ON songs(folder_id)"),
        QStringLiteral("CREATE INDEX idx_folders_type ON folders(type)"),
        QStringLiteral("CREATE UNIQUE INDEX idx_songs_path ON songs(folder_id, path)"),
        QStringLiteral("CREATE INDEX idx_favorites_folder ON favorites(folder_id)"),
        QStringLiteral("CREATE INDEX idx_favorites_type_created ON favorites(type, created_at DESC)"),

        QStringLiteral("PRAGMA user_version = %1").arg(kSchemaVersion)
    };
    for (const auto &sql : statements) {
        if (!query.exec(sql)) {
            qWarning() << "[db] 建表失败:" << query.lastError().text();
            return false;
        }
    }
    return ensureFavoriteFolder();
}

#include "DbService.moc"