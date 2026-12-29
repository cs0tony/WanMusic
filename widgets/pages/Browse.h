// SPDX-License-Identifier: Apache-2.0

// 归一化插件返回的曲目与媒体卡片，提供播放和导航辅助函数。
#ifndef WANMUSIC_PAGES_BROWSE_H
#define WANMUSIC_PAGES_BROWSE_H

#include <QList>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace Browse {

struct Section
{
    QString title;
    QString morePage;
    QString empty;
    QString subtitle;
    QVariantList tracks;      // 老播放行形状
    QVariantList albums;      // 卡片形状
    QVariantList artists;
    QVariantList playlists;
    QVariantList shows;
    QVariantList stations;    // {id, name, description}（电台行）
    QVariantList links;       // {title, subtitle, imageUrl, page}（原样 + page）
    bool hasContent = false;
    bool primary = false;    // the named section owns page actions, even when empty
};

struct BrowseData
{
    QString title;
    QString subtitle;
    QString meta;
    QString description;
    QString imageUrl;
    QList<Section> sections;
};

// 归一入口（裸数组 / 单 section / 全形回包都吃）。
BrowseData normalize(const QVariant &value, const QString &page = {});

// 主分区的行，未指定主分区时取首个有曲目的分区（整表入队用）。
QVariantList firstTrackRows(const BrowseData &data);

// 共用侧边栏与浏览分区的导航图标。
QString navigationIcon(const QVariantMap &item, const QString &fallback);

// 卡片 kind 复数 → 详情方法单数（playlists→playlist 等）。
QString detailKind(const QString &cardKind);

// 播放辅助（sourceId 为目录源 id；内部换 int handle 走旧播放路径）。
void playTrack(const QVariantMap &trackRow, const QString &sourceId);
void enqueueTrack(const QVariantMap &trackRow, const QString &sourceId, bool next);
// 整表分批入队（每批 200），play=true 从第一首播起；返回实加数。
int queueRows(const QVariantList &trackRows, const QString &sourceId, bool play);
// 卡片/链接的悬停播放钮：拉详情（playlist/album/artist/show）或 browse 子页，
// 回包整表入队开播。
void playCard(const QVariantMap &card, const QString &sourceId);
void playLink(const QString &page, const QString &sourceId);

} // namespace Browse

#endif // WANMUSIC_PAGES_BROWSE_H
