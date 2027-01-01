// SPDX-License-Identifier: Apache-2.0

#include "BrowsePage.h"

#include "QWPage.h"
#include "PageKit.h"
#include "RadioSession.h"
#include "RadioCard.h"
#include "SongListView.h"
#include "api/SourceCatalog.h"
#include "widgets/controls/QWElidedLabel.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/controls/QWEmptyState.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWToolTip.h"

#include <QAbstractListModel>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

// ------------------------------------------------------------- 行内小模型

// 归一后的行表（QVariantList）→ 只读模型（列名=键，roleNames 动态表）。
// SongListView 只要求 QAbstractListModel + roleNames。
class VariantRowModel final : public QAbstractListModel
{
    Q_OBJECT
public:
    explicit VariantRowModel(QObject *parent = nullptr)
        : QAbstractListModel(parent)
    {
    }

    void setRows(const QVariantList &rows)
    {
        beginResetModel();
        m_rows = rows;
        m_keys.clear();
        if (!rows.isEmpty())
            m_keys = rows.first().toMap().keys();
        endResetModel();
    }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : m_rows.size();
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || role < Qt::UserRole)
            return {};
        const int col = role - Qt::UserRole - 1;
        if (col < 0 || col >= m_keys.size())
            return {};
        return m_rows.value(index.row()).toMap().value(m_keys.at(col));
    }

    Q_INVOKABLE QVariantMap get(int row) const
    {
        return row >= 0 && row < m_rows.size() ? m_rows.at(row).toMap() : QVariantMap();
    }

    QHash<int, QByteArray> roleNames() const override
    {
        QHash<int, QByteArray> out;
        for (int i = 0; i < m_keys.size(); ++i)
            out.insert(Qt::UserRole + 1 + i, m_keys.at(i).toUtf8());
        return out;
    }

private:
    QVariantList m_rows;
    QStringList m_keys;
};

// ------------------------------------------------------------- 瓦片/电台行

class LinkTile final : public QAbstractButton
{
public:
    LinkTile(QWidget *parent)
        : QAbstractButton(parent)
    {
        setCursor(Qt::PointingHandCursor);
        setFixedSize(248, 64);
        setMouseTracking(true);
    }

    void setData(const QVariantMap &link)
    {
        m_title = link.value(QStringLiteral("title")).toString();
        m_sub = link.value(QStringLiteral("subtitle")).toString();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QWTheme *t = QWTheme::instance();
        QWTheme::drawRoundedFrame(&p, QRectF(rect()), 16,
                                  t->color(underMouse() ? QWTheme::Role::Hover
                                                        : QWTheme::Role::Raised),
                                  t->color(QWTheme::Role::Line), 1.0);
        QFont f = font();
        f.setPixelSize(13);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.setPen(t->color(QWTheme::Role::Ink));
        m_tips.clear();
        m_tips.draw(p, rect().adjusted(14, 12, -14, -12), m_title, Qt::AlignTop);
        if (!m_sub.isEmpty()) {
            f.setPixelSize(11);
            f.setWeight(QFont::Normal);
            p.setFont(f);
            p.setPen(t->color(QWTheme::Role::Ink2));
            m_tips.draw(p, rect().adjusted(14, 32, -14, -8), m_sub, Qt::AlignTop);
        }
    }

private:
    bool event(QEvent *e) override
    {
        return m_tips.handle(this, e) || QAbstractButton::event(e);
    }
    QWElidedTips m_tips;
    QString m_title;
    QString m_sub;
};

// 电台行（名称 + 简介 + 播放字形）。
class StationRow final : public QAbstractButton
{
public:
    StationRow(QWidget *parent)
        : QAbstractButton(parent)
    {
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(52);
        setMouseTracking(true);
    }

