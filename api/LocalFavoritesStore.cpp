// SPDX-License-Identifier: Apache-2.0

#include "LocalFavoritesStore.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlEngine>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <utility>

namespace {

constexpr int kMaxEntries = 5000;         // 收藏量上限：超出按最旧淘汰，防文件无限膨胀
constexpr qint64 kMaxFileBytes = 8 * 1024 * 1024;
constexpr int kMaxFolders = 100;          // 收藏夹数上限：防误建上百个夹把选择器撑爆
const QString kDefaultFolderId = QStringLiteral("default");
const QString kDefaultFolderName = QStringLiteral("默认收藏夹");

constexpr int kJsonVersion = 2;

// 本地路径归一：file:// URL → 本地文件路径（同 Playback::localFile 的容错方向），
// 同一文件两种书写形式（DB song.path / fileUrl.toString()）下得到同一键。
QString normalizeLocalPath(const QString &path)
{
    if (path.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
        const QUrl url(path);
        if (url.isLocalFile())
            return url.toLocalFile();
    }
    return path;
}

QString sha256Hex(const QString &text)
{
    return QString::fromUtf8(
        QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}

// generic add*/toggle 快照里的本地路径：本地条目（sourceId=="local"）
// 播放要走真实路径，meta 带 path 就归一收下；音源条目恒为空（path 只归本地）。
QString localPathFromMeta(const QString &sourceId, const QVariantMap &meta)
{
    if (sourceId != QLatin1String("local"))
        return QString();
    return ::normalizeLocalPath(meta.value(QLatin1String("path")).toString());
}

} // namespace

LocalFavoritesStore *LocalFavoritesStore::s_instance = nullptr;

LocalFavoritesStore::LocalFavoritesStore(QObject *parent)
    : QObject(parent)
{
    // 数据目录隔离：WANMUSIC_DATA_DIR 显式指定（与 DbService 同开关），
    // 未设置时走 QStandardPaths 正常落点
    QString dir = qEnvironmentVariable("WANMUSIC_DATA_DIR");
    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    m_filePath = dir + QStringLiteral("/local-favorites.json");
    load();
    m_likesPath = dir + QStringLiteral("/local-likes.json");
    loadLikes();
}

LocalFavoritesStore *LocalFavoritesStore::instance()
{
    if (!s_instance)
        s_instance = new LocalFavoritesStore(QCoreApplication::instance());
    return s_instance;
}

LocalFavoritesStore *LocalFavoritesStore::create(QQmlEngine *qmlEngine, QJSEngine *jsEngine)
{
    Q_UNUSED(qmlEngine)
    Q_UNUSED(jsEngine)
    auto *store = instance();
    QQmlEngine::setObjectOwnership(store, QQmlEngine::CppOwnership);
    return store;
}

QString LocalFavoritesStore::trackIdForPath(const QString &path) const
{
    return sha256Hex(::normalizeLocalPath(path));
}

void LocalFavoritesStore::loadLikes()
{
    QFile file(m_likesPath);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const auto rows = QJsonDocument::fromJson(file.read(kMaxFileBytes + 1)).array();
    for (const auto &value : rows) {
        auto row = value.toObject().toVariantMap();
        const auto path = normalizeLocalPath(row.value("path").toString());
        if (path.isEmpty() || m_likedPaths.contains(path))
            continue;
        row["path"] = path;
        row["trackId"] = trackIdForPath(path);
        m_likes.append(row);
        m_likedPaths.insert(path);
    }
}

bool LocalFavoritesStore::isLocalLiked(const QString &path) const
{
    return m_likedPaths.contains(normalizeLocalPath(path));
}

bool LocalFavoritesStore::toggleLocalLike(const QString &path, const QVariantMap &meta)
{
    const auto local = normalizeLocalPath(path);
    if (local.isEmpty())
        return false;
    const bool liked = m_likedPaths.contains(local);
    auto next = m_likes;
    if (liked) {
        next.removeIf([&](const QVariant &item) {
            return item.toMap().value("path").toString() == local;
        });
    } else {
        QVariantMap row{{"path", local}, {"trackId", trackIdForPath(local)}};
        for (const auto &key : {"title", "artist", "album", "duration", "cover"})
            if (meta.contains(key))
                row.insert(key, meta.value(key));
        next.prepend(row);
    }

    // 仅在写入成功后切换按钮和列表，保留已有喜欢，永不淘汰旧条目。
    const auto data = QJsonDocument(QJsonArray::fromVariantList(next)).toJson(QJsonDocument::Compact);
    QSaveFile file(m_likesPath);
    if (data.size() > kMaxFileBytes || !QDir().mkpath(QFileInfo(m_likesPath).absolutePath())
        || !file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        emit prompt(tr("无法保存我喜欢的音乐"), 2);
        return liked;
    }
    m_likes = std::move(next);
    if (liked)
        m_likedPaths.remove(local);
    else
        m_likedPaths.insert(local);
    emit localLikesChanged();
    return !liked;
}

// ---- 收藏夹 ----

QVariantMap LocalFavoritesStore::folderMeta(const Folder &folder) const
{
    QVariantMap out;
    out.insert(QStringLiteral("id"), folder.id);
    out.insert(QStringLiteral("name"), folder.name);
    out.insert(QStringLiteral("createdAt"), folder.createdAt);
    out.insert(QStringLiteral("builtin"), folder.builtin);
    out.insert(QStringLiteral("count"), countIn(folder.id));
    return out;
}

QVariantList LocalFavoritesStore::folders() const
{
    QVariantList out;
    out.reserve(m_folders.size());
    for (const Folder &folder : m_folders)
        out.append(folderMeta(folder));
    return out;
}

LocalFavoritesStore::Folder *LocalFavoritesStore::findFolder(const QString &folderId)
{
    for (Folder &folder : m_folders) {
        if (folder.id == folderId)
            return &folder;
    }
    return nullptr;
}

// 越界回退默认夹：QML 传来的夹 id 在夹被删后可能失效，收进默认夹而不是丢数据。
QString LocalFavoritesStore::folderIdOr(const QString &folderId) const
{
    for (const Folder &folder : m_folders) {
        if (folder.id == folderId)
            return folder.id;
    }
    return kDefaultFolderId;
}

QVariantList LocalFavoritesStore::itemsIn(const QString &folderId) const
{
    const QString resolved = folderIdOr(folderId);
    QVariantList out;
    for (const Entry &entry : m_entries) {
        if (entry.folder == resolved)
            out.append(metaOf(entry));
    }
    return out;
}

int LocalFavoritesStore::countIn(const QString &folderId) const
{
    const QString resolved = folderIdOr(folderId);
    int total = 0;
    for (const Entry &entry : m_entries) {
        if (entry.folder == resolved)
            ++total;
    }
    return total;
}

QString LocalFavoritesStore::createFolder(const QString &name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || m_folders.size() >= kMaxFolders)
        return {};
    for (const Folder &folder : m_folders) {
        if (folder.name.compare(trimmed, Qt::CaseInsensitive) == 0)
            return {}; // 重名拒绝（不区分大小写，夹名是给人看的）
    }
    Folder folder;
    folder.id = QStringLiteral("f%1-%2").arg(QDateTime::currentMSecsSinceEpoch())
                    .arg(m_folders.size());
    folder.name = trimmed;
    folder.createdAt = QDateTime::currentMSecsSinceEpoch();
    m_folders.append(folder);
    save();
    emit changed();
    return folder.id;
}

