// SPDX-License-Identifier: Apache-2.0

#include "PlaylistDetailPage.h"

#include "QWPage.h"
#include "CloudPlaylists.h"
#include "PageKit.h"
#include "SongListView.h"
#include "api/LocalFavoritesStore.h"
#include "api/MusicApiService.h"
#include "api/OnlineListModel.h"
#include "api/SourceCatalog.h"
#include "cpp/MediaIdentity.h"
#include "widgets/AppFont.h"
#include "widgets/local/FavoritePickerDialog.h"
#include "widgets/controls/QWElidedLabel.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include "widgets/controls/QWToolTip.h"

#include <QBoxLayout>
#include <QFont>
#include <QHash>
#include <QHelpEvent>
#include <QLabel>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QTimer>

namespace {
// 主题改变时同步刷新按钮图标。
static void bindGlyphButtonIcon(QAbstractButton *b, const QString &name,
                                QWTheme::Role role, int px)
{
    b->setIconSize({px, px});
    auto apply = [b, name, role, px] {
        b->setIcon(QWIcon::glyphIcon(name, QWTheme::instance()->color(role), px));
    };
    apply();
    QObject::connect(QWTheme::instance(), &QWTheme::changed, b, apply);
}
} // namespace

namespace {
// 根据详情类别选择页头标签。
QString browseKindLabel(const QString &kind)
{
    static const QHash<QString, QString> table = {
        { QStringLiteral("playlist"), QStringLiteral("歌单") },
        { QStringLiteral("album"), QStringLiteral("专辑") },
        { QStringLiteral("artist"), QStringLiteral("歌手") },
        { QStringLiteral("show"), QStringLiteral("节目") },
        { QStringLiteral("stationNext"), QStringLiteral("电台") },
    };
    return table.value(kind, kind);
}
} // namespace

// 节目简介跟随可用宽度排为至多两行，悬停保留原始换行和完整文本。
// 普通歌单等其他详情继续使用原来的自动换行。
class PlaylistDetailPage::Description final : public QLabel
{
public:
    explicit Description(QWidget *parent) : QLabel(parent)
    {
        setObjectName("pageHint");
        setTextFormat(Qt::PlainText);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    }

    void setDescription(const QString &full, bool preview)
    {
        setAccessibleName(full);
        setWordWrap(!preview);
        reflow();
        setVisible(!full.isEmpty());
    }

protected:
    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::ToolTip && m_cut) {
            event->accept();
            QWToolTip::showForRect(this, contentsRect(), accessibleName(),
                                   static_cast<QHelpEvent *>(event)->globalPos());
            return true;
        }
        const bool result = QLabel::event(event);
        if (event->type() == QEvent::Resize || event->type() == QEvent::FontChange)
            reflow();
        return result;
    }

private:
    void reflow()
    {
        m_cut = false;
        const auto full = accessibleName();
        if (wordWrap())
            setText(full);
        else
            setText(PageKit::elideTwoLine(full.simplified(), fontMetrics(),
                                          contentsRect().width(), &m_cut).join('\n'));
    }
    bool m_cut = false;
};

