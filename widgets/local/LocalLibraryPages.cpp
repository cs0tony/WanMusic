// SPDX-License-Identifier: Apache-2.0

#include "LocalLibraryPages.h"

#include "FavoritePickerDialog.h"
#include "LocalDialogs.h"
#include "QWElidedLabel.h"
#include "QWDialogs.h"
#include "QWEmptyState.h"
#include "QWIcon.h"
#include "QWOverlayScrollBar.h"
#include "QWPage.h"
#include "QWTheme.h"
#include "QWWidgets.h"
#include "api/LocalFavoritesStore.h"
#include "api/MusicApiService.h"
#include "cpp/AppModels.h"
#include "cpp/DbService.h"
#include "cpp/FolderModel.h"
#include "cpp/MediaIdentity.h"
#include "cpp/playback/Playback.h"
#include "widgets/pages/PageKit.h"

#include <QDate>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSqlQuery>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace {

// 内联样式需要在主题变化时重新计算文字颜色。
static void bindThemedStyle(QWidget *w, QWTheme::Role role,
                            const QString &styleTemplate)
{
    auto apply = [w, role, styleTemplate] {
        w->setStyleSheet(styleTemplate.arg(QWTheme::instance()->colorName(role)));
    };
    apply();
    QObject::connect(QWTheme::instance(), &QWTheme::changed, w, apply);
}

// 多 token 模板版（hover 垫/双 token 面等）
static void bindStyleFn(QWidget *w, const std::function<QString()> &make)
{
    auto apply = [w, make] { w->setStyleSheet(make()); };
    apply();
    QObject::connect(QWTheme::instance(), &QWTheme::changed, w, apply);
}

// 位图图标也需要在主题变化时重新生成。
static void bindGlyphButtonIcon(QAbstractButton *b, const QString &name,
                                QWTheme::Role role, int px,
                                bool rotate180 = false)
{
    b->setIconSize({px, px});
    auto apply = [b, name, role, px, rotate180] {
        b->setIcon(QWIcon::glyphIcon(name, QWTheme::instance()->color(role),
                                     px, rotate180));
    };
    apply();
    QObject::connect(QWTheme::instance(), &QWTheme::changed, b, apply);
}

QWidget *makePageHeaderImpl(const QString &lucideName, const QString &title,
                            QLabel **subtitleOut, QWidget *parent)
{
    auto *header = new QWidget(parent);
    header->setFixedHeight(QWPage::kTitleTop + 44 + 4);
    auto *layout = new QHBoxLayout(header);
    layout->setContentsMargins(0, QWPage::kTitleTop, 0, 4);
    layout->setSpacing(12);
    auto *iconBox = new QWIconWidget(lucideName, header);
    iconBox->setFixedSize(44, 44);
    iconBox->setIconSize(20);
    iconBox->setRole(QWTheme::Role::Ink);
    iconBox->setBadge(QWTheme::Role::ChipBg, 10);
    layout->addWidget(iconBox);
    auto *col = new QWidget(header);
    auto *colLayout = new QVBoxLayout(col);
    colLayout->setContentsMargins(0, 0, 0, 0);
    colLayout->setSpacing(1);
    col->setStyleSheet(QStringLiteral("background: transparent;"));
    auto *titleLabel = new QWElidedLabel(title, col);
    QWPage::setTitleStyle(titleLabel);
    bindThemedStyle(titleLabel, QWTheme::Role::Ink,
                    QStringLiteral("color: %1; font-size: 20px; font-weight: 600;"));
    auto *subtitle = new QLabel(col);
    bindThemedStyle(subtitle, QWTheme::Role::Ink2,
                    QStringLiteral("color: %1; font-size: 12px;"));
    colLayout->addWidget(titleLabel);
    colLayout->addWidget(subtitle);
    layout->addWidget(col);
    layout->addStretch(1);
    if (subtitleOut)
        *subtitleOut = subtitle;
    return header;
}

QString homeGreeting(int hour)
{
    if (hour < 5)
        return QStringLiteral("晚安");
    if (hour < 12)
        return QStringLiteral("早上好");
    if (hour < 18)
        return QStringLiteral("下午好");
    return QStringLiteral("晚上好");
}
} // namespace

// 首页专辑与歌单沿用音源页的自适应网格。扫描回填元数据时复用已有卡片。
class LocalHomeCards final : public QWidget
{
public:
    LocalHomeCards(const QString &title, bool withMore, QWidget *parent)
        : QWidget(parent)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 6, 0, 0);
        layout->setSpacing(8);
        heading = new SectionTitle(title, withMore, this);
        layout->addWidget(heading);
        auto *host = new QWidget(this);
        m_grid = new AdaptiveCardGrid(host, [](QWidget *w, int width) {
            static_cast<CoverCard *>(w)->setCardSize(width, 0);
        });
        m_grid->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(host);
    }

    void populate(int count, const std::function<void(CoverCard *, int)> &fill)
    {
        const bool resized = m_grid->count() != count;
        while (m_grid->count() > count) {
            auto *item = m_grid->takeAt(m_grid->count() - 1);
            delete item->widget();
            delete item;
        }
        for (int i = 0; i < count; ++i) {
            if (i == m_grid->count()) {
                auto *card = new CoverCard(m_grid->parentWidget());
                connect(card, &CoverCard::clicked, this, [this, i] { activate(i); });
                m_grid->addWidget(card);
            }
            fill(static_cast<CoverCard *>(m_grid->itemAt(i)->widget()), i);
        }
        if (resized)
            m_grid->invalidate();
        setVisible(count > 0);
    }

    SectionTitle *heading = nullptr;
    std::function<void(int)> activate;

private:
    AdaptiveCardGrid *m_grid = nullptr;
};

QWidget *LocalLibraryContainer::makePageHeader(const QString &lucideName,
                                               const QString &title,
                                               QLabel **subtitleOut, QWidget *parent)
{
    auto *header = makePageHeaderImpl(lucideName, title, subtitleOut, parent);
    header->setContentsMargins(QWPage::kContent);
    return header;
}

// ─────────────────────────────── 构造 ───────────────────────────────

LocalLibraryContainer::LocalLibraryContainer(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("centralArea"));
#ifdef WANMUSIC_ENABLE_UI_TESTS
    // WANMUSIC_B8F_THEME 可在创建本地首页前设置预览主题。
    if (qEnvironmentVariableIsSet("WANMUSIC_B8F_THEME"))
        QWTheme::instance()->setDark(
            qEnvironmentVariable("WANMUSIC_B8F_THEME")
            != QLatin1String("light"));
