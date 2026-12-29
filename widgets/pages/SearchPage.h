// SPDX-License-Identifier: Apache-2.0

// 曲目由 MusicApiService 提供，其他类别通过媒体卡片进入详情。按已加载条目数续取。
#ifndef WANMUSIC_PAGES_SEARCHPAGE_H
#define WANMUSIC_PAGES_SEARCHPAGE_H

#include "PageKit.h"

class QLabel;
class OnlineListModel;
class QScrollArea;
class QWEmptyState;
class QWTabBar;
class SongListView;

class SearchPage final : public OnlinePage
{
    Q_OBJECT
public:
    explicit SearchPage(QWidget *parent = nullptr);

    void search(QString keyword, QString kind = {});
    void clearResults();
    QString keyword() const { return m_keyword; }
    QString kind() const;

signals:
    void searchKindRequested(const QString &kind);
    void artistSearchRequested(const QString &name);
    void playRequested(const QVariantMap &row);
    void cardOpenRequested(const QVariantMap &card);

private:
    void setupTabs(const QString &kind);
    void fetchPage();
    void pageFinished(bool more, bool failed);
    void appendCards(int first, int last);
    bool songRows() const;

    OnlineListModel *m_model = nullptr;
    SongListView *m_list = nullptr;
    QLabel *m_meta = nullptr;
    QWTabBar *m_tabs = nullptr;
    QScrollArea *m_cards = nullptr;
    AdaptiveCardGrid *m_grid = nullptr;
    QWEmptyState *m_empty = nullptr;
    QWButton *m_more = nullptr;
    QWButton *m_refresh = nullptr;
    QString m_keyword;
    bool m_hasMore = false;
};

#endif // WANMUSIC_PAGES_SEARCHPAGE_H