PlaylistDetailPage::PlaylistDetailPage(QWidget *parent)
    : CachedPage(parent)
    // 使用服务持有的 playlistSong 模型。请求结果只写入这个实例。
    , m_model(MusicApiService::instance()
                  ? MusicApiService::instance()->playlistSong()
                  : nullptr)
{
    if (!m_model)
        m_model = new OnlineListModel(this);   // 防御：服务未建（非常规启动序）

    m_libraryModel = m_model;
    m_showModel = new OnlineListModel(this);

    // Let a long description and the episodes scroll together. Ordinary paged
    // playlists keep their virtualized list and their own scroll position.
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(m_scroll);
    auto *body = new QWidget(m_scroll);
    body->setObjectName("centralArea");
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    layout->addWidget(setupHeader());

    m_list = new SongListView(body);
    m_list->setPageMargins();
    m_list->setModel(m_model);
    wireList();
    layout->addWidget(m_list, 1);
    m_retry = QWButton::ghost(tr("加载失败，重试"), body);
    m_retry->setPill();
    m_retry->hide();
    layout->addWidget(m_retry, 0, Qt::AlignHCenter);
    m_scroll->setWidget(body);
    outer->addWidget(m_scroll);

    auto *bar = m_scroll->verticalScrollBar();
    connect(bar, &QScrollBar::rangeChanged, this, &PlaylistDetailPage::maybeMoreEpisodes,
            Qt::QueuedConnection);
    connect(bar, &QScrollBar::valueChanged, this, &PlaylistDetailPage::maybeMoreEpisodes,
            Qt::QueuedConnection);
    connect(m_retry, &QWButton::clicked, this, [this] {
        loadShow(entry() && entry()->more ? PageCache::More : PageCache::Refresh);
    });
    connect(this, &CachedPage::contextChanged, this, [this] {
        if (!isShow())
            return;
        if (isVisible() && m_sourceId == SourceCatalog::instance()->currentSourceId())
            reload();
        else
            reset();
    });
    connect(this, &CachedPage::refreshRequested, this, [this] {
        if (isShow())
            loadShow(PageCache::Refresh);
    });

    // 重新计算可补收的歌曲，已收藏的保留原夹。
    connect(LocalFavoritesStore::instance(), &LocalFavoritesStore::changed,
            this, &PlaylistDetailPage::refreshFavoriteState);
    refreshFavoriteState();
}

QWidget *PlaylistDetailPage::setupHeader()
{
    auto *head = new QWidget(this);
    head->setObjectName(QStringLiteral("centralArea"));
    auto *hl = new QHBoxLayout(head);
    hl->setContentsMargins(QWPage::kHeader);
    hl->setSpacing(28);

    m_coverLabel = new QWCoverBox(head);
    m_coverLabel->setFixedSize(212, 212);
    m_coverLabel->setCornerRadius(14);
    m_coverLabel->setSurfaceRole(QWTheme::Role::Raised);
    m_coverLabel->setPlaceholder(QStringLiteral("disc"));
    m_coverLabel->setGlyphPixelSize(64);

    auto *info = new QVBoxLayout;
    info->setSpacing(8);
    m_eyebrowLabel = new QWElidedLabel(head);
    m_eyebrowLabel->setObjectName(QStringLiteral("pageEyebrow"));
    m_eyebrowLabel->hide();
    m_titleLabel = new QWElidedLabel(head);
    m_titleLabel->setObjectName(QStringLiteral("pageTitleBig"));
    {
        // 标题显式使用文字字体，避免数字缺失。
        QFont f = m_titleLabel->font();
        f.setFamily(AppFont::textFamily());
        m_titleLabel->setFont(f);
    }
    m_metaLabel = new QWElidedLabel(head);
    m_metaLabel->setObjectName(QStringLiteral("pageHint"));
    m_descLabel = new Description(head);
    m_descLabel->hide();

    auto *btnRow = new QHBoxLayout;
    btnRow->setSpacing(10);
    m_playAllBtn = PageKit::playButton(head, QWPage::kActionHeight);
    m_enqueueBtn = PageKit::enqueueButton(head, QWPage::kActionHeight);
    m_favBtn = new QWChipButton(QStringLiteral("收藏"), head);
    m_favBtn->setIconName(QStringLiteral("star"));
    m_favBtn->setFixedHeight(m_playAllBtn->height());
    btnRow->addWidget(m_playAllBtn);
    btnRow->addWidget(m_enqueueBtn);
    btnRow->addWidget(m_favBtn);
    m_renameBtn = QWButton::ghost(QStringLiteral("改名"), head);
    bindGlyphButtonIcon(m_renameBtn, QStringLiteral("pencil"),
                        QWTheme::Role::Ink, 16);
    m_deleteBtn = QWButton::ghost(QStringLiteral("删除"), head);
    bindGlyphButtonIcon(m_deleteBtn, QStringLiteral("trash-2"),
                        QWTheme::Role::Danger, 16);
    m_renameBtn->setFixedHeight(QWPage::kActionHeight);
    m_deleteBtn->setFixedHeight(QWPage::kActionHeight);
    m_renameBtn->hide();
    m_deleteBtn->hide();
    btnRow->addWidget(m_renameBtn);
    btnRow->addWidget(m_deleteBtn);
    btnRow->addStretch(1);

    info->addWidget(m_eyebrowLabel);
    info->addWidget(m_titleLabel);
    info->addWidget(m_metaLabel);
    info->addWidget(m_descLabel);
    info->addLayout(btnRow);
    info->addStretch(1);

    hl->addWidget(m_coverLabel, 0, Qt::AlignTop);
    hl->addLayout(info, 1);

    auto queue = [this](bool play) {
        QVariantList rows;
        rows.reserve(m_model->rowCount());
        for (int i = 0; i < m_model->rowCount(); ++i)
            rows.append(m_model->get(i));
        Browse::queueRows(rows, m_sourceId, play);
    };
    connect(m_playAllBtn, &QAbstractButton::clicked, this, [queue] { queue(true); });
    connect(m_enqueueBtn, &QAbstractButton::clicked, this, [queue] { queue(false); });
    connect(m_renameBtn, &QAbstractButton::clicked, this, [this] {
        CloudPlaylists::rename(this, m_sourceId, m_id, m_title, [this](bool ok) {
            if (ok) {
                // 改名成功：重开详情（标题刷新）
                reload();
            }
        });
    });
    connect(m_deleteBtn, &QAbstractButton::clicked, this, [this] {
        CloudPlaylists::remove(this, m_sourceId, m_id, m_title, [this](bool ok) {
            Q_UNUSED(ok)
            // 删除成功：清空本页（壳层随后回退/换页）
            clearModel();
            rebuildHeader(tr("已删除"), m_cover, QString(), QString());
        });
    });
    connect(m_favBtn, &QAbstractButton::clicked, this, [this] {
        FavoritePickerDialog::pickMissing(m_sourceId, m_missingSongs);
    });
    return head;
}