    void setData(const QVariantMap &st)
    {
        m_name = st.value(QStringLiteral("name")).toString();
        m_desc = st.value(QStringLiteral("description")).toString();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QWTheme *t = QWTheme::instance();
        if (underMouse())
            p.fillRect(rect(), t->color(QWTheme::Role::Hover));
        p.setFont([] { QFont g; g.setFamily(QWIcon::fontFamily()); g.setPixelSize(16); return g; }());
        p.setPen(t->color(QWTheme::Role::Accent));
        p.drawText(QRect(4, 0, 32, height()), Qt::AlignCenter,
                   QWIcon::glyph(QStringLiteral("radio")));
        QFont f = font();
        f.setPixelSize(14);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.setPen(t->color(QWTheme::Role::Ink));
        m_tips.clear();
        m_tips.draw(p, rect().adjusted(44, 4, -40, -4), m_name);
        const int w = p.fontMetrics().horizontalAdvance(m_name);
        if (!m_desc.isEmpty()) {
            f.setPixelSize(12);
            f.setWeight(QFont::Normal);
            p.setFont(f);
            p.setPen(t->color(QWTheme::Role::Ink2));
            m_tips.draw(p, QRect(48 + w, 4, width() - 92 - w, height() - 8), m_desc);
        }
        p.setFont([] { QFont g; g.setFamily(QWIcon::fontFamily()); g.setPixelSize(14); return g; }());
        p.setPen(t->color(QWTheme::Role::Ink2));
        p.drawText(rect().adjusted(0, 0, -12, 0), Qt::AlignRight | Qt::AlignVCenter,
                   QWIcon::glyph(QStringLiteral("play")));
        m_tips.add(QRect(width() - 36, (height() - 32) / 2, 32, 32), tr("播放电台"));
    }

private:
    bool event(QEvent *e) override
    {
        return m_tips.handle(this, e) || QAbstractButton::event(e);
    }
    QWElidedTips m_tips;
    QString m_name;
    QString m_desc;
};

// ------------------------------------------------------------- BrowseSections

static AdaptiveCardGrid *cardGrid(QWidget *host)
{
    auto *grid = new AdaptiveCardGrid(host, [](QWidget *w, int width) {
        if (auto *card = qobject_cast<CoverCard *>(w))
            card->setCardSize(width, 0);
    });
    grid->setContentsMargins(0, 0, 0, 0);
    return grid;
}

BrowseSections::BrowseSections(QWidget *parent)
    : QWidget(parent)
{
    m_sectionHost = new QVBoxLayout(this);
    m_sectionHost->setContentsMargins(0, 0, 0, 0);
    m_sectionHost->setSpacing(20);
}

void BrowseSections::clearSectionsLayout(QVBoxLayout *layout)
{
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
}

void BrowseSections::renderRadio(const QString &selected)
{
    auto *catalog = SourceCatalog::instance();
    const auto stationSource = catalog->sourceInfo(m_sourceId);
    const auto exports = stationSource.value("exports").toStringList();
    QVariantList stations;
    for (const auto &section : std::as_const(m_data.sections)) {
        for (const auto &entry : section.stations) {
            const auto station = entry.toMap();
            if (!station.value("id").toString().isEmpty() && !station.value("name").toString().isEmpty())
                stations.append(station);
        }
    }
    auto *header = new QWidget(this);
    auto *layout = new QHBoxLayout(header);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *titles = new QVBoxLayout;
    titles->setSpacing(5);
    auto *title = new QLabel(m_data.title.isEmpty() ? tr("私人FM") : m_data.title, header);
    QWPage::setTitleStyle(title);
    title->setTextFormat(Qt::PlainText);
    auto *subtitle = new QLabel(tr("音乐不落幕"), header);
    subtitle->setObjectName("pageHint");
    titles->addWidget(title);
    titles->addWidget(subtitle);
    layout->addLayout(titles, 1);
    m_sectionHost->addWidget(header);

    if (stations.isEmpty() || (!stationSource.value("exportsPending").toBool() && !exports.contains("stationNext"))) {
        auto *empty = new QWEmptyState(this);
        const auto error = m_data.description;
        empty->setup("radio", !error.isEmpty() ? tr("电台加载失败")
                             : stations.isEmpty() ? tr("暂无电台") : tr("当前音源不支持电台播放"),
                     error, tr("重试"));
        connect(empty, &QWEmptyState::actionClicked, this, &BrowseSections::retryRequested);
        m_sectionHost->addWidget(empty, 1);
        return;
    }

    auto *tabs = new QWTabBar(header);
    constexpr int maxTabs = 4;
    if (stations.size() > 1 && stations.size() <= maxTabs) {
        for (const auto &v : stations) {
            tabs->addTab_(v.toMap().value("name").toString());
            if (v.toMap().value("id").toString() == selected)
                tabs->setCurrentIndex(tabs->count() - 1);
        }
        connect(tabs, &QWTabBar::currentChanged, this, [this, stations](int index) {
            emit stationSelected(stations.value(index).toMap().value("id").toString());
        });
        layout->addWidget(tabs, 0, Qt::AlignVCenter);
    } else {
        tabs->hide();
    }
    auto *radio = new RadioCard(m_sourceId, stations, tabs, this);
    connect(radio, &RadioCard::artistRequested, this, [this](const QString &id, const QString &name) {
        if (id.isEmpty())
            emit artistSearchRequested(name);
        else
            emit cardOpenRequested({{"kind", "artists"}, {"hash", id}, {"title", name}});
    });
    m_sectionHost->addWidget(radio);
    if (stations.size() > maxTabs) {
        m_sectionHost->addWidget(new SectionTitle(tr("电台"), false, this));
        auto *host = new QWidget(this);
        auto *grid = cardGrid(host);
        for (const auto &entry : stations) {
            const auto station = entry.toMap();
            auto *card = new CoverCard(host);
            card->setData(station.value("imageUrl").toString(), station.value("name").toString(),
                          station.value("description").toString(), "radio");
            auto play = [this, station] { emit stationPlayRequested(station); };
            connect(card, &CoverCard::clicked, this, play);
            connect(card, &CoverCard::playClicked, this, play);
            grid->addWidget(card);
        }
        m_sectionHost->addWidget(host);
    }
    m_sectionHost->addStretch();
}