bool LocalFavoritesStore::renameFolder(const QString &folderId, const QString &name)
{
    const QString trimmed = name.trimmed();
    Folder *folder = findFolder(folderId);
    if (!folder || folder->builtin || trimmed.isEmpty())
        return false;
    for (const Folder &other : m_folders) {
        if (other.id != folderId && other.name.compare(trimmed, Qt::CaseInsensitive) == 0)
            return false;
    }
    folder->name = trimmed;
    save();
    emit changed();
    return true;
}

bool LocalFavoritesStore::deleteFolder(const QString &folderId)
{
    Folder *folder = findFolder(folderId);
    if (!folder || folder->builtin)
        return false;
    const QString removedId = folder->id;
    // 删夹时将曲目移回默认夹，保留收藏。
    for (Entry &entry : m_entries) {
        if (entry.folder == removedId)
            entry.folder = kDefaultFolderId;
    }
    for (int i = 0; i < m_folders.size(); ++i) {
        if (m_folders.at(i).id == removedId) {
            m_folders.removeAt(i);
            break;
        }
    }
    save();
    emit changed();
    return true;
}

// ---- 条目 ----

QVariantMap LocalFavoritesStore::metaOf(const Entry &entry)
{
    QVariantMap out;
    out.insert(QStringLiteral("sourceId"), entry.sourceId);
    out.insert(QStringLiteral("trackId"), entry.trackId);
    out.insert(QStringLiteral("title"), entry.title);
    out.insert(QStringLiteral("artist"), entry.artist);
    out.insert(QStringLiteral("album"), entry.album);
    out.insert(QStringLiteral("duration"), entry.duration);
    out.insert(QStringLiteral("cover"), entry.cover);
    out.insert(QStringLiteral("path"), entry.path);
    out.insert(QStringLiteral("addedAt"), entry.addedAt);
    out.insert(QStringLiteral("isLocal"), entry.isLocal());
    out.insert(QStringLiteral("folder"), entry.folder);
    return out;
}