void PlaylistDetailPage::rebuildHeader(const QString &title, const QString &cover,
                                       const QString &meta, const QString &description)
{
    // 页头标签表示类别，统计行只显示数量。
    if (meta.isEmpty()) {
        m_eyebrowLabel->hide();
    } else {
        m_eyebrowLabel->setText(meta);
        m_eyebrowLabel->show();
    }
    m_titleLabel->setText(title);
    m_metaLabel->clear();
    m_descLabel->setDescription(description, isShow());
    // The header survives route changes. Ignore late replies for older
    // titles, including the card thumbnail once show() supplies a new URL.
    if (m_cover != cover || cover.isEmpty())
        m_coverLabel->setCoverPixmap({});
    m_cover = cover;
    m_coverLabel->setLoading(!cover.isEmpty());
    if (cover.isEmpty())
        return;
    CoverLoader::instance()->fetch(cover, 264, [page = QPointer(this), cover](const QPixmap &pm) {
        if (!page || page->m_cover != cover)
            return;
        page->m_coverLabel->setLoading(false);
        page->m_coverLabel->setCoverPixmap(pm);
    });
}

void PlaylistDetailPage::openPlaylist(const QString &id, const QString &title,
                                      const QString &cover, bool mine, bool saved)
{
    if (id.isEmpty())
        return;
    m_mode = Playlist;
    m_kind.clear();
    m_id = id;
    m_title = title;
    m_mine = mine;
    m_saved = saved;
    m_kindLabel = mine ? tr("云歌单") : saved ? tr("收藏的歌单") : tr("歌单");
    m_hasMore = true;
    m_sourceId = SourceCatalog::instance()->currentSourceId();
    rebuildHeader(title, cover, m_kindLabel, QString());
    m_renameBtn->setVisible(mine);
    m_deleteBtn->setVisible(mine);
    m_list->setCloudPlaylist(mine ? id : QString());
    m_list->setCloudAddEnabled(true);
    clearModel();
    fetchPage(1);
}

