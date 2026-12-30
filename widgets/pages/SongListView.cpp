// SPDX-License-Identifier: Apache-2.0

#include "SongListView.h"

#include "CloudPlaylists.h"
#include "SourceDownloads.h"
#include "cpp/MediaIdentity.h"
#include "PageKit.h"
#include "../AppFont.h"
#include "api/ApiCommon.h"
#include "api/LocalFavoritesStore.h"
#include "api/MusicApiService.h"
#include "api/OnlineListModel.h"
#include "api/SourceCatalog.h"
#include "cpp/playback/Playback.h"
#include "widgets/local/FavoritePickerDialog.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWToolTip.h"

#include <QCursor>
#include <QEvent>
#include <QHelpEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScrollBar>
#include <QStyleOptionViewItem>
#include <QTextLayout>
#include <QTimer>
#include <array>

namespace {

// 分列布局
constexpr int kColIndexX = 6;        // 序号列 x（= QWListItem kLeadBadgeX）
constexpr int kColIndexW = 28;
constexpr int kColCoverX = 42;       // 封面 x（序号 6..34 + 8 间隙）
constexpr int kColCover = 44;        // 封面边长
constexpr int kColTitleX = kColCoverX + kColCover + 20; // 标题 x = 106
constexpr int kColArtistW = 196;
constexpr int kColDurationW = 60;
constexpr int kColToolX = 248;       // 四键起点（自右向左）
constexpr int kColBtn = 36;
constexpr int kColBtnStep = 38;

// 双行布局
constexpr int kStkCover = 38;
constexpr int kStkTitleFrac = 40;    // 文字列宽 = 行宽 40%
constexpr int kStkAlbumFrac = 26;    // 专辑列宽
constexpr int kStkAlbumX = 52;       // 专辑列起点（% 行宽）
constexpr int kStkDurMargin = 16;
constexpr int kStkDurW = 48;
constexpr int kStkBtn = 30;
constexpr int kStkBtnStep = 34;

QFont iconFont(const QFont &base, int px)
{
    QFont f = base;
    f.setFamily(QWIcon::fontFamily());
    f.setPixelSize(px);
    return f;
}

// 文字与数字显式使用正文字体，避免命中图标字体中的空字形。
QFont textFont(const QFont &base, int px)
{
    QFont f = base;
    f.setFamily(AppFont::textFamily());
    f.setPixelSize(px);
    return f;
}

QString effectiveSource(const QString &ctx)
{
    return ctx.isEmpty() ? SourceCatalog::instance()->currentSourceId() : ctx;
}

void pickFavorite(const QString &sourceId, const QVariantMap &row)
{
    auto song = row;
    song.insert("sourceId", sourceId);
    song.insert("trackId", row.value("hash"));
    FavoritePickerDialog::pick(song);
}

} // namespace

// 非方形封面按短边居中裁切。
QRectF squareSrc(const QPixmap &pm)
{
    const qreal side = qMin<qreal>(pm.width(), pm.height());
    return QRectF((pm.width() - side) / 2.0, (pm.height() - side) / 2.0, side, side);
}

// ------------------------------------------------------------- delegate

class SongListDelegate final : public QAbstractItemDelegate
{
public:
    explicit SongListDelegate(SongListView *view)
        : QAbstractItemDelegate(view), m_view(view) {}

    void paint(QPainter *p, const QStyleOptionViewItem &opt,
               const QModelIndex &idx) const override
    {
        m_view->paintRow(p, opt, idx);
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return { 200, m_view->rowHeight() };
    }

private:
    SongListView *m_view;
};

// ------------------------------------------------------------- view 基础

SongListView::SongListView(QWidget *parent)
    : QWListView(parent)
{
    setItemDelegate(new SongListDelegate(this));
    setMouseTracking(true);
    setSelectionMode(QAbstractItemView::NoSelection);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(QFrame::NoFrame);
    setUniformItemSizes(true);
    viewport()->setMouseTracking(true);
    connect(this, &QWListView::atEndChanged, this, &SongListView::onAtEnd);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, &SongListView::refreshHover);
    // 只有悬停行绘制星标。其他入口的收藏变更也必须同步到这里。
    connect(LocalFavoritesStore::instance(), &LocalFavoritesStore::changed, this, [this] {
        if (m_hover.isValid())
            update(m_hover);
    });
    connect(SourceCatalog::instance(), &SourceCatalog::signInStateChanged, this,
            [this](const QString &source) {
        if (source != effectiveSource(m_sourceId))
            return;
        m_heart.clear();
        m_heartBusy.clear();
        viewport()->update();
    });
    connect(SourceCatalog::instance(), &SourceCatalog::trackLikedChanged, this,
            [this](const QString &source, const QString &id, bool liked) {
        if (source == effectiveSource(m_sourceId) && m_heart.contains(id)) {
            m_heart.insert(id, liked ? 1 : 0);
            viewport()->update();
        }
    });
    // 悬停行变化时重置截断提示的 550ms 计时。
    m_tipTimer = new QTimer(this);
    m_tipTimer->setSingleShot(true);
    m_tipTimer->setInterval(550);
    connect(m_tipTimer, &QTimer::timeout, this, &SongListView::maybeShowRowTip);
}

