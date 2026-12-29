// SPDX-License-Identifier: Apache-2.0

#include "AccountPage.h"

#include "QWPage.h"
#include "Browse.h"
#include "CloudPlaylists.h"
#include "PageKit.h"
#include "RowText.h"
#include "SongListView.h"
#include "api/MygoConvert.h"
#include "api/OnlineListModel.h"
#include "api/SourceCatalog.h"
#include "widgets/controls/QWElidedLabel.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWEmptyState.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"

#include <QBoxLayout>
#include <QScrollArea>
#include <QComboBox>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QMenu>
#include <QPointer>
#include <QStyle>
#include <QStackedWidget>
#include <QTabBar>

// 歌单/歌手通用行（封面 + 标题 + 副题 + 右键菜单）——云端歌单 CRUD 的 UI 面。
class SimpleRowList final : public QWListView
{
    Q_OBJECT
public:
    enum Kind { Playlists, Artists };

    SimpleRowList(Kind kind, OnlineListModel *model, QWidget *parent = nullptr)
        : QWListView(parent)
        , m_kind(kind)
        , m_model(model)
    {
        setModel(model);
        setUniformItemSizes(true);
        setFrameShape(QFrame::NoFrame);
        setContextMenuPolicy(Qt::DefaultContextMenu);
    }

    QString playlistIdAt(int row) const
    {
        return m_model ? m_model->get(row).value(QStringLiteral("hash")).toString() : QString();
    }

signals:
    void rowRequested(int row);
    void rowMenu(int row, const QPoint &globalPos);

protected:
    void mouseDoubleClickEvent(QMouseEvent *e) override
    {
        const QModelIndex idx = indexAt(e->position().toPoint());
        if (idx.isValid())
            emit rowRequested(idx.row());
        QWListView::mouseDoubleClickEvent(e);
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::RightButton) {
            const QModelIndex idx = indexAt(e->position().toPoint());
            if (idx.isValid())
                emit rowMenu(idx.row(), e->globalPosition().toPoint());
            return;
        }
        QWListView::mousePressEvent(e);
    }

private:
    Kind m_kind;
    OnlineListModel *m_model = nullptr;
};

namespace {

// 歌单行委托：封面小图 + 标题 + 副题（CoverLoader 异步图，回包后刷视图）。
class SimpleRowDelegate final : public QAbstractItemDelegate
{
public:
    using QAbstractItemDelegate::QAbstractItemDelegate;

    static PageKit::RowText field(const QStyleOptionViewItem &opt, const QVariantMap &row, bool title)
    {
        QFont font = opt.font;
        font.setPixelSize(title ? 14 : 12);
        font.setWeight(title ? QFont::DemiBold : QFont::Normal);
        return {{opt.rect.x() + 68, opt.rect.y() + (title ? 10 : 34), opt.rect.width() - 84,
                 title ? 20 : 16}, font, row.value(title ? "title" : "subtitle").toString()};
    }

    bool helpEvent(QHelpEvent *event, QAbstractItemView *view, const QStyleOptionViewItem &opt,
                   const QModelIndex &idx) override
    {
        if (auto *model = qobject_cast<const OnlineListModel *>(idx.model())) {
            const auto row = model->get(idx.row());
            if (field(opt, row, true).help(event, view) || field(opt, row, false).help(event, view))
                return true;
        }
        return QAbstractItemDelegate::helpEvent(event, view, opt, idx);
    }