#endif
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    m_agg = new LibraryAggregator(this);
    m_addedModel = new LocalLibraryModel(this);
    m_detailModel = new LocalLibraryModel(this);
    m_localFolders = new FolderModel(this);
    m_localFolders->setFilterType(QStringLiteral("local"));
    m_myFolders = new FolderModel(this);
    m_myFolders->setFilterType(QStringLiteral("my"));
    m_songs = new SongModel(this);
    connect(m_songs, &SongModel::songsAdded, this, [](int count) {
        if (count > 0)
            QWTip::show(tr("已加入歌单，共 %1 首").arg(count), 1);
        else
            QWTip::show(tr("没有新增歌曲"), 0);
    });
    connect(m_myFolders, &FolderModel::errorOccurred, this, [](const QString &message) {
        QWTip::show(message, 0);
    });
    m_agg->bindFolders(m_localFolders);

    m_stack = new QStackedWidget(this);
    buildPages();
    layout->addWidget(m_stack, 1);

    // 扫描中状态 → 顶栏"正在扫描…"语义
    connect(m_agg, &LibraryAggregator::scanningChanged, this,
            [this] { emit scanningChanged(m_agg->scanning()); });
    // 曲库变化 → 首页统计/各副标题刷新
    connect(m_agg, &LibraryAggregator::libraryChanged, this, [this] {
        refreshHome();
        const auto subtitle = [](QLabel *l, const QString &text) {
            if (l)
                l->setText(text);
        };
        subtitle(m_songsSubtitle, QStringLiteral("%1 首歌曲")
            .arg(m_agg->allModel()->rowCount()));
        subtitle(m_albumsSubtitle, QStringLiteral("%1 张专辑")
            .arg(m_agg->albumsModel()->rowCount()));
        subtitle(m_artistsSubtitle, QStringLiteral("%1 位歌手")
            .arg(m_agg->artistsModel()->rowCount()));
        if (isDetailOpen() && m_detailKind != QLatin1String("playlist"))
            rebuildDetailRows();
    });
    connect(LocalFavoritesStore::instance(), &LocalFavoritesStore::localLikesChanged,
            this, &LocalLibraryContainer::refreshHomeStats);
    // 重排过的快照可能与前一次行数相同；清空历史也要即时切换回歌曲列表。
    auto *history = Playback::create(nullptr, nullptr)->history();
    const auto refreshHistory = [this] {
        refreshRecentlyPlayed();
        if (m_detailKind == "recent")
            rebuildDetailRows();
    };
    connect(history, &PlaybackHistory::modelReset, this, refreshHistory);
    connect(history, &PlaybackHistory::countChanged, this, refreshHistory);

    // 登记文件夹变化 → 文件夹页重建
    connect(m_localFolders, &QAbstractItemModel::modelReset, this,
            &LocalLibraryContainer::rebuildFolderRows);
    connect(m_localFolders, &QAbstractItemModel::rowsInserted, this,
            &LocalLibraryContainer::rebuildFolderRows);
    connect(m_localFolders, &QAbstractItemModel::rowsRemoved, this,
            &LocalLibraryContainer::rebuildFolderRows);
    // 我的歌单变化 → 歌单列表重建
    connect(m_myFolders, &QAbstractItemModel::modelReset, this,
            [this] { refreshHome(); rebuildPlaylistRows(); });
    connect(m_myFolders, &QAbstractItemModel::rowsInserted, this,
            [this] { refreshHome(); rebuildPlaylistRows(); });
    connect(m_myFolders, &QAbstractItemModel::rowsRemoved, this,
            [this] { refreshHome(); rebuildPlaylistRows(); });
    connect(m_myFolders, &QAbstractItemModel::dataChanged, this,
            [this] { refreshHome(); rebuildPlaylistRows(); });
    connect(m_songs, &SongModel::songsAdded, this, &LocalLibraryContainer::loadPlaylistPreviews);
    connect(m_songs, &QAbstractItemModel::modelReset, this, [this] {
        if (m_songs->folderId() >= 0)
            loadPlaylistPreviews();
    });
    // 回收站删除进度（成员 QPointer：finish 即焚后不再重建）
    connect(m_agg, &LibraryAggregator::deleteProgress, this,
            [this](int processed, int total) {
                if (auto *d = openTrashProgress())
                    d->setProgress(processed, total);
            });
    connect(m_agg, &LibraryAggregator::deleteFinished, this,
            [this](int removed, int failedCount) {
                if (m_trashProgress) {
                    m_trashProgress->finish(removed, failedCount);
                    m_trashProgress.clear();
                }
            });
    // 歌单详情：SQL 搜索完成 → 切搜索结果模型
    connect(m_songs, &SongModel::searchFinished, this, [this](int) {
        m_playlistSearching = m_songs->searchActive();
        m_playlistDetailTable->setModel(m_playlistSearching
            ? static_cast<QAbstractItemModel *>(m_songs->searchResults())
            : static_cast<QAbstractItemModel *>(m_songs));
    });

    refreshHome();
    rebuildFolderRows();
    rebuildPlaylistRows();
}

void LocalLibraryContainer::buildPages()
{
    m_stack->addWidget(buildHomePage());        // 0 首页
    m_stack->addWidget(buildSongsPage());       // 1 歌曲
    m_stack->addWidget(buildGridPage(false));   // 2 专辑
    m_stack->addWidget(buildGridPage(true));    // 3 歌手
    m_stack->addWidget(buildLikedPage());       // 4 我喜欢的
    m_stack->addWidget(buildPlaylistsPage());   // 5 我的歌单
    m_groupDetailPage = buildGroupDetailPage(); // 6 专辑/歌手/最近播放详情
    m_playlistDetailPage = buildPlaylistDetailPage(); // 7 歌单详情
    m_stack->addWidget(m_groupDetailPage);
    m_stack->addWidget(m_playlistDetailPage);
    m_stack->addWidget(buildFoldersPage());     // 8 文件夹
}

// ─────────────────────────────── 首页 ───────────────────────────────

QWidget *LocalLibraryContainer::buildHomePage()
{
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(scroll);
    auto *body = new QWidget(scroll);
    auto *layout = new QVBoxLayout(body);
    // 留白在滚动内容内，阴影可以画到卡片两侧。
    layout->setContentsMargins(QWPage::kContent);
    layout->setSpacing(18);
    m_homeTitle = new QWElidedLabel(body);
    QWPage::setTitleStyle(m_homeTitle);
    m_homeTitle->installEventFilter(this);
    auto *heading = new QVBoxLayout;
    heading->setContentsMargins(QWPage::kHeaderInner);
    heading->addWidget(m_homeTitle);
    layout->addLayout(heading);

    m_homeHero = new DailyFeatureCard(body);
    m_homeHero->setLocalMode(true);
    m_homeHero->setSectionTitle(QStringLiteral("最近播放"));
    layout->addWidget(m_homeHero);
    connect(m_homeHero, &DailyFeatureCard::playAllRequested, this, [this] {
        if (m_recentlyPlayed.isEmpty())
            return;
        // 与音源首页一致：保留原队列，首曲即使已在队列中也从它开始。
        auto *pb = Playback::create(nullptr, nullptr);
        const QString first = m_recentlyPlayed.first().toMap().value("path").toString();
        pb->queue()->appendBatch(m_recentlyPlayed);
        const int start = pb->queue()->indexOfPath(first, MediaIdentity::Local);
        if (start >= 0)
            pb->playIndex(start);
    });
    connect(m_homeHero, &DailyFeatureCard::songRequested, this, [this](int i) {
        if (i < 0 || i >= m_recentlyPlayed.size())
            return;
        const auto row = m_recentlyPlayed.at(i).toMap();
        playLocal(row.value("path").toString(), row.value("title").toString(),
                  row.value("artist").toString());
    });
    connect(m_homeHero, &QAbstractButton::clicked, this, [this] {
        openDetail("recent", "recent", tr("最近播放"));
    });
    connect(m_homeHero, &DailyFeatureCard::artistSearchRequested, this,
            [this](const QString &name) { openGroupDetail("artist", name); });

    m_homeChips = new QHBoxLayout;
    m_homeChips->setSpacing(8);
    const QStringList labels = { tr("歌曲"), tr("专辑"), tr("歌手"), tr("我喜欢的"), tr("歌单") };
    for (int i = 0; i < labels.size(); ++i) {
        auto *chip = new QWChipButton(labels.at(i), body);
        chip->setBaseBackground(QWTheme::Role::ChipBg);
        chip->setObjectName(QStringLiteral("localHomeView%1").arg(i + 1));
        chip->setProperty("statLabel", labels.at(i));
        connect(chip, &QAbstractButton::clicked, this,
                [this, view = i + 1] { emit homeViewRequested(view); });
        m_homeChips->addWidget(chip);
    }
    m_homeChips->addStretch();
    layout->addLayout(m_homeChips);

    m_homeEmpty = new QWEmptyState(body);
    m_homeEmpty->setup("music", tr("还没有本地歌曲"),
                       tr("在文件夹页添加音乐所在的文件夹，扫描后即可在这里浏览。"),
                       tr("管理文件夹"));
    connect(m_homeEmpty, &QWEmptyState::actionClicked, this,
            [this] { emit homeViewRequested(8); });
    layout->addWidget(m_homeEmpty, 1);

    m_homeAlbums = new LocalHomeCards(tr("专辑"), true, body);
    m_homeAlbums->activate = [this](int i) {
        const QString name = m_agg->albumsModel()->index(i).data(GroupListModel::NameRole).toString();
        openGroupDetail(QStringLiteral("album"), name);
    };
    connect(m_homeAlbums->heading, &SectionTitle::moreClicked, this,
            [this] { emit homeViewRequested(2); });
    layout->addWidget(m_homeAlbums);

    m_homePlaylists = new LocalHomeCards(tr("歌单"), false, body);
    m_homePlaylists->activate = [this](int i) {
        const auto idx = m_myFolders->index(i);
        openPlaylistDetail(idx.data(FolderModel::IdRole).toInt(),
                           idx.data(FolderModel::NameRole).toString());
    };
    layout->addWidget(m_homePlaylists);

    m_addedSection = new QWidget(body);
    auto *added = new QVBoxLayout(m_addedSection);
    added->setContentsMargins(0, 6, 0, 12);
    added->setSpacing(8);
    auto *caption = new SectionTitle(tr("歌曲"), true, m_addedSection);
    connect(caption, &SectionTitle::moreClicked, this, [this] { emit homeViewRequested(1); });
    added->addWidget(caption);
    m_addedTable = new TrackTableWidget(m_addedSection);
    m_addedTable->setModel(m_addedModel);
    m_addedTable->setSortable(false);
    connect(m_addedTable, &TrackTableWidget::playRequested, this,
            [this](const TrackRow &r) { playLocal(r.path, r.displayTitle(), r.artist); });
    connect(m_addedTable, &TrackTableWidget::starClicked, this,
            [this](const TrackRow &r) { favoriteRow(TrackRowToMap(r)); });
    connect(m_addedTable, &TrackTableWidget::enqueueClicked, this,
            [this](const TrackRow &r) { enqueueLocal(r.path, r.displayTitle(), r.artist); });
    connect(m_addedTable, &TrackTableWidget::folderClicked, this,
            [this](const TrackRow &r) { openSongFolder(r.path); });
    connect(m_addedTable, &TrackTableWidget::contextRequested, this,
            [this](const TrackRow &r, const QPoint &gp) {
                showRowMenu(TrackRowToMap(r), QStringLiteral("home"), gp);
            });
    added->addWidget(m_addedTable);
    layout->addWidget(m_addedSection);
    layout->addStretch();
    scroll->setWidget(body);
    return scroll;
}

