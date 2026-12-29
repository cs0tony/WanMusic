// SPDX-License-Identifier: Apache-2.0
//
// 本地跨源收藏：纯 UI 进程记账，不经守护进程——
// 本地文件与任何音源的曲目都能加入，数据只存本机 JSON，与各音源平台自带的
// "喜欢"完全无关（平台喜欢是插件自己的 liked 能力，走 Browse 页 builtin=liked
// 路由，两者互不相通）。条目归属收藏夹：内置默认收藏夹不可删/不可改名，用户
// 可建/删/改名（删夹时其中曲目回默认夹，收藏不丢）。去重键 = 来源标识（音源
// id 字符串或 "local"）+ 曲目 id（插件曲目的 opaque id；本地文件为归一路径的
// SHA-256），全库唯一——同一曲目同一时刻只属于一个夹（单 folder 模型），
// 加入其他夹 = 移动。同一曲目重复添加幂等。快照只做展示元数据
// （title/artist/album/duration/cover/path + addedAt），播放时音源曲仍按
// SourceCatalog 目录 handle 入队，不直接消费快照。
// 加载只认当前 JSON 格式。

#ifndef LOCALFAVORITESSTORE_H
#define LOCALFAVORITESSTORE_H

#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

class QQmlEngine;
class QJSEngine;

class LocalFavoritesStore : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(LocalFavoritesStore)
    QML_SINGLETON

    // 收藏列表（新在前，全夹合集）。条目形状：{sourceId, trackId, title,
    // artist, album, duration(毫秒), cover, path, addedAt(epoch ms), isLocal,
    // folder(夹 id)}。
    Q_PROPERTY(QVariantList items READ items NOTIFY changed FINAL)
    Q_PROPERTY(int count READ count NOTIFY changed FINAL)
    // 收藏夹列表（默认夹恒在首位）。形状：{id, name, createdAt(epoch ms),
    // builtin, count}。
    Q_PROPERTY(QVariantList folders READ folders NOTIFY changed FINAL)
    // 默认收藏夹 id（常量 "default"）。
    Q_PROPERTY(QString defaultFolderId READ defaultFolderId NOTIFY changed FINAL)

public:
    // 同 SourceCatalog/ExtensionCatalog：不可默认构造（QML_SINGLETON 下"默认
    // 构造优先于 create() 工厂"会让引擎自建实例、与 instance() 分裂双实例），
    // 构造函数必填 parent 逼引擎走 create() 工厂。
    explicit LocalFavoritesStore(QObject *parent);
    static LocalFavoritesStore *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
    static LocalFavoritesStore *instance();

    QVariantList items() const { return m_items; }
    int count() const { return m_items.size(); }
    QVariantList folders() const;
    QString defaultFolderId() const { return QStringLiteral("default"); }

    // 条目直读（越界返回空表）。
    Q_INVOKABLE QVariantMap itemAt(int index) const;
    // 查询：sourceId ∈ 音源 id 字符串或 "local"；isFavorite = 全夹任一命中
    // （行内星形图标按它点亮），isFavoriteIn = 精确到夹（选择器勾选态）。
    Q_INVOKABLE bool isFavorite(const QString &sourceId, const QString &trackId) const;
    Q_INVOKABLE bool isFavoriteIn(const QString &folderId, const QString &sourceId,
                                  const QString &trackId) const;
    // 本地文件重载：按路径判收藏（内部归一 + 哈希，全夹任一命中）。
    Q_INVOKABLE bool isLocalFavorite(const QString &path) const;
    // 本地文件路径 → 去重键（归一路径 SHA-256 hex；本地收藏/歌词路径判重用）。
    Q_INVOKABLE QString trackIdForPath(const QString &path) const;

    // 本地音乐库的爱心与星形收藏夹分别存储。path 可传原始路径或 file URL。
    bool isLocalLiked(const QString &path) const;
    bool toggleLocalLike(const QString &path, const QVariantMap &meta);
    QVariantList localLikes() const { return m_likes; }

    // 夹内条目（序同 items：新在前）。folderId 越界返回空表。
    Q_INVOKABLE QVariantList itemsIn(const QString &folderId) const;
    Q_INVOKABLE int countIn(const QString &folderId) const;

    // 音源曲目收藏：meta = {title, artist, album, duration(毫秒), cover} 快照，
    // 均可缺省。本地条目须在 meta 带真实路径 "path" 供播放。
    // 同夹重复添加不改动快照并返回 false；在其他夹则移到目标夹。
    // add* 系列落默认夹（= addToFolder(defaultFolderId, ...) 的便捷形）。
    Q_INVOKABLE bool add(const QString &sourceId, const QString &trackId,
                         const QVariantMap &meta);
    Q_INVOKABLE bool addToFolder(const QString &folderId, const QString &sourceId,
                                 const QString &trackId, const QVariantMap &meta);
    // 批量收藏只补缺，已有条目保留原夹。songs 使用单曲快照并带 trackId。
    int addMissingToFolder(const QString &folderId, const QString &sourceId,
                           const QVariantList &songs);
    Q_INVOKABLE bool remove(const QString &sourceId, const QString &trackId);
    // 切换收藏，返回收藏后的状态（true=已在收藏中）：已收藏（任一夹）= 移出，
    // 未收藏 = 进默认夹。"一键进默认夹"快速路径用它。
    Q_INVOKABLE bool toggle(const QString &sourceId, const QString &trackId,
                            const QVariantMap &meta);
    // 本地文件收藏：path 归一后进哈希键，path 本身进快照（播放要走真实路径）；
    // meta.duration 若调用方是秒单位需自行 ×1000（store 不猜单位）。
    Q_INVOKABLE bool addLocal(const QString &path, const QVariantMap &meta);
    Q_INVOKABLE bool addLocalToFolder(const QString &folderId, const QString &path,
                                      const QVariantMap &meta);
    Q_INVOKABLE bool removeLocal(const QString &path);
    Q_INVOKABLE bool toggleLocal(const QString &path, const QVariantMap &meta);
    // 从指定夹移出：条目当前不在此夹 = false（不跨夹误删）。
    Q_INVOKABLE bool removeFromFolder(const QString &folderId, const QString &sourceId,
                                      const QString &trackId);
    Q_INVOKABLE void clear();
    Q_INVOKABLE void clearFolder(const QString &folderId);

    // 收藏夹管理：createFolder 返回新夹 id（""=失败：空名/重名/超上限）；
    // 默认夹不可改名不可删除；deleteFolder 把其中曲目移回默认夹。
    Q_INVOKABLE QString createFolder(const QString &name);
    Q_INVOKABLE bool renameFolder(const QString &folderId, const QString &name);
    Q_INVOKABLE bool deleteFolder(const QString &folderId);

