// SPDX-License-Identifier: Apache-2.0

#include "TrackViews.h"

#include "QWEmptyState.h"
#include "QWIcon.h"
#include "QWOverlayScrollBar.h"
#include "QWPage.h"
#include "widgets/pages/PageKit.h"
#include "QWTheme.h"
#include "QWToolTip.h"
#include "api/LocalFavoritesStore.h"
#include "cpp/FolderModel.h"
#include "cpp/audio/AudioEngine.h"
#include "cpp/playback/Playback.h"

#include <QAbstractButton>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QVBoxLayout>

namespace {
constexpr int kActionStar = 0;
constexpr int kActionLike = 1;
constexpr int kActionEnqueue = 2;
constexpr int kActionFolder = 3;
constexpr int kActionCount = 4;

// 标题从封面末端 + 12 起排。预留四枚动作，窄视图悬停时用时长区放动作。
constexpr int kTitleInset = 62;
constexpr int kEndPad = 8;
constexpr int kDurationWidth = 76;
constexpr int kColumnGap = 12;
constexpr int kActionSize = 32;
constexpr int kActionGap = 4;
constexpr int kActionWidth = kActionCount * kActionSize + (kActionCount - 1) * kActionGap;

int durationSpace(const QRect &row)
{
    // 窄窗先让出动作和时长间的空间，避免跨过阈值时文字列反向跳动。
    return qBound(0, row.width() - kTitleInset - 240 - kActionWidth - kEndPad,
                  kDurationWidth + kActionGap);
}

QFont textFont(QFont font, int size, QFont::Weight weight = QFont::Normal)
{
    font.setPixelSize(size);
    font.setWeight(weight);
    return font;
}

QFont trackFont(QFont font, int column)
{
    return column == 0 ? textFont(font, 14, QFont::Medium) : textFont(font, 13);
}

bool showElided(QAbstractItemView *view, QHelpEvent *event, const QRect &box,
                const QString &text, const QString &display)
{
    if (display == text || display.isEmpty() || !box.contains(event->pos()))
        return false;
    QWToolTip::showForRect(view->viewport(), box, text, event->globalPos());
    return true;
}

QString glyphOf(const QString &name)
{
    return QWIcon::glyph(name);
}

void drawRounded(QPainter *p, const QRectF &rect, const QPixmap &pm,
                 qreal radius, bool circle = false)
{
    QPainterPath path;
    if (circle)
        path.addEllipse(rect);
    else
        path.addRoundedRect(rect, radius, radius);
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setClipPath(path);
    p->setRenderHint(QPainter::SmoothPixmapTransform);
    // cover 填充裁剪（KeepAspectRatioByExpanding 等价的居中裁剪）
    const QSizeF box = rect.size();
    const QSizeF src = pm.size().isEmpty() ? box : QSizeF(pm.size());
    qreal scale = qMax(box.width() / qMax<qreal>(1, src.width()),
                       box.height() / qMax<qreal>(1, src.height()));
    const QSizeF scaled = src * scale;
    const QPointF topLeft(rect.x() + (box.width() - scaled.width()) / 2,
                          rect.y() + (box.height() - scaled.height()) / 2);
    p->drawPixmap(QRectF(topLeft, scaled).toRect(), pm);
    p->restore();
}

// ─────────────────────────────── 行委托 ───────────────────────────────

class TrackRowDelegate final : public QStyledItemDelegate
{
public:
    explicit TrackRowDelegate(TrackTableView *view) : QStyledItemDelegate(view), m_view(view) {}