QWidget *LocalLibraryContainer::buildFoldersPage()
{
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(scroll);
    auto *page = new QWidget(scroll);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(QWPage::kContent);
    layout->setSpacing(12);
    layout->addWidget(makePageHeaderImpl(QStringLiteral("folder"), tr("音乐文件夹"),
                                         &m_foldersSubtitle, page));
    auto *actions = new QHBoxLayout;
    actions->setSpacing(8);
    auto *add = QWButton::primary(tr("添加音乐文件夹"), page);
    add->setIconSize({18, 18});
    add->setIcon(QWIcon::glyphIcon(QStringLiteral("folder-plus"), Qt::white, 18));
    connect(add, &QPushButton::clicked, this, &LocalLibraryContainer::addFolderFromDialog);
    m_rescan = QWButton::ghost(tr("重新扫描"), page);
    bindGlyphButtonIcon(m_rescan, QStringLiteral("rotate-cw"), QWTheme::Role::Ink, 18);
    m_rescan->setToolTip(tr("重新扫描全部已登记文件夹"));
    connect(m_rescan, &QPushButton::clicked, this, [this] {
        m_agg->rescanAll();
        QWTip::show(tr("已开始重新扫描本地文件夹"), 1);
    });
    actions->addWidget(add);
    actions->addWidget(m_rescan);
    actions->addStretch();
    layout->addLayout(actions);

    m_folderRowsLayout = new QVBoxLayout;
    m_folderRowsLayout->setSpacing(6);
    layout->addLayout(m_folderRowsLayout);
    layout->addStretch();
    scroll->setWidget(page);
    return scroll;
}

// ───────────────────────── 歌曲 / 专辑 / 歌手 / 我喜欢的 / 歌单 ─────────────────────────

QWidget *LocalLibraryContainer::buildSongsPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    layout->addWidget(makePageHeader(QStringLiteral("music"), QStringLiteral("歌曲"),
                                     &m_songsSubtitle, page));
    m_songsTable = makeLibraryTable(page, m_agg->allModel());
    auto *empty = new QWEmptyState(m_songsTable->view());
    empty->setup(QStringLiteral("music"), QStringLiteral("还没有本地歌曲"),
                 QStringLiteral("登记音乐文件夹后，扫描结果会平铺在这里。"));
    m_songsTable->setEmptyState(empty);
    layout->addWidget(m_songsTable, 1);
    return page;
}

TrackTableWidget *LocalLibraryContainer::makeLibraryTable(QWidget *parent, LocalLibraryModel *model)
{
    auto *table = new TrackTableWidget(parent);
    table->view()->setPageMargins();
    table->setModel(model);
    connect(table, &TrackTableWidget::playRequested, this,
            [this](const TrackRow &r) { playLocal(r.path, r.displayTitle(), r.artist); });
    connect(table, &TrackTableWidget::starClicked, this,
            [this](const TrackRow &r) { favoriteRow(TrackRowToMap(r)); });
    connect(table, &TrackTableWidget::enqueueClicked, this,
            [this](const TrackRow &r) { enqueueLocal(r.path, r.displayTitle(), r.artist); });
    connect(table, &TrackTableWidget::folderClicked, this,
            [this](const TrackRow &r) { openSongFolder(r.path); });
    connect(table, &TrackTableWidget::contextRequested, this,
            [this](const TrackRow &r, const QPoint &gp) {
                showRowMenu(TrackRowToMap(r), QStringLiteral("library"), gp);
            });
    return table;
}

QWidget *LocalLibraryContainer::buildGridPage(bool artist)
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    QLabel *subtitle = nullptr;
    layout->addWidget(makePageHeader(
        artist ? QStringLiteral("user") : QStringLiteral("disc"),
        artist ? QStringLiteral("歌手") : QStringLiteral("专辑"), &subtitle, page));
    auto *grid = new CardGridView(page);
    grid->setItemDelegate(makeGroupCardDelegate(artist));
    grid->setModel(artist ? m_agg->artistsModel() : m_agg->albumsModel());
    auto *empty = new QWEmptyState(grid->viewport());
    empty->setup(QStringLiteral("music"),
                 artist ? QStringLiteral("还没有歌手") : QStringLiteral("还没有专辑"),
                 QStringLiteral("扫描结果会按元数据聚合到这里；无标签文件归「未知」分组。"));
    grid->setEmptyState(empty);
    if (artist) {
        m_artistsSubtitle = subtitle;
        m_artistsGrid = grid;
    } else {
        m_albumsSubtitle = subtitle;
        m_albumsGrid = grid;
    }
    connect(grid, &CardGridView::cardActivated, this,
            [this](const QVariantMap &card) {
                openDetail(card.value(QStringLiteral("kind")).toString(),
                           card.value(QStringLiteral("name")).toString(),
                           card.value(QStringLiteral("name")).toString());
            });
    layout->addWidget(grid, 1);
    return page;
}

QWidget *LocalLibraryContainer::buildLikedPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    layout->addWidget(makePageHeader(QStringLiteral("heart"),
                                     QStringLiteral("我喜欢的音乐"), &m_likedSubtitle,
                                     page));
    m_likedTable = new TrackTableWidget(page);
    m_likedTable->view()->setPageMargins();
    m_likedTable->setSortable(false);
    m_likedTable->setModel(m_agg->likedModel());
    auto *empty = new QWEmptyState(m_likedTable->view());
    empty->setup(QStringLiteral("heart"), tr("还没有喜欢的本地曲目"),
                 tr("点击本地歌曲旁的爱心，即可添加到这里。"));
    m_likedTable->setEmptyState(empty);
    connect(m_likedTable, &TrackTableWidget::playRequested, this,
            [this](const TrackRow &r) { playLocal(r.path, r.displayTitle(), r.artist); });
    connect(m_likedTable, &TrackTableWidget::starClicked, this,
            [this](const TrackRow &r) { favoriteRow(TrackRowToMap(r)); });
    connect(m_likedTable, &TrackTableWidget::enqueueClicked, this,
            [this](const TrackRow &r) { enqueueLocal(r.path, r.displayTitle(), r.artist); });
    connect(m_likedTable, &TrackTableWidget::folderClicked, this,
            [this](const TrackRow &r) { openSongFolder(r.path); });
    connect(m_likedTable, &TrackTableWidget::contextRequested, this,
            [this](const TrackRow &r, const QPoint &gp) {
                showRowMenu(TrackRowToMap(r), QStringLiteral("liked"), gp);
            });
    layout->addWidget(m_likedTable, 1);
    return page;
}

