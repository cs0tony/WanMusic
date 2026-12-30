// SPDX-License-Identifier: Apache-2.0

// 主窗口管理主视图、设置页、歌词覆盖层和全局弹窗。
// 本地库与音源模式共用导航历史，页面快照包含当前音源及浏览路径。
#ifndef WANMUSIC_SHELL_SHELLWINDOW_H
#define WANMUSIC_SHELL_SHELLWINDOW_H

#include <QHash>
#include <QMainWindow>
#include <QStringList>
#include <QPointer>
#include <QVector>

class QComboBox;
class QLabel;
class QWIconWidget;
class QPushButton;
class QStackedWidget;
class QVariantAnimation;
class QVBoxLayout;
namespace QWK { class WidgetWindowAgent; }
class TitleBarWidget;
class AccountPage;
class BrowsePage;
class FavoritesPage;
class LocalLibraryContainer;
class LyricPageHost;
class LikedPage;
class PlaylistDetailPage;
class PlayBarWidget;
class SearchPage;
class SettingsPage;
class SourceHomePage;
class QWComboBox;
class QWNavList;
class QWSearchInput;
class SearchSuggestions;

class ShellWindow final : public QMainWindow
{
    Q_OBJECT
public:
    explicit ShellWindow(QWidget *parent = nullptr);

    // 路由入口负责记录导航历史。
    void openPage(int pageId);

    void openLyricPage();
    void closeLyricPage();
    void openCurrentFavoritePicker();

    void openSettingsView(int section = -1);
    void closeSettingsView();
    bool settingsViewVisible() const;