    bool helpEvent(QHelpEvent *event, QAbstractItemView *view,
                   const QStyleOptionViewItem &opt, const QModelIndex &index) override
    {
        if (event->type() != QEvent::ToolTip || !index.isValid())
            return QStyledItemDelegate::helpEvent(event, view, opt, index);
        for (int action = 0; action < kActionCount; ++action) {
            const QRect box = TrackTableView::actionRect(action, opt.rect);
            if (!box.contains(event->pos()))
                continue;
            QString tip;
            switch (action) {
            case kActionStar: tip = tr("收藏到收藏夹"); break;
            case kActionLike:
                tip = LocalFavoritesStore::instance()->isLocalLiked(rowOf(index).path)
                    ? tr("从我喜欢的移除") : tr("添加到我喜欢的");
                break;
            case kActionEnqueue: tip = tr("加入播放列表"); break;
            case kActionFolder: tip = tr("打开所在文件夹"); break;
            }
            QWToolTip::showForRect(view->viewport(), box, tip, event->globalPos());
            return true;
        }
        for (int col = 0; col < 3; ++col) {
            const auto box = textRect(col, opt.rect);
            if (!box.contains(event->pos()))
                continue;
            const auto row = rowOf(index);
            const QString text = col == 0 ? row.displayTitle() : col == 1 ? row.artist : row.album;
            return showElided(view, event, box, text, elide(text, trackFont(opt.font, col), box.width()));
        }
        return false;
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return { 200, TrackTableView::kRowHeight };
    }

    void paint(QPainter *p, const QStyleOptionViewItem &opt,
               const QModelIndex &index) const override
    {
        const QRect rect = opt.rect;
        const TrackRow row = rowOf(index);
        QWTheme *theme = QWTheme::instance();
        const bool hovered = m_view->hoverIndex() == index.row();
        const bool playing = isPlaying(row.path);

        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        // 行底：当前播放（AccentSoft 垫）> 悬停（Hover 垫）> 透明
        if (playing || hovered) {
            QColor bg = playing ? theme->color(QWTheme::Role::AccentSoft)
                                : theme->color(QWTheme::Role::Hover);
            bg.setAlphaF(bg.alphaF() * (playing ? 0.55 : 1.0));
            QPainterPath clip;
            clip.addRoundedRect(rect.adjusted(2, 1, -2, -1), 10, 10);
            p->setClipPath(clip);
            p->fillPath(clip, bg);
        }

        // 封面（44 圆角 10；无封面画占位面 + music 字形）
        const QRect coverRect(rect.x() + 6, rect.y() + 6, 44, 44);
        auto *loader = CoverLoader::instance();
        const QPixmap pm = loader->forPaint(row.cover, {CoverSize::Row, coverRect.width()}, m_view, index);
        if (!pm.isNull()) {
            drawRounded(p, coverRect, pm, 10);
        } else {
            p->setPen(Qt::NoPen);
            p->setBrush(theme->color(QWTheme::Role::Raised));
            p->drawRoundedRect(coverRect, 10, 10);
            p->setPen(theme->color(QWTheme::Role::Ink2));
            QFont f = p->font();
            f.setFamily(QWIcon::fontFamily());
            f.setPixelSize(16);
            p->setFont(f);
            p->drawText(coverRect, Qt::AlignCenter, glyphOf(QStringLiteral("music")));
        }

        auto drawColumn = [&](int col, const QString &text) {
            const QRect box = textRect(col, rect);
            if (!box.isEmpty()) {
                p->setFont(trackFont(opt.font, col));
                p->drawText(box, Qt::AlignVCenter | Qt::AlignLeft,
                            elide(text, p->font(), box.width()));
            }
        };
        p->setPen(theme->color(playing ? QWTheme::Role::Accent : QWTheme::Role::Ink));
        drawColumn(0, row.displayTitle());
        p->setPen(theme->color(QWTheme::Role::Ink2));
        drawColumn(1, row.artist);
        drawColumn(2, row.album);
        if (!hovered || durationSpace(rect) >= kDurationWidth) {
            p->setFont(trackFont(opt.font, 3));
            p->drawText(TrackTableView::columnRect(3, rect), Qt::AlignCenter,
                        formatDuration(row.duration));
        }

        if (hovered) {
            const auto *store = LocalFavoritesStore::instance();
            const bool fav = store->isLocalFavorite(row.path);
            const bool liked = store->isLocalLiked(row.path);
            for (int a = 0; a < kActionCount; ++a) {
                const QRect ar = TrackTableView::actionRect(a, rect);
                QColor chip = theme->color(QWTheme::Role::Hover);
                chip.setAlphaF(0.7);
                if (m_view->hoverAction() == a) {
                    p->setPen(Qt::NoPen);
                    p->setBrush(chip);
                    p->drawRoundedRect(ar, 16, 16);
                }
                QColor ink = theme->color(QWTheme::Role::Ink2);
                if (a == kActionStar && fav)
                    ink = theme->color(QWTheme::Role::Accent);
                else if (a == kActionLike && liked)
                    ink = QColor(0xff, 0x4d, 0x6d); // 与音源歌曲表的爱心一致
                p->setPen(ink);
                QFont f = p->font();
                f.setFamily(QWIcon::fontFamily());
                f.setPixelSize(16);
                p->setFont(f);
                p->drawText(ar, Qt::AlignCenter, glyphOf(actionGlyph(a)));
            }
        }
        p->restore();
    }