QWidget *LocalLibraryContainer::buildPlaylistsPage()
{
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(scroll);
    auto *page = new QWidget(scroll);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(QWPage::kContent);
    layout->setSpacing(8);
    // 此页的页头在滚动内容内，已含左右留白。
    layout->addWidget(makePageHeaderImpl(QStringLiteral("list-music"),
                                     QStringLiteral("我的歌单"), &m_playlistsSubtitle,
                                     page));
    auto *newBtn = QWButton::primary(QStringLiteral("新建歌单"), page);
    newBtn->setIconSize({18, 18});
    newBtn->setIcon(QWIcon::glyphIcon(QStringLiteral("list-plus"), Qt::white, 18));
    connect(newBtn, &QPushButton::clicked, this, [this] {
        LocalDialogs::inputText(QStringLiteral("新建歌单"),
                                QStringLiteral("为歌单设定一个名称："), QString(),
                                [this](bool ok, const QString &text) {
                                    if (!ok || text.trimmed().isEmpty()) {
                                        if (ok)
                                            QWTip::show(QStringLiteral("请输入名称"), 0);
                                        return;
                                    }
                                    m_myFolders->createFolder(text.trimmed(), "my", {},
                                        [name = text.trimmed()](int) {
                                            QWTip::show(tr("已新建歌单「%1」").arg(name), 1);
                                        });
                                });
    });
    layout->addWidget(newBtn, 0, Qt::AlignLeft);

    m_playlistsEmpty = new QWidget(page);
    {
        auto *l = new QVBoxLayout(m_playlistsEmpty);
        l->setContentsMargins(0, 32, 0, 0);
        l->setSpacing(10);
        auto *hint = new QLabel(QStringLiteral("还没有歌单，点「新建歌单」创建一个。"),
                                m_playlistsEmpty);
        hint->setAlignment(Qt::AlignCenter);
        bindThemedStyle(hint, QWTheme::Role::Ink2,
                        QStringLiteral("color: %1;"));
        l->addWidget(hint);
    }
    layout->addWidget(m_playlistsEmpty);

    auto *rowsHost = new QWidget(page);
    m_playlistRowsLayout = new QVBoxLayout(rowsHost);
    m_playlistRowsLayout->setContentsMargins(0, 0, 0, 0);
    m_playlistRowsLayout->setSpacing(6);
    layout->addWidget(rowsHost);
    layout->addStretch(1);
    scroll->setWidget(page);
    return scroll;
}

QWidget *LocalLibraryContainer::buildGroupDetailPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *header = makePageHeader(QStringLiteral("disc"), QString(),
                                  &m_groupDetailSubtitle, page);
    m_groupDetailIcon = header->findChild<QWIconWidget *>();
    {
        auto *hLayout = qobject_cast<QHBoxLayout *>(header->layout());
        QWidget *colWidget = hLayout && hLayout->count() > 1
            ? hLayout->itemAt(1)->widget() : nullptr;
        auto *col = colWidget
            ? qobject_cast<QVBoxLayout *>(colWidget->layout()) : nullptr;
        if (col && col->count() > 0 && col->itemAt(0)->widget())
            m_groupDetailTitle = qobject_cast<QLabel *>(col->itemAt(0)->widget());
        // 播放全部 / 入列
        auto *playAll = QWButton::primary(QStringLiteral("播放全部"), page);
        playAll->setFixedHeight(QWPage::kMultiLineTitleActionHeight);
        playAll->setIconSize({16, 16});
        playAll->setIcon(QWIcon::glyphIcon(QStringLiteral("circle-play"), Qt::white, 16));
        connect(playAll, &QPushButton::clicked, this,
                [this] { playRows(TrackRowsToMaps(m_detailRows), true); });
        auto *enqueueAll = QWButton::ghost(QStringLiteral("加入列表"), page);
        enqueueAll->setFixedHeight(QWPage::kMultiLineTitleActionHeight);
        bindGlyphButtonIcon(enqueueAll, QStringLiteral("list-plus"), QWTheme::Role::Ink, 16);
        connect(enqueueAll, &QPushButton::clicked, this,
                [this] { playRows(TrackRowsToMaps(m_detailRows), false); });
        hLayout->addWidget(playAll);
        hLayout->addWidget(enqueueAll);
    }
    layout->addWidget(header);
    m_groupDetailTable = new TrackTableWidget(page);
    m_groupDetailTable->view()->setPageMargins();
    m_groupDetailTable->setModel(m_detailModel);
    connect(m_groupDetailTable, &TrackTableWidget::playRequested, this,
            [this](const TrackRow &r) { playLocal(r.path, r.displayTitle(), r.artist); });
    connect(m_groupDetailTable, &TrackTableWidget::starClicked, this,
            [this](const TrackRow &r) { favoriteRow(TrackRowToMap(r)); });
    connect(m_groupDetailTable, &TrackTableWidget::enqueueClicked, this,
            [this](const TrackRow &r) { enqueueLocal(r.path, r.displayTitle(), r.artist); });
    connect(m_groupDetailTable, &TrackTableWidget::folderClicked, this,
            [this](const TrackRow &r) { openSongFolder(r.path); });
    connect(m_groupDetailTable, &TrackTableWidget::contextRequested, this,
            [this](const TrackRow &r, const QPoint &gp) {
                showRowMenu(TrackRowToMap(r), QStringLiteral("library"), gp);
            });
    layout->addWidget(m_groupDetailTable, 1);
    return page;
}

QWidget *LocalLibraryContainer::buildPlaylistDetailPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *header = makePageHeader(QStringLiteral("list-music"), QString(),
                                  &m_playlistDetailSubtitle, page);
    {
        auto *hLayout = qobject_cast<QHBoxLayout *>(header->layout());
        QWidget *colWidget = hLayout && hLayout->count() > 1
            ? hLayout->itemAt(1)->widget() : nullptr;
        auto *col = colWidget
            ? qobject_cast<QVBoxLayout *>(colWidget->layout()) : nullptr;
        if (col && col->count() > 0 && col->itemAt(0)->widget())
            m_playlistDetailTitle = qobject_cast<QLabel *>(col->itemAt(0)->widget());
        auto *playAll = QWButton::primary(QStringLiteral("播放全部"), page);
        playAll->setFixedHeight(QWPage::kMultiLineTitleActionHeight);
        playAll->setIconSize({16, 16});
        playAll->setIcon(QWIcon::glyphIcon(QStringLiteral("circle-play"), Qt::white, 16));
        connect(playAll, &QPushButton::clicked, this, [this] {
            const int total = m_songs->rowCount();
            QVector<QVariantMap> rows;
            for (int i = 0; i < total; ++i) {
                const QVariantMap song = m_songs->get(i);
                if (!song.value(QStringLiteral("path")).toString().isEmpty())
                    rows.append(song);
            }
            playRows(rows, true);
        });
        m_importBtn = QWButton::ghost(QStringLiteral("导入歌曲"), page);
        m_importBtn->setFixedHeight(QWPage::kMultiLineTitleActionHeight);
        bindGlyphButtonIcon(m_importBtn, QStringLiteral("file-plus"), QWTheme::Role::Ink, 16);
        m_importBtn->setToolTip(QStringLiteral("选择音频文件加入当前歌单"));
        connect(m_importBtn, &QPushButton::clicked, this, [this] {
            const QStringList files = QFileDialog::getOpenFileNames(
                this, QStringLiteral("选择音乐文件"), QString(),
                QStringLiteral("音频文件 (*.mp3 *.wav *.aac *.flac *.ogg *.wma "
                               "*.m4a)"));
            if (files.isEmpty())
                return;
            QVariantList importList;
            for (const QString &filePath : files) {
                const QString fileName = QFileInfo(filePath).fileName();
                importList.append(QVariantMap {
                    { "name", fileName },
                    { "path", filePath },
                    { "artist", QString() },
                });
            }
            m_songs->addSongs(m_detailKey.toInt(), importList);
        });
        hLayout->addWidget(playAll);
        hLayout->addWidget(m_importBtn);
    }
    layout->addWidget(header);
    m_playlistDetailTable = new TrackTableWidget(page);
    m_playlistDetailTable->view()->setPageMargins();
    m_playlistDetailTable->setModel(m_songs);
    m_playlistDetailTable->setSortable(false);
    m_playlistSongsEmpty = new QWEmptyState(m_playlistDetailTable->view());
    m_playlistSongsEmpty->setup(QStringLiteral("list-music"),
                                QStringLiteral("歌单还是空的"),
                                QStringLiteral("点「导入歌曲」选择音频文件加入歌单。"));
    m_playlistDetailTable->setEmptyState(m_playlistSongsEmpty);
    const auto rowOf = [this](const TrackRow &r) {
        // 歌单行补 songId（右键「从歌单移除」需要）
        QVariantMap row = TrackRowToMap(r);
        for (int i = 0; i < m_songs->rowCount(); ++i) {
            const QVariantMap song = m_songs->get(i);
            if (song.value(QStringLiteral("path")).toString() == r.path) {
                row.insert(QStringLiteral("songId"),
                           song.value(QStringLiteral("songId")));
                break;
            }
        }
        return row;
    };
    connect(m_playlistDetailTable, &TrackTableWidget::playRequested, this,
            [this, rowOf](const TrackRow &r) {
                playLocal(r.path, r.displayTitle(), r.artist);
            });
    connect(m_playlistDetailTable, &TrackTableWidget::starClicked, this,
            [this, rowOf](const TrackRow &r) { favoriteRow(rowOf(r)); });
    connect(m_playlistDetailTable, &TrackTableWidget::enqueueClicked, this,
            [this](const TrackRow &r) {
                enqueueLocal(r.path, r.displayTitle(), r.artist);
            });
    connect(m_playlistDetailTable, &TrackTableWidget::folderClicked, this,
            [this](const TrackRow &r) { openSongFolder(r.path); });
    connect(m_playlistDetailTable, &TrackTableWidget::contextRequested, this,
            [this, rowOf](const TrackRow &r, const QPoint &gp) {
                showRowMenu(rowOf(r), QStringLiteral("playlist"), gp);
            });
    layout->addWidget(m_playlistDetailTable, 1);
    return page;
}

