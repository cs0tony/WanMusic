// SPDX-License-Identifier: Apache-2.0

// 账户页展示当前音源的登录状态和用户数据。
#ifndef WANMUSIC_PAGES_ACCOUNTPAGE_H
#define WANMUSIC_PAGES_ACCOUNTPAGE_H

#include "CachedPage.h"

class QLabel;
class QWCoverBox;
class OnlineListModel;
class QTabBar;
class QStackedWidget;
class QVBoxLayout;
class QHBoxLayout;
class QWButton;
class QWListView;
class SongListView;
class SimpleRowList;
class QWidget;
class FlowLayout;

class AccountPage final : public CachedPage
{
    Q_OBJECT
public:
    explicit AccountPage(QWidget *parent = nullptr);

    void refresh();
    QString currentPlatformId() const { return m_sourceId; }

signals:
    void playRequested(const QVariantMap &row);
    void artistOpenRequested(const QString &artistId, const QString &name);
    void artistSearchRequested(const QString &name);
    void playlistOpenRequested(const QString &playlistId, const QString &title,
                               const QString &cover, bool mine);

private slots:
    void onPlatformChanged(int index);
    void onTabChanged(int index);
    void onLoginClicked();
    void onLogoutClicked();
    void onCreatePlaylist();
    void loadTabData(PageCache::Mode mode = PageCache::Open);

private:
    void clearTabs();
    void buildHeader();
    void buildTabs();
    void refreshHeader();
    void wireTabLists();
    QWidget *makePlaylistTab(QWidget *parent);
    void rebuildArtists(const QVariantList &artists);

    class QWComboBox *m_platform = nullptr;
    QWCoverBox *m_avatar = nullptr;
    QLabel *m_nick = nullptr;
    QLabel *m_state = nullptr;
    QWButton *m_loginBtn = nullptr;
    QWButton *m_logoutBtn = nullptr;
    QWButton *m_createBtn = nullptr;
    class QWTabBar *m_tabs = nullptr;
    QStackedWidget *m_tabPages = nullptr;

    OnlineListModel *m_favModel = nullptr;
    OnlineListModel *m_plModel = nullptr;
    OnlineListModel *m_artModel = nullptr;
    SongListView *m_favList = nullptr;
    SimpleRowList *m_plList = nullptr;

    QVBoxLayout *m_layout = nullptr;
    QWidget *m_artHost = nullptr;
    FlowLayout *m_artFlow = nullptr;

    QString m_sourceId;
    quint64 m_playlistsRevision = 0;
    quint64 m_artistsRevision = 0;
    QString m_avatarUrl;
};

#endif // WANMUSIC_PAGES_ACCOUNTPAGE_H