void BrowseSections::render(const Browse::BrowseData &data, const QString &sourceId,
                            const QString &page, const QString &station)
{
    m_data = data;
    m_sourceId = sourceId;
    clearSectionsLayout(m_sectionHost);
    if (page.isEmpty())
        return;   // 加载中不提前显示“这里还没有内容”

    if (page == QLatin1String("fm")) {
        renderRadio(station);
        return;
    }
    const bool homeMode = page == QLatin1String("home");
    const bool discover = page == QLatin1String("discover");
    // Routes are opaque. Identify artist filters and overview sections by
    // their content, even when the plugin uses entirely different page keys.
    bool artists = false;
    bool hasLinks = false;
    bool hasPreview = false;
    bool fullTracks = false;
    for (const auto &section : data.sections) {
        artists |= !section.artists.isEmpty();
        hasLinks |= !section.links.isEmpty();
        if (!section.tracks.isEmpty()) {
            hasPreview |= !section.morePage.isEmpty();
            fullTracks |= section.morePage.isEmpty();
        }
    }
    const bool overview = discover || (hasLinks && hasPreview && !fullTracks);
    const bool navigation = homeMode || overview || artists;
    QHash<QString, QVariantMap> destinations;
    if (hasLinks && !sourceId.isEmpty()) {
        for (const auto &row : SourceCatalog::instance()->navigationOf(sourceId)) {
            const auto item = row.toMap();
            const auto key = item.value("page").toString();
            if (!key.isEmpty())
                destinations.insert(key, item);
        }
    }
    const bool charts = page == "charts" || destinations.value(page).value("icon") == "chart";
    const bool actions = !homeMode && !overview && !leadTrackRows().isEmpty();
    const QString meta = overview ? QString() : data.meta;
    QString heading = data.title;
    if (heading.isEmpty() && page == "daily")
        heading = tr("每日推荐");
    if (!homeMode && (actions || !heading.isEmpty() || !meta.isEmpty() || !data.description.isEmpty())) {
        auto *head = new QWidget(this);
        auto *hl = new QVBoxLayout(head);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(6);
        if (actions || !heading.isEmpty()) {
            auto *row = new QHBoxLayout;
            row->setSpacing(10);
            if (!heading.isEmpty()) {
                auto *title = new QWElidedLabel(heading, head);
                QWPage::setTitleStyle(title);
                row->addWidget(title);
            }
            if (actions) {
                auto *play = PageKit::playButton(head, QWPage::kTitleActionHeight);
                auto *add = PageKit::enqueueButton(head, QWPage::kTitleActionHeight);
                row->addWidget(play);
                row->addWidget(add);
                connect(play, &QWButton::clicked, this,
                        [this] { Browse::queueRows(leadTrackRows(), m_sourceId, true); });
                connect(add, &QWButton::clicked, this,
                        [this] { Browse::queueRows(leadTrackRows(), m_sourceId, false); });
            }
            row->addStretch();
            hl->addLayout(row);
        }
        QString line = meta;
        if (!data.subtitle.isEmpty() && data.subtitle != data.description)
            line = line.isEmpty() ? data.subtitle
                                  : line + QStringLiteral("  ·  ") + data.subtitle;
        if (!line.isEmpty()) {
            auto *m = new QWElidedLabel(line, head);
            m->setObjectName(QStringLiteral("pageHint"));
            hl->addWidget(m);
        }
        if (!data.description.isEmpty()) {
            auto *d = new QLabel(data.description, head);
            d->setObjectName(QStringLiteral("pageHint"));
            d->setWordWrap(true);
            hl->addWidget(d);
        }
        m_sectionHost->addWidget(head);
    }

    int sectionIndex = -1;
    for (const Browse::Section &sec : data.sections) {
        ++sectionIndex;
        // 首页的首个曲目分区已用于每日推荐卡，跳过重复展示。
        const bool featureTaken = homeMode && sectionIndex == 0 && !sec.tracks.isEmpty();

        auto *box = new QWidget(this);
        box->setObjectName(QStringLiteral("centralArea"));
        auto *bl = new QVBoxLayout(box);
        bl->setContentsMargins(0, 0, 0, 0);
        bl->setSpacing(12);

        // 分区标题行（morePage → 「更多」）
        const bool repeatsHeading = !homeMode && sectionIndex == 0 && sec.title == heading;
        if ((!sec.morePage.isEmpty() || (!sec.title.isEmpty() && !repeatsHeading)) && !featureTaken) {
            auto *st = new SectionTitle(sec.title, !sec.morePage.isEmpty(), box);
            if (!sec.morePage.isEmpty()) {
                const QString page = sec.morePage;
                connect(st, &SectionTitle::moreClicked, this,
                        [this, page] { emit morePageRequested(page); });
            }
            bl->addWidget(st);
        }

        // Home/Discover are previews. The page a link opens owns its entire reply,
        // including arbitrary plugin routes such as rank:<id>, recent and cloud.
        if (!sec.tracks.isEmpty() && !featureTaken) {
            const bool preview = homeMode || discover || !sec.morePage.isEmpty();
            auto *model = new VariantRowModel(box);
            model->setRows(preview ? sec.tracks.mid(0, 10) : sec.tracks);
            auto *view = new SongListView(box);
            view->setStackedLayout(true);
            view->setModel(model);
            view->setSourceContext(m_sourceId);
            view->setFixedHeight(model->rowCount() * view->sizeHintForRow(0));
            connect(view, &SongListView::playRequested, this,
                    [this](const QVariantMap &row) { emit trackPlayRequested(row); });
            connect(view, &SongListView::artistClicked, this,
                    [this](const QString &name, int) { emit artistSearchRequested(name); });
            // 歌手或专辑具有 ID 且音源支持详情时，才提供跳转。
            connect(view, &SongListView::artistActivated, this,
                    [this](const QString &id, const QString &name) {
                        QVariantMap card;
                        card.insert(QStringLiteral("kind"), QStringLiteral("artists"));
                        card.insert(QStringLiteral("hash"), id);
                        card.insert(QStringLiteral("title"), name);
                        emit cardOpenRequested(card);
                    });
            connect(view, &SongListView::albumActivated, this,
                    [this](const QString &albumId, const QString &album) {
                        QVariantMap card;
                        card.insert(QStringLiteral("kind"), QStringLiteral("albums"));
                        card.insert(QStringLiteral("hash"), albumId);
                        card.insert(QStringLiteral("title"), album);
                        emit cardOpenRequested(card);
                    });
            bl->addWidget(view);
        }

        // 网格均分可用宽度，保证首尾卡片与标题行对齐。
        auto renderCards = [this, box, bl](const QVariantList &cards) {
            if (cards.isEmpty())
                return;
            auto *host = new QWidget(box);
            auto *grid = cardGrid(host);
            for (const QVariant &e : cards) {
                const QVariantMap card = e.toMap();
                auto *c = new CoverCard(host);
                c->setPortrait(card.value("kind") == "artists");
                c->setData(card.value(QStringLiteral("cover")).toString(),
                           card.value(QStringLiteral("title")).toString(),
                           card.value(QStringLiteral("subtitle")).toString());
                connect(c, &QAbstractButton::clicked, this,
                        [this, card] { emit cardOpenRequested(card); });
                connect(c, &CoverCard::playClicked, this,
                        [this, card] { Browse::playCard(card, m_sourceId); });
                grid->addWidget(c);
            }
            bl->addWidget(host);
        };
        renderCards(sec.playlists);
        renderCards(sec.albums);
        renderCards(sec.artists);
        renderCards(sec.shows);

        // 歌手分类与发现入口共用大卡片。分类链接只导航，不触发整组播放。
        if (!sec.links.isEmpty()) {
            auto *host = new QWidget(box);
            QLayout *flow;
            if (navigation || charts) {
                flow = cardGrid(host);
            } else {
                flow = new FlowLayout(host, 12, 12);
                flow->setContentsMargins(0, 0, 0, 0);
            }
            for (const QVariant &e : sec.links) {
                const QVariantMap link = e.toMap();
                const QString page = link.value(QStringLiteral("page")).toString();
                const QString cover = link.value(QStringLiteral("imageUrl")).toString();
                if (!navigation && !charts && cover.isEmpty()) {
                    auto *tile = new LinkTile(host);
                    tile->setData(link);
                    connect(tile, &QAbstractButton::clicked, this,
                            [this, page] { emit linkOpenRequested(page); });
                    flow->addWidget(tile);
                    continue;
                }

                const QString title = link.value(QStringLiteral("title")).toString();
                const QString subtitle = link.value(QStringLiteral("subtitle")).toString();
                const auto fallback = charts ? QStringLiteral("chart-bar")
                    : navigation ? QStringLiteral("layout-dashboard") : QString();
                auto destination = destinations.value(page, link);
                if (!link.value("icon").toString().isEmpty())
                    destination.insert("icon", link.value("icon"));
                const auto icon = Browse::navigationIcon(destination, fallback);
                auto *c = new CoverCard(host);
                c->setData(cover, title, subtitle, icon, !navigation);
                if (cover.isEmpty()) {
                    connect(c, &QAbstractButton::clicked, this,
                            [this, page] { emit linkOpenRequested(page); });
                } else {
                    const QVariantMap card{{"kind", "links"}, {"hash", page}, {"title", title},
                                           {"cover", cover}, {"subtitle", subtitle}};
                    connect(c, &QAbstractButton::clicked, this,
                            [this, card] { emit cardOpenRequested(card); });
                }
                if (!navigation)
                    connect(c, &CoverCard::playClicked, this,
                            [this, page] { Browse::playLink(page, m_sourceId); });
                flow->addWidget(c);
            }
            bl->addWidget(host);
        }

        // 电台行分区
        if (!sec.stations.isEmpty()) {
            auto *host = new QWidget(box);
            auto *sl = new QVBoxLayout(host);
            sl->setContentsMargins(0, 0, 0, 0);
            sl->setSpacing(4);
            for (const QVariant &e : sec.stations) {
                auto *row = new StationRow(host);
                row->setData(e.toMap());
                connect(row, &QAbstractButton::clicked, this,
                        [this, st = e.toMap()] { emit stationPlayRequested(st); });
                sl->addWidget(row);
            }
            bl->addWidget(host);
        }

        // 空分区占位（empty 文案）
        if (!sec.hasContent && !sec.empty.isEmpty()) {
            auto *hint = new QWElidedLabel(sec.empty, box);
            hint->setObjectName(QStringLiteral("pageHint"));
            bl->addWidget(hint);
        }

        if (bl->count() > 0)
            m_sectionHost->addWidget(box);
    }

    // 全空 → 空态占位
    if (m_sectionHost->count() == 0
        || (data.sections.isEmpty() && data.title.isEmpty() && data.description.isEmpty())) {
        auto *empty = new QWEmptyState(this);
        empty->setup(QStringLiteral("music"), tr("这里还没有内容"),
                     data.description.isEmpty() ? tr("换一页试试") : data.description);
        m_sectionHost->addWidget(empty);
    }

    m_sectionHost->addStretch(1);
}