    static QString actionGlyph(int action)
    {
        switch (action) {
        case kActionStar: return QStringLiteral("star");
        case kActionLike: return QStringLiteral("heart");
        case kActionEnqueue: return QStringLiteral("list-plus");
        default: return QStringLiteral("folder");
        }
    }

    static QRect textRect(int col, const QRect &row)
    {
        return TrackTableView::columnRect(col, row).adjusted(0, 0, -kColumnGap, 0);
    }

    static QString elide(const QString &text, const QFont &font, int width)
    {
        return QFontMetrics(font).elidedText(text, Qt::ElideRight, width);
    }

    static TrackRow rowOf(const QModelIndex &index)
    {
        const auto *model = index.model();
        if (const auto *library = qobject_cast<const LocalLibraryModel *>(model))
            return library->trackAt(index.row());

        // 歌单和搜索使用各自的 role 编号，不能借用曲库的枚举值。
        QVariantMap item;
        if (const auto *songs = qobject_cast<const SongModel *>(model))
            item = songs->get(index.row());
        else if (const auto *search = qobject_cast<const SearchResultModel *>(model))
            item = search->getRow(index.row());
        TrackRow r;
        r.path = item.value("path").toString();
        r.fileName = item.value("name").toString();
        r.title = item.value("tagTitle").toString();
        r.artist = item.value("tagArtist").toString();
        if (r.artist.isEmpty())
            r.artist = item.value("artist").toString();
        r.album = item.value("tagAlbum").toString();
        r.duration = item.value("duration").toInt();
        r.cover = item.value("tagCoverUrl").toString();
        return r;
    }

    static bool isPlaying(const QString &path)
    {
        // 以播放源与行路径匹配当前曲目。
        return !path.isEmpty() && Playback::create(nullptr, nullptr)->player()->source().toString() == path;
    }

    QString formatDuration(int value) const
    {
        if (value <= 0)
            return {};
        return Playback::create(nullptr, nullptr)->fmt(qint64(value) * 1000);
    }

private:
    TrackTableView *m_view;
};

} // namespace

// ─────────────────────────────── TrackTableView ───────────────────────────────

TrackTableView::TrackTableView(QWidget *parent)
    : QWListView(parent)
{
    setItemDelegate(new TrackRowDelegate(this));
    setUniformItemSizes(true);
    setBatchSize(40);
    setMouseTracking(true);
    setFrameShape(QFrame::NoFrame);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        if (m_hoverIndex >= 0 && viewport()->underMouse())
            refreshHover(viewport()->mapFromGlobal(QCursor::pos()));
    });
    const auto refreshActions = [this] {
        if (model() && m_hoverIndex >= 0)
            update(model()->index(m_hoverIndex, 0));
    };
    auto *store = LocalFavoritesStore::instance();
    connect(store, &LocalFavoritesStore::changed, this, refreshActions);
    connect(store, &LocalFavoritesStore::localLikesChanged, this, refreshActions);
}

QRect TrackTableView::columnRect(int column, const QRect &row)
{
    if (column < 0 || column > 3)
        return {};
    const int duration = row.x() + row.width() - kEndPad - kDurationWidth;
    if (column == 3)
        return {duration, row.y(), kDurationWidth, row.height()};
    const int start = row.x() + kTitleInset;
    const int space = qMax(0, actionRect(0, row).left() - start);
    // 各列用累积百分比取整，避免布局管理器和独立四舍五入引入偏移。
    constexpr int stops[] = {0, 44, 71, 100};
    const int left = start + space * stops[column] / 100;
    const int right = start + space * stops[column + 1] / 100;
    return {left, row.y(), right - left, row.height()};
}