void PlaylistDetailPage::openArtist(const QString &id, const QString &title,
                                    const QString &cover)
{
    m_mode = Artist;
    m_kind.clear();
    m_kindLabel = tr("歌手");
    m_id = id;
    m_title = title;
    m_mine = false;
    m_hasMore = true;
    m_sourceId = SourceCatalog::instance()->currentSourceId();
    rebuildHeader(title, cover, tr("歌手歌曲"), QString());
    m_renameBtn->hide();
    m_deleteBtn->hide();
    m_list->setCloudPlaylist(QString());
    m_list->setCloudAddEnabled(true);
    clearModel();
    fetchPage(1);
}

void PlaylistDetailPage::openRank(const QString &id, const QString &title, const QString &cover)
{
    m_mode = Rank;
    m_kind.clear();
    m_kindLabel = tr("排行榜");
    m_id = id;
    m_title = title;
    m_mine = false;
    m_hasMore = true;
    m_sourceId = SourceCatalog::instance()->currentSourceId();
    rebuildHeader(title, cover, tr("排行榜"), QString());
    m_renameBtn->hide();
    m_deleteBtn->hide();
    m_list->setCloudPlaylist(QString());
    m_list->setCloudAddEnabled(true);
    clearModel();
    fetchPage(1);
}

void PlaylistDetailPage::openBrowseDetail(const QString &kind, const QString &id,
                                          const QString &title, const QString &cover)
{
    m_mode = BrowseDetail;
    m_kind = kind;
    m_id = id;
    m_title = title;
    m_mine = false;
    m_hasMore = false;
    m_sourceId = SourceCatalog::instance()->currentSourceId();
    rebuildHeader(title, cover, browseKindLabel(kind), QString());
    m_renameBtn->hide();
    m_deleteBtn->hide();
    m_list->setCloudPlaylist(QString());
    m_list->setCloudAddEnabled(true);
    clearModel();

    if (isShow()) {
        loadShow(PageCache::Open);
        return;
    }
    requestPage(
        m_sourceId, kind, {{QStringLiteral("id"), id}}, 25000,
        [this](const SourceCatalog::Reply &r) {
            if (!r.ok) {
                QWTip::show(r.message.isEmpty()
                                ? SourceCatalog::instance()->errorText(r.code, m_sourceId)
                                : r.message, 2);
                return;
            }
            const auto data = Browse::normalize(r.value);
            rebuildHeader(data.title.isEmpty() ? m_title : data.title,
                          data.imageUrl.isEmpty() ? m_cover : data.imageUrl,
                          browseKindLabel(m_kind), data.description);
            // browse 自带统计串（如「2024 · 50 首」）落统计行（行数回包会覆盖）
            if (!data.meta.isEmpty())
                m_metaLabel->setText(data.meta);
            const QVariantList rows = Browse::firstTrackRows(data);
            if (!rows.isEmpty())
                m_model->append(rows);
            emit countChanged(m_model->rowCount());
            m_list->scrollToTop();
        });
}