// ------------------------------------------------------------- BrowsePage

BrowsePage::BrowsePage(QWidget *parent)
    : CachedPage(parent)
{
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(12);

    auto *scroll = m_scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(scroll);
    auto *root = new QWidget(scroll);
    root->setObjectName(QStringLiteral("centralArea"));
    auto *layout = new QVBoxLayout(root);
    layout->setContentsMargins(QWPage::kContent);
    m_sections = new BrowseSections(root);
    m_sections->setContentsMargins(QWPage::kHeaderInner);
    layout->addWidget(m_sections);
    scroll->setWidget(root);
    rootLayout->addWidget(scroll, 1);

    connect(m_sections, &BrowseSections::trackPlayRequested, this,
            [this](const QVariantMap &row) { Browse::playTrack(row, m_sourceId); });
    connect(m_sections, &BrowseSections::artistSearchRequested, this,
            &BrowsePage::artistSearchRequested);
    connect(m_sections, &BrowseSections::cardOpenRequested, this,
            &BrowsePage::cardOpenRequested);
    // 链接/更多跳转交壳层路由（压导航栈，回退统一）
    connect(m_sections, &BrowseSections::linkOpenRequested, this,
            &BrowsePage::pageRequested);
    connect(m_sections, &BrowseSections::morePageRequested, this,
            &BrowsePage::pageRequested);
    connect(m_sections, &BrowseSections::stationPlayRequested, this,
            [this](const QVariantMap &station) {
                RadioSession::instance()->play(m_sourceId, station);
            });

    auto refresh = [this] { loadPage(m_page, m_fallbackTitle); };
    connect(m_sections, &BrowseSections::retryRequested, this, refresh);
    connect(this, &CachedPage::refreshRequested, this, refresh);
    connect(m_sections, &BrowseSections::stationSelected, this, [this](const QString &id) {
        if (auto *e = entry())
            e->station = id;
    });
    connect(this, &CachedPage::contextChanged, this, [this] {
        clearPage();
        // navApply may still be replacing the old source's route.
        QTimer::singleShot(0, this, [this] {
            if (isVisible() && !m_page.isEmpty() && m_sourceId.isEmpty())
                openPage(m_page, m_fallbackTitle);
        });
    });
}