QRect TrackTableView::actionRect(int action, const QRect &rowRect)
{
    const int right = rowRect.x() + rowRect.width() - kEndPad - durationSpace(rowRect);
    const int x = right - kActionWidth + action * (kActionSize + kActionGap);
    return {x, rowRect.y() + (rowRect.height() - kActionSize) / 2, kActionSize, kActionSize};
}

TrackRow TrackTableView::rowAtPos(const QPoint &pos, int *actionOut) const
{
    const QModelIndex idx = indexAt(pos);
    if (actionOut)
        *actionOut = -1;
    if (!idx.isValid())
        return {};
    if (actionOut) {
        const QRect row = visualRect(idx);
        for (int a = 0; a < kActionCount; ++a) {
            if (actionRect(a, row).contains(pos)) {
                *actionOut = a;
                break;
            }
        }
    }
    return TrackRowDelegate::rowOf(idx);
}

void TrackTableView::refreshHover(const QPoint &pos)
{
    const QModelIndex idx = indexAt(pos);
    const int newIndex = idx.isValid() ? idx.row() : -1;
    int action = -1;
    if (newIndex >= 0) {
        const QRect row = visualRect(idx);
        for (int a = 0; a < kActionCount; ++a) {
            if (actionRect(a, row).contains(pos)) {
                action = a;
                break;
            }
        }
    }
    if (newIndex != m_hoverIndex || action != m_hoverAction) {
        if (model() && m_hoverIndex >= 0 && newIndex != m_hoverIndex)
            update(model()->index(m_hoverIndex, 0));
        m_hoverIndex = newIndex;
        m_hoverAction = action;
        if (idx.isValid())
            update(idx);
        setCursor(action >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
}

void TrackTableView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        int action = -1;
        const TrackRow row = rowAtPos(event->pos(), &action);
        if (action >= 0) {
            switch (action) {
            case kActionStar: emit starClicked(row); break;
            case kActionLike: toggleTrackLike(TrackRowToMap(row)); break;
            case kActionEnqueue: emit enqueueClicked(row); break;
            default: emit folderClicked(row); break;
            }
            return;   // 动作命中不改变选中（行内钮语义）
        }
    }
    QWListView::mousePressEvent(event);
    refreshHover(event->pos());
}

void TrackTableView::mouseMoveEvent(QMouseEvent *event)
{
    QWListView::mouseMoveEvent(event);
    refreshHover(event->pos());
}

void TrackTableView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        const TrackRow row = rowAtPos(event->pos());
        if (!row.path.isEmpty()) {
            emit playRequested(row);
            return;
        }
    }
    QWListView::mouseDoubleClickEvent(event);
}

void TrackTableView::leaveEvent(QEvent *event)
{
    if (model() && m_hoverIndex >= 0)
        update(model()->index(m_hoverIndex, 0));
    m_hoverIndex = -1;
    m_hoverAction = -1;
    unsetCursor();
    QWListView::leaveEvent(event);
}

void TrackTableView::contextMenuEvent(QContextMenuEvent *event)
{
    const TrackRow row = rowAtPos(event->pos());
    if (row.path.isEmpty())
        return;
    emit contextRequested(row, event->globalPos());
}

// ─────────────────────────────── TrackTableWidget ───────────────────────────────

namespace {
// 原生 QPushButton 的前置图标和平台内边距会移动列名。保留按钮的
// 键盘/辅助功能，文字独立定位，排序箭头始终画在文字之后。
class HeaderCell final : public QAbstractButton
{
public:
    HeaderCell(QWidget *parent, bool centered) : QAbstractButton(parent), m_centered(centered)
    {
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_Hover);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        using Role = QWTheme::Role;
        QPainter p(this);
        auto *theme = QWTheme::instance();
        const bool active = !icon().isNull();
        const bool hot = underMouse() || hasFocus();
        p.setFont(textFont(font(), 13, QFont::DemiBold));
        const int labelWidth = p.fontMetrics().horizontalAdvance(text());
        const int x = m_centered ? (width() - labelWidth) / 2 : 0;
        p.setPen(theme->color(active ? Role::Accent : hot ? Role::Ink : Role::Ink2));
        p.drawText(rect(), m_centered ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignVCenter, text());
        if (active)
            icon().paint(&p, x + labelWidth + 3, (height() - 14) / 2, 14, 14);
        if (hot)
            p.fillRect(x, height() - 2, labelWidth, 2, theme->color(Role::Accent));
    }
private:
    bool m_centered;
};
} // namespace