void PlaylistDetailPage::loadShow(PageCache::Mode mode)
{
    m_retry->hide();
    bind(m_sourceId, PageCache::showKey(m_id), mode, [this](const PageCache::Entry &e) {
        m_retry->setVisible(!e.error.isEmpty());
        if (!e.revision)
            return;
        if (m_showFirstPage != e.firstPage) {
            m_showFirstPage = e.firstPage;
            m_episodeArtists.clear();
            m_model->clear();
            const QString title = e.show.value("name", e.show.value("title")).toString();
            const QString image = e.show.value("imageUrl").toString();
            rebuildHeader(title.isEmpty() ? m_title : title, image.isEmpty() ? m_cover : image,
                          browseKindLabel(m_kind), e.show.value("description").toString());
            m_scroll->verticalScrollBar()->setValue(0);
        } else {
            // Show metadata and episodes are fetched independently. A later
            // page can supply the description without resetting the list.
            const auto description = e.show.value("description").toString();
            if (!description.isEmpty() && m_descLabel->accessibleName() != description)
                m_descLabel->setDescription(description, true);
        }
        auto next = e.value.toList().mid(m_model->rowCount());
        const int handle = MediaIdentity::handle(m_sourceId);
        for (auto &v : next) {
            auto episode = v.toMap();
            // 同一主播在续页可能出现嘉宾。只检查新到的分集，不回扫整本。
            if (m_episodeArtists.size() < 2) {
                const auto artist = episode.value("artist").toString().trimmed().replace(", ", "、");
                if (!artist.isEmpty() && !m_episodeArtists.contains(artist))
                    m_episodeArtists.append(artist);
            }
            episode.insert("source", handle);
            v = episode;
        }
        if (!next.isEmpty())
            m_model->append(next);
        QStringList meta;
        QString publisher = e.show.value("publisher").toString().trimmed();
        const auto common = m_episodeArtists.size() == 1 ? m_episodeArtists.first() : QString();
        if (publisher.isEmpty())
            publisher = common;
        const bool repeated = m_episodeArtists.isEmpty()
            || (!common.isEmpty() && common == QString(publisher).replace(", ", "、"));
        m_list->setEpisodeLayout(repeated ? SongListView::EpisodeLayout::TitleOnly
                                          : SongListView::EpisodeLayout::WithArtist);
        if (!publisher.isEmpty())
            meta << publisher;
        const int total = e.show.value("episodeCount").toInt();
        if (total > 0 || !e.more)
            meta << tr("%1 集").arg(qMax(total, m_model->rowCount()));
        m_metaLabel->setText(meta.join(tr(" · ")));
        QTimer::singleShot(0, this, &PlaylistDetailPage::maybeMoreEpisodes);
    });
}

void PlaylistDetailPage::maybeMoreEpisodes()
{
    if (!isShow() || !isVisible() || loading())
        return;
    const auto *e = entry();
    auto *bar = m_scroll->verticalScrollBar();
    // Qt may still report the previous scroll range until layout completes.
    // Include the new rows before applying the 800 px margin.
    const int lastRow = m_list->y() + m_list->minimumHeight();
    const int end = qMax(bar->maximum(), lastRow - m_scroll->viewport()->height());
    if (e && e->more && e->error.isEmpty() && end - bar->value() <= 800)
        loadShow(PageCache::More);
}

void PlaylistDetailPage::reset()
{
    resetLoading();
    m_mode = Playlist;
    m_id.clear();
    m_title.clear();
    clearModel();
    rebuildHeader(QString(), QString(), QString(), QString());
}

void PlaylistDetailPage::reload()
{
    if (m_id.isEmpty())
        return;
    switch (m_mode) {
    case Playlist:
        openPlaylist(m_id, m_title, m_cover, m_mine, m_saved);
        break;
    case Artist:
        openArtist(m_id, m_title, m_cover);
        break;
    case Rank:
        openRank(m_id, m_title, m_cover);
        break;
    case BrowseDetail:
        openBrowseDetail(m_kind, m_id, m_title, m_cover);
        break;
    }
}

void PlaylistDetailPage::clearModel()
{
    resetLoading();
    unbind();
    m_retry->hide();
    m_showFirstPage = 0;
    m_scroll->verticalScrollBar()->setValue(0);
    m_list->setMinimumHeight(0);
    m_list->setEpisodeLayout(SongListView::EpisodeLayout::Off);
    m_list->setSourceContext(m_sourceId);
    auto *model = isShow() ? m_showModel : m_libraryModel;
    if (model != m_model) {
        m_model = model;
        m_list->setModel(model);
        if (!isShow())
            m_showModel->clear();
    }
    m_model->clear();
    refreshFavoriteState();
    emit countChanged(0);
}