void BrowsePage::clearPage()
{
    if (auto *e = entry())
        e->scroll = m_scroll->verticalScrollBar()->value();
    ++m_render;
    unbind();
    m_sourceId.clear();
    m_sections->render({}, {});
    m_scroll->verticalScrollBar()->setValue(0);
}

void BrowsePage::openPage(const QString &page, const QString &fallbackTitle)
{
    load(page, fallbackTitle, PageCache::Open);
}

void BrowsePage::loadPage(const QString &page, const QString &fallbackTitle)
{
    load(page, fallbackTitle, PageCache::Refresh);
}

void BrowsePage::load(const QString &page, const QString &fallbackTitle, PageCache::Mode mode)
{
    if (page.isEmpty())
        return;
    auto *catalog = SourceCatalog::instance();
    const auto source = catalog->currentSourceId();
    if (m_page != page || m_sourceId != source)
        clearPage();
    m_page = page;
    m_fallbackTitle = fallbackTitle;
    m_sourceId = source;
    if (page == "fm") {
        for (const auto &v : catalog->navigationOf(source)) {
            const auto item = v.toMap();
            if (item.value("builtin") == "stations" && !item.value("title").toString().isEmpty())
                m_fallbackTitle = item.value("title").toString();
        }
    }
    if (!catalog->isEnabled(source)) {
        bind(source, {}, mode, {});
        Browse::BrowseData data;
        data.title = m_fallbackTitle;
        data.description = tr("请选择可用音源");
        rebuild(data);
        return;
    }
    bind(source, PageCache::browseKey(page), mode, [this](const PageCache::Entry &e) {
        auto data = Browse::normalize(e.value, m_page);
        if (data.title.isEmpty() || m_page == "fm")
            data.title = m_fallbackTitle;
        if (!e.revision)
            data.description = e.error;
        rebuild(data);
    });
}

void BrowsePage::rebuild(const Browse::BrowseData &data)
{
    auto *e = entry();
    const auto y = qMax(m_scroll->verticalScrollBar()->value(), e ? e->scroll : 0);
    if (e)
        e->scroll = 0;
    m_sections->render(data, m_sourceId, m_page, e ? e->station : QString{});
    // Cover grids report their height after layout. Restore only this render's
    // offset once the scroll range exists. Never reset a user's later scroll.
    const auto render = ++m_render;
    if (y > 0) {
        auto *bar = m_scroll->verticalScrollBar();
        auto restore = [this, render, bar, y] {
            if (render == m_render)
                bar->setValue(y);
        };
        QTimer::singleShot(0, this, [this, render, restore, bar] {
            if (render != m_render)
                return;
            if (bar->maximum() > 0)
                restore();
            else
                QTimer::singleShot(0, this, restore);
        });
    }
}

#include "BrowsePage.moc"