TrackTableWidget::TrackTableWidget(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // 表头：列排序（标题/歌手/专辑/时长）+ 排序箭头指示
    m_header = new QWidget(this);
    m_header->setFixedHeight(36);
    const QStringList labels = {
        tr("标题"), tr("歌手"), tr("专辑"), tr("时长"),
    };
    for (int col = 0; col < labels.size(); ++col) {
        auto *cell = new HeaderCell(m_header, col == 3);
        cell->setText(labels.at(col));
        cell->setObjectName(QStringLiteral("tableHeaderCell"));
        cell->setCursor(Qt::PointingHandCursor);
        cell->setToolTip(tr("按%1排序").arg(labels.at(col)));
        connect(cell, &QAbstractButton::clicked, this, [this, col] {
            auto *model = qobject_cast<LocalLibraryModel *>(m_view->model());
            if (!model)
                return;
            const int cur = model->sortColumn();
            const auto order = (cur == col && model->sortOrder() == Qt::AscendingOrder)
                ? Qt::DescendingOrder : Qt::AscendingOrder;
            model->sort(col, order);
        });
        m_headerCells.append(cell);
    }
    connect(QWTheme::instance(), &QWTheme::changed, this, &TrackTableWidget::refreshHeaderMarks);
    layout->addWidget(m_header);
    m_view = new TrackTableView(this);
    m_view->viewport()->installEventFilter(this);
    layout->addWidget(m_view, 1);
    connect(m_view, &TrackTableView::playRequested, this, &TrackTableWidget::playRequested);
    connect(m_view, &TrackTableView::contextRequested, this,
            &TrackTableWidget::contextRequested);
    connect(m_view, &TrackTableView::starClicked, this, &TrackTableWidget::starClicked);
    connect(m_view, &TrackTableView::enqueueClicked, this, &TrackTableWidget::enqueueClicked);
    connect(m_view, &TrackTableView::folderClicked, this, &TrackTableWidget::folderClicked);
}

void TrackTableWidget::paintEvent(QPaintEvent *)
{
    if (!m_header->isVisible())
        return;
    QPainter p(this);
    const QRect viewport = m_view->viewport()->geometry();
    p.fillRect(viewport.x(), m_header->height() - 1, viewport.width(), 1,
               QWTheme::instance()->color(QWTheme::Role::Line));
}

bool TrackTableWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Resize || event->type() == QEvent::Move) {
        const QRect viewport = m_view->viewport()->geometry();
        const QRect header(viewport.x(), 0, viewport.width(), m_header->height());
        for (int col = 0; col < m_headerCells.size(); ++col)
            m_headerCells[col]->setGeometry(TrackTableView::columnRect(col, header));
    }
    return QWidget::eventFilter(watched, event);
}

void TrackTableWidget::setModel(QAbstractItemModel *model)
{
    if (auto *prev = m_view->model())
        disconnect(prev, nullptr, this, nullptr);
    m_view->setModel(model);
    if (auto *lib = qobject_cast<LocalLibraryModel *>(model))
        connect(lib, &LocalLibraryModel::sortChanged, this,
                &TrackTableWidget::refreshHeaderMarks);
    refreshHeaderMarks();
}

void TrackTableWidget::setSortable(bool on)
{
    m_header->setVisible(on);
}

void TrackTableWidget::refreshHeaderMarks()
{
    // 排序指示 = lucide chevron（升序由 chevron-down 旋转 180°，子集无
    // chevron-up 码点；lucide-mapping.json 唯一事实源）
    auto *model = qobject_cast<LocalLibraryModel *>(m_view->model());
    for (int col = 0; col < m_headerCells.size(); ++col) {
        if (model && model->sortColumn() == col) {
            m_headerCells[col]->setIcon(QWIcon::glyphIcon(
                QStringLiteral("chevron-down"),
                QWTheme::instance()->color(QWTheme::Role::Accent), 13,
                model->sortOrder() == Qt::AscendingOrder));
            m_headerCells[col]->setToolTip(
                model->sortOrder() == Qt::AscendingOrder
                    ? tr("升序（点击切换降序）") : tr("降序（点击切换升序）"));
        } else {
            m_headerCells[col]->setIcon(QIcon());
            m_headerCells[col]->setToolTip(tr("按%1排序").arg(
                m_headerCells[col]->text()));
        }
    }
}