// ─────────────────────────── 首页动态块 ───────────────────────────

void LocalLibraryContainer::refreshHomeStats()
{
    m_likedSubtitle->setText(tr("%1 首本地曲目").arg(m_agg->likedCount()));
    m_homeEmpty->setVisible(!m_agg->totalCount() && !m_myFolders->rowCount() && !m_agg->likedCount());
    const int counts[] = { m_agg->totalCount(), m_agg->albumCount(), m_agg->artistCount(),
                           m_agg->likedCount(), m_myFolders->rowCount() };
    for (int i = 0; i < int(std::size(counts)); ++i) {
        auto *chip = static_cast<QWChipButton *>(m_homeChips->itemAt(i)->widget());
        chip->setText(QStringLiteral("%1 %2").arg(counts[i])
                          .arg(chip->property("statLabel").toString()));
    }
}

void LocalLibraryContainer::refreshHome()
{
    refreshHomeStats();
    auto *albums = m_agg->albumsModel();
    m_homeAlbums->populate(qMin(albums->rowCount(), LibraryAggregator::kHomeRows),
                           [albums](CoverCard *card, int i) {
        const auto idx = albums->index(i);
        card->setData(idx.data(GroupListModel::CoverRole).toString(),
                      idx.data(GroupListModel::NameRole).toString(),
                      idx.data(GroupListModel::ArtistRole).toString(), "disc", false);
    });
    refreshHomePlaylists();
    refreshRecentlyPlayed();
}

void LocalLibraryContainer::loadPlaylistPreviews()
{
    const auto generation = ++m_previewGeneration;
    if (!m_myFolders->rowCount()) {
        m_playlistPreviews.clear();
        return;
    }
    // 一次读出每个歌单的总数和第一张封面。曲库导入的歌曲可能还没写入
    // tag_cover，保留首曲路径，待扫描完成后可从聚合器补齐。
    QPointer<LocalLibraryContainer> self(this);
    DbService::instance()->submit([self, generation](QSqlDatabase &db) {
        QSqlQuery query(db);
        if (!query.exec(QStringLiteral(
                "SELECT s.folder_id, p.total, s.path, s.tag_cover FROM songs s "
                "JOIN (SELECT COUNT(*) AS total, "
                "COALESCE(MIN(CASE WHEN tag_cover <> '' THEN id END), MIN(id)) AS first_id "
                "FROM songs GROUP BY folder_id) p ON s.id = p.first_id")))
            return;
        QHash<int, PlaylistPreview> previews;
        while (query.next()) {
            previews.insert(query.value(0).toInt(), { query.value(1).toInt(),
                query.value(2).toString(), query.value(3).toString() });
        }
        DbService::post(self, [self, generation, previews] {
            if (!self || self->m_previewGeneration != generation)
                return;
            self->m_playlistPreviews = previews;
            self->refreshHomePlaylists();
        });
    });
}

void LocalLibraryContainer::refreshHomePlaylists()
{
    m_homePlaylists->populate(m_myFolders->rowCount(), [this](CoverCard *card, int i) {
        const auto idx = m_myFolders->index(i);
        const auto preview = m_playlistPreviews.value(idx.data(FolderModel::IdRole).toInt());
        QString cover = preview.cover;
        if (cover.isEmpty() && !preview.path.isEmpty()) {
            const auto id = LocalFavoritesStore::instance()->trackIdForPath(preview.path);
            cover = m_agg->libraryRowByTrackId(id).value("cover").toString();
        }
        const auto count = tr("%1 首").arg(preview.count);
        card->setData(cover, idx.data(FolderModel::NameRole).toString(), count, "list-music", false);
        card->setAccessibleDescription(count);
    });
    emit statsChanged();
}

void LocalLibraryContainer::refreshRecentlyPlayed()
{
    const auto *history = Playback::create(nullptr, nullptr)->history();
    QVariantList songs;
    for (const auto &track : m_agg->recentlyPlayed(history, LibraryAggregator::kHomeRows)) {
        auto row = TrackRowToMap(track);
        row.insert("title", track.displayTitle());
        row.insert("name", track.displayTitle());
        row.insert("hash", track.path);
        row.insert("source", MediaIdentity::Local);
        if (!track.artist.trimmed().isEmpty()) {
            QVariantList artists;
            for (const auto &name : track.artistNames())
                artists.append(QVariantMap{{"name", name}});
            row.insert("artists", artists);
        }
        songs.append(row);
    }
    if (m_recentlyPlayed != songs) {
        m_recentlyPlayed = songs;
        m_homeHero->setSongs(songs);
    }
    const bool hasRecent = !songs.isEmpty();
    // 配合主布局 18px 的间距，为阴影留出 36px。
    m_homeChips->setContentsMargins(0, hasRecent ? 18 : 0, 0, 0);
    m_homeHero->setVisible(hasRecent);
    m_addedSection->setVisible(!hasRecent && m_agg->totalCount());
    if (!hasRecent) {
        m_addedModel->setRows(m_agg->recentTracks());
        m_addedTable->setFixedHeight(m_addedModel->rowCount() * TrackTableView::kRowHeight);
    }
}