signals:
    void changed();
    void localLikesChanged();
    // 单条收藏状态变化（QML 行内图标/菜单联动）；sourceId 同上去重键约定。
    // 只在条目进出全库时发：夹间移动不算（isFavorite 语义不变，列表走 changed）。
    void favoriteChanged(const QString &sourceId, const QString &trackId, bool favorite);
    // 存取失败告警（写盘失败等），QML 侧接 QWarn。
    void prompt(const QString &text, int type);

private:
    struct Entry
    {
        QString sourceId;
        QString trackId;
        QString title;
        QString artist;
        QString album;
        qint64 duration = 0; // 毫秒
        QString cover;
        QString path;    // 本地文件真实路径（音源曲为空）
        qint64 addedAt = 0; // epoch ms
        QString folder;  // 归属收藏夹 id（"default" = 默认夹）
        bool isLocal() const { return sourceId == QLatin1String("local"); }
        bool isValid() const
        {
            return !sourceId.isEmpty() && !trackId.isEmpty() && (!isLocal() || !path.isEmpty());
        }
    };
    struct Folder
    {
        QString id;
        QString name;
        qint64 createdAt = 0; // epoch ms
        bool builtin = false; // 默认夹：不可改名/删除
    };

    Entry *find(const QString &sourceId, const QString &trackId);
    Folder *findFolder(const QString &folderId);
    QString folderIdOr(const QString &folderId) const; // 越界回退默认夹 id
    void ensureDefaultFolder(); // 默认夹恒在首位（加载缺失/坏文件都补回）
    static Entry songEntry(const QString &folderId, const QString &sourceId,
                           const QString &trackId, const QVariantMap &meta);
    bool addEntry(Entry &&entry);
    bool removeEntry(const QString &sourceId, const QString &trackId);
    void load();
    void save();
    void rebuildItems();
    static QVariantMap metaOf(const Entry &entry);
    QVariantMap folderMeta(const Folder &folder) const;

    QList<Entry> m_entries;   // 新在前（加载保持文件序，插入总在头部）
    QVariantList m_items;     // items() 缓存，变更时 rebuild
    QList<Folder> m_folders;  // 默认夹恒在首位
    QString m_filePath;       // AppData/local-favorites.json（构造时定，测试走 qttest 目录）

    void loadLikes();
    QString m_likesPath;
    QVariantList m_likes;      // 最新喜欢在前，供本地库按曲目 ID 回填标签
    QSet<QString> m_likedPaths;

    static LocalFavoritesStore *s_instance;
};

#endif // LOCALFAVORITESSTORE_H