// ─────────────────────────────── CardGridView ───────────────────────────────

void toggleTrackLike(const QVariantMap &row)
{
    auto meta = row;
    if (meta.value("title").toString().isEmpty())
        meta["title"] = row.value("fileName");
    meta["duration"] = row.value("duration").toLongLong() * 1000;
    LocalFavoritesStore::instance()->toggleLocalLike(row.value("path").toString(), meta);
}

QVariantMap TrackRowToMap(const TrackRow &row)
{
    return {
        { "path", row.path },
        { "fileName", row.fileName },
        { "title", row.title },
        { "artist", row.artist },
        { "album", row.album },
        { "duration", row.duration },
        { "cover", row.cover },
    };
}

QVector<QVariantMap> TrackRowsToMaps(const QVector<TrackRow> &rows)
{
    QVector<QVariantMap> out;
    out.reserve(rows.size());
    for (const TrackRow &r : rows)
        out.append(TrackRowToMap(r));
    return out;
}

namespace {

class GroupCardDelegate final : public QStyledItemDelegate
{
public:
    explicit GroupCardDelegate(bool circle) : m_circle(circle) {}

    struct Label {
        QRect box;
        QFont font;
        QString text;
        QString display;
    };

    static Label label(const QStyleOptionViewItem &opt, const QModelIndex &index, int line)
    {
        const auto card = opt.rect.adjusted(4, 4, -4, -4);
        const int y = card.y() + card.width() + 7;
        const int width = card.width();
        if (line == 0) {
            const auto font = textFont(opt.font, 13, QFont::Bold);
            const auto name = index.data(GroupListModel::NameRole).toString();
            return {{card.x(), y, width, 18}, font, name,
                    QFontMetrics(font).elidedText(name, Qt::ElideRight, width)};
        }
        const auto font = textFont(opt.font, 11);
        const auto artist = index.data(GroupListModel::ArtistRole).toString();
        const auto count = QStringLiteral("%1 首").arg(index.data(GroupListModel::CountRole).toInt());
        const auto suffix = artist.isEmpty() ? count : QStringLiteral(" · ") + count;
        const QFontMetrics fm(font);
        const int room = qMax(0, width - fm.horizontalAdvance(suffix));
        return {{card.x(), y + 18, width, 16}, font, artist + suffix,
                fm.elidedText(artist, Qt::ElideRight, room) + suffix};
    }

    bool helpEvent(QHelpEvent *event, QAbstractItemView *view, const QStyleOptionViewItem &opt,
                   const QModelIndex &index) override
    {
        if (event->type() != QEvent::ToolTip || !index.isValid())
            return QStyledItemDelegate::helpEvent(event, view, opt, index);
        for (int i = 0; i < 2; ++i) {
            const auto field = label(opt, index, i);
            if (showElided(view, event, field.box, field.text, field.display))
                return true;
        }
        return false;
    }