void LocalFavoritesStore::rebuildItems()
{
    m_items.clear();
    m_items.reserve(m_entries.size());
    for (const Entry &entry : m_entries)
        m_items.append(metaOf(entry));
}

QVariantMap LocalFavoritesStore::itemAt(int index) const
{
    if (index < 0 || index >= m_entries.size())
        return {};
    return metaOf(m_entries.at(index));
}

bool LocalFavoritesStore::isFavorite(const QString &sourceId, const QString &trackId) const
{
    if (sourceId.isEmpty() || trackId.isEmpty())
        return false;
    for (const Entry &entry : m_entries) {
        if (entry.sourceId == sourceId && entry.trackId == trackId)
            return true;
    }
    return false;
}

bool LocalFavoritesStore::isFavoriteIn(const QString &folderId, const QString &sourceId,
                                       const QString &trackId) const
{
    if (sourceId.isEmpty() || trackId.isEmpty())
        return false;
    const QString resolved = folderIdOr(folderId);
    for (const Entry &entry : m_entries) {
        if (entry.sourceId == sourceId && entry.trackId == trackId
            && entry.folder == resolved)
            return true;
    }
    return false;
}

bool LocalFavoritesStore::isLocalFavorite(const QString &path) const
{
    return isFavorite(QStringLiteral("local"), trackIdForPath(path));
}

LocalFavoritesStore::Entry *LocalFavoritesStore::find(const QString &sourceId,
                                                      const QString &trackId)
{
    for (Entry &entry : m_entries) {
        if (entry.sourceId == sourceId && entry.trackId == trackId)
            return &entry;
    }
    return nullptr;
}

bool LocalFavoritesStore::addEntry(Entry &&entry)
{
    if (!entry.isValid())
        return false;
    entry.folder = folderIdOr(entry.folder); // 未指定/越界 → 默认夹
    Entry *existing = find(entry.sourceId, entry.trackId);
    if (existing) {
        if (existing->folder == entry.folder)
            return false;
        existing->folder = entry.folder;
        rebuildItems();
        save();
        emit changed();
        return true;
    }
    entry.addedAt = QDateTime::currentMSecsSinceEpoch();
    const QString sourceId = entry.sourceId;
    const QString trackId = entry.trackId;
    m_entries.prepend(std::move(entry)); // 新在前
    while (m_entries.size() > kMaxEntries)
        m_entries.removeLast();
    rebuildItems();
    save();
    emit changed();
    emit favoriteChanged(sourceId, trackId, true);
    return true;
}

