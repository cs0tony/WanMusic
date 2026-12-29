// SPDX-License-Identifier: Apache-2.0
#include "LocalLibraryPages.h"

#include "cpp/FolderModel.h"
#include "widgets/controls/QWElidedLabel.h"
#include "widgets/controls/QWEmptyState.h"
#include "widgets/controls/QWPage.h"
#include "widgets/controls/QWWidgets.h"

#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

QStringList LocalLibraryContainer::searchSuggestions(const QString &query) const
{
    const auto phrase = query.simplified();
    if (phrase.isEmpty())
        return {};
    const auto words = phrase.split(' ');
    constexpr int limit = 10;
    // 每组只保留前十条，避免为宽泛的匹配构建、排序完整结果集。
    QStringList exact, prefixes, contains, combined;
    const auto add = [](QStringList &list, const QString &text) {
        if (list.size() < limit && !list.contains(text, Qt::CaseInsensitive))
            list.append(text);
    };
    const auto consider = [&](const QString &value, const TrackRow *track = nullptr) {
        const auto name = value.trimmed();
        if (name.isEmpty())
            return;
        if (name.startsWith(phrase, Qt::CaseInsensitive)) {
            add(name.size() == phrase.size() ? exact : prefixes, name);
        } else if (prefixes.size() < limit && contains.size() < limit) {
            if (LibraryAggregator::matchesQuery(name, words))
                add(contains, name);
            else if (track && words.size() > 1 && combined.size() < limit
                     && std::any_of(words.cbegin(), words.cend(), [&](const auto &word) {
                            return name.contains(word, Qt::CaseInsensitive);
                        }) && LibraryAggregator::matchesQuery(*track, words))
                add(combined, name); // 例如“歌手 歌名”跨字段命中，补充可直接提交的歌名。
        }
    };
    for (const auto &track : m_agg->allModel()->rows())
        consider(track.displayTitle(), &track);
    for (const auto *groups : {m_agg->artistsModel(), m_agg->albumsModel()})
        for (const auto &card : groups->groups())
            consider(card.name);
    for (int i = 0; i < m_myFolders->rowCount(); ++i)
        consider(m_myFolders->index(i).data(FolderModel::NameRole).toString());

    QStringList result;
    for (const auto *bucket : {&exact, &prefixes, &contains, &combined})
        for (const auto &name : std::as_const(*bucket))
            add(result, name);
    return result;
}

// 搜索页面只持有当前分类的结果，不改变常规歌曲、专辑、歌手或歌单页的模型。
class LocalLibraryContainer::SearchResults final : public QWidget
{
public:
    explicit SearchResults(LocalLibraryContainer *library)
        : QWidget(library), m_library(library)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(10);
        auto *header = new QHBoxLayout;
        header->setContentsMargins(QWPage::kHeader);
        header->setSpacing(12);
        auto *title = new QLabel(tr("搜索结果"), this);
        QWPage::setTitleStyle(title);
        header->addWidget(title);
        m_hint = new QWElidedLabel(this);
        m_hint->setObjectName("pageHint");
        header->addWidget(m_hint, 1);
        layout->addLayout(header);

        m_tabs = new QWTabBar(this);
        m_tabs->setObjectName("localSearchTabs");
        m_tabs->setExpanding(false);
        layout->addLayout(QWPage::inset(m_tabs));
        m_pages = new QStackedWidget(this);
        layout->addWidget(m_pages, 1);

