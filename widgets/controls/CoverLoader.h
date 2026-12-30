// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QCache>
#include <QDeadlineTimer>
#include <QHash>
#include <QPersistentModelIndex>
#include <QPixmap>
#include <QPointer>
#include <QScopedValueRollback>
#include <QWidget>
#include <functional>

class QNetworkAccessManager;
class QThreadPool;

// 下载档位和展示尺寸分离。固定 URL 不改写，模板 URL 只展开 {size}。
// 自适应网格在物理像素上合并相邻尺寸，避免拖动窗口时每个像素都解码一次。
struct CoverSize {
    static constexpr int Row = 96;
    static constexpr int Player = 120;
    static constexpr int Compact = 240;
    static constexpr int Card = 400;
    static constexpr int Detail = 600;

    int request;
    int logical;
    bool adaptive = false;

    int pixels(const QWidget *widget) const;
};

// 解码与降采样在工作线程完成，缩略图与网格复用的压缩数据共用一份 LRU 预算。
class CoverLoader final : public QObject
{
    Q_OBJECT
public:
    static CoverLoader *instance();

    using Callback = std::function<void(const QPixmap &)>;

    void fetch(const QString &raw, CoverSize size, const QWidget *widget, const Callback &cb);
    // 同步取缓存（未命中返回空 pixmap）。
    QPixmap cached(const QString &raw, CoverSize size, const QWidget *widget) const;

    // 列表绘制只借用位图。未命中时登记当前控件或委托行，成功后局部重绘。
    QPixmap forPaint(const QString &raw, CoverSize size, const QWidget *widget,
                     const QModelIndex &index = {});
    // 离屏绘制只借用已有封面，禁止额外的下载、解码和本地元数据读取。
    auto cacheOnlyScope() { return QScopedValueRollback<bool>(m_cacheOnly, true); }
    bool cacheOnly() const { return m_cacheOnly; }
    qsizetype cacheBytes() const { return m_cache.totalCost(); }
    qsizetype cacheLimit() const { return m_cache.maxCost(); }

signals:
    void sampledCoverReady();

private:
    explicit CoverLoader();
    bool m_cacheOnly = false;
    using Target = QPair<QPointer<const QWidget>, QPersistentModelIndex>;
    struct Pending {
        bool sampled = false;
        bool adaptive = false;
        QString id;
        QList<Callback> callbacks;
        QList<Target> targets;
    };
    QPixmap request(const QString &raw, CoverSize size, const QWidget *widget,
                    const QModelIndex &index, const Callback &cb);
    void decode(const QString &key, int pixels, const QString &file, QByteArray data);
    void deliver(const QString &key, const QPixmap &pm);

    QNetworkAccessManager *m_nam = nullptr;
    QThreadPool *m_workers = nullptr;
    struct Download {
        QList<QPair<QString, int>> sizes;
        bool adaptive = false;
    };
    // 0:id 记录网格最近一次成功的缩略图键和可选的压缩数据。其余键为物理边长:id。
    struct Cached {
        QPixmap pixmap;
        QByteArray data;
        QString lastThumbnail = {};
    };
    QCache<QString, Cached> m_cache;
    QCache<QString, QDeadlineTimer> m_failed;
    QHash<QString, Pending> m_pending;
    QHash<QString, Download> m_downloads; // 同 URL 的多个尺寸共用下载
};