    void paint(QPainter *p, const QStyleOptionViewItem &opt,
               const QModelIndex &idx) const override
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        QWTheme *t = QWTheme::instance();
        const QRect rc = opt.rect;
        const auto *model = qobject_cast<const OnlineListModel *>(idx.model());
        const auto row = model ? model->get(idx.row()) : QVariantMap{};
        const bool hovered = opt.state & QStyle::State_MouseOver;
        if (hovered)
            p->fillRect(rc, t->color(QWTheme::Role::Hover));
        // 封面 48px
        const QRect coverRect(rc.x() + 8, rc.y() + 8, 48, 48);
        const QString coverUrl = row.value(QStringLiteral("cover")).toString();
        QPainterPath path;
        path.addRoundedRect(coverRect, 6, 6);
        const QPixmap pm = CoverLoader::instance()->forPaint(coverUrl, 96, opt.widget, idx);
        p->save();
        if (pm.isNull()) {
            p->fillPath(path, t->color(QWTheme::Role::Raised));
            QFont f = p->font();
            f.setFamily(QWIcon::fontFamily());
            f.setPixelSize(16);
            p->setFont(f);
            p->setPen(t->color(QWTheme::Role::Ink2));
            p->drawText(coverRect, Qt::AlignCenter, QWIcon::glyph(QStringLiteral("music")));
        } else {
            p->setClipPath(path);
            p->drawPixmap(coverRect, pm);
        }
        p->restore();
        field(opt, row, true).draw(p, t->color(QWTheme::Role::Ink));
        field(opt, row, false).draw(p, t->color(QWTheme::Role::Ink2));
        // 底部细线
        p->setPen(t->color(QWTheme::Role::Line));
        p->drawLine(rc.x(), rc.bottom(), rc.x() + rc.width(), rc.bottom());
        p->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return { 240, 64 };
    }
};

} // namespace

AccountPage::AccountPage(QWidget *parent)
    : CachedPage(parent)
{
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(12);

    buildHeader();

    connect(this, &CachedPage::refreshRequested, this, [this] { loadTabData(PageCache::Refresh); });
    connect(this, &CachedPage::contextChanged, this, [this] {
        clearTabs();
        QMetaObject::invokeMethod(this, [this] {
            if (isVisible())
                refreshHeader();
        }, Qt::QueuedConnection);
    });
    connect(SourceCatalog::instance(), &SourceCatalog::currentSourceIdChanged, this, [this] {
        m_sourceId = SourceCatalog::instance()->currentSourceId();
    });

    buildTabs();
    wireTabLists();
}

void AccountPage::buildHeader()
{
    auto *head = new QWidget(this);
    head->setObjectName(QStringLiteral("centralArea"));
    auto *hl = new QHBoxLayout(head);
    hl->setContentsMargins(QWPage::kHeader);
    hl->setSpacing(14);

    m_avatar = new QWCoverBox(head);
    m_avatar->setFixedSize(64, 64);
    m_avatar->setCircle(true);
    m_avatar->setSurfaceRole(QWTheme::Role::ChipBg);
    m_avatar->setPlaceholder(QStringLiteral("user"));
    m_avatar->setGlyphPixelSize(26);

    auto *info = new QVBoxLayout;
    info->setSpacing(4);
    auto *platformRow = new QWidget(head);
    auto *prl = new QHBoxLayout(platformRow);
    prl->setContentsMargins(0, 0, 0, 0);
    prl->setSpacing(10);
    m_platform = new QWComboBox(platformRow);
    m_platform->setFixedWidth(220);
    prl->addWidget(m_platform);
    prl->addStretch(1);

    m_nick = new QWElidedLabel(tr("未登录"), head);
    QWPage::setTitleStyle(m_nick);
    m_state = new QWElidedLabel(head);
    m_state->setObjectName(QStringLiteral("pageHint"));
    info->addWidget(m_nick);
    info->addWidget(m_state);
    info->addWidget(platformRow);
    info->addStretch(1);

    m_loginBtn = QWButton::primary(QStringLiteral("登录"), head);
    m_loginBtn->setIcon(QWIcon::iconPixmap(QStringLiteral("user"), Qt::white, 15));
    m_logoutBtn = QWButton::ghost(QStringLiteral("退出登录"), head);
    // 主题切换时重新生成按钮位图。
    {
        auto *b = m_logoutBtn;
        auto apply = [b] {
            b->setIcon(QWIcon::iconPixmap(
                QStringLiteral("x"), QWTheme::instance()->color(QWTheme::Role::Ink), 15));
        };
        apply();
        connect(QWTheme::instance(), &QWTheme::changed, b, apply);
    }
    m_loginBtn->setFixedHeight(QWPage::kMultiLineTitleActionHeight);
    m_logoutBtn->setFixedHeight(QWPage::kMultiLineTitleActionHeight);
    m_loginBtn->hide();
    m_logoutBtn->hide();
    hl->addWidget(m_avatar);
    hl->addLayout(info, 1);
    hl->addWidget(m_loginBtn);
    hl->addWidget(m_logoutBtn);
    m_layout->addWidget(head);

    connect(m_loginBtn, &QAbstractButton::clicked, this, &AccountPage::onLoginClicked);
    connect(m_logoutBtn, &QAbstractButton::clicked, this, &AccountPage::onLogoutClicked);
    connect(m_platform, &QComboBox::activated, this, &AccountPage::onPlatformChanged);
}

