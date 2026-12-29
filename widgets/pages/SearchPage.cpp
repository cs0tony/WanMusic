// SPDX-License-Identifier: Apache-2.0

#include "SearchPage.h"

#include "QWPage.h"
#include "Browse.h"
#include "SongListView.h"
#include "widgets/controls/QWElidedLabel.h"
#include "api/MusicApiService.h"
#include "api/OnlineListModel.h"
#include "widgets/controls/QWEmptyState.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include "widgets/controls/QWWidgets.h"

#include <QBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>

SearchPage::SearchPage(QWidget *parent)
    : OnlinePage(parent)
    , m_model(MusicApiService::instance()->searchSongsResults())
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);
    auto *head = new QWidget(this);
    head->setObjectName(QStringLiteral("centralArea"));
    auto *hl = new QHBoxLayout(head);
    hl->setContentsMargins(QWPage::kHeader);
    hl->setSpacing(12);
    auto *title = new QLabel(tr("搜索结果"), head);
    QWPage::setTitleStyle(title);
    m_meta = new QWElidedLabel(head);
    m_meta->setObjectName(QStringLiteral("pageHint"));
    hl->addWidget(title);
    hl->addWidget(m_meta);
    hl->addStretch(1);
    m_refresh = QWButton::icon("refresh-cw", tr("重新搜索"), head);
    m_refresh->setObjectName("searchRefresh");
    hl->addWidget(m_refresh);
    layout->addWidget(head);

    m_tabs = new QWTabBar(this);
    m_tabs->setExpanding(false);
    layout->addLayout(QWPage::inset(m_tabs));
    m_list = new SongListView(this);
    m_list->setPageMargins();
    m_list->setModel(m_model);
    m_list->setCloudAddEnabled(true);
    // 源自定页长，是否续取由 more 决定，跳过 SongListView 的固定页长推断。
    m_list->setPageSize(1);
    layout->addWidget(m_list, 1);

    m_cards = new QScrollArea(this);
    m_cards->setFrameShape(QFrame::NoFrame);
    m_cards->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_cards->setWidgetResizable(true);
    QWOverlayScrollBar::attach(m_cards);
    auto *host = new QWidget(m_cards);
    host->setObjectName("centralArea");
    m_grid = new AdaptiveCardGrid(host, [](QWidget *widget, int width) {
        static_cast<CoverCard *>(widget)->setCardSize(width, 0);
    });
    m_grid->setContentsMargins(QWPage::kContent);
    m_cards->setWidget(host);
    layout->addWidget(m_cards, 1);

    m_empty = new QWEmptyState(this);
    layout->addWidget(m_empty, 1);
    m_more = QWButton::ghost(tr("加载更多"), this);
    m_more->setObjectName("searchMore");
    layout->addWidget(m_more, 0, Qt::AlignHCenter);

    connect(m_tabs, &QTabBar::currentChanged, this, [this] { emit searchKindRequested(kind()); });
    connect(m_refresh, &QAbstractButton::clicked, this, [this] { search(m_keyword); });
    connect(m_list, &SongListView::playRequested, this, &SearchPage::playRequested);
    connect(m_list, &SongListView::artistClicked, this,
            [this](const QString &name, int) { emit artistSearchRequested(name); });
    connect(m_empty, &QWEmptyState::actionClicked, this, &SearchPage::fetchPage);
    connect(m_more, &QAbstractButton::clicked, this, &SearchPage::fetchPage);
    connect(m_list, &SongListView::loadMore, this, &SearchPage::fetchPage);
    auto *bar = m_cards->verticalScrollBar();
    connect(bar, &QScrollBar::valueChanged, this, [this, bar](int value) {
        if (m_hasMore && bar->maximum() > 0 && value == bar->maximum())
            fetchPage();
    });
    connect(m_model, &OnlineListModel::rowsInserted, this,
            [this](const QModelIndex &, int first, int last) {
                if (!songRows())
                    appendCards(first, last);
            });
    auto *api = MusicApiService::instance();
    connect(api, &MusicApiService::searchPageFinished, this, &SearchPage::pageFinished);
    connect(api, &MusicApiService::songSourceChanged, this, &SearchPage::clearResults);
    connect(api, &MusicApiService::sourcesChanged, this, [this] {
        if (m_keyword.isEmpty() || m_list->sourceContext().isEmpty())
            return;
        const QString previous = kind();
        setupTabs(previous);
        if (kind() != previous)
            search(m_keyword, kind());
    });
    clearResults();
}

QString SearchPage::kind() const
{
    return m_tabs->tabData(m_tabs->currentIndex()).toString();
}

bool SearchPage::songRows() const
{
    return kind() == "tracks" || kind() == "lyrics";
}

