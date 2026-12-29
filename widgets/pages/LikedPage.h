// SPDX-License-Identifier: Apache-2.0

// 平台喜欢列表与账号页共用分页缓存。
#ifndef WANMUSIC_PAGES_LIKEDPAGE_H
#define WANMUSIC_PAGES_LIKEDPAGE_H

#include "CachedPage.h"

class QLabel;
class OnlineListModel;
class SongListView;
class QWButton;

class LikedPage final : public CachedPage
{
    Q_OBJECT
public:
    explicit LikedPage(QWidget *parent = nullptr);

    void refresh();

signals:
    void artistOpenRequested(const QString &artistId, const QString &name);
    void artistSearchRequested(const QString &name);
    void playRequested(const QVariantMap &row);

private:
    void loadPage(PageCache::Mode mode);

    OnlineListModel *m_model = nullptr;
    SongListView *m_list = nullptr;
    QLabel *m_meta = nullptr;
    QWButton *m_loginBtn = nullptr;
    QString m_sourceId;
};

#endif // WANMUSIC_PAGES_LIKEDPAGE_H