void AccountPage::buildTabs()
{
    m_tabs = new QWTabBar(this);
    m_tabs->addTab_(tr("收藏歌曲"));
    m_tabs->addTab_(tr("云端歌单"));
    m_tabs->addTab_(tr("关注歌手"));
    m_tabs->setExpanding(false);

    m_tabPages = new QStackedWidget(this);

    // tab 0：收藏歌曲（与「我喜欢」共用分页缓存）
    m_favModel = new OnlineListModel(this);
    m_favList = new SongListView(this);
    m_favList->setPageMargins();
    m_favList->setModel(m_favModel);
    m_favList->setLikedMode(true);
    m_favList->setCloudAddEnabled(true);
    m_tabPages->addWidget(m_favList);

    // tab 1：云端歌单（CRUD）
    m_plModel = new OnlineListModel(this);
    QWidget *plTab = makePlaylistTab(this);
    m_tabPages->addWidget(plTab);

    // tab 2：关注歌手（browse following 透传 → 卡片网格）
    m_artModel = new OnlineListModel(this);
    auto *artScroll = new QScrollArea(this);
    artScroll->setWidgetResizable(true);
    artScroll->setFrameShape(QFrame::NoFrame);
    artScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(artScroll);
    auto *artHost = new QWidget(artScroll);
    auto *artFlow = new FlowLayout(artHost, 14, 14);
    artFlow->setContentsMargins(QWPage::kContent);
    artScroll->setWidget(artHost);
    m_artHost = artHost;
    m_artFlow = artFlow;
    m_tabPages->addWidget(artScroll);

    m_layout->addLayout(QWPage::inset(m_tabs));
    m_layout->addWidget(m_tabPages, 1);
    connect(m_tabs, &QTabBar::currentChanged, this, &AccountPage::onTabChanged);
}

QWidget *AccountPage::makePlaylistTab(QWidget *parent)
{
    auto *box = new QWidget(parent);
    box->setObjectName(QStringLiteral("centralArea"));
    auto *l = new QVBoxLayout(box);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(8);

    auto *tools = new QWidget(box);
    tools->setObjectName(QStringLiteral("centralArea"));
    auto *tl = new QHBoxLayout(tools);
    tl->setContentsMargins(QWPage::kContent);
    tl->addStretch(1);
    m_createBtn = QWButton::primary(QStringLiteral("新建歌单"), tools);
    m_createBtn->setIcon(QWIcon::iconPixmap(QStringLiteral("plus"), Qt::white, 15));
    tl->addWidget(m_createBtn);
    l->addWidget(tools);

    m_plList = new SimpleRowList(SimpleRowList::Playlists, m_plModel, box);
    m_plList->setPageMargins();
    m_plList->setItemDelegate(new SimpleRowDelegate(m_plList));
    m_plList->setContextMenuPolicy(Qt::DefaultContextMenu);
    l->addWidget(m_plList, 1);

    connect(m_createBtn, &QAbstractButton::clicked, this, &AccountPage::onCreatePlaylist);
    connect(m_plList, &SimpleRowList::rowRequested, this, [this](int row) {
        const QVariantMap pl = m_plModel->get(row);
        emit playlistOpenRequested(pl.value(QStringLiteral("hash")).toString(),
                                   pl.value(QStringLiteral("title")).toString(),
                                   pl.value(QStringLiteral("cover")).toString(),
                                   pl.value(QStringLiteral("mine")).toBool());
    });
    connect(m_plList, &SimpleRowList::rowMenu, this, [this](int row, const QPoint &gp) {
        const QVariantMap pl = m_plModel->get(row);
        const QString id = pl.value(QStringLiteral("hash")).toString();
        const QString name = pl.value(QStringLiteral("title")).toString();
        QMenu menu(m_plList);
        // 菜单图标走 glyphIcon 位图（QMenu 文本系统字体，PUA 混排会乱字）
        menu.addAction(QStringLiteral("打开"), this, [this, row] {
                           const QVariantMap p = m_plModel->get(row);
                           emit playlistOpenRequested(p.value(QStringLiteral("hash")).toString(),
                                                      p.value(QStringLiteral("title")).toString(),
                                                      p.value(QStringLiteral("cover")).toString(),
                                                      p.value(QStringLiteral("mine")).toBool());
                       })
            ->setIcon(QWIcon::glyphIcon(QStringLiteral("play"),
                                        QWTheme::instance()->color(QWTheme::Role::Ink2), 16));
        if (pl.value(QStringLiteral("mine")).toBool()) {
            menu.addAction(QStringLiteral("改名"), this, [this, id, name] {
                               CloudPlaylists::rename(this, m_sourceId, id, name, {});
                           })
                ->setIcon(QWIcon::glyphIcon(QStringLiteral("pencil"),
                                            QWTheme::instance()->color(QWTheme::Role::Ink2), 16));
            menu.addAction(QStringLiteral("删除"), this, [this, id, name] {
                               CloudPlaylists::remove(this, m_sourceId, id, name, {});
                           })
                ->setIcon(QWIcon::glyphIcon(QStringLiteral("trash"),
                                            QWTheme::instance()->color(QWTheme::Role::Ink2), 16));
        }
        QWMenuUtil::execClamped(&menu, gp);
    });
    return box;
}