void SearchPage::setupTabs(const QString &requested)
{
    const QSignalBlocker block(m_tabs);
    while (m_tabs->count())
        m_tabs->removeTab(0);
    const auto add = [&](const QString &key, const QString &title) {
        const int index = m_tabs->addTab_(title);
        m_tabs->setTabData(index, key);
        if (key == requested)
            m_tabs->setCurrentIndex(index);
    };
    const auto *api = MusicApiService::instance();
    const auto info = api->sources().value(api->sourceIds().indexOf(api->songSource())).toMap();
    m_list->setSourceContext(info.value("pluginId").toString());
    if (info.value("type") == "source") {
        // 隐藏无法打开详情的类别。握手结束后 sourcesChanged 会刷新分类。
        const auto exports = info.value("exports").toStringList();
        add("tracks", tr("歌曲"));
        if (exports.contains("artist")) add("artists", tr("歌手"));
        if (exports.contains("album")) add("albums", tr("专辑"));
        if (exports.contains("playlist")) add("playlists", tr("歌单"));
        if (exports.contains("show")) add("shows", tr("播客"));
    } else {
        const auto types = info.value("searchTypes").toList();
        if (types.isEmpty() || types.contains(0)) add("tracks", tr("歌曲"));
        if ((types.isEmpty() || types.contains(1)) && api->supports(ApiAction::PlaylistSongs))
            add("playlists", tr("歌单"));
        if ((types.isEmpty() || types.contains(3)) && api->supports(ApiAction::SearchLyrics))
            add("lyrics", tr("歌词"));
    }
    m_tabs->setVisible(m_tabs->count() > 1);
}

void SearchPage::clearResults()
{
    resetLoading();
    m_keyword.clear();
    m_hasMore = false;
    MusicApiService::instance()->clearSearch();
    m_meta->clear();
    m_tabs->hide();
    m_list->setHasMore(false);
    m_list->scrollToTop();
    m_list->show();
    m_cards->hide();
    m_cards->verticalScrollBar()->setValue(0);
    while (auto *item = m_grid->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    m_empty->hide();
    m_more->hide();
    m_refresh->hide();
}

void SearchPage::search(QString keyword, QString requested)
{
    if (requested.isEmpty() && !m_keyword.isEmpty())
        requested = kind();
    clearResults();
    m_keyword = keyword.trimmed();
    if (m_keyword.isEmpty())
        return;
    setupTabs(requested);
    m_refresh->show();
    m_meta->setText(QStringLiteral("“%1”").arg(m_keyword));
    fetchPage();
}

void SearchPage::fetchPage()
{
    if (loading() || m_keyword.isEmpty())
        return;
    m_hasMore = false;
    m_list->setHasMore(false);
    m_empty->hide();
    m_list->setVisible(songRows());
    m_cards->setVisible(!songRows());
    m_more->setEnabled(false);
    MusicApiService::instance()->searchPage(m_keyword, kind(), m_model->rowCount());
    watchList(ApiAction::SearchSongs);
}

void SearchPage::pageFinished(bool more, bool failed)
{
    if (m_keyword.isEmpty())
        return;
    const int count = m_model->rowCount();
    if (count == 0) {
        m_list->hide();
        m_cards->hide();
        m_empty->setup("search", failed ? tr("搜索失败") : tr("没有找到结果"),
                       failed ? QString() : tr("试试其他关键词或分类"),
                       failed ? tr("重试") : QString());
        m_empty->show();
        return;
    }
    m_meta->setText((songRows() ? tr("“%1” · %2 首") : tr("“%1” · %2 项"))
                        .arg(m_keyword, QString::number(count)));
    // 续页失败保留已显示的结果，手动重试同一偏移。短页不可滚动时也可续取。
    m_hasMore = more;
    m_list->setHasMore(more);
    m_more->setEnabled(true);
    m_more->setText(failed ? tr("加载失败，重试") : tr("加载更多"));
    m_more->setVisible(more || failed);
}

void SearchPage::appendCards(int first, int last)
{
    for (int i = first; i <= last; ++i) {
        auto row = m_model->get(i);
        row.insert("kind", kind());
        auto *card = new CoverCard(m_cards->widget());
        QString subtitle = row.value("artist").toString();
        if (kind() == "playlists" && row.value("count").toInt() > 0)
            subtitle = tr("%1 首").arg(row.value("count").toInt());
        if (kind() == "shows")
            subtitle = row.value("publisher").toString();
        card->setPortrait(kind() == "artists");
        card->setData(row.value("cover").toString(), row.value("title").toString(), subtitle);
        connect(card, &QAbstractButton::clicked, this, [this, row] { emit cardOpenRequested(row); });
        connect(card, &CoverCard::playClicked, this,
                [this, row] { Browse::playCard(row, m_list->sourceContext()); });
        m_grid->addWidget(card);
    }
}