void LocalLibraryContainer::rebuildFolderRows()
{
    while (QLayoutItem *item = m_folderRowsLayout->takeAt(0)) {
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    const int n = m_localFolders->rowCount();
    m_foldersSubtitle->setText(n ? tr("%1 个文件夹").arg(n) : tr("添加音乐所在的文件夹以开始扫描"));
    m_rescan->setEnabled(n > 0);
    for (int i = 0; i < n; ++i) {
        const QModelIndex idx = m_localFolders->index(i, 0);
        const QString name = m_localFolders->data(idx, FolderModel::NameRole).toString();
        const int folderId = m_localFolders->data(idx, FolderModel::IdRole).toInt();
        QString path = m_localFolders->data(idx, FolderModel::PathRole).toString();
        if (path.startsWith(QLatin1String("file://")))
            path = QUrl(path).toLocalFile();

        auto *row = new QWidget(m_folderRowsLayout->parentWidget());
        row->setFixedHeight(52);
        bindStyleFn(row, [] {
            return QStringLiteral(
                "QWidget#libFolderRow { border-radius: 10px; }"
                "QWidget#libFolderRow:hover { background: %1; }")
                .arg(QWTheme::instance()->colorName(QWTheme::Role::Hover));
        });
        row->setObjectName(QStringLiteral("libFolderRow"));
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(8, 0, 12, 0);
        rowLayout->setSpacing(10);
        auto *iconBox = new QWIconWidget(QStringLiteral("folder"), row);
        iconBox->setFixedSize(36, 36);
        iconBox->setIconSize(18);
        iconBox->setRole(QWTheme::Role::Ink);
        iconBox->setBadge(QWTheme::Role::ChipBg, 8);
        auto *nameLabel = new QWElidedLabel(name, row);
        bindThemedStyle(nameLabel, QWTheme::Role::Ink,
                        QStringLiteral("color: %1; font-size: 13px; font-weight: 600;"));
        auto *pathLabel = new QWElidedLabel(path, row);
        pathLabel->setElideMode(Qt::ElideMiddle);
        bindThemedStyle(pathLabel, QWTheme::Role::Ink2,
                        QStringLiteral("color: %1; font-size: 12px;"));
        rowLayout->addWidget(iconBox);
        rowLayout->addWidget(nameLabel, 1);
        rowLayout->addWidget(pathLabel, 2);
        auto *openBtn = QWButton::icon(QStringLiteral("chevron-right"),
                                       QStringLiteral("打开文件夹位置"), row);
        connect(openBtn, &QPushButton::clicked, row, [path] {
            if (!path.isEmpty())
                MusicApiService::instance()->revealInFileManager(path);
        });
        auto *removeBtn = QWButton::icon(QStringLiteral("folder-minus"),
                                         QStringLiteral("移除该文件夹（不删除磁盘文件）"),
                                         row);
        connect(removeBtn, &QPushButton::clicked, row, [this, folderId, name] {
            QWDialog::confirm(QStringLiteral("移除文件夹"),
                QStringLiteral("将把「%1」移出本地库（不删除磁盘文件），是否移除？")
                    .arg(name), [this, folderId] {
                    m_localFolders->deleteFolder(folderId);
                    QWTip::show(QStringLiteral("已移除本地文件夹"), 1);
                }, QStringLiteral("移除"), true);
        });
        rowLayout->addWidget(openBtn);
        rowLayout->addWidget(removeBtn);
        m_folderRowsLayout->addWidget(row);
    }
}

void LocalLibraryContainer::addFolderFromDialog()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择音乐的文件夹"), QString());
    if (dir.isEmpty())
        return;
    m_localFolders->addFolder(QFileInfo(dir).fileName(),
                              QStringLiteral("local"),
                              QUrl::fromLocalFile(dir).toString());
    QWTip::show(QStringLiteral("已定位本地文件夹"), 1);
}