void AccountPage::wireTabLists()
{
    connect(m_favList, &SongListView::playRequested, this, &AccountPage::playRequested);
    connect(m_favList, &SongListView::loadMore, this, [this] {
        if (m_favList->isVisible() && !loading())
            loadTabData(PageCache::More);
    });
    connect(m_favList, &SongListView::artistClicked, this,
            [this](const QString &name, int row) {
                Q_UNUSED(row)
                emit artistSearchRequested(name);
            });
}

void AccountPage::clearTabs()
{
    unbind();
    m_favModel->clear();
    m_plModel->clear();
    m_artModel->clear();
    rebuildArtists({});
    m_playlistsRevision = m_artistsRevision = 0;
}

void AccountPage::refresh()
{
    refreshHeader();
}

void AccountPage::onPlatformChanged(int index)
{
    Q_UNUSED(index)
    clearTabs();
    m_sourceId = m_platform->currentData_();
    refresh();
}

void AccountPage::onTabChanged(int index)
{
    m_tabPages->setCurrentIndex(index);
    loadTabData();
}

void AccountPage::onLoginClicked()
{
    if (!m_sourceId.isEmpty())
        PageKit::promptSignIn(m_sourceId);
    // 登录过程按需显示二维码或网页登录窗口，由 signInStateChanged 更新账号状态。
}

void AccountPage::onLogoutClicked()
{
    if (!m_sourceId.isEmpty())
        SourceCatalog::instance()->signOut(m_sourceId);
}

void AccountPage::onCreatePlaylist()
{
    CloudPlaylists::create(this, m_sourceId, {});
}

