// SPDX-License-Identifier: Apache-2.0

// 音源页面共用的封面加载、布局和媒体卡片组件。
#ifndef WANMUSIC_PAGES_PAGEKIT_H
#define WANMUSIC_PAGES_PAGEKIT_H

#include "api/SourceCatalog.h"
#include "widgets/controls/QWElidedTips.h"

#include <QAbstractButton>
#include <QCache>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QLayout>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QPixmap>
#include <QPixmapCache>
#include <QScopedValueRollback>
#include <QWidget>
#include <functional>

class QNetworkAccessManager;
class QThreadPool;
class QWButton;

namespace PageKit {

// UI 登录统一先确认。只有用户接受后才发起长调用并进入登录中状态。
void promptSignIn(const QString &sourceId);

// Standard actions for a collection of tracks. The page owns the queue policy.
QWButton *playButton(QWidget *parent, int height);
QWButton *enqueueButton(QWidget *parent, int height);

// 封面尺寸占位符支持 {size} 和 URL 转义后的 %7Bsize%7D。
QString resolveCoverUrl(const QString &raw, int side = 256);

// 播放量达到一万时以万为单位显示。
QString fmtCount(qint64 n);
// ms → m:ss（超 1h 进 h:mm:ss）。
QString fmtDuration(qint64 ms);
// 统一居中裁方、圆角和无封面时的音符占位。
void paintRoundedCover(QPainter *p, const QRectF &rc, const QPixmap &pm, qreal radius);
QStringList elideTwoLine(const QString &text, const QFontMetrics &fm, int width, bool *cut = nullptr);

// 卡片网格统一卡尺寸（基准宽度 150px；AdaptiveCardGrid 会按
// 容器宽放大卡体，此值是窄容器/固定用法（账号页歌手格等）的缺省）。
constexpr int kCardW = 150;
constexpr int kCoverSide = 150;
// CoverCard 的图文左缘均为 0。顶部给悬停抬升留位，右侧留白只参与占位。
constexpr int kCardPadTop = 6;
constexpr int kCardPadRight = 6;
constexpr int kCardPadBottom = 8;   // 副题下留白
// 文字区高（封面下间距 8 + 两行 13px 标题 ≈32 + 副题 11px ≈16）。
constexpr int kCardTextH = 56;
}

// 在线页面的两条取数路径：直接透传给源，或借用 MusicApi 的分页列表。
class OnlinePage : public QWidget
{
    Q_OBJECT
public:
    explicit OnlinePage(QWidget *parent);
    bool loading() const { return m_loading; }

signals:
    void loadingChanged();

protected:
    void requestPage(const QString &source, const QString &method, const QVariantMap &args,
                     int timeout, const SourceCatalog::ReplyHandler &reply);
    void watchList(const QString &action);
    void resetLoading();
    void setLoading(bool loading);

private:
    QString m_action;
    quint64 m_request = 0;
    bool m_loading = false;
};

// 异步加载封面，按 URL 和边长缓存。通过 setScaledSize 控制解码内存，回调在主线程执行。
class CoverLoader final : public QObject
{
    Q_OBJECT
public:
    static CoverLoader *instance();

    using Callback = std::function<void(const QPixmap &)>;

    // raw 允许 {size}/%7Bsize%7D 模板；side 为目标边长像素。
    void fetch(const QString &raw, int side, const Callback &cb);
    // 同步取缓存（未命中返回空 pixmap）。
    QPixmap cached(const QString &raw, int side) const;

    // 列表绘制只借用位图。未命中时登记当前控件或委托行，成功后局部重绘。
    QPixmap forPaint(const QString &raw, int side, const QWidget *widget,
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
        QList<Callback> callbacks;
        QList<Target> targets;
    };
    QPixmap request(const QString &raw, int side, const QWidget *widget,
                    const QModelIndex &index, const Callback &cb);
    void decode(const QString &key, int cap, const QString &file, QByteArray data);
    void deliver(const QString &key, const QPixmap &pm);

    QNetworkAccessManager *m_nam = nullptr;
    QThreadPool *m_workers = nullptr;
    QCache<QString, QPixmap> m_cache;
    QCache<QString, QDeadlineTimer> m_failed;
    QHash<QString, Pending> m_pending;
    QHash<QString, QList<QPair<QString, int>>> m_downloads; // 同 URL 的多个尺寸共用下载
};

class FlowLayout final : public QLayout
{
    Q_OBJECT
public:
    explicit FlowLayout(QWidget *parent, int hSpacing = 14, int vSpacing = 16);
    ~FlowLayout() override;

    void addItem(QLayoutItem *item) override;
    Qt::Orientations expandingDirections() const override;
    bool hasHeightForWidth() const override;
    int heightForWidth(int w) const override;
    int count() const override;
    QLayoutItem *itemAt(int i) const override;
    QLayoutItem *takeAt(int) override;
    void setGeometry(const QRect &rect) override;
    QSize sizeHint() const override;
    QSize minimumSize() const override;

private:
    int doLayout(const QRect &rect, bool testOnly) const;

    QList<QLayoutItem *> m_items;
    int m_hSpace;
    int m_vSpace;
};

// 推荐歌单网格均分可用宽度。
class AdaptiveCardGrid final : public QLayout
{
    Q_OBJECT
public:
    using Resizer = std::function<void(QWidget *, int width)>;
    explicit AdaptiveCardGrid(QWidget *parent, Resizer resizer, int spacing = 16);
    ~AdaptiveCardGrid() override;