// 绘制和命中共用视口内的实际行矩形。悬停时文字止于第一颗按钮之前。
struct SongListView::RowLayout
{
    QRect badge, title, artist, album, date;
    QString published;
    std::array<Zone, 4> actions;
    std::array<QRect, 4> buttons;

    RowLayout(const QRect &row, const SongListView &view, bool hovered,
              const QVariantMap &values = {})
    {
        const bool stacked = view.m_stacked;
        const int x = row.x(), w = row.width(), cy = row.y() + row.height() / 2;
        badge = QRect(x + kColIndexX, cy - kColIndexW / 2, kColIndexW, kColIndexW);
        const int side = stacked ? kStkBtn : kColBtn;
        const int step = stacked ? kStkBtnStep : kColBtnStep;
        // 右端对齐时长左边 10px，四键宽 = 三个步进 + 最后一个按钮。
        const int start = x + w - (stacked ? kStkDurMargin + kStkDurW + 10 + 3 * step + side
                                            : kColToolX);
        actions = stacked ? std::array{Star, Heart, Play, Add} : std::array{More, Star, Heart, Add};
        for (int i = 0; i < 4; ++i)
            buttons[i] = QRect(start + i * step, cy - side / 2, side, side);
        if (stacked) {
            const int ax = x + 42 + kStkCover + 12;
            const int bx = x + w * kStkAlbumX / 100;
            artist = QRect(ax, cy + 3, qMin(w * kStkTitleFrac / 100, bx - ax - 8), 15);
            title = QRect(ax, cy - 17, artist.width(), 17);
            const int limit = hovered ? start : x + w - kStkDurMargin - kStkDurW;
            album = QRect(bx, row.y(), qMin(w * kStkAlbumFrac / 100, limit - bx) - 8, row.height());
        } else {
            const int limit = hovered ? start : x + w - 92;
            const bool hideArtist = view.m_episodeLayout == EpisodeLayout::TitleOnly;
            const int ax = hideArtist ? limit : x + w / 2 - 32;
            title = QRect(x + kColTitleX, row.y(), ax - x - kColTitleX - 24, row.height());
            if (!hideArtist)
                artist = QRect(ax, row.y(), qMin(kColArtistW, limit - ax) - 8, row.height());
            if (view.m_episodeLayout != EpisodeLayout::Off)
                published = values.value("published").toString();
            if (!published.isEmpty()) {
                date = QRect(title.x(), cy + 2, title.width(), 17);
                title = QRect(title.x(), cy - 19, title.width(), 18);
            }
        }
    }
};

void SongListView::setModel(QAbstractItemModel *model)
{
    if (auto *old = this->model()) {
        disconnect(old, &QAbstractItemModel::modelReset, this, &SongListView::refreshHover);
        disconnect(old, &QAbstractItemModel::rowsInserted, this, &SongListView::refreshHover);
        disconnect(old, &QAbstractItemModel::rowsRemoved, this, &SongListView::refreshHover);
    }
    m_online = qobject_cast<OnlineListModel *>(model);
    if (model) {
        m_roles.clear();
        const QHash<int, QByteArray> names = model->roleNames();
        for (auto it = names.cbegin(); it != names.cend(); ++it)
            m_roles.insert(QString::fromUtf8(it.value()), QByteArray::number(it.key()));
    }
    QWListView::setModel(model);
    if (model) {
        // 搜索结果或有声书数据替换时鼠标可能一直停在原处。
        connect(model, &QAbstractItemModel::modelReset, this, &SongListView::refreshHover);
        connect(model, &QAbstractItemModel::rowsInserted, this, &SongListView::refreshHover);
        connect(model, &QAbstractItemModel::rowsRemoved, this, &SongListView::refreshHover);
    }
    scrollToTop();
    refreshHover();
}

void SongListView::setEpisodeLayout(EpisodeLayout layout)
{
    if (layout == m_episodeLayout)
        return;
    m_episodeLayout = layout;
    refreshHover();
    viewport()->update();
}

void SongListView::setSourceContext(const QString &sourceId)
{
    if (m_sourceId == sourceId)
        return;
    m_sourceId = sourceId;
    m_heart.clear();
    m_heartBusy.clear();
    m_unsupportedTipSource.clear();
    viewport()->update();
}