bool LocalFavoritesStore::removeEntry(const QString &sourceId, const QString &trackId)
{
    for (int i = 0; i < m_entries.size(); ++i) {
        const Entry &entry = m_entries.at(i);
        if (entry.sourceId == sourceId && entry.trackId == trackId) {
            m_entries.removeAt(i);
            rebuildItems();
            save();
            emit changed();
            emit favoriteChanged(sourceId, trackId, false);
            return true;
        }
    }
    return false;
}

bool LocalFavoritesStore::add(const QString &sourceId, const QString &trackId,
                              const QVariantMap &meta)
{
    return addToFolder(kDefaultFolderId, sourceId, trackId, meta);
}

LocalFavoritesStore::Entry LocalFavoritesStore::songEntry(
    const QString &folderId, const QString &sourceId, const QString &trackId, const QVariantMap &meta)
{
    Entry entry;
    entry.sourceId = sourceId;
    entry.trackId = trackId;
    entry.title = meta.value(QStringLiteral("title")).toString();
    entry.artist = meta.value(QStringLiteral("artist")).toString();
    entry.album = meta.value(QStringLiteral("album")).toString();
    entry.duration = meta.value(QStringLiteral("duration")).toLongLong();
    entry.cover = meta.value(QStringLiteral("cover")).toString();
    entry.path = localPathFromMeta(sourceId, meta);
    entry.folder = folderId;
    return entry;
}

bool LocalFavoritesStore::addToFolder(const QString &folderId, const QString &sourceId,
                                      const QString &trackId, const QVariantMap &meta)
{
    return addEntry(songEntry(folderId, sourceId, trackId, meta));
}

int LocalFavoritesStore::addMissingToFolder(const QString &folderId, const QString &sourceId,
                                            const QVariantList &songs)
{
    if (sourceId.isEmpty() || !findFolder(folderId))
        return 0;
    // 弹窗打开后收藏可能已改变。提交时按同一音源去重，不移动已有条目，
    // 不为整表收藏淘汰旧收藏。快照、写盘和列表刷新只做一次。
    QSet<QString> known;
    for (const auto &entry : std::as_const(m_entries))
        if (entry.sourceId == sourceId)
            known.insert(entry.trackId);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    QStringList added;
    for (const auto &song : songs) {
        if (m_entries.size() >= kMaxEntries)
            break;
        const auto meta = song.toMap();
        const auto id = meta.value("trackId").toString();
        if (known.contains(id))
            continue;
        auto entry = songEntry(folderId, sourceId, id, meta);
        if (!entry.isValid())
            continue;
        entry.addedAt = now;
        m_entries.prepend(std::move(entry));
        added.append(id);
        known.insert(id);
    }
    if (!added.isEmpty()) {
        rebuildItems();
        save();
        emit changed();
        for (const auto &id : std::as_const(added))
            emit favoriteChanged(sourceId, id, true);
    }
    return added.size();
}

bool LocalFavoritesStore::remove(const QString &sourceId, const QString &trackId)
{
    return removeEntry(sourceId, trackId);
}

bool LocalFavoritesStore::removeFromFolder(const QString &folderId, const QString &sourceId,
                                           const QString &trackId)
{
    Entry *entry = find(sourceId, trackId);
    if (!entry || entry->folder != folderIdOr(folderId))
        return false; // 不在此夹：不跨夹误删（选择器只对勾选夹生效）
    return removeEntry(sourceId, trackId);
}

bool LocalFavoritesStore::toggle(const QString &sourceId, const QString &trackId,
                                 const QVariantMap &meta)
{
    if (isFavorite(sourceId, trackId)) {
        remove(sourceId, trackId);
        return false;
    }
    return add(sourceId, trackId, meta);
}