        auto empty = [](QWidget *parent) {
            auto *state = new QWEmptyState(parent);
            state->setup("search", tr("没有找到结果"), tr("试试其他关键词或分类。"));
            return state;
        };
        m_tracks = new LocalLibraryModel(this);
        auto *table = library->makeLibraryTable(m_pages, m_tracks);
        table->setEmptyState(empty(table->view()));
        m_pages->addWidget(table);
        m_tabs->setTabData(m_tabs->addTab_(tr("歌曲")), "tracks");
        auto addGrid = [&](const QString &label, const QString &kind) {
            auto *grid = new CardGridView(m_pages);
            auto *delegate = makeGroupCardDelegate(kind == "artists");
            delegate->setParent(grid);
            grid->setItemDelegate(delegate);
            auto *model = new GroupListModel(kind.chopped(1), grid);
            m_groups.append(model);
            grid->setModel(model);
            grid->setEmptyState(empty(grid->viewport()));
            connect(grid, &CardGridView::cardActivated, library, [library](const QVariantMap &card) {
                const auto name = card.value("name").toString();
                const auto kind = card.value("kind").toString();
                if (kind == "playlist")
                    library->openPlaylistDetail(card.value("folderId").toInt(), name);
                else
                    library->openGroupDetail(kind, name);
            });
            m_pages->addWidget(grid);
            m_tabs->setTabData(m_tabs->addTab_(label), kind);
        };
        addGrid(tr("歌手"), "artists");
        addGrid(tr("专辑"), "albums");
        addGrid(tr("歌单"), "playlists");
        connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
            emit m_library->searchKindRequested(m_tabs->tabData(index).toString());
        });
        connect(library, &LocalLibraryContainer::statsChanged, this, [this] {
            if (m_library->currentView() == SearchView)
                refresh();
        });
    }

    void search(const QString &query, const QString &kind)
    {
        const QSignalBlocker block(m_tabs);
        const int previous = m_pages->currentIndex();
        for (int i = 0; i < m_tabs->count(); ++i)
            if (m_tabs->tabData(i) == kind)
                m_tabs->setCurrentIndex(i);
        const int current = m_tabs->currentIndex();
        if (previous != current)
            resetTab(previous);
        m_query = query;
        m_pages->setCurrentIndex(current);
        refresh();
    }

private:
    void resetTab(int tab)
    {
        if (tab == 0)
            m_tracks->setRows({});
        else
            m_groups.at(tab - 1)->setGroups({});
    }

    void refresh()
    {
        const int tab = m_tabs->currentIndex();
        if (m_query.isEmpty()) {
            resetTab(tab);
            return;
        }
        const auto words = m_query.simplified().split(' ', Qt::SkipEmptyParts);
        const auto kind = m_tabs->tabData(tab).toString();
        int count = 0;
        if (tab == 0) {
            auto results = m_library->m_agg->searchTracks(words);
            count = results.size();
            m_tracks->setRows(std::move(results));
        } else {
            QVector<GroupCard> results;
            if (kind == "playlists") {
                auto *folders = m_library->m_myFolders;
                for (int i = 0; i < folders->rowCount(); ++i) {
                    const auto idx = folders->index(i);
                    const auto name = idx.data(FolderModel::NameRole).toString();
                    if (!LibraryAggregator::matchesQuery(name, words))
                        continue;
                    const int id = idx.data(FolderModel::IdRole).toInt();
                    const auto preview = m_library->m_playlistPreviews.value(id);
                    const auto cover = preview.cover.isEmpty() && !preview.path.isEmpty()
                        ? m_library->coverForPath(preview.path) : preview.cover;
                    results.append({name, {}, cover, preview.count, id});
                }
            } else {
                auto *groups = kind == "artists" ? m_library->m_agg->artistsModel()
                                                 : m_library->m_agg->albumsModel();
                for (const auto &card : groups->groups())
                    if (LibraryAggregator::matchesQuery(card.name, words))
                        results.append(card);
            }
            count = results.size();
            m_groups.at(tab - 1)->setGroups(std::move(results));
        }
        const auto unit = kind == "artists" ? tr("位") : kind == "albums" ? tr("张")
                        : kind == "playlists" ? tr("个") : tr("首");
        m_hint->setText(tr("“%1” · %2 %3").arg(m_query, QString::number(count), unit));
    }

    LocalLibraryContainer *m_library;
    QWTabBar *m_tabs;
    QStackedWidget *m_pages;
    QWElidedLabel *m_hint;
    LocalLibraryModel *m_tracks;
    QList<GroupListModel *> m_groups;
    QString m_query;
};

void LocalLibraryContainer::search(const QString &query, const QString &kind)
{
    if (!m_searchResults) {
        if (query.isEmpty())
            return;
        m_searchResults = new SearchResults(this);
        m_stack->addWidget(m_searchResults);
    }
    m_searchResults->search(query, kind);
}