void SongListView::scrollToTop()
{
    verticalScrollBar()->setValue(0);
    m_loadMoreArmed = true;
}

QVariantMap SongListView::rowAt(const QModelIndex &idx) const
{
    if (!idx.isValid())
        return {};
    if (m_online)
        return m_online->get(idx.row());
    QVariantMap row;
    const QHash<int, QByteArray> names = idx.model()->roleNames();
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        row.insert(QString::fromUtf8(it.value()), idx.data(it.key()));
    return row;
}

void SongListView::onAtEnd(bool atEnd)
{
    if (!atEnd) {
        m_loadMoreArmed = true;   // 回滚后重新武装
        return;
    }
    if (!m_loadMoreArmed || !m_hasMore || !m_online)
        return;
    const int count = m_online->rowCount();
    if (count == 0 || count % m_pageSize != 0)
        return;   // 返回条数不足一页时停止分页
    m_loadMoreArmed = false;
    emit loadMore();
}

// ------------------------------------------------------------- 几何与命中

namespace {
// 用同一个基线绘制和测量省略后的文字。tightBoundingRect 除去行距及上下空白。
struct SongLink
{
    QFont font;
    QString text;
    QPointF baseline;

    SongLink(const QFont &base, bool stacked, const QRect &box, const QString &name)
        : font(textFont(base, stacked ? 11 : 12))
    {
        font.setWeight(QFont::Normal);
        const QFontMetricsF fm(font);
        text = fm.elidedText(name.trimmed(), Qt::ElideRight, qMax(0, box.width()));
        baseline = QPointF(box.x(), box.y() + (box.height() - fm.height()) / 2 + fm.ascent());
    }

    QRectF bounds() const
    {
        return QFontMetricsF(font).tightBoundingRect(text).translated(baseline);
    }

    bool contains(const QPoint &pt) const
    {
        return !text.isEmpty() && bounds().contains(pt);
    }

    // 歌手组用排版后的字符位置映射到各段，跳过逗号和间隔，不把省略号映射到隐藏歌手。
    QVariantMap artistAt(const QVariantList &artists, const QPoint &pt) const
    {
        QTextLayout layout(text, font);
        layout.beginLayout();
        auto line = layout.createLine();
        line.setLineWidth(QFontMetricsF(font).horizontalAdvance(text) + 1);
        layout.endLayout();
        const int c = line.xToCursor(pt.x() - baseline.x(), QTextLine::CursorOnCharacter);
        int start = 0;
        for (const auto &entry : artists) {
            const auto artist = entry.toMap();
            const auto name = artist.value("name").toString();
            if (name.isEmpty())
                continue;
            if (c >= start && c < start + name.size() && c < text.size()
                && !text.at(c).isSpace() && text.at(c) != QChar(0x2026))
                return artist;
            start += name.size() + 2; // Browse::joinArtistNames 使用 ", "
        }
        return {};
    }
};
} // namespace

SongListView::RowHit SongListView::hitTest(const QPoint &vpPos) const
{
    RowHit hit;
    hit.index = indexAt(vpPos);
    if (!hit.index.isValid())
        return hit;
    const RowLayout layout(visualRect(hit.index), *this, true);
    if (layout.badge.contains(vpPos)) {
        hit.zone = Badge;
        return hit;
    }
    for (int i = 0; i < 4; ++i) {
        if (layout.buttons[i].contains(vpPos)) {
            hit.zone = layout.actions[i];
            return hit;
        }
    }
    const bool album = layout.album.contains(vpPos);
    if (!album && !layout.artist.contains(vpPos))
        return hit;
    const QVariantMap row = rowAt(hit.index);
    QString name = row.value(album ? "album" : "artist").toString().trimmed();
    const SongLink link(font(), m_stacked, album ? layout.album : layout.artist, name);
    if (!link.contains(vpPos))
        return hit;
    if (album) {
        hit.id = row.value("albumId").toString();
    } else if (m_stacked) {
        const auto artists = row.value("artists").toList();
        if (artists.size() == 1) {
            hit.id = artists.first().toMap().value("id").toString();
        } else if (!artists.isEmpty()) {
            const auto artist = link.artistAt(artists, vpPos);
            name = artist.value("name").toString().trimmed();
            hit.id = artist.value("id").toString();
        }
    }
    if (!name.isEmpty()) {
        hit.zone = album ? Album : Artist;
        hit.name = name;
    }
    return hit;
}

// ------------------------------------------------------------- 悬停/点击

