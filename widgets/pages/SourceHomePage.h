// SPDX-License-Identifier: Apache-2.0

// 音源首页按分区展示歌曲、推荐卡片和导航入口。
#ifndef WANMUSIC_PAGES_SOURCEHOMEPAGE_H
#define WANMUSIC_PAGES_SOURCEHOMEPAGE_H

#include "Browse.h"

#include "CachedPage.h"

class QLabel;
class QWCoverBox;
class DailyFeatureCard;
class BrowseSections;

class SourceHomePage final : public CachedPage
{
    Q_OBJECT
public:
    explicit SourceHomePage(QWidget *parent = nullptr);

    void open();
    void refresh();

signals:
    void pageRequested(const QString &page);   // 壳层路由（更多/链接）
    void cardOpenRequested(const QVariantMap &card);
    void artistSearchRequested(const QString &name);

private:
    void load(PageCache::Mode mode);
    void rebuild();
    void updateLogin();

    QLabel *m_title = nullptr;
    QLabel *m_subtitle = nullptr;
    QWCoverBox *m_headCover = nullptr;   // 顶行 48 封面（数据带 imageUrl 才显示）
    DailyFeatureCard *m_dailyCard = nullptr;
    BrowseSections *m_sections = nullptr;
    QString m_sourceId;
    QString m_dailyPage;     // 整卡点击目标
    Browse::BrowseData m_homeData;
    QVariantList m_dailyTracks;   // 每日卡整表入队用（首曲目分区行）
};

#endif // WANMUSIC_PAGES_SOURCEHOMEPAGE_H