    // 登录取消或完成后关闭二维码弹窗。
    void closeLoginDialog();

protected:
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    bool event(QEvent *event) override;
#endif
    void showEvent(QShowEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    // 本地库多个视图共享同一页面容器。
    enum PageId {
        PageSourceHome = 0,
        PageSearch,
        PageLyric,
        PageDiscover,
        PageLiked,
        PageAccount,
        PageBrowse,
        PagePlaylistDetail,
        PageLocalHome,
        PageLocalSongs,
        PageLocalAlbums,
        PageLocalArtists,
        PageLocalLiked,
        PageLocalPlaylists,
        PageFavorites,
        PageWebDav = 16,
        PageDownloads,
        PageLocalFolders,
        PageLocalSearch,
        PageCount
    };

    // 只保存路由数据。恢复时先选择音源，再恢复浏览路径或重新执行搜索。
    struct NavSnap {
        int page = 0;
        QStringList browse;      // PageBrowse 路由栈整份
        QString search;          // PageSearch 关键词（回放重查）
        QString searchKind;
        QString detailKind, detailKey, detailName;
        bool localMode = false;
        QString src;             // 活动音源 id
        bool operator==(const NavSnap &) const = default;
    };

    // 侧栏行的数据为 page:<int>、browse:<key> 或 plugins。
    // 前两种定位固定页和动态浏览页，最后一种进入设置中的插件中心。
    static QString navRowPayload(int pageId) {
        return QStringLiteral("page:%1").arg(pageId);
    }
    static QString navRowBrowse(const QString &key) {
        return QStringLiteral("browse:%1").arg(key);
    }

    class Shortcuts;
    void bindShortcuts();
    void buildSidebar();
    void buildBottomNav();
    void buildPages();
    void rebuildNav();
    void switchPage(PageId id);
    void navigateTo(PageId id);   // 同路由去重 + 入历史栈 + switchPage
    // 根据当前音源提供的导航项切换顶层页面。
    void openSourceNav(const QString &key, const QString &title);
    static PageId localPage(int view);
    static int localView(PageId page);
    void selectCurrentNavRow();
    void onAccountRowClicked();
    bool eventFilter(QObject *watched, QEvent *event) override;
    struct SearchRoute {
        QString query;
        QString kind;
    };
    QString searchScope() const;
    void submitSearch(QString query, QString kind = {});
    void clearSearch();
    void syncSearchInput();
    void showSearch(PageId id);
    void toggleLibraryMode();
    void syncLibraryMode();
    QString pageTitle(PageId id) const;
    void updateBreadcrumb();
    // 后退和前进栈保存离开前的页面快照，相同状态不重复入栈。
    NavSnap navSnapshot() const;
    void navPush();
    void navApply(const NavSnap &snap);
    void navGoBack();
    void navGoForward();
    void updateNavButtons();
    // 浏览详情栈是当前路由的一部分，随导航历史一并保存。
    void openBrowse(const QString &page, const QString &title = QString());
    void openBrowseCard(const QVariantMap &card);
    void openArtist(const QString &artistId, const QString &name);
    void resetOnlineView();

#ifdef WANMUSIC_ENABLE_UI_TESTS
    // Offscreen acceptance checks. Implementations are grouped in tests/ui/shell.
    void prepareChecks();
    void startChecks();
    void runBlurChecks();
    void runB3Driver();
    void runB7Driver();
    void runB4Driver();
    void runB6aDriver();
    void runB8aDriver();
    void runB8gDriver();
    void runTb2Driver();
    void runLyric3Driver();
    void runQp5Driver();
    void runPo6Driver();
    void runPq7Driver();
    void runSb8Driver();
    void runB9Driver();
    void runM11Driver();
    void runDd13Driver();
    void runFw14Driver();
    void runTr15Driver();
    void runRw16Driver();
    void runFv17Driver();
    void runIc18Driver();
    void runSl19Driver();
    void runGp20Driver();
    void runBg21Driver();
    void runTb21Driver();
    void runCt22Driver();
    void runCt22Audit(const QString &dir);
    void runCb23Driver();
    void runCv24Driver();
    void runNa25Driver();
    void runSt26Driver();
    void runIf27Driver();
    // 通过鼠标事件检查音源切换器的下拉菜单。
    bool probeComboMouseClick();
    bool probeComboShowPopup();
#endif

    void syncStageHostState();
    void setPlayBarLyricOverlayMode(bool overlay);
    // 舞台三色渐变时间为 320ms。
    void animateStageColors(const QColor &c1, const QColor &c2, const QColor &c3);
    void attachWindowChrome();
#ifdef Q_OS_MACOS
    void syncSidebarMaterial();
    bool m_materialSyncPending = false;
#endif
#ifdef Q_OS_WIN
    void syncWindowsSidebarMaterial(bool force = false);
    void setWindowsSidebarPaint(bool transparent);
    bool m_windowsMaterialSyncPending = false;
    int m_windowsSidebarApplied = -1;
#endif
    bool nativeWindowPlatform() const;
    QWidget *buildAccountRow();
    void refreshAccountRow();

    QStackedWidget *m_rootStack = nullptr;
    QWidget *m_mainView = nullptr;

    // 左侧导航
    QWidget *m_sidebar = nullptr;
    QWComboBox *m_sourceBox = nullptr;
    class QWButton *m_modeToggle = nullptr;
    QWNavList *m_navList = nullptr;
    QWNavList *m_bottomNav = nullptr;
    QWSearchInput *m_searchInput = nullptr;
    SearchSuggestions *m_suggestions = nullptr;
    QWidget *m_accountRow = nullptr;
    QWIconWidget *m_accountAvatar = nullptr;
    QLabel *m_accountName = nullptr;
    QString m_accountNickname;
    bool m_accountLoggedIn = false;
    QHash<QString, QString> m_browseTitles;   // 浏览页标识到侧栏标题的映射，用于历史恢复

    TitleBarWidget *m_titleBar = nullptr;
    QWK::WidgetWindowAgent *m_windowAgent = nullptr;   // 非原生平台/noWindowKit 时为 null
    QWButton *m_backBtn = nullptr;
    QWButton *m_forwardBtn = nullptr;
    QWButton *m_settingsBtn = nullptr;
    QLabel *m_breadcrumb = nullptr;
    QStackedWidget *m_pages = nullptr;
    PlayBarWidget *m_playBar = nullptr;
    QVBoxLayout *m_mainRightLayout = nullptr;   // 关闭歌词后恢复播放条位置
    class LyricOverlayWidget *m_lyricOverlay = nullptr;
    class LyricThemeDialog *m_lyricThemeDialog = nullptr;   // 歌词界面（目录真源）
    class ColorExtractor *m_colorExtractor = nullptr;
    LyricPageHost *m_lyricHost = nullptr;
    bool m_lyricTranslateOpen = true;
    QColor m_stageColor1{0x18, 0x18, 0x1b};
    QColor m_stageColor2{0x25, 0x25, 0x2a};
    QColor m_stageColor3{0x34, 0x34, 0x39};
    class QVariantAnimation *m_stageColorAnime = nullptr;   // 320ms OutCubic 渐变
    QMetaObject::Connection m_stageColorLerp;               // 渐变插值接线（换向重挂）
    LocalLibraryContainer *m_localContainer = nullptr;
    FavoritesPage *m_favoritesPage = nullptr;
    QWidget *m_webdavPage = nullptr;
    QWidget *m_downloadPage = nullptr;
    QHash<QString, SearchRoute> m_searchRoutes;
    SettingsPage *m_settings = nullptr;

    SourceHomePage *m_home = nullptr;
    SearchPage *m_search = nullptr;
    BrowsePage *m_discover = nullptr;   // 发现页（BrowsePage "discover" 落点）
    BrowsePage *m_browse = nullptr;
    LikedPage *m_liked = nullptr;
    AccountPage *m_account = nullptr;
    PlaylistDetailPage *m_detail = nullptr;

    QStringList m_browseStack;   // browse 页当前路由栈（PageBrowse 专用；快照入 NavHistory）
    QVector<NavSnap> m_backHist;
    QVector<NavSnap> m_fwdHist;
    bool m_navRestoring = false;
    // 登录期间可能多次刷新二维码。复用已打开的弹窗，避免每次刷新创建新窗口。
    QPointer<class SourceLoginPrompt> m_loginDialog;
    bool m_localMode = false;
};

#endif // WANMUSIC_SHELL_SHELLWINDOW_H