// 使用实际悬停行的列宽和链接落点。多歌手姓名被截断时，省略号本身也能查看全文。
void SongListView::maybeShowRowTip()
{
    if (!m_hover.isValid() || !m_tracking)
        return;
    const QPoint pos = viewport()->mapFromGlobal(m_pointerGlobal);
    const QVariantMap row = rowAt(m_hover);
    const RowLayout layout(visualRect(m_hover), *this, true, row);
    if (layout.title.contains(pos)) {
        QFont f = textFont(font(), 13);
        f.setWeight(QFont::DemiBold);
        const QFontMetrics fm(f);
        const QString full = row.value("title").toString();
        const auto shown = fm.elidedText(full, Qt::ElideRight, layout.title.width());
        if (shown != full) {
            const QRect bounds = fm.boundingRect(layout.title, Qt::AlignVCenter, shown);
            QWToolTip::showForRect(viewport(), bounds, full, m_pointerGlobal);
        }
    } else if (layout.date.contains(pos)) {
        const SongLink date(font(), false, layout.date, layout.published);
        if (date.text != layout.published && date.contains(pos))
            QWToolTip::showForRect(viewport(), date.bounds().toAlignedRect(), layout.published, m_pointerGlobal);
    } else if (layout.artist.contains(pos) || layout.album.contains(pos)) {
        const bool album = layout.album.contains(pos);
        const auto full = row.value(album ? "album" : "artist").toString().trimmed();
        const SongLink link(font(), m_stacked, album ? layout.album : layout.artist, full);
        if (link.text != full && link.contains(pos))
            QWToolTip::showForRect(viewport(), link.bounds().toAlignedRect(), full, m_pointerGlobal);
    }
}

void SongListView::updateHover(const QPoint &vpPos)
{
    m_tracking = true;
    m_pointerGlobal = viewport()->mapToGlobal(vpPos);
    const RowHit hit = hitTest(vpPos);
    const bool changed = hit.index != m_hover;
    if (changed || hit.zone != m_hoverZone) {
        const auto old = m_hover;
        m_hover = hit.index;
        m_hoverZone = hit.zone;
        viewport()->setCursor(hit.zone == None ? Qt::ArrowCursor : Qt::PointingHandCursor);
        if (changed && old.isValid() && old.model() == model() && old.row() < model()->rowCount())
            update(old);
        if (m_hover.isValid())
            update(m_hover);
        if (changed) {
            m_tipTimer->stop();
            QWToolTip::hide();
            if (m_hover.isValid() && !m_likedMode) {
                const auto id = rowAt(m_hover).value("hash").toString();
                if (!m_heart.contains(id) && !m_heartBusy.contains(id))
                    lazyQueryHeart(id);
            }
        }
    }
    if (m_hover.isValid())
        m_tipTimer->start();
}

void SongListView::clearHover()
{
    m_tracking = false;
    if (m_hover.isValid()) {
        update(m_hover);
        m_hover = {};
        m_hoverZone = None;
        m_tipTimer->stop();
        QWToolTip::hide();
    }
    viewport()->unsetCursor();
}

void SongListView::refreshHover()
{
    if (!m_tracking)
        return;
    const auto pos = viewport()->mapFromGlobal(m_pointerGlobal);
    if (viewport()->rect().contains(pos))
        updateHover(pos);
    else
        clearHover();
}

void SongListView::showEvent(QShowEvent *e)
{
    QWListView::showEvent(e);
    // 发现/推荐及有声书的列表会随外层页面移动，本身滚动值仍为零。
    for (auto *p = parentWidget(); p; p = p->parentWidget()) {
        if (auto *area = qobject_cast<QAbstractScrollArea *>(p))
            connect(area->verticalScrollBar(), &QScrollBar::valueChanged,
                    this, &SongListView::refreshHover, Qt::UniqueConnection);
    }
}

bool SongListView::viewportEvent(QEvent *event)
{
    // macOS 的 viewport 不保证收到 HoverMove。直接使用跟踪开启后的原始移动事件。
    switch (event->type()) {
    case QEvent::ToolTip:
        updateHover(static_cast<QHelpEvent *>(event)->pos());
        m_tipTimer->stop();
        maybeShowRowTip();
        return true;
    case QEvent::MouseButtonPress:
        m_tipTimer->stop();
        break;
    case QEvent::MouseMove:
        updateHover(static_cast<QMouseEvent *>(event)->position().toPoint());
        break;
    case QEvent::Enter:
        updateHover(static_cast<QEnterEvent *>(event)->position().toPoint());
        break;
    case QEvent::Leave:
    case QEvent::Hide:
        clearHover();
        break;
    default:
        break;
    }
    return QWListView::viewportEvent(event);
}

void SongListView::leaveEvent(QEvent *e)
{
    clearHover();
    QWListView::leaveEvent(e);
}