    void paint(QPainter *p, const QStyleOptionViewItem &opt,
               const QModelIndex &index) const override
    {
#ifdef WANMUSIC_ENABLE_UI_TESTS
        static bool logged = false;
        if (!logged && qEnvironmentVariableIsSet("QW_GRID_DEBUG")) {
            logged = true;
            qInfo() << "[grid] first paint rect =" << opt.rect
                    << "row =" << index.row();
        }
#endif
        QWTheme *theme = QWTheme::instance();
        const QString cover = index.data(GroupListModel::CoverRole).toString();
        const QRect rect = opt.rect.adjusted(4, 4, -4, -4);
        const int coverSide = rect.width();
        const QRect coverRect(rect.x(), rect.y(), coverSide, coverSide);

        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QPixmap pm = CoverLoader::instance()->forPaint(
            cover, {CoverSize::Card, coverSide, true}, opt.widget, index);
        if (!pm.isNull()) {
            drawRounded(p, coverRect, pm, 12, m_circle);
        } else {
            p->setPen(Qt::NoPen);
            p->setBrush(theme->color(QWTheme::Role::Raised));
            if (m_circle)
                p->drawEllipse(coverRect);
            else
                p->drawRoundedRect(coverRect, 12, 12);
            p->setPen(theme->color(QWTheme::Role::Ink2));
            QFont f = p->font();
            f.setFamily(QWIcon::fontFamily());
            f.setPixelSize(qMax(20, coverSide / 3));
            p->setFont(f);
            p->drawText(coverRect, Qt::AlignCenter,
                        glyphOf(m_circle ? QStringLiteral("user") : QStringLiteral("disc")));
        }

        for (int i = 0; i < 2; ++i) {
            const auto field = label(opt, index, i);
            p->setFont(field.font);
            p->setPen(theme->color(i ? QWTheme::Role::Ink2 : QWTheme::Role::Ink));
            p->drawText(field.box, Qt::AlignHCenter, field.display);
        }
        if (opt.state & QStyle::State_MouseOver) {
            QColor ring = theme->color(QWTheme::Role::Hover);
            ring.setAlphaF(0.4);
            p->setPen(Qt::NoPen);
            p->setBrush(ring);
            QPainterPath path;
            if (m_circle)
                path.addEllipse(coverRect);
            else
                path.addRoundedRect(coverRect, 12, 12);
            p->drawPath(path);
        }
        p->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        // IconMode 布局期 opt.rect 为空：返回固定卡尺寸（recomputeGrid 的
        // gridSize 与此对齐），自引用 opt.rect 会得到 0 宽 cell
        return { 170, 210 };
    }

private:
    bool m_circle;
};

} // namespace

CardGridView::CardGridView(QWidget *parent)
    : QListView(parent)
{
    setViewMode(QListView::IconMode);
    setFlow(QListView::LeftToRight);
    setWrapping(true);
    setResizeMode(QListView::Adjust);
    setMouseTracking(true);
    setSpacing(12);
    setUniformItemSizes(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setViewportMargins(QWPage::kContent);
    QWOverlayScrollBar::attachToFrame(this);
    connect(this, &QListView::clicked, this, [this](const QModelIndex &index) {
        auto *model = qobject_cast<GroupListModel *>(this->model());
        if (model)
            emit cardActivated(model->cardAt(index.row()));
    });
}

void CardGridView::setEmptyState(QWEmptyState *empty)
{
    m_empty = empty;
    empty->setParent(viewport());
    empty->hide();
    if (model()) {
        connect(model(), &QAbstractItemModel::rowsInserted, this,
                [this] { recomputeGrid(); });
        connect(model(), &QAbstractItemModel::rowsRemoved, this,
                [this] { recomputeGrid(); });
        connect(model(), &QAbstractItemModel::modelReset, this,
                [this] { recomputeGrid(); });
    }
}

void CardGridView::resizeEvent(QResizeEvent *event)
{
    QListView::resizeEvent(event);
    recomputeGrid();
}

void CardGridView::showEvent(QShowEvent *event)
{
    QListView::showEvent(event);
    // QStackedLayout 切页不给新几何：首显时视口仍是默认 100 宽，需重排
    QMetaObject::invokeMethod(this, &CardGridView::refreshLayout,
                              Qt::QueuedConnection);
}

void CardGridView::refreshLayout()
{
    recomputeGrid();
}

void CardGridView::recomputeGrid()
{
    const int width = viewport()->width();
#ifdef WANMUSIC_ENABLE_UI_TESTS
    if (qEnvironmentVariableIsSet("QW_GRID_DEBUG"))
        qInfo() << "[grid]" << objectName() << "viewportW =" << width
                << "rows =" << (model() ? model()->rowCount() : -1)
                << "gridSize =" << gridSize();
#endif
    const int cols = qBound(3, width / 176, 8);
    const int cellW = qMax(140, (width - 24) / cols - 12);
    setGridSize(QSize(cellW + 12, 222));
    if (!itemDelegate())
        setItemDelegate(makeGroupCardDelegate(false));
    const bool empty = !model() || model()->rowCount() == 0;
    if (m_empty) {
        m_empty->setGeometry(viewport()->rect());
        m_empty->setVisible(empty);
    }
}

QStyledItemDelegate *makeGroupCardDelegate(bool circle)
{
    return new GroupCardDelegate(circle);
}