void LocalLibraryContainer::rebuildPlaylistRows()
{
    loadPlaylistPreviews();
    while (QLayoutItem *item = m_playlistRowsLayout->takeAt(0)) {
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    const int n = m_myFolders->rowCount();
    m_playlistsEmpty->setVisible(n == 0);
    for (int i = 0; i < n; ++i) {
        const QModelIndex idx = m_myFolders->index(i, 0);
        const QString name = m_myFolders->data(idx, FolderModel::NameRole).toString();
        const int folderId = m_myFolders->data(idx, FolderModel::IdRole).toInt();
        const QDateTime createdAt =
            m_myFolders->data(idx, FolderModel::CreatedAtRole).toDateTime();

        auto *row = new QWidget(m_playlistRowsLayout->parentWidget());
        row->setFixedHeight(52);
        row->setCursor(Qt::PointingHandCursor);
        bindStyleFn(row, [] {
            return QStringLiteral(
                "QWidget#libPlaylistRow { border-radius: 10px; }"
                "QWidget#libPlaylistRow:hover { background: %1; }")
                .arg(QWTheme::instance()->colorName(QWTheme::Role::Hover));
        });
        row->setObjectName(QStringLiteral("libPlaylistRow"));
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(8, 0, 12, 0);
        rowLayout->setSpacing(10);
        auto *iconBox = new QWIconWidget(QStringLiteral("list-music"), row);
        iconBox->setFixedSize(36, 36);
        iconBox->setIconSize(18);
        iconBox->setRole(QWTheme::Role::Ink);
        iconBox->setBadge(QWTheme::Role::ChipBg, 8);
        auto *nameLabel = new QWElidedLabel(name, row);
        bindThemedStyle(nameLabel, QWTheme::Role::Ink,
                        QStringLiteral("color: %1; font-size: 13px; font-weight: 600;"));
        auto *metaLabel = new QLabel(
            createdAt.isValid()
                ? createdAt.toString(QStringLiteral("yyyy-MM-dd")) : QString(), row);
        bindThemedStyle(metaLabel, QWTheme::Role::Ink2,
                        QStringLiteral("color: %1; font-size: 12px;"));
        rowLayout->addWidget(iconBox);
        rowLayout->addWidget(nameLabel, 1);
        rowLayout->addWidget(metaLabel);
        auto *renameBtn = QWButton::icon(QStringLiteral("pencil"),
                                         QStringLiteral("重命名"), row);
        connect(renameBtn, &QPushButton::clicked, row, [this, folderId, name] {
            LocalDialogs::inputText(QStringLiteral("重命名歌单"),
                QStringLiteral("为歌单重新命名："), name,
                [this, folderId](bool ok, const QString &text) {
                    if (!ok || text.trimmed().isEmpty())
                        return;
                    m_myFolders->renameFolder(folderId, text.trimmed());
                    QWTip::show(QStringLiteral("已重命名歌单"), 1);
                });
        });
        auto *removeBtn = QWButton::icon(QStringLiteral("trash-2"),
                                         QStringLiteral("删除歌单"), row);
        connect(removeBtn, &QPushButton::clicked, row, [this, folderId, name] {
            QWDialog::confirm(QStringLiteral("删除歌单"),
                QStringLiteral("将删除歌单「%1」，是否继续？").arg(name),
                [this, folderId] {
                    m_myFolders->deleteFolder(folderId);
                    QWTip::show(QStringLiteral("已删除歌单"), 1);
                    if (m_detailKind == QLatin1String("playlist")
                        && m_detailKey.toInt() == folderId)
                        closeDetail();
                }, QStringLiteral("删除"), true);
        });
        rowLayout->addWidget(renameBtn);
        rowLayout->addWidget(removeBtn);
        row->installEventFilter(this);
        row->setProperty("playlistFolderId", folderId);
        row->setProperty("playlistName", name);
        m_playlistRowsLayout->addWidget(row);
    }
    if (m_playlistsSubtitle)
        m_playlistsSubtitle->setText(QStringLiteral("%1 个歌单").arg(n));
}

// ─────────────────────────── 详情导航 ───────────────────────────

void LocalLibraryContainer::openGroupDetail(const QString &kind, const QString &name)
{
    openDetail(kind, name, name);
}

void LocalLibraryContainer::openDetail(const QString &kind, const QString &key,
                                       const QString &name)
{
    if (m_detailKind == kind && m_detailKey == key)
        return;
    emit detailOpening();
    closeDetail();
    m_detailKind = kind;
    m_detailKey = key;
    m_detailName = name.isEmpty() ? key : name;
    rebuildDetailRows();
    m_groupDetailTitle->setText(m_detailName);
    m_groupDetailIcon->setIconName(kind == "recent" ? "list-music" : kind == "artist" ? "user" : "disc");
    m_stack->setCurrentIndex(6);
    emit detailChanged(true);
    emit viewChanged(6);
}

void LocalLibraryContainer::openPlaylistDetail(int folderId, const QString &name)
{
    if (m_detailKind == "playlist" && m_detailKey == QString::number(folderId))
        return;
    emit detailOpening();
    closeDetail();
    m_detailKind = QStringLiteral("playlist");
    m_detailKey = QString::number(folderId);
    m_detailName = name;
    m_playlistDetailTitle->setText(name);
    m_songs->setFolderId(folderId);
    m_playlistSearching = false;
    m_playlistDetailTable->setModel(m_songs);
    m_stack->setCurrentIndex(7);
    emit detailChanged(true);
    emit viewChanged(7);
}

void LocalLibraryContainer::restoreDetail(const QString &kind, const QString &key,
                                          const QString &name)
{
    if (kind == "album" || kind == "artist" || kind == "recent") {
        openDetail(kind, key, name);
    } else if (kind == "playlist") {
        // Song lists may be renamed or deleted between two history visits.
        for (int i = 0; i < m_myFolders->rowCount(); ++i) {
            const auto idx = m_myFolders->index(i, 0);
            if (idx.data(FolderModel::IdRole).toInt() == key.toInt()) {
                openPlaylistDetail(key.toInt(), idx.data(FolderModel::NameRole).toString());
                return;
            }
        }
    }
}

void LocalLibraryContainer::rebuildDetailRows()
{
    m_detailRows.clear();
    if (m_detailKind == "recent") {
        const auto *history = Playback::create(nullptr, nullptr)->history();
        m_detailRows = m_agg->recentlyPlayed(history);
    } else if (m_detailKind == "album" || m_detailKind == "artist") {
        const bool album = m_detailKind == "album";
        for (const TrackRow &row : m_agg->allModel()->rows()) {
            if (album ? row.groupAlbum() == m_detailKey
                      : row.artistNames().contains(m_detailKey, Qt::CaseInsensitive))
                m_detailRows.append(row);
        }
    }
    m_detailModel->setRows(m_detailRows);
    if (m_groupDetailSubtitle)
        m_groupDetailSubtitle->setText(QStringLiteral("%1 首")
            .arg(m_detailRows.size()));
}

void LocalLibraryContainer::closeDetail()
{
    if (m_detailKind.isEmpty())
        return;
    if (m_detailKind == QLatin1String("playlist")) {
        m_songs->clearSearch();
        m_playlistSearching = false;
        m_songs->setFolderId(-1);
    }
    m_detailKind.clear();
    m_detailKey.clear();
    m_detailName.clear();
    m_detailRows.clear();
    m_detailModel->sort(-1, Qt::AscendingOrder);
    m_detailModel->setRows({});
    m_playlistDetailTable->setModel(m_songs);
    m_stack->setCurrentIndex(m_currentView);
    emit detailChanged(false);
    emit viewChanged(m_stack->currentIndex());
}

bool LocalLibraryContainer::handleBack()
{
    if (!isDetailOpen())
        return false;
    closeDetail();
    return true;
}

int LocalLibraryContainer::currentView() const
{
    return m_currentView;
}

void LocalLibraryContainer::showView(int index)
{
    if (index < 0 || (index > 5 && index != FolderView && index != SearchView) || index >= m_stack->count())
        return;
    closeDetail();
    m_currentView = index;
    m_stack->setCurrentIndex(index);
    // QStackedLayout 隐藏页不接收几何（停在默认 100x30）：切到网格视图后
    // 主动重排（事件队列落定后视口已有真实尺寸）
    if (index == 2 && m_albumsGrid) {
        QMetaObject::invokeMethod(m_albumsGrid, &CardGridView::refreshLayout,
                                  Qt::QueuedConnection);
    } else if (index == 3 && m_artistsGrid) {
        QMetaObject::invokeMethod(m_artistsGrid, &CardGridView::refreshLayout,
                                  Qt::QueuedConnection);
    }
    emit viewChanged(index);
}

// ─────────────────────────── 播放/收藏/文件动作 ───────────────────────────

QString LocalLibraryContainer::coverForPath(const QString &path) const
{
    const auto id = LocalFavoritesStore::instance()->trackIdForPath(path);
    return m_agg->libraryRowByTrackId(id).value("cover").toString();
}

void LocalLibraryContainer::playLocal(const QString &path, const QString &title,
                                      const QString &artist)
{
    Playback::create(nullptr, nullptr)->playItem(title, path, artist, -1, coverForPath(path));
}

void LocalLibraryContainer::enqueueLocal(const QString &path, const QString &title,
                                         const QString &artist)
{
    const bool ok = Playback::create(nullptr, nullptr)->enqueue(title, path, artist, -1, coverForPath(path));
    QWTip::show(ok ? QStringLiteral("已加入播放列表") : QStringLiteral("已在播放列表中"),
                1);
}

void LocalLibraryContainer::playNextLocal(const QString &path, const QString &title,
                                          const QString &artist)
{
    Playback::create(nullptr, nullptr)->playNext(title, path, artist, -1, coverForPath(path));
    QWTip::show(QStringLiteral("已设为下一首播放"), 1);
}

void LocalLibraryContainer::playRows(const QVector<QVariantMap> &rows, bool play)
{
    if (rows.isEmpty()) {
        QWTip::show(QStringLiteral("没有可播放的歌曲"), 0);
        return;
    }
    QVariantList list;
    for (const QVariantMap &row : rows) {
        const QString name = row.value(QStringLiteral("title")).toString().isEmpty()
            ? row.value(QStringLiteral("fileName")).toString()
            : row.value(QStringLiteral("title")).toString();
        QString path = row.value(QStringLiteral("path")).toString();
        if (path.startsWith("file://", Qt::CaseInsensitive))
            path = QUrl(path).toLocalFile();
        if (name.isEmpty() || path.isEmpty())
            continue;
        list.append(QVariantMap {
            { "name", name },
            { "path", path },
            { "cover", row.value("cover") },
            { "artist", row.value(QStringLiteral("artist")).toString() },
            { "source", -1 },
        });
    }
    Playback *pb = Playback::create(nullptr, nullptr);
    const int added = list.isEmpty() ? 0 : pb->queue()->appendBatch(list);
    if (added == 0) {
        QWTip::show(play ? QStringLiteral("所选歌曲都已在播放列表中")
                         : QStringLiteral("列表中的歌曲都已在播放列表中"), 0);
        return;
    }
    QWTip::show(QStringLiteral("已加入播放列表 %1 首").arg(added), 1);
    if (play)
        pb->playIndex(pb->queue()->rowCount() - added);
}

void LocalLibraryContainer::favoriteRow(const QVariantMap &row)
{
    const QString path = row.value(QStringLiteral("path")).toString();
    if (path.isEmpty())
        return;
    const QVariantMap song = {
        { "sourceId", QStringLiteral("local") },
        { "trackId", LocalFavoritesStore::instance()->trackIdForPath(path) },
        { "path", path },
        { "title", row.value(QStringLiteral("title")).toString().isEmpty()
            ? row.value(QStringLiteral("fileName")).toString()
            : row.value(QStringLiteral("title")).toString() },
        { "artist", row.value(QStringLiteral("artist")).toString() },
        { "album", row.value(QStringLiteral("album")).toString() },
        { "duration", row.value(QStringLiteral("duration")).toLongLong() * 1000 },
        { "cover", row.value(QStringLiteral("cover")).toString() },
    };
    FavoritePickerDialog::pick(song);
}

void LocalLibraryContainer::openSongFolder(const QString &path)
{
    if (path.isEmpty()) {
        QWTip::show(QStringLiteral("无法定位所在文件夹"), 0);
        return;
    }
    MusicApiService::instance()->revealInFileManager(path);
}

void LocalLibraryContainer::showRowMenu(const QVariantMap &row, const QString &context,
                                        const QPoint &globalPos)
{
    QWContextMenu menu(this);
    QAction *actions[7] = { nullptr, nullptr, nullptr, nullptr, nullptr,
                            nullptr, nullptr };
    actions[0] = menu.addAction(QStringLiteral("立即播放"));
    actions[1] = menu.addAction(QStringLiteral("下一首播放"));
    actions[2] = menu.addAction(QStringLiteral("添加到播放列表"));
    auto *playlists = menu.addMenu(tr("添加到我的歌单"));
    const auto insertTrack = [this, row](int id) {
        const QString path = row.value("path").toString();
        QString title = row.value("title").toString();
        if (title.isEmpty())
            title = QFileInfo(path).fileName();
        m_songs->addSongs(id, {QVariantMap{{"name", title}, {"path", path},
                                           {"artist", row.value("artist")}}});
    };
    playlists->addAction(tr("新建歌单…"), this, [this, insertTrack] {
        LocalDialogs::inputText(tr("新建歌单"), tr("为歌单设定一个名称："), {},
            [this, insertTrack](bool ok, const QString &text) {
                if (!ok)
                    return;
                if (text.trimmed().isEmpty())
                    return QWTip::show(tr("请输入名称"), 0);
                m_myFolders->createFolder(text.trimmed(), "my", {}, insertTrack);
            });
    });
    for (int i = 0; i < m_myFolders->rowCount(); ++i) {
        const auto idx = m_myFolders->index(i, 0);
        const int id = idx.data(FolderModel::IdRole).toInt();
        if (context == "playlist" && id == m_detailKey.toInt())
            continue;
        if (playlists->actions().size() == 1)
            playlists->addSeparator();
        QString title = idx.data(FolderModel::NameRole).toString();
        playlists->addAction(title.replace('&', "&&"), this, [insertTrack, id] { insertTrack(id); });
    }
    const bool liked = LocalFavoritesStore::instance()->isLocalLiked(row.value("path").toString());
    menu.addAction(liked ? tr("从我喜欢的移除") : tr("添加到我喜欢的"), this,
                   [row] { toggleTrackLike(row); });
    actions[3] = menu.addAction(QStringLiteral("收藏到收藏夹"));
    if (context == QLatin1String("liked")) {
        actions[4] = menu.addAction(QStringLiteral("打开所在文件夹"));
    } else {
        actions[4] = menu.addAction(QStringLiteral("音频详情"));
        actions[5] = menu.addAction(QStringLiteral("编辑元数据"));
        actions[6] = menu.addAction(context == QLatin1String("playlist")
            ? QStringLiteral("从歌单移除") : QStringLiteral("移入回收站"));
    }
    QAction *picked = menu.exec(globalPos);
    if (!picked)
        return;
    for (int choice = 0; choice < 7; ++choice) {
        if (picked == actions[choice]) {
            trackMenuAction(choice, row, context);
            return;
        }
    }
}

void LocalLibraryContainer::trackMenuAction(int choice, const QVariantMap &row,
                                            const QString &context)
{
    if (row.isEmpty())
        return;
    const QString path = row.value(QStringLiteral("path")).toString();
    const QString title = row.value(QStringLiteral("title")).toString().isEmpty()
        ? row.value(QStringLiteral("fileName")).toString()
        : row.value(QStringLiteral("title")).toString();
    const QString artist = row.value(QStringLiteral("artist")).toString();
    switch (choice) {
    case 0:
        playLocal(path, title, artist);
        break;
    case 1:
        playNextLocal(path, title, artist);
        break;
    case 2:
        enqueueLocal(path, title, artist);
        break;
    case 3:
        // 通过选择器指定目标收藏夹。
        favoriteRow(row);
        break;
    case 4:
        // liked 上下文 4 号位是「打开所在文件夹」；其余上下文是音频详情
        if (context == QLatin1String("liked"))
            openSongFolder(path);
        else
            LocalDialogs::showAudioInfo(path);
        break;
    case 5:
        // context == playlist → saved 后走 Songs.rescanTags（source=0），否则全量重扫
        LocalDialogs::editMetadata(path, context == QLatin1String("playlist") ? 0 : 1,
            [self = QPointer(this)](const QString &filePath, int source) {
                if (!self) return;
                if (source == 0) self->m_songs->rescanTags(filePath);
                self->m_agg->rescanAll();
            });
        break;
    case 6:
        if (context == QLatin1String("playlist")) {
            m_songs->deleteSong(row.value(QStringLiteral("songId")).toInt());
            QWTip::show(QStringLiteral("已从歌单移除"), 1);
        } else {
            // 移入回收站交给扫描器工作线程，进度/结果弹窗直连聚合器信号
            deleteFromScanner(row);
        }
        break;
    default:
        break;
    }
}

void LocalLibraryContainer::deleteFromScanner(const QVariantMap &row)
{
    if (m_agg->deleteTrack(row.value(QStringLiteral("path")).toString())) {
        if (auto *d = LocalDialogs::TrashProgressDialog::openInstance())
            d->setProgress(0, 1);
        return;
    }
    QWTip::show(QStringLiteral("未找到「%1」所在的扫描目录")
                    .arg(row.value(QStringLiteral("fileName")).toString()), 0);
}

// 回到首页时刷新问候语和歌单；歌单行点击打开详情。
bool LocalLibraryContainer::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_homeTitle && event->type() == QEvent::Show) {
        const auto now = QDateTime::currentDateTime();
        m_homeTitle->setText(homeGreeting(now.time().hour()));
        m_homeHero->setDateText(now.date().toString(tr("今天 · M月d日")));
        m_homeHero->setDayText(now.date().toString(QStringLiteral("d")));
        loadPlaylistPreviews();
    }
    if (event->type() == QEvent::MouseButtonPress) {
        auto *row = qobject_cast<QWidget *>(watched);
        if (row && row->property("playlistFolderId").isValid()) {
            auto *mouseEvent = static_cast<QMouseEvent *>(event);
            if (mouseEvent->button() == Qt::LeftButton) {
                openPlaylistDetail(row->property("playlistFolderId").toInt(),
                                   row->property("playlistName").toString());
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void LocalLibraryContainer::playFirstFiltered()
{
    const QVector<TrackRow> rows = m_agg->allModel()->rows();
    if (rows.isEmpty())
        return;
    playLocal(rows.first().path, rows.first().displayTitle(), rows.first().artist);
}

LocalDialogs::TrashProgressDialog *LocalLibraryContainer::openTrashProgress()
{
    if (!m_trashProgress) {
        m_trashProgress = LocalDialogs::TrashProgressDialog::openInstance();
    }
    return m_trashProgress.data();
}

void LocalLibraryContainer::preparePlaylistFixture()
{
    if (m_playlistFixtureDone)
        return;
    const QVector<TrackRow> tracks = m_agg->allModel()->rows();
    if (tracks.size() < 3)
        return;
    m_playlistFixtureDone = true;
    QVariantList songs;
    for (const auto &row : tracks.first(3)) {
        songs.append(QVariantMap{{"name", row.displayTitle()}, {"path", row.path},
                                 {"artist", row.artist}});
    }
    m_myFolders->createFolder(QStringLiteral("司机测试歌单"), "my", {},
                            [this, songs](int id) { m_songs->addSongs(id, songs); });
}

void LocalLibraryContainer::openPlaylistFixtureDetail()
{
    const int n = m_myFolders->rowCount();
    for (int i = 0; i < n; ++i) {
        const QModelIndex idx = m_myFolders->index(i, 0);
        if (idx.data(FolderModel::NameRole).toString() == QStringLiteral("司机测试歌单")) {
            openPlaylistDetail(idx.data(FolderModel::IdRole).toInt(),
                               QStringLiteral("司机测试歌单"));
            return;
        }
    }
}

int LocalLibraryContainer::registeredFolderCount() const
{
    return m_localFolders->rowCount();
}

void LocalLibraryContainer::registerFolders(const QStringList &dirs)
{
    QSet<QString> existing;
    for (int i = 0; i < m_localFolders->rowCount(); ++i) {
        const QModelIndex idx = m_localFolders->index(i, 0);
        QString path = m_localFolders->data(idx, FolderModel::PathRole).toString();
        if (path.startsWith(QLatin1String("file://")))
            path = QUrl(path).toLocalFile();
        existing.insert(path);
    }
    for (const QString &dir : dirs) {
        const QString canonical = QDir(dir).absolutePath();
        if (canonical.isEmpty() || existing.contains(canonical))
            continue;
        m_localFolders->addFolder(QFileInfo(canonical).fileName(),
                                  QStringLiteral("local"),
                                  QUrl::fromLocalFile(canonical).toString());
        qInfo() << "[b3] fixture folder registered:" << canonical;
    }
}