void SongListView::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::RightButton) {
        const RowHit hit = hitTest(e->position().toPoint());
        if (hit.index.isValid())
            openRowMenu(hit.index, e->globalPosition().toPoint());
        return;
    }
    if (e->button() == Qt::LeftButton) {
        const RowHit hit = hitTest(e->position().toPoint());
        if (hit.index.isValid()) {
            const QVariantMap row = rowAt(hit.index);
            if (hit.zone == Star)
                pickFavorite(effectiveSource(m_sourceId), row);
            else if (hit.zone == Heart)
                toggleHeart(row);
            else if (hit.zone == More)
                openRowMenu(hit.index, e->globalPosition().toPoint());
            else if (hit.zone == Play || hit.zone == Badge) {
                SourceDownloads::remember(row.value("source").toInt(), row);
                emit playRequested(row);
            } else if (hit.zone == Add)
                enqueueRow(row);
            else if (hit.zone == Album || hit.zone == Artist) {
                const bool album = hit.zone == Album;
                if (!hit.id.isEmpty() && SourceCatalog::instance()->supports(
                        effectiveSource(m_sourceId), album ? "album" : "artist")) {
                    if (album)
                        emit albumActivated(hit.id, hit.name);
                    else
                        emit artistActivated(hit.id, hit.name);
                } else {
                    emit artistClicked(hit.name, hit.index.row());
                }
            } else {
                SourceDownloads::remember(row.value("source").toInt(), row);
                emit playRequested(row);
            }
        }
        return;
    }
    QWListView::mousePressEvent(e);
}

void SongListView::mouseReleaseEvent(QMouseEvent *e)
{
    QWListView::mouseReleaseEvent(e);
}

void SongListView::mouseDoubleClickEvent(QMouseEvent *e)
{
    // 单击即可播放，双击事件不重复触发播放。
    QWListView::mouseDoubleClickEvent(e);
}

void SongListView::resizeEvent(QResizeEvent *e)
{
    viewport()->update();
    QWListView::resizeEvent(e);
    refreshHover();
}

// ------------------------------------------------------------- 动作

void SongListView::toggleHeart(const QVariantMap &row)
{
    const QString trackId = row.value(QStringLiteral("hash")).toString();
    const QString src = effectiveSource(m_sourceId);
    if (trackId.isEmpty() || src.isEmpty())
        return;

    const bool current = m_likedMode ? true : m_heart.value(trackId, 0) == 1;
    const bool target = !current;
    m_heart.insert(trackId, target ? 1 : 0);
    viewport()->update();

    QPointer<SongListView> self(this);
    SourceCatalog::instance()->like(
        src, trackId, target,
        [self, trackId, target, src](const SourceCatalog::Reply &r) {
            if (!self || src != effectiveSource(self->m_sourceId))
                return;
            if (r.ok) {
                if (self->m_likedMode && !target)
                    emit self->refreshRequested();   // 取消成功即重拉（liked 语义）
                return;
            }
            if (r.code == QLatin1String("unsupported")) {
                // 每个音源仅提示一次不支持此操作。
                if (self->m_unsupportedTipSource != src) {
                    self->m_unsupportedTipSource = src;
                    QWTip::show(r.message.isEmpty()
                                    ? QStringLiteral("该源不支持平台喜欢")
                                    : r.message, 1);
                }
            } else if (r.code == QLatin1String("signIn")) {
                PageKit::promptSignIn(src);
            } else {
                QWTip::show(r.message.isEmpty()
                                ? QStringLiteral("操作失败，请稍后重试")
                                : r.message, 2);
            }
            self->m_heart.insert(trackId, target ? 0 : 1);   // 失败回退乐观置位
            self->viewport()->update();
        });
}

void SongListView::enqueueRow(const QVariantMap &row)
{
    Playback *pb = Playback::create(nullptr, nullptr);
    SourceDownloads::remember(row.value("source").toInt(), row);
    const bool ok = pb->enqueue(row.value(QStringLiteral("title")).toString(),
                                row.value(QStringLiteral("hash")).toString(),
                                row.value(QStringLiteral("artist")).toString(),
                                row.value(QStringLiteral("source")).toInt(), row.value("cover").toString());
    QWTip::show(ok ? QStringLiteral("已加入播放列表")
                   : QStringLiteral("已在播放列表中"), 1);
}