    void addItem(QLayoutItem *item) override;
    Qt::Orientations expandingDirections() const override;
    bool hasHeightForWidth() const override;
    int heightForWidth(int w) const override;
    int count() const override;
    QLayoutItem *itemAt(int i) const override;
    QLayoutItem *takeAt(int) override;
    void setGeometry(const QRect &rect) override;
    QSize sizeHint() const override;
    QSize minimumSize() const override;

private:
    int doLayout(const QRect &rect, bool testOnly) const;

    QList<QLayoutItem *> m_items;
    Resizer m_resizer;
    int m_space;
    mutable int m_cellH = 0;
};

// 媒体卡片提供独立的播放和详情入口。
class CoverCard final : public QAbstractButton
{
    Q_OBJECT
    Q_PROPERTY(qreal lift READ lift WRITE setLift NOTIFY liftChanged FINAL)
public:
    CoverCard(QWidget *parent = nullptr);

    // w=内容宽（封面边长同宽）；h 忽略（高度由内容推导：封面 + 文字区）。
    void setCardSize(int w, int h);
    // 原始封面 URL 可包含 {size}。纯导航入口可关闭播放按钮。
    void setData(const QString &coverUrl, const QString &title, const QString &subtitle,
                 const QString &fallbackIcon = {}, bool playable = true);

    void setPortrait(bool portrait) { m_portrait = portrait; update(); }
    bool isPortrait() const { return m_portrait; }
    int contentWidth() const { return m_w; }
    int fullHeight() const { return PageKit::kCardPadTop + m_w + PageKit::kCardTextH
                                      + PageKit::kCardPadBottom; }

    qreal lift() const { return m_lift; }
    void setLift(qreal v) { m_lift = v; emit liftChanged(); update(); }

signals:
    void liftChanged();
    void playClicked();   // 悬停播放圆钮（不冒泡成卡片点击）

protected:
    void paintEvent(QPaintEvent *) override;
    void enterEvent(QEnterEvent *) override;
    void leaveEvent(QEvent *) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;

private:
    bool event(QEvent *e) override
    {
        return m_tips.handle(this, e) || QAbstractButton::event(e);
    }
    QWElidedTips m_tips;
    QRect coverRect() const;   // widget 坐标系，含抬升位移

    int m_w = PageKit::kCardW;
    QString m_title;
    QString m_subtitle;
    QString m_coverUrl;
    QString m_fallbackIcon;
    bool m_playable = true;
    bool m_portrait = false;
    qreal m_lift = 0;
    bool m_playHover = false;
};

// 父布局需为卡片阴影左右各预留 22px，下方预留 34px。
class DailyFeatureCard final : public QAbstractButton
{
    Q_OBJECT
    Q_PROPERTY(qreal open READ open WRITE setOpen NOTIFY openChanged FINAL)
public:
    explicit DailyFeatureCard(QWidget *parent = nullptr);
    ~DailyFeatureCard() override;

    void setLocalMode(bool local);
    void setSongs(const QVariantList &songs);
    void setSectionTitle(const QString &title);
    void setArtistsLine(const QString &line);
    void setCovers(const QStringList &urls);
    void setDateText(const QString &date);
    void setDayText(const QString &day);
    void setLoginState(bool available, bool busy);

    qreal open() const { return m_open; }
    void setOpen(qreal value);

signals:
    void openChanged();
    void playAllRequested();
    void loginRequested();
    void songRequested(int index);
    void artistSearchRequested(const QString &name);

protected:
    void paintEvent(QPaintEvent *) override;
    void enterEvent(QEnterEvent *) override;
    void leaveEvent(QEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void hideEvent(QHideEvent *) override;

private:
    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::FontChange || e->type() == QEvent::DevicePixelRatioChange)
            invalidateFrame();
        return m_tips.handle(this, e) || QAbstractButton::event(e);
    }
    QWElidedTips m_tips;
    QPixmapCache::Key m_idleFrame;
    QRect m_playBounds;
    void invalidateFrame();
    bool paintIdleFrame(QPainter &p, const QRect &dirty);
    void drawCard(QPainter &p, const QRect &dirty);
    void layoutSongs();
    void syncPlayback();
    void animateTo(bool open);
    void advance();
    void drawStack(QPainter &p, const QPointF &center);
    void drawBackdrop(QPainter &p, const QPointF &center);

    QString m_title;
    QString m_date;
    QString m_day;
    QVariantList m_songs;
    QStringList m_coverUrls;
    QList<QPixmap> m_covers;
    QImage m_tint;
    class DailyArtistLine *m_artists;
    QList<class DailyPick *> m_picks;
    QWButton *m_play;
    QWButton *m_login;
    bool m_local = false;
    bool m_hovered = false;
    bool m_playing = false;
    class QTimer *m_clock;
    QElapsedTimer m_step;
    int m_elapsed = 0;
    qreal m_from = 0;
    qreal m_open = 0;
    qreal m_outFrom = 0;
    qreal m_out = 0;
    qreal m_speed = 0;
    qreal m_angle = 0;
    qreal m_ripple = 0;
};

// 区块标题及可选的“更多”按钮。
class SectionTitle final : public QWidget
{
    Q_OBJECT
public:
    SectionTitle(const QString &title, bool withMore = false, QWidget *parent = nullptr);

signals:
    void moreClicked();

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void leaveEvent(QEvent *e) override;

private:
    bool event(QEvent *e) override
    {
        return m_tips.handle(this, e) || QWidget::event(e);
    }
    QWElidedTips m_tips;
    QRect moreRect() const;

    QString m_title;
    bool m_more = false;
    bool m_moreHover = false;
};

#endif // WANMUSIC_PAGES_PAGEKIT_H