void AccountPage::refreshHeader()
{
    SourceCatalog *catalog = SourceCatalog::instance();
    // 平台下拉 = 已启用源
    const QSignalBlocker blocker(m_platform);
    m_platform->clear();
    const QVariantList sources = catalog->sources();
    for (const QVariant &e : sources) {
        const QVariantMap info = e.toMap();
        if (!info.value(QStringLiteral("enabled")).toBool())
            continue;
        const QString id = info.value(QStringLiteral("id")).toString();
        m_platform->addItem_(info.value(QStringLiteral("name")).toString(), id);
    }
    if (m_platform->count() > 0)
        m_platform->selectData(m_sourceId.isEmpty() ? catalog->currentSourceId() : m_sourceId);
    m_sourceId = m_platform->currentData_();

    const QVariantMap info = catalog->sourceInfo(m_sourceId);
    const bool signedIn = catalog->isSignedIn(m_sourceId);
    const bool loggedIn = info.value(QStringLiteral("loggedIn")).toBool() || signedIn;
    m_loginBtn->setVisible(!loggedIn);
    m_logoutBtn->setVisible(loggedIn);
    m_createBtn->setEnabled(loggedIn);
    m_nick->setText(loggedIn
        ? info.value(QStringLiteral("nickname")).toString().isEmpty()
              ? tr("已登录") : info.value(QStringLiteral("nickname")).toString()
        : tr("未登录"));
    m_state->setText(loggedIn ? QStringLiteral("%1 · 已连接")
                                    .arg(catalog->sourceName(m_sourceId))
                              : QStringLiteral("%1 · 登录后同步收藏与云歌单")
                                    .arg(catalog->sourceName(m_sourceId)));

    const QString avatarUrl = info.value(QStringLiteral("avatar")).toString();
    m_avatarUrl = avatarUrl;
    const QPointer<QWCoverBox> avatarGuard(m_avatar);
    if (avatarUrl.isEmpty()) {
        avatarGuard->setCoverPixmap(QPixmap());
        avatarGuard->setLoading(false);
    } else {
        avatarGuard->setLoading(true);
        CoverLoader::instance()->fetch(avatarUrl, 128, [this, avatarGuard, avatarUrl](const QPixmap &pm) {
            if (!avatarGuard || avatarUrl != m_avatarUrl)
                return;
            avatarGuard->setLoading(false);
            if (!pm.isNull())
                avatarGuard->setCoverPixmap(pm);
        });
    }

    loadTabData();
}

void AccountPage::loadTabData(PageCache::Mode mode)
{
    if (m_sourceId.isEmpty() || !SourceCatalog::instance()->isSignedIn(m_sourceId)) {
        bind(m_sourceId, {}, mode, {});
        return;
    }
    switch (m_tabs->currentIndex()) {
    case 0:
        bindLiked(m_sourceId, m_favList, m_favModel, mode);
        break;
    case 1:
        bind(m_sourceId, "playlists", mode, [this](const PageCache::Entry &e) {
            if (m_playlistsRevision == e.revision)
                return;
            m_playlistsRevision = e.revision;
            const auto rows = MygoConvert::pickList(e.value, {"playlists", "list", "info"});
            QVariantList converted;
            converted.reserve(rows.size());
            for (const QVariant &e : rows) {
                const QVariantMap pl = e.toMap();
                const QString id = pl.value(QStringLiteral("id")).toString();
                QVariantMap row;
                row.insert(QStringLiteral("hash"), id);
                row.insert(QStringLiteral("title"), pl.value(QStringLiteral("name")));
                row.insert(QStringLiteral("cover"), pl.value(QStringLiteral("imageUrl")));
                row.insert(QStringLiteral("subtitle"),
                           QStringLiteral("%1 首").arg(
                               pl.value(QStringLiteral("trackCount")).toInt()));
                row.insert(QStringLiteral("mine"), pl.value(QStringLiteral("mine"), false));
                row.insert(QStringLiteral("saved"), pl.value(QStringLiteral("saved"), false));
                converted.append(row);
            }
            m_plModel->clear();
            m_plModel->append(converted);
        });
        break;
    case 2:
        bind(m_sourceId, PageCache::browseKey("following"), mode, [this](const PageCache::Entry &e) {
            if (m_artistsRevision == e.revision)
                return;
            m_artistsRevision = e.revision;
            const auto data = Browse::normalize(e.value);
            QVariantList artists;
            for (const Browse::Section &s : data.sections) {
                if (!s.artists.isEmpty()) {
                    artists = s.artists;
                    break;
                }
            }
            m_artModel->clear();
            m_artModel->append(artists);
            rebuildArtists(artists);
        });
        break;
    }
}

void AccountPage::rebuildArtists(const QVariantList &artists)
{
    while (QLayoutItem *item = m_artFlow->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    for (const QVariant &e : artists) {
        const QVariantMap card = e.toMap();
        auto *c = new CoverCard(m_artHost);
        c->setData(card.value(QStringLiteral("cover")).toString(),
                   card.value(QStringLiteral("title")).toString(),
                   card.value(QStringLiteral("subtitle")).toString());
        connect(c, &QAbstractButton::clicked, this, [this, card] {
            emit artistOpenRequested(card.value(QStringLiteral("hash")).toString(),
                                     card.value(QStringLiteral("title")).toString());
        });
        m_artFlow->addWidget(c);
    }
}

#include "AccountPage.moc"