void SongListView::lazyQueryHeart(const QString &trackId)
{
    if (trackId.isEmpty() || m_likedMode)
        return;
    const QString src = effectiveSource(m_sourceId);
    if (src.isEmpty())
        return;
    m_heartBusy.insert(trackId);
    m_heart.insert(trackId, -2);   // 占位防重
    QPointer<SongListView> self(this);
    SourceCatalog::instance()->isLiked(
        src, trackId, [self, trackId, src](const SourceCatalog::Reply &r) {
            if (!self || src != effectiveSource(self->m_sourceId))
                return;
            self->m_heartBusy.remove(trackId);
            if (self->m_heart.value(trackId) != -2)
                return; // 查询期间的喜欢操作优先。
            if (!r.ok) {
                self->m_heart.remove(trackId);   // 回到未知，下次悬停可再试
                return;
            }
            self->m_heart.insert(trackId,
                                 r.value.toMap().value(trackId).toBool() ? 1 : 0);
            self->viewport()->update();
        });
}

void SongListView::openRowMenu(const QModelIndex &idx, const QPoint &globalPos)
{
    const QVariantMap row = rowAt(idx);
    const QString trackId = row.value(QStringLiteral("hash")).toString();

    // 打开菜单时也按需查询喜欢状态。
    if (!m_likedMode && !m_heart.contains(trackId))
        lazyQueryHeart(trackId);

    // 视口的直接子控件继承滚动区的透明底，菜单应与列表同属页面层。
    QWContextMenu menu(this);
    QWMenuUtil::styleTrackMenu(&menu);
    menu.addAction(QStringLiteral("播放"), this, [this, row] {
        SourceDownloads::remember(row.value("source").toInt(), row);
        emit playRequested(row);
    })
        ->setIcon(QWMenuUtil::trackIcon(QStringLiteral("play")));
    menu.addAction(QStringLiteral("下一首播放"), this, [row] {
                       SourceDownloads::remember(row.value("source").toInt(), row);
                       Playback *pb = Playback::create(nullptr, nullptr);
                       pb->playNext(row.value(QStringLiteral("title")).toString(),
                                    row.value(QStringLiteral("hash")).toString(),
                                    row.value(QStringLiteral("artist")).toString(),
                                    row.value(QStringLiteral("source")).toInt(), row.value("cover").toString());
                       QWTip::show(QStringLiteral("已设为下一首播放"), 1);
                   })
        ->setIcon(QWMenuUtil::trackIcon(QStringLiteral("skip-forward")));
    menu.addAction(QStringLiteral("添加到列表"), this, [row] {
                       SourceDownloads::remember(row.value("source").toInt(), row);
                       Playback *pb = Playback::create(nullptr, nullptr);
                       const bool ok = pb->enqueue(row.value(QStringLiteral("title")).toString(),
                                                   row.value(QStringLiteral("hash")).toString(),
                                                   row.value(QStringLiteral("artist")).toString(),
                                                   row.value(QStringLiteral("source")).toInt(), row.value("cover").toString());
                       QWTip::show(ok ? QStringLiteral("已加入播放列表")
                                      : QStringLiteral("已在播放列表中"), 1);
                   })
        ->setIcon(QWMenuUtil::trackIcon(QStringLiteral("list-plus")));
    menu.addSeparator();
    if (m_cloudAdd)
        menu.addAction(QStringLiteral("加入云歌单"), this, [this, row] {
                           CloudPlaylists::pickAndAdd(viewport(),
                               QStringList{ row.value(QStringLiteral("hash")).toString() },
                               effectiveSource(m_sourceId));
                       })
            ->setIcon(QWMenuUtil::trackIcon(QStringLiteral("list-music")));
    if (!m_cloudPlaylistId.isEmpty()) {
        const int rowIdx = idx.row();
        menu.addAction(QStringLiteral("从歌单移出"), this, [this, row] {
                           CloudPlaylists::removeTracks(
                               viewport(), m_cloudPlaylistId,
                               QStringList{ row.value(QStringLiteral("hash")).toString() },
                               QStringLiteral("已从歌单移出"));
                       })
            ->setIcon(QWMenuUtil::trackIcon(QStringLiteral("x")));
        menu.addAction(QStringLiteral("上移"), this,
                       [this, rowIdx] { emit cloudMoveRequested(rowIdx, rowIdx - 1); })
            ->setIcon(QWMenuUtil::trackIcon(QStringLiteral("chevron-up")));
        menu.addAction(QStringLiteral("下移"), this,
                       [this, rowIdx] { emit cloudMoveRequested(rowIdx, rowIdx + 1); })
            ->setIcon(QWMenuUtil::trackIcon(QStringLiteral("chevron-down")));
        menu.addSeparator();
    }
    const auto sourceId = effectiveSource(m_sourceId);
    menu.addAction(QWMenuUtil::trackIcon("star"), tr("收藏到收藏夹"), this,
                   [sourceId, row] { pickFavorite(sourceId, row); });
    const int fallback = sourceId.isEmpty() ? -1 : MediaIdentity::handle(sourceId);
    auto bindSource = [fallback](QVariantMap song) {
        if (song.value("source", -1).toInt() < 0 && fallback > 0) song["source"] = fallback;
        return song;
    };
    const auto song = bindSource(row);
    if (SourceDownloads::available(song)) {
        menu.addAction(QWMenuUtil::trackIcon("download"), "下载到本地", this,
                       [this, song] { SourceDownloads::enqueue(this, {song}); });
        menu.addAction(QWMenuUtil::trackIcon("folder"), "另存为…", this,
                       [this, song] { SourceDownloads::enqueue(this, {song}, true); });
        if (model()->rowCount() > 1) {
            menu.addAction(QWMenuUtil::trackIcon("list-music"), "下载当前列表", this, [this, bindSource] {
                if (!model()) return;
                QVariantList tracks;
                for (int i = 0; i < model()->rowCount(); ++i)
                    tracks << bindSource(rowAt(model()->index(i, 0)));
                SourceDownloads::enqueue(this, tracks);
            });
        }
    }
    menu.addAction(QStringLiteral("歌曲信息"), this,
                   [this, row] { CloudPlaylists::showSongInfo(viewport(), row); })
        ->setIcon(QWMenuUtil::trackIcon(QStringLiteral("info")));

    QWMenuUtil::execClamped(&menu, globalPos);
}

