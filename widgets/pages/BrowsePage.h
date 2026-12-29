// SPDX-License-Identifier: Apache-2.0

// 浏览页按音源返回的分区显示曲目、卡片和导航链接。
#ifndef WANMUSIC_PAGES_BROWSEPAGE_H
#define WANMUSIC_PAGES_BROWSEPAGE_H

#include "Browse.h"

#include "CachedPage.h"

class QLabel;
class QVBoxLayout;
class QScrollArea;
class SongListView;

// 分区流渲染引擎（标题行 + 曲目/卡片/链接/电台分区）。
// 动作经信号交宿主路由；播放辅助内部走 Browse 自由函数。
// page 用插件路由键；home 的首曲目分区已被特性卡领走，不再重复列行。空键用于加载态。
// 曲目采用双行布局，卡片按可用宽度自动分栏。
class BrowseSections final : public QWidget
{
    Q_OBJECT
public:
    explicit BrowseSections(QWidget *parent = nullptr);

    void render(const Browse::BrowseData &data, const QString &sourceId,
                const QString &page = {}, const QString &station = {});

    // 页面标题旁播放和入列按钮对应的曲目。
    QVariantList leadTrackRows() const { return Browse::firstTrackRows(m_data); }

signals:
    void trackPlayRequested(const QVariantMap &row);
    void artistSearchRequested(const QString &name);
    void cardOpenRequested(const QVariantMap &card);
    void linkOpenRequested(const QString &page);
    void morePageRequested(const QString &page);
    void stationPlayRequested(const QVariantMap &station);
    void retryRequested();
    void stationSelected(const QString &id);

private:
    void renderRadio(const QString &station);
    void clearSectionsLayout(QVBoxLayout *layout);

    Browse::BrowseData m_data;
    QString m_sourceId;
    QVBoxLayout *m_sectionHost = nullptr;
};

// Browse 通用页：页头行（播放全部）+ 分区流。
class BrowsePage final : public CachedPage
{
    Q_OBJECT
public:
    explicit BrowsePage(QWidget *parent = nullptr);

    // 装载 browse 子页（内容替换式；导航栈由壳层持有）。
    void openPage(const QString &page, const QString &fallbackTitle = {});
    void loadPage(const QString &page, const QString &fallbackTitle = {});
    QString currentPage() const { return m_page; }

signals:
    void cardOpenRequested(const QVariantMap &card);
    void artistSearchRequested(const QString &name);
    void pageRequested(const QString &page);   // 壳层路由（压导航栈）

private:
    void load(const QString &page, const QString &fallbackTitle, PageCache::Mode mode);
    void clearPage();
    void rebuild(const Browse::BrowseData &data);

    QString m_page;
    QString m_fallbackTitle;
    QScrollArea *m_scroll = nullptr;
    quint64 m_render = 0;
    BrowseSections *m_sections = nullptr;
    QString m_sourceId;
};

#endif // WANMUSIC_PAGES_BROWSEPAGE_H