bool LocalFavoritesStore::addLocal(const QString &path, const QVariantMap &meta)
{
    return addLocalToFolder(kDefaultFolderId, path, meta);
}

bool LocalFavoritesStore::addLocalToFolder(const QString &folderId, const QString &path,
                                           const QVariantMap &meta)
{
    const QString normalized = ::normalizeLocalPath(path);
    if (normalized.isEmpty())
        return false;
    Entry entry;
    entry.sourceId = QStringLiteral("local");
    entry.trackId = sha256Hex(normalized);
    entry.title = meta.value(QStringLiteral("title")).toString();
    entry.artist = meta.value(QStringLiteral("artist")).toString();
    entry.album = meta.value(QStringLiteral("album")).toString();
    entry.duration = meta.value(QStringLiteral("duration")).toLongLong();
    entry.cover = meta.value(QStringLiteral("cover")).toString();
    entry.path = normalized;
    entry.folder = folderIdOr(folderId);
    return addEntry(std::move(entry));
}

bool LocalFavoritesStore::removeLocal(const QString &path)
{
    return removeEntry(QStringLiteral("local"), trackIdForPath(path));
}

bool LocalFavoritesStore::toggleLocal(const QString &path, const QVariantMap &meta)
{
    if (isLocalFavorite(path)) {
        removeLocal(path);
        return false;
    }
    return addLocal(path, meta);
}

void LocalFavoritesStore::clear()
{
    if (m_entries.isEmpty())
        return;
    m_entries.clear();
    rebuildItems();
    save();
    emit changed();
}

void LocalFavoritesStore::clearFolder(const QString &folderId)
{
    const QString resolved = folderIdOr(folderId);
    bool removedAny = false;
    for (int i = m_entries.size() - 1; i >= 0; --i) {
        if (m_entries.at(i).folder == resolved) {
            const Entry entry = m_entries.at(i);
            m_entries.removeAt(i);
            emit favoriteChanged(entry.sourceId, entry.trackId, false);
            removedAny = true;
        }
    }
    if (!removedAny)
        return;
    rebuildItems();
    save();
    emit changed();
}

// ---- 持久化 ----

void LocalFavoritesStore::load()
{
    m_entries.clear();
    m_folders.clear();
    ensureDefaultFolder(); // 默认夹恒在首位：坏文件/首次使用也保底
    QFile file(m_filePath);
    if (!file.open(QIODevice::ReadOnly))
        return; // 首次使用：空列表起步
    const QByteArray bytes = file.read(kMaxFileBytes + 1);
    if (bytes.size() > kMaxFileBytes) {
        qWarning() << "[local-favorites] 文件过大，忽略:" << m_filePath;
        emit prompt(QStringLiteral("收藏文件过大已忽略，列表已重置"), 0);
        return;
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        qWarning() << "[local-favorites] 解析失败:" << parseError.errorString();
        return; // 坏文件不覆盖：保存动作会把好数据写回（首次变更时）
    }
    const QJsonObject root = document.object();
    if (root.value(QLatin1String("version")).toInteger(0) != kJsonVersion) {
        qWarning() << "[local-favorites] 非当前格式(v" << kJsonVersion
                   << ")，按空库起步:" << m_filePath;
        return;
    }
    const QJsonArray folderArray = root.value(QLatin1String("folders")).toArray();
    for (const QJsonValue &value : folderArray) {
        const QJsonObject object = value.toObject();
        Folder folder;
        folder.id = object.value(QLatin1String("id")).toString();
        folder.name = object.value(QLatin1String("name")).toString().trimmed();
        folder.createdAt = object.value(QLatin1String("createdAt")).toInteger(0);
        folder.builtin = object.value(QLatin1String("builtin")).toBool();
        if (folder.id.isEmpty() || folder.name.isEmpty())
            continue; // 跳过坏行
        if (findFolder(folder.id))
            continue; // 夹 id 重复防御（默认夹已预置，文件里的同名条目按预置为准）
        m_folders.append(folder);
    }
    const QJsonArray items = root.value(QLatin1String("items")).toArray();
    for (const QJsonValue &value : items) {
        const QJsonObject object = value.toObject();
        Entry entry;
        entry.sourceId = object.value(QLatin1String("sourceId")).toString();
        entry.trackId = object.value(QLatin1String("trackId")).toString();
        entry.title = object.value(QLatin1String("title")).toString();
        entry.artist = object.value(QLatin1String("artist")).toString();
        entry.album = object.value(QLatin1String("album")).toString();
        entry.duration = object.value(QLatin1String("duration")).toInteger(0);
        entry.cover = object.value(QLatin1String("cover")).toString();
        entry.path = object.value(QLatin1String("path")).toString();
        entry.addedAt = object.value(QLatin1String("addedAt")).toInteger(0);
        entry.folder = object.value(QLatin1String("folder")).toString();
        if (!entry.isValid())
            continue; // 跳过坏行，不让一条脏数据拖垮整表
        if (find(entry.sourceId, entry.trackId))
            continue;
        if (!findFolder(entry.folder))
            entry.folder = kDefaultFolderId; // 夹已被删 → 回默认夹
        m_entries.append(entry);
    }
    rebuildItems();
}