// ------------------------------------------------------------- 绘制

void SongListView::paintRow(QPainter *p, const QStyleOptionViewItem &opt,
                            const QModelIndex &idx) const
{
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    QWTheme *t = QWTheme::instance();
    const QRect rc = opt.rect;
    const bool hovered = idx == m_hover;

    const QVariantMap row = rowAt(idx);
    const QString trackId = row.value(QStringLiteral("hash")).toString();
    const QString title = row.value(QStringLiteral("title")).toString();
    const QString artist = row.value(QStringLiteral("artist")).toString();
    const QString album = row.value(QStringLiteral("album")).toString();
    const int w = rc.width();

    const RowLayout layout(rc, *this, hovered, row);
    if (hovered) {
        QPainterPath hoverPath;
        hoverPath.addRoundedRect(rc, 12, 12);
        p->fillPath(hoverPath, t->color(QWTheme::Role::Hover));
        p->setFont(iconFont(font(), 17));
        p->setPen(t->color(m_hoverZone == Badge ? QWTheme::Role::Ink : QWTheme::Role::Ink2));
        p->drawText(layout.badge, Qt::AlignCenter, QWIcon::glyph("play"));

        const bool starOn = LocalFavoritesStore::instance()->isFavorite(
            effectiveSource(m_sourceId), trackId);
        const int heart = m_likedMode ? 1 : m_heart.value(trackId, 0);
        p->setFont(iconFont(font(), 18));
        for (int i = 0; i < 4; ++i) {
            const Zone zone = layout.actions[i];
            QColor color = t->color(m_hoverZone == zone ? QWTheme::Role::Ink : QWTheme::Role::Ink2);
            if (zone == Star && starOn)
                color = t->color(QWTheme::Role::Accent);
            if (zone == Heart && heart == 1)
                color = QColor(0xff, 0x4d, 0x6d);
            else if (zone == Heart && heart == -2)
                color.setAlphaF(0.35);
            const char *glyph = zone == Star ? "star" : zone == Heart ? "heart"
                              : zone == Play ? "play" : zone == More ? "ellipsis" : "list-plus";
            p->setPen(color);
            p->drawText(layout.buttons[i], Qt::AlignCenter, QWIcon::glyph(glyph));
        }
    } else {
        QFont number = textFont(font(), 13);
        number.setWeight(QFont::DemiBold);
        p->setFont(number);
        QColor nc = t->color(QWTheme::Role::Ink2);
        nc.setAlphaF(0.8);
        p->setPen(nc);
        p->drawText(layout.badge, Qt::AlignCenter, QString::number(idx.row() + 1));
    }

    const auto drawLink = [&](Zone zone, const QRect &box, const QString &name) {
        if (name.isEmpty() || box.isEmpty())
            return;
        const SongLink link(font(), m_stacked, box, name);
        p->setFont(link.font);
        p->setPen(t->color(hovered && m_hoverZone == zone ? QWTheme::Role::Ink : QWTheme::Role::Ink2));
        p->drawText(link.baseline, link.text);
    };
    drawLink(Artist, layout.artist, artist);
    if (!layout.published.isEmpty()) {
        const SongLink date(font(), false, layout.date, layout.published);
        p->setFont(date.font);
        p->setPen(t->color(QWTheme::Role::Ink2));
        p->drawText(date.baseline, date.text);
    }

    p->setRenderHint(QPainter::SmoothPixmapTransform);
    const QPixmap cover = CoverLoader::instance()->forPaint(
        row.value(QStringLiteral("cover")).toString(), {CoverSize::Row, m_stacked ? kStkCover : kColCover},
        this, idx);
    if (m_stacked) {
        QFont f = font();
        drawLink(Album, layout.album, album);
        // 封面 38 r6（x=42）
        const QRect coverRc(rc.x() + 42, rc.y() + (rc.height() - kStkCover) / 2,
                            kStkCover, kStkCover);
        if (!cover.isNull()) {
            QPainterPath cp;
            cp.addRoundedRect(coverRc, 6, 6);
            p->setClipPath(cp);
            p->drawPixmap(coverRc, cover, squareSrc(cover));
            p->setClipping(false);
        } else {
            QPainterPath cp;
            cp.addRoundedRect(coverRc, 6, 6);
            p->fillPath(cp, t->color(QWTheme::Role::ChipBg));
            p->setClipping(false);
            p->setFont(iconFont(f, 14));
            QColor gc = t->color(QWTheme::Role::Ink2);
            gc.setAlphaF(0.5);
            p->setPen(gc);
            p->drawText(coverRc, Qt::AlignCenter, QWIcon::glyph(QStringLiteral("music")));
        }

        f = textFont(f, 13);
        f.setWeight(QFont::DemiBold);
        p->setFont(f);
        p->setPen(t->color(QWTheme::Role::Ink));
        p->drawText(layout.title, Qt::AlignVCenter,
                    QFontMetrics(f).elidedText(title.isEmpty() ? QStringLiteral("Unknown")
                                                               : title,
                                               Qt::ElideRight, layout.title.width()));
        // 时长（右缘 16，11px）
        p->setFont(textFont(font(), 11));
        p->setPen(t->color(QWTheme::Role::Ink2));
        const qint64 durMs = row.value(QStringLiteral("duration")).toLongLong();
        const QString durText = durMs > 0 ? PageKit::fmtDuration(durMs) : QString();
        p->drawText(QRect(rc.x() + w - kStkDurMargin - kStkDurW, rc.y(), kStkDurW, rc.height()),
                    Qt::AlignRight | Qt::AlignVCenter, durText);

        p->restore();
        return;
    }

    // 封面 44 r10 @ (42,8)
    const QRect coverRc(rc.x() + kColCoverX, rc.y() + 8, kColCover, kColCover);
    if (!cover.isNull()) {
        QPainterPath cp;
        cp.addRoundedRect(coverRc, 10, 10);
        p->setClipPath(cp);
        p->drawPixmap(coverRc, cover, squareSrc(cover));
        p->setClipping(false);
    } else {
        QPainterPath cp;
        cp.addRoundedRect(coverRc, 10, 10);
        p->fillPath(cp, t->color(QWTheme::Role::ChipBg));
        p->setClipping(false);
        p->setFont(iconFont(font(), 16));
        QColor gc = t->color(QWTheme::Role::Ink2);
        gc.setAlphaF(0.5);
        p->setPen(gc);
        p->drawText(coverRc, Qt::AlignCenter, QWIcon::glyph(QStringLiteral("music")));
    }

    // 仅对明确标记付费的条目展示 VIP。
    QFont titleFont = textFont(font(), 13);
    titleFont.setWeight(QFont::DemiBold);
    p->setFont(titleFont);
    const QFontMetrics fmT(titleFont);
    const QString elidedTitle = fmT.elidedText(title.isEmpty() ? QStringLiteral("Unknown")
                                                              : title,
                                               Qt::ElideRight, layout.title.width());
    p->setPen(t->color(QWTheme::Role::Ink));
    p->drawText(layout.title, Qt::AlignVCenter, elidedTitle);
    const int titleW = fmT.horizontalAdvance(elidedTitle);
    if (row.value(ApiCommon::kPaytype).toInt() == ApiCommon::kPaytypePaid) {
        const QRect badge(layout.title.x() + titleW + 8, layout.title.center().y() - 8, 32, 18);
        QPainterPath path;
        path.addRoundedRect(badge, 9, 9);
        p->fillPath(path, t->color(QWTheme::Role::AccentSoft));
        QFont bf = textFont(font(), 9);
        bf.setWeight(QFont::DemiBold);
        p->setFont(bf);
        p->setPen(t->color(QWTheme::Role::Accent));
        p->drawText(badge, Qt::AlignCenter, QStringLiteral("VIP"));
    }

    p->setFont(textFont(font(), 12));
    p->setPen(t->color(QWTheme::Role::Ink2));
    p->drawText(QRect(rc.x() + w - 92, rc.y(), kColDurationW, rc.height()),
                Qt::AlignRight | Qt::AlignVCenter,
                PageKit::fmtDuration(row.value(QStringLiteral("duration")).toLongLong()));

    p->restore();
}