void PlaylistDetailPage::fetchPage(int page)
{
    m_page = page;
    MusicApiService *api = MusicApiService::instance();
    switch (m_mode) {
    case Playlist:
        api->getPlaylistSongs(m_id, page, 20, -1);
        watchList(ApiAction::PlaylistSongs);
        break;
    case Artist:
        api->getSingerSongs(m_id, page, 20, -1);
        watchList(ApiAction::SingerSongs);
        break;
    case Rank:
        api->getMusicToplist(page, 20, m_id.toInt(), -1);
        watchList(ApiAction::MusicToplist);
        break;
    case BrowseDetail:
        break;   // 一次性回包，无分页
    }
}

void PlaylistDetailPage::moveTrack(int from, int to)
{
    if (!m_mine)
        return;
    CloudPlaylists::moveTrack(this, m_id, from, to, [this](bool ok) {
        if (ok)
            reload();   // 排序后重拉（远端为准）
    });
}

void PlaylistDetailPage::wireList()
{
    connect(m_list, &SongListView::playRequested, this,
            [this](const QVariantMap &row) { Browse::playTrack(row, m_sourceId); });
    connect(m_list, &SongListView::loadMore, this, [this] {
        if (m_mode == BrowseDetail || !m_hasMore)
            return;
        fetchPage(m_page + 1);
    });
    connect(m_list, &SongListView::artistClicked, this,
            [this](const QString &name, int row) {
        // 优先使用 artists 中的歌手 ID 打开详情。
        const QVariantMap r = row >= 0 ? m_model->get(row) : QVariantMap();
        const QVariantList artists = r.value(QStringLiteral("artists")).toList();
        for (const QVariant &e : artists) {
            const QVariantMap a = e.toMap();
            if (a.value(QStringLiteral("name")).toString() == name
                && !a.value(QStringLiteral("id")).toString().isEmpty()) {
                emit artistOpenRequested(a.value(QStringLiteral("id")).toString(), name);
                return;
            }
        }
        // 缺 id → 转搜索（保底路径）
        emit artistOpenRequested(QString(), name);
    });
    connect(m_list, &SongListView::cloudMoveRequested, this,
            &PlaylistDetailPage::moveTrack);

    // 模型行数变化：触底判定 + 页头统计行（眉标已承载类型文案，这里只报条数）
    for (auto *model : {m_libraryModel, m_showModel})
        connect(model, &OnlineListModel::countChanged, this, [this, model] {
            if (model == m_model)
                updateCount();
        });
}

void PlaylistDetailPage::updateCount()
{
    const int n = m_model->rowCount();
    m_hasMore = m_mode != BrowseDetail && n > 0 && n % 20 == 0;
    m_list->setHasMore(m_hasMore);
    if (m_mode == BrowseDetail)
        m_list->setMinimumHeight(n > 0 ? n * m_list->sizeHintForRow(0) : 0);
    emit countChanged(n);
    if (!isShow())
        m_metaLabel->setText(tr("%1 首").arg(n));
    refreshFavoriteState();
}

void PlaylistDetailPage::refreshFavoriteState()
{
    m_missingSongs.clear();
    m_favBtn->setVisible(!isShow());
    if (isShow())
        return;

    QSet<QString> known;
    const auto items = LocalFavoritesStore::instance()->items();
    for (const auto &v : items) {
        const auto item = v.toMap();
        if (item.value("sourceId") == m_sourceId)
            known.insert(item.value("trackId").toString());
    }
    bool usable = false;
    for (int i = 0; i < m_model->rowCount(); ++i) {
        auto song = m_model->get(i);
        const auto id = song.value("hash").toString();
        if (id.isEmpty())
            continue;
        usable = true;
        if (known.contains(id))
            continue;
        known.insert(id);
        song.insert("trackId", id);
        m_missingSongs.append(song);
    }
    m_favBtn->setEnabled(!m_sourceId.isEmpty() && !m_missingSongs.isEmpty());
    m_favBtn->setText(usable && m_missingSongs.isEmpty() ? tr("已收藏") : tr("收藏"));
}