void LocalFavoritesStore::save()
{
    QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    QJsonArray items;
    for (const Entry &entry : m_entries) {
        QJsonObject object;
        object.insert(QLatin1String("sourceId"), entry.sourceId);
        object.insert(QLatin1String("trackId"), entry.trackId);
        object.insert(QLatin1String("title"), entry.title);
        object.insert(QLatin1String("artist"), entry.artist);
        object.insert(QLatin1String("album"), entry.album);
        object.insert(QLatin1String("duration"), entry.duration);
        object.insert(QLatin1String("cover"), entry.cover);
        object.insert(QLatin1String("path"), entry.path);
        object.insert(QLatin1String("addedAt"), entry.addedAt);
        object.insert(QLatin1String("folder"), entry.folder);
        items.append(object);
    }
    QJsonArray folderArray;
    for (const Folder &folder : m_folders) {
        QJsonObject object;
        object.insert(QLatin1String("id"), folder.id);
        object.insert(QLatin1String("name"), folder.name);
        object.insert(QLatin1String("createdAt"), folder.createdAt);
        object.insert(QLatin1String("builtin"), folder.builtin);
        folderArray.append(object);
    }
    QJsonObject root;
    root.insert(QLatin1String("version"), kJsonVersion);
    root.insert(QLatin1String("folders"), folderArray);
    root.insert(QLatin1String("items"), items);
    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "[local-favorites] 写入失败:" << m_filePath << file.errorString();
        emit prompt(QStringLiteral("收藏保存失败：无法写入 %1").arg(m_filePath), 0);
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    if (!file.commit()) {
        qWarning() << "[local-favorites] 提交失败:" << m_filePath << file.errorString();
        emit prompt(QStringLiteral("收藏保存失败：%1").arg(file.errorString()), 0);
    }
}

// ---- 收藏夹 ----

void LocalFavoritesStore::ensureDefaultFolder()
{
    // 默认夹恒在首位：加载缺失/被手工改坏都补回来
    for (int i = 0; i < m_folders.size(); ++i) {
        if (m_folders.at(i).id == kDefaultFolderId) {
            Folder folder = m_folders.takeAt(i);
            folder.builtin = true;
            if (folder.name.isEmpty())
                folder.name = kDefaultFolderName;
            m_folders.prepend(folder);
            return;
        }
    }
    Folder folder;
    folder.id = kDefaultFolderId;
    folder.name = kDefaultFolderName;
    folder.builtin = true;
    m_folders.prepend(folder);
}
