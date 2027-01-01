// SPDX-License-Identifier: Apache-2.0

#include "ShellWindow.h"

#if defined(Q_OS_MACOS)
#include "ShellChromeProbe.h"
#endif
#include "ScrollEdges.h"
#include "SearchSuggestions.h"
#include "SidebarGestures.h"
#include "TitleBarWidget.h"

#include "../pages/AccountPage.h"
#include "../pages/StorageList.h"
#include "../pages/BrowsePage.h"
#include "../pages/Browse.h"
#include "../pages/CloudPlaylists.h"
#include "../pages/LikedPage.h"
#include "../pages/MusicInfoDialog.h"
#include "../pages/PageKit.h"
#include "../pages/PlaylistDetailPage.h"
#include "../pages/SearchPage.h"
#include "../pages/SourceHomePage.h"
#include "LyricPageHost.h"
#include "LyricOverlayWidget.h"
#include "LyricDialogs.h"
#include "PlayBarWidget.h"
#include "../controls/QWElidedLabel.h"
#include "login/WebLoginDialog.h"
#include "login/SourceLoginPrompt.h"
#include "local/FavoritesPage.h"
#include "local/LocalLibraryPages.h"
#include "../pages/settings/SettingsPage.h"
#include "QWContextMenu.h"
#include "QWDialogs.h"
#include "QWIcon.h"
#include "QWLists.h"
#include "QWPopup.h"
#include "QWSliders.h"
#include "QWTheme.h"
#include "QWWidgets.h"
#include "../controls/SourceSelector.h"

#include "api/MusicApiService.h"
#include "api/LocalFavoritesStore.h"
#include "api/SourceCatalog.h"
#include "cpp/audio/AudioEngine.h"
#include "cpp/module/ColorExtractor.h"
#include "cpp/playback/Playback.h"
#include "widgets/Config.h"
#include "widgets/Style.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QGuiApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyle>
#include <QVariantAnimation>
#include <QTimer>
#include <QVBoxLayout>

#include <functional>
#include <memory>
#include <QVariantList>
#include <QVariantMap>
#include <QStyleHints>

// 窗口通过 QWindowKit 接入系统移动、缩放和标题栏命中测试。
#include <QWKWidgets/widgetwindowagent.h>

ShellWindow::ShellWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("WanMusic — Widgets Shell"));
    resize(1140, 760);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    // 透明缓冲区必须在 QWK 创建原生句柄前申请。无材质时仍按 QSS 画实底。
    // Windows 上窗口常驻歌词 QQuickWidget，整窗走 RHI 交换链合成；不透明
    // 窗口的交换链（DXGI_ALPHA_MODE_IGNORE）会丢弃 alpha，侧栏让出的区域
    // 无法透出 Mica/Acrylic，只会呈现黑色。半透明窗口由 DComp 以预乘
    // alpha 提交，系统材质才能在侧栏让出的区域显示。
    if (!Config::instance()->noWindowKit() && nativeWindowPlatform())
        setAttribute(Qt::WA_TranslucentBackground);
#endif
    m_localMode = Config::instance()->libraryMode() != QLatin1String("source")
        || SourceCatalog::instance()->currentSourceId().isEmpty();

    // 界面设置首次打开前也要应用持久主题、响应系统和配置变化。
    auto *style = Style::instance();
    applyStyleTheme(style->theme());
    QWTheme::instance()->bindWindow(this);
    connect(style, &Style::themeChanged, this, [style] { applyStyleTheme(style->theme()); });
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [style] {
        if (style->theme() == 2)
            applyStyleTheme(2);
    });

    // 设置与主视图使用根栈切换，歌词覆盖整个中央区域。
    setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
    auto *central = new QWidget(this);
    central->setObjectName(QStringLiteral("centralArea"));
    auto *centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);
    m_titleBar = new TitleBarWidget(central);
    centralLayout->addWidget(m_titleBar);
    m_rootStack = new QStackedWidget(central);
    centralLayout->addWidget(m_rootStack, 1);
    setCentralWidget(central);
    QWDialogHost::instance()->bindWindow(this);
    QWTip::bindWindow(this);

    m_mainView = new QWidget(m_rootStack);
    m_mainView->setObjectName(QStringLiteral("centralArea"));
    auto *rootLayout = new QHBoxLayout(m_mainView);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);
    m_mainRightLayout = nullptr;   // buildSidebar/buildPages 里落实例

    buildSidebar();

    rootLayout->addWidget(m_sidebar);
    {
        auto *right = new QWidget(m_mainView);
        right->setObjectName(QStringLiteral("centralArea"));
        auto *rightLayout = new QVBoxLayout(right);
        rightLayout->setContentsMargins(0, 0, 0, 0);
        rightLayout->setSpacing(0);
        m_mainRightLayout = rightLayout;   // 歌词页关闭后将播放条放回主布局

        m_backBtn = m_titleBar->backButton();
        m_forwardBtn = m_titleBar->forwardButton();
        m_breadcrumb = m_titleBar->breadcrumbLabel();
        m_settingsBtn = m_titleBar->settingsButton();

        m_pages = new QStackedWidget(right);
        buildPages();
        m_suggestions = new SearchSuggestions(m_searchInput, m_localContainer, this);
        connect(m_suggestions, &SearchSuggestions::selected, this,
                [this](const QString &query) { submitSearch(query); });
        syncSearchInput();

        rightLayout->addWidget(m_pages, 1);
        m_playBar = new PlayBarWidget(right);
        connect(m_playBar, &PlayBarWidget::toggleLyricsRequested, this, [this] {
            if (m_lyricOverlay && m_lyricOverlay->active()
                && m_lyricOverlay->phase() != LyricOverlayWidget::Phase::Closing)
                closeLyricPage();
            else
                openLyricPage();
        });
        // 右键搜索菜单 → 搜索页路由
        connect(m_playBar, &PlayBarWidget::searchRequested, this, [this](const QString &text) {
            if (m_localMode)
                toggleLibraryMode();
            submitSearch(text);
        });
        connect(m_playBar, &PlayBarWidget::openDetailRequested, this,
                [this] { MusicInfoDialog::open(this); });
        rightLayout->addWidget(m_playBar);
        rootLayout->addWidget(right, 1);
    }
    m_rootStack->addWidget(m_mainView);   // 根栈 0 = 主视图

    // 根栈 1 = 设置视图（SettingsPage 左栏 tab + 分区栈整体复用，播放条不在场）
    m_rootStack->addWidget(m_settings);
    new ScrollEdges(m_pages, m_settings, m_titleBar, m_playBar);
    connect(m_settings, &SettingsPage::closeRequested, this,
            &ShellWindow::closeSettingsView);

    // 歌词覆盖层延伸至标题栏。打开时将同一个播放条放在覆盖层底部，关闭后放回主布局。
    m_lyricOverlay = new LyricOverlayWidget(central);
    m_lyricHost = new LyricPageHost(m_lyricOverlay);
    m_lyricOverlay->initialize(m_lyricHost, m_playBar, m_titleBar);
    connect(m_lyricOverlay, &LyricOverlayWidget::collapseRequested, this,
            &ShellWindow::closeLyricPage);
    // 锚点按钮负责切换弹窗，外部点击过滤需排除对应按钮。
    connect(m_lyricOverlay, &LyricOverlayWidget::themeDialogRequested, this, [this] {
        if (m_lyricThemeDialog->isVisible()) {
            m_lyricThemeDialog->reject();
            return;
        }
        m_lyricThemeDialog->refreshRows();   // 目录真源（内置三件 + 已装插件）
        m_lyricThemeDialog->openInWindow();
    });
    connect(m_lyricOverlay, &LyricOverlayWidget::styleDialogRequested, this, [this] {
        if (m_lyricOverlay->isOpen())
            m_lyricHost->setStyleOpen(!m_lyricHost->styleActive());
    });
    connect(m_lyricHost, &LyricPageHost::styleActiveChanged, this, [this] {
        const bool active = m_lyricHost->styleActive();
        m_lyricOverlay->setStyleActive(active);
        if (m_windowAgent)
            m_windowAgent->setHitTestVisible(m_lyricHost, active);
    });
    connect(m_lyricOverlay, &LyricOverlayWidget::translateToggled, this, [this](bool open) {
        m_lyricTranslateOpen = open;
        syncStageHostState();   // MainLyric.openTranslate 注入链（真实译文开关）
    });
    connect(m_lyricOverlay, &LyricOverlayWidget::hideOffsetChanged, this, [this] {
        m_titleBar->setStageButtonsOpacity(m_lyricOverlay->chromeOpacity());
        syncStageHostState();
    });
    // 歌词页停稳后将浮在标题栏上的按钮注册为可点击区域。
    connect(m_lyricOverlay, &LyricOverlayWidget::chromeEngaged, this, [this] {
        if (m_windowAgent)
            for (QWidget *b : m_lyricOverlay->chromeButtons())
                m_windowAgent->setHitTestVisible(b, true);
    });
    connect(m_lyricOverlay, &LyricOverlayWidget::chromeDisengaged, this, [this] {
        if (m_windowAgent)
            for (QWidget *b : m_lyricOverlay->chromeButtons())
                m_windowAgent->setHitTestVisible(b, false);
    });
    connect(m_lyricOverlay, &LyricOverlayWidget::slideOutFinished, this, [this] {
        m_lyricHost->closeLyrics();
        if (m_playBar->parentWidget() == m_lyricOverlay && m_mainRightLayout) {
            m_playBar->setParent(m_mainRightLayout->parentWidget());
            m_mainRightLayout->addWidget(m_playBar);
            setPlayBarLyricOverlayMode(false);
            m_playBar->show();
        }
#ifdef Q_OS_MACOS
        syncSidebarMaterial();
#endif
        qInfo() << "[nav] lyric page close finished (playbar restored)";
    });

    m_lyricThemeDialog = new LyricThemeDialog(this);
    m_lyricThemeDialog->setToggleAnchor(m_lyricOverlay->themeButton());
    m_lyricOverlay->setAutoHideEnabled(Style::instance()->lyricHideGui());
    // 自动进入沉浸模式（Style 单例链，设置页/对话框任一侧改动都回贴）
    connect(Style::instance(), &Style::lyricHideGuiChanged, this, [this] {
        m_lyricOverlay->setAutoHideEnabled(Style::instance()->lyricHideGui());
    });

    // 根据当前封面颜色更新舞台。
    m_colorExtractor = new ColorExtractor(this);
    m_stageColorAnime = new QVariantAnimation(this);
    m_stageColorAnime->setDuration(320);
    m_stageColorAnime->setEasingCurve(QEasingCurve::OutCubic);
    Playback *pb = Playback::create(nullptr, nullptr);
    const auto syncCoverColor = [this, player = pb->player()] {
        m_colorExtractor->setImageSource(QUrl(player->urlStr()));
    };
    connect(pb->player(), &AudioEngine::urlStrChanged, this, syncCoverColor);
    connect(m_colorExtractor, &ColorExtractor::colorsExtracted, this,
            [this](const QVector<QColor> &colors) {
        animateStageColors(colors.value(0, QColor(0x18, 0x18, 0x1b)),
                           colors.value(1, QColor(0x25, 0x25, 0x2a)),
                           colors.value(2, colors.value(0, QColor(0x34, 0x34, 0x39))));
    });
    syncCoverColor();
    // 翻译入口跟随顶栏，仅可用性随译文更新
    connect(MusicApiService::instance(), &MusicApiService::lyricsTranslateChanged,
            this, [this] {
        m_lyricOverlay->setTranslationAvailable(
            !MusicApiService::instance()->lyricsTranslate().isEmpty());
    });
    m_lyricOverlay->setTranslationAvailable(
        !MusicApiService::instance()->lyricsTranslate().isEmpty());

    auto *catalog = SourceCatalog::instance();
    connect(catalog, &SourceCatalog::changed, this, [this, catalog] {
        // 被卸载或停用的源不能再通过历史记录进入。
        const auto invalid = [catalog](const NavSnap &entry) {
            return !entry.localMode && !catalog->isEnabled(entry.src);
        };
        m_backHist.removeIf(invalid);
        m_fwdHist.removeIf(invalid);
        updateNavButtons();
        refreshAccountRow();
        rebuildNav();
    });
    connect(catalog, &SourceCatalog::currentSourceIdChanged, this, &ShellWindow::syncLibraryMode);
    connect(Config::instance(), &Config::libraryModeChanged, this, &ShellWindow::syncLibraryMode);

    refreshAccountRow();
    rebuildNav();
    switchPage(m_localMode ? PageLocalHome : PageSourceHome);

    connect(Playback::create(nullptr, nullptr), &Playback::warned, this,
            [](const QString &text, int type) { QWTip::show(text, type); });

    connect(SourceCatalog::instance(), &SourceCatalog::signInPrompt, this,
            [this](const QString &id, const QString &qr, const QString &text) {
                if (m_loginDialog && m_loginDialog->sourceId() != id)
                    closeLoginDialog();
                if (!m_loginDialog || !m_loginDialog->isVisible())
                    m_loginDialog = new SourceLoginPrompt(id, QApplication::activeWindow());
                m_loginDialog->updatePrompt(qr, text);
                if (!m_loginDialog->isVisible())
                    m_loginDialog->openInWindow();
            });
    // 失败或超时同样收窗；其他音源的状态变化不影响本次扫码。
    connect(SourceCatalog::instance(), &SourceCatalog::signingInChanged, this, [this] {
        if (!SourceCatalog::instance()->signingIn())
            closeLoginDialog();
    });
    connect(SourceCatalog::instance(), &SourceCatalog::signInStateChanged, this,
            [this](const QString &id, bool loggedIn, const QString &, const QString &) {
                if (loggedIn && m_loginDialog && m_loginDialog->sourceId() == id)
                    closeLoginDialog();
            });
    // 登录态变化轻提示（目录 changed 随之刷新侧栏/切换器）
    connect(SourceCatalog::instance(), &SourceCatalog::signInStateChanged,
            this, [this](const QString &id, bool loggedIn, const QString &nickname,
                     const QString &avatar) {
                Q_UNUSED(avatar)
                QWTip::show(loggedIn
                    ? QStringLiteral("已登录 %1（%2）")
                          .arg(SourceCatalog::instance()->sourceName(id),
                               nickname.isEmpty() ? QStringLiteral("已认证") : nickname)
                    : QStringLiteral("已退出 %1")
                          .arg(SourceCatalog::instance()->sourceName(id)), 0);
            });
    // 网页登录询问（daemon webSignInNeeded 转发）→ 内嵌 WebView 登录窗
    // （mac=WKWebView 抓 cookie 回填；其余平台回退系统浏览器+粘贴）
    connect(SourceCatalog::instance(), &SourceCatalog::webSignInAsked, this,
            [this](const QString &id, const QString &url) {
                qInfo() << "[shell] web sign-in ask" << id << url;
                const QVariantMap ask = SourceCatalog::instance()->webSignInAsk();
                auto *d = new WebLoginDialog(ask, this);
                d->openInWindow();   // 进全局弹窗链（Esc 分层）
            });
    bindShortcuts();
#ifdef WANMUSIC_ENABLE_UI_TESTS
    prepareChecks();
#endif

    // 在原生平台注册标题栏拖拽区域和窗口按钮。
    attachWindowChrome();
#ifdef WANMUSIC_ENABLE_UI_TESTS
    startChecks();
#endif
}

void ShellWindow::openSettingsView(int section)
{
    m_settings->showSection(section);
    if (m_lyricOverlay && m_lyricOverlay->active())
        closeLyricPage();
    m_rootStack->setCurrentWidget(m_settings);
    m_settingsBtn->setChecked(true);
    // 设置视图隐藏导航按钮，保留全屏与设置按钮。
    m_titleBar->setImmersive(true);
    qInfo().noquote() << QStringLiteral("[nav] settingsView open section=%1").arg(section);
}

void ShellWindow::closeSettingsView()
{
    if (m_rootStack->currentWidget() != m_settings)
        return;
    m_rootStack->setCurrentWidget(m_mainView);
    if (m_settingsBtn)
        m_settingsBtn->setChecked(false);
    m_titleBar->setImmersive(false);
    qInfo() << "[nav] settingsView closed";
}

bool ShellWindow::settingsViewVisible() const
{
    return m_rootStack && m_rootStack->currentWidget() == m_settings;
}

void ShellWindow::buildSidebar()
{
    m_sidebar = new QWidget(this);
    m_sidebar->setObjectName(QStringLiteral("sidebar"));
    m_sidebar->setFixedWidth(210);
    auto *layout = new QVBoxLayout(m_sidebar);
    constexpr int side = 14;
    layout->setContentsMargins(0, 16, 0, 14);
    layout->setSpacing(8);

    constexpr int kSwitcherControlH = 30;   // 与 QWComboBox ctor/QSS 家族 30 同源
    auto *switcherRow = new QWidget(m_sidebar);
    switcherRow->setFixedHeight(36);
    auto *rowLayout = new QHBoxLayout(switcherRow);
    rowLayout->setContentsMargins(side, 0, side, 0);
    rowLayout->setSpacing(6);
    m_sourceBox = new SourceSelector(switcherRow);
    m_sourceBox->setProperty("sidebarControl", true);
    m_sourceBox->setFixedHeight(kSwitcherControlH);
    m_sourceBox->setToolTip(QStringLiteral("切换音乐源"));
    connect(m_sourceBox, &QComboBox::activated, this, [this](int index) {
        auto *catalog = SourceCatalog::instance();
        const QString id = m_sourceBox->itemData(index).toString();
        if (!catalog->isEnabled(id))
            return;
        // 先激活选中的插件，再进入源首页，避免向上一个源发起请求。
        catalog->setCurrentSourceId(id);
        if (m_localMode)
            toggleLibraryMode();
    });
    m_modeToggle = QWButton::icon(QStringLiteral("headphones"),
                                  QStringLiteral("切换本地库"), switcherRow);
    m_modeToggle->setObjectName(QStringLiteral("modeToggle"));
    m_modeToggle->setFixedSize(kSwitcherControlH, kSwitcherControlH);
    m_modeToggle->setProperty("sidebarControl", true);
    m_modeToggle->setToolTip(QStringLiteral("切换本地曲库和音乐源"));
    connect(m_modeToggle, &QPushButton::clicked, this, &ShellWindow::toggleLibraryMode);
    rowLayout->addWidget(m_sourceBox, 1);
    rowLayout->addWidget(m_modeToggle);
    layout->addWidget(switcherRow);

    m_searchInput = new QWSearchInput(m_sidebar);
    m_searchInput->setObjectName("sidebarSearch");
    m_searchInput->setProperty("sidebarControl", true);
    connect(m_searchInput, &QWSearchInput::submitted, this,
            [this](const QString &query) { submitSearch(query); });
    connect(m_searchInput, &QWSearchInput::clearRequested, this, &ShellWindow::clearSearch);
    auto *searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(side, 0, side, 0);
    searchRow->addWidget(m_searchInput);
    layout->addLayout(searchRow);

    m_navList = new QWNavList(m_sidebar, side);
    connect(m_navList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0 || !m_navList->item(row))
            return;
        const QString payload = m_navList->item(row)->data(Qt::UserRole).toString();
        if (payload == QLatin1String("plugins")) {
            // 插件入口打开设置视图，不改变当前页面选中状态。
            openSettingsView(5);
            const QSignalBlocker blocker(m_navList);
            selectCurrentNavRow();
            return;
        }
        if (payload.startsWith(QLatin1String("browse:"))) {
            // 将音源导航标题一并传给浏览页。
            openSourceNav(payload.mid(7),
                          m_navList->item(row)->data(Qt::UserRole + 1).toString());
            return;
        }
        navigateTo(static_cast<PageId>(payload.mid(5).toInt()));
    });
    layout->addWidget(m_navList, 1);

    buildBottomNav();

    // 底部导航和账号行使用独立布局，减小间距以抵消图标与头像自身的留白。
    auto *bottomBlock = new QWidget(m_sidebar);
    auto *blockLayout = new QVBoxLayout(bottomBlock);
    blockLayout->setContentsMargins(side, 0, side, 0);
    blockLayout->setSpacing(4);
    blockLayout->addWidget(m_bottomNav);

    m_accountRow = buildAccountRow();
    blockLayout->addWidget(m_accountRow);
    layout->addWidget(bottomBlock);
    new SidebarGestures(m_sidebar, m_titleBar, {switcherRow, bottomBlock});
}

void ShellWindow::buildBottomNav()
{
    m_bottomNav = new QWNavList(m_sidebar);
    const QList<QPair<QString, QPair<QString, QString>>> rows = {
        { navRowPayload(PageFavorites), { QStringLiteral("收藏"), QStringLiteral("star") } },
        { navRowPayload(PageWebDav), { QStringLiteral("WebDAV"), QStringLiteral("globe") } },
        { navRowPayload(PageDownloads), { QStringLiteral("下载"), QStringLiteral("download") } },
        { QStringLiteral("plugins"), { QStringLiteral("插件"), QStringLiteral("package") } },
    };
    for (const auto &rowSpec : rows) {
        m_bottomNav->addNav(rowSpec.second.first, rowSpec.first,
                            rowSpec.second.second);
    }
    // 待样式表和布局生效后再按实际行高调整。
    m_bottomNav->setFixedHeight(m_bottomNav->count() * 44 + 6);
    m_bottomNav->installEventFilter(this);
    connect(m_bottomNav, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0 || !m_bottomNav->item(row))
            return;
        const QString payload = m_bottomNav->item(row)->data(Qt::UserRole).toString();
        if (payload == QLatin1String("plugins")) {
            // 插件入口打开设置页，保留原导航选中状态。
            openSettingsView(5);
            const QSignalBlocker blocker(m_bottomNav);
            selectCurrentNavRow();
            return;
        }
        navigateTo(static_cast<PageId>(payload.mid(5).toInt()));
    });
}

QWidget *ShellWindow::buildAccountRow()
{
    auto *row = new QWidget(m_sidebar);
    row->setFixedHeight(40);
    row->setCursor(Qt::PointingHandCursor);
    row->setToolTip(QStringLiteral("账号 / 登录"));
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(8, 4, 8, 4);
    rowLayout->setSpacing(10);

    m_accountAvatar = new QWIconWidget(QStringLiteral("user"), row);
    m_accountAvatar->setFixedSize(26, 26);
    m_accountAvatar->setIconSize(14);
    m_accountAvatar->setRole(QWTheme::Role::Ink2);
    m_accountAvatar->setBadge(QWTheme::Role::Hover, 13);
    rowLayout->addWidget(m_accountAvatar);

    m_accountName = new QWElidedLabel(QStringLiteral("登录 / 账号"), row);
    m_accountName->setObjectName(QStringLiteral("accountName"));
    rowLayout->addWidget(m_accountName, 1);
    rowLayout->addStretch(0);

    // 点击 → AccountPage 落地页（登录态/歌单/歌手等既有内容全保留）
    row->installEventFilter(this);
    m_accountAvatar->installEventFilter(this);
    m_accountName->installEventFilter(this);

    return row;
}

bool ShellWindow::eventFilter(QObject *watched, QEvent *event)
{
    // 样式应用后推迟一轮，按首末行的实际跨度设置固定高度。布局未就绪时保留占位值。
    if (watched == m_bottomNav && event->type() == QEvent::Polish) {
        QTimer::singleShot(0, this, [this] {
            if (!m_bottomNav || m_bottomNav->count() <= 0)
                return;
            const QRect first =
                m_bottomNav->visualItemRect(m_bottomNav->item(0));
            const QRect last = m_bottomNav->visualItemRect(
                m_bottomNav->item(m_bottomNav->count() - 1));
            if (first.isNull() || last.isNull())
                return;
            const int content = last.bottom() - first.top() + 1;
#ifdef WANMUSIC_ENABLE_UI_TESTS
            if (qEnvironmentVariableIsSet("WANMUSIC_BG21_PROBE"))
                qInfo().noquote() << QStringLiteral(
                    "[bg21fit] polish-fit first=%1,%2 last=%3,%4 content=%5 "
                    "height=%6 action=%7")
                    .arg(first.left()).arg(first.top()).arg(last.left())
                    .arg(last.bottom()).arg(content).arg(m_bottomNav->height())
                    .arg(content != m_bottomNav->height() ? QStringLiteral("resize")
                                                          : QStringLiteral("keep"));
#endif
            if (content > 0 && content != m_bottomNav->height())
                m_bottomNav->setFixedHeight(content);
        });
    }
    // 未登录时打开登录流程，已登录时显示账号菜单。
    if ((watched == m_accountRow || watched == m_accountAvatar || watched == m_accountName)
        && event->type() == QEvent::MouseButtonPress) {
        if (!m_localMode)
            onAccountRowClicked();
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void ShellWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    // 首次显示或从托盘恢复时，不让系统把搜索框作为首个文本输入控件激活。
    // 已显示的窗口重获焦点及从最小化恢复时，保留用户正在编辑的内容和焦点。
    if (!event->spontaneous() && (!focusWidget() || focusWidget() == m_searchInput))
        centralWidget()->setFocus(Qt::OtherFocusReason);
}

void ShellWindow::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::WindowStateChange && m_titleBar)
        m_titleBar->syncWindowState();
    QMainWindow::changeEvent(event);
}

void ShellWindow::resizeEvent(QResizeEvent *event)
{
    // 歌词覆盖层不参与布局，窗口变化时需要同步几何。
    QMainWindow::resizeEvent(event);
    if (m_lyricOverlay)
        m_lyricOverlay->syncWindowResize();
}

bool ShellWindow::nativeWindowPlatform() const
{
    // offscreen 和 minimal 平台的 winId 可能是合成值，不能用作原生窗口句柄。
    const QString platform = QGuiApplication::platformName();
    return platform != QLatin1String("offscreen") && platform != QLatin1String("minimal");
}

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
bool ShellWindow::event(QEvent *event)
{
#ifdef Q_OS_MACOS
    // 首次装载 QQuickWidget 时 Qt 可能重建原生窗口。待 QWK 接管新句柄后再挂材质。
    if ((event->type() == QEvent::WinIdChange || event->type() == QEvent::Show)
        && m_windowAgent && !m_materialSyncPending) {
        m_materialSyncPending = true;
        QTimer::singleShot(0, this, [this] {
            m_materialSyncPending = false;
            syncSidebarMaterial();
        });
    }
#endif
#ifdef Q_OS_WIN
    if (event->type() == QEvent::WinIdChange
        && m_windowAgent && !m_windowsMaterialSyncPending) {
        m_windowsMaterialSyncPending = true;
        QTimer::singleShot(0, this, [this] {
            m_windowsMaterialSyncPending = false;
            syncWindowsSidebarMaterial(true);
        });
    }
#endif
    return QMainWindow::event(event);
}
#endif

#ifdef Q_OS_MACOS
void ShellWindow::syncSidebarMaterial()
{
    if (!m_windowAgent || !testAttribute(Qt::WA_TranslucentBackground) || !internalWinId())
        return;
    if (!macSidebarMaterial(internalWinId(), m_sidebar->width(), QWTheme::instance()->dark())
        || property("nativeSidebar").toBool())
        return;
    auto layers = findChildren<QWidget *>(QStringLiteral("sidebar"));
    layers << this << centralWidget() << m_mainView;
    for (auto *layer : layers) {
        layer->setProperty("nativeSidebar", true);
        layer->style()->unpolish(layer);
        layer->style()->polish(layer);
    }
}
#endif

#ifdef Q_OS_WIN
void ShellWindow::setWindowsSidebarPaint(bool transparent)
{
    if (property("nativeSidebar").toBool() == transparent)
        return;
    auto layers = findChildren<QWidget *>(QStringLiteral("sidebar"));
    layers << this << centralWidget() << m_mainView;
    for (auto *layer : layers) {
        layer->setProperty("nativeSidebar", transparent);
        layer->style()->unpolish(layer);
        layer->style()->polish(layer);
        layer->update();
    }
    m_titleBar->update();
}

void ShellWindow::syncWindowsSidebarMaterial(bool force)
{
    if (!m_windowAgent || !internalWinId())
        return;

    const int selected = Style::instance()->windowsSidebarMaterial();
    const int desired = Style::windowsSidebarMaterialSupported()
        && (selected == Style::WindowsSidebarMica
            || selected == Style::WindowsSidebarAcrylic)
        ? selected : int(Style::WindowsSidebarSolid);
    if (desired == m_windowsSidebarApplied
        && property("nativeSidebar").toBool()
               == (desired != Style::WindowsSidebarSolid)) {
        if (!force || desired == Style::WindowsSidebarSolid)
            return;
        const QString activeKey = desired == Style::WindowsSidebarMica
            ? QStringLiteral("mica") : QStringLiteral("acrylic-material");
        if (m_windowAgent->windowAttribute(activeKey).toBool())
            return;
    }

    // 在撤销旧材质前先恢复侧栏实底，避免切换时露出未初始化的窗口背景。
    setWindowsSidebarPaint(false);
    bool cleared = true;
    for (const QString &key : {QStringLiteral("mica"),
                               QStringLiteral("acrylic-material")}) {
        if (m_windowAgent->windowAttribute(key).toBool()
            && !m_windowAgent->setWindowAttribute(key, false)) {
            qWarning() << "Windows sidebar material could not be disabled:" << key;
            cleared = false;
        }
    }
    if (!cleared) {
        m_windowsSidebarApplied = -1;
        return;
    }
    m_windowsSidebarApplied = Style::WindowsSidebarSolid;

    if (desired == Style::WindowsSidebarSolid)
        return;
    const QString key = desired == Style::WindowsSidebarMica
        ? QStringLiteral("mica") : QStringLiteral("acrylic-material");
    if (!m_windowAgent->setWindowAttribute(key, true)) {
        qWarning() << "Windows sidebar material unavailable:" << key;
        return;
    }
    m_windowsSidebarApplied = desired;
    setWindowsSidebarPaint(true);
}
#endif

void ShellWindow::attachWindowChrome()
{
    if (m_windowAgent)
        return;
    // 禁用窗口集成时保留系统窗口框架。
    if (Config::instance()->noWindowKit())
        return;
    if (!nativeWindowPlatform()) {
        qInfo() << "[b8g] non-native platform, QWK skipped (native frame kept)";
        return;
    }
    m_windowAgent = new QWK::WidgetWindowAgent(this);
    if (!m_windowAgent->setup(this)) {
        qWarning() << "[b8g] QWK setup failed, native frame kept";
        m_windowAgent->deleteLater();
        m_windowAgent = nullptr;
        return;
    }
    m_windowAgent->setTitleBar(m_titleBar);
    // 将可交互控件排除在标题栏拖动区域之外。
    for (auto *child : m_titleBar->interactiveChildren()) {
        if (child)
            m_windowAgent->setHitTestVisible(child, true);
    }
#ifdef Q_OS_MACOS
    connect(QWTheme::instance(), &QWTheme::changed, this, &ShellWindow::syncSidebarMaterial);
    syncSidebarMaterial();
    // QWK 在窗口创建、缩放和退出全屏时用区域中心定位原生三键，保留系统间距。
    m_windowAgent->setSystemButtonAreaCallback(
        [bar = QPointer<TitleBarWidget>(m_titleBar)](const QSize &nativeBar) {
            if (!bar)
                return QRect();
            const QSize lights = macTrafficLightsSize(bar->window()->internalWinId());
            return macTrafficLightsArea(lights, bar->height(), nativeBar.height());
        });
#else
    // 只有 QWK 已接管原生边框，才显示并注册自绘窗口按钮。
    m_titleBar->setNativeFrame(false);
    if (auto *b = m_titleBar->minimizeButton())
        m_windowAgent->setSystemButton(QWK::WindowAgentBase::Minimize, b);
    if (auto *b = m_titleBar->maximizeButton())
        m_windowAgent->setSystemButton(QWK::WindowAgentBase::Maximize, b);
    if (auto *b = m_titleBar->closeButton())
        m_windowAgent->setSystemButton(QWK::WindowAgentBase::Close, b);
#ifdef Q_OS_WIN
    connect(QWTheme::instance(), &QWTheme::changed, this, [this] {
        if (!m_windowAgent)
            return;
        // 切主题后不能当场重挂：随后的调色板/样式处理会把刚写入的深浅标记
        // 覆盖掉（症状：切材质能变深、切主题不行）。把深浅标记与材质重挂
        // 一起排队到主题流水线落定之后，让标记的写入最后生效。
        m_windowsSidebarApplied = -1;
        QTimer::singleShot(0, this, [this] {
            m_windowAgent->setWindowAttribute(QStringLiteral("dark-mode"),
                                               QWTheme::instance()->dark());
            syncWindowsSidebarMaterial();
        });
    });
    m_windowAgent->setWindowAttribute(QStringLiteral("dark-mode"),
                                       QWTheme::instance()->dark());
    connect(Style::instance(), &Style::windowsSidebarMaterialChanged,
            this, [this] { syncWindowsSidebarMaterial(); });
    syncWindowsSidebarMaterial();
#endif
#endif
    m_titleBar->syncWindowState();
    qInfo() << "[b8g] QWK WidgetWindowAgent attached (frameless + custom title bar)";
}

void ShellWindow::onAccountRowClicked()
{
    const QString sid = SourceCatalog::instance()->currentSourceId();
    if (!m_accountLoggedIn) {
        // 先确认，插件后续的 QR / 文案仍由壳层 signInPrompt 展示。
        if (sid.isEmpty()) {
            QWTip::show(QStringLiteral("没有可登录的音源"), 0);
            return;
        }
        qInfo().noquote() << QStringLiteral(
            "[shell] account row click → promptSignIn source=%1").arg(sid);
        PageKit::promptSignIn(sid);
        return;
    }
    // 账号菜单提供账号详情和退出登录。
    auto *menu = new QWContextMenu(m_accountRow);
    const QString title = m_accountNickname.isEmpty()
        ? tr("账号信息") : tr("账号信息 · %1").arg(m_accountNickname);
    menu->addItem({}, title, [this] { navigateTo(PageAccount); });
    menu->addSeparator();
    menu->addItem({}, tr("退出登录"), [sid] {
        if (sid.isEmpty())
            return;
        qInfo().noquote() << QStringLiteral("[shell] account menu → signOut source=%1").arg(sid);
        SourceCatalog::instance()->signOut(sid);
    });
    menu->setPreferredEdge(QWPopup::Edge::Above);
    menu->setAnchorGap(4);
    menu->popupAt(m_accountRow->mapToGlobal(QPoint()));
}

void ShellWindow::refreshAccountRow()
{
    if (!m_accountName)
        return;
    const auto *catalog = SourceCatalog::instance();
    const QString sid = catalog->currentSourceId();
    m_accountLoggedIn = catalog->isSignedIn(sid);
    m_accountNickname = catalog->sourceInfo(sid).value(QStringLiteral("nickname")).toString();
    const QString name = m_accountLoggedIn
        ? (m_accountNickname.isEmpty() ? QStringLiteral("已登录") : m_accountNickname)
        : QStringLiteral("登录 / 账号");
    m_accountName->setText(name);
    m_accountRow->setToolTip(m_accountLoggedIn
        ? QStringLiteral("%1 · 账号已登录").arg(SourceCatalog::instance()->sourceName(sid))
        : QStringLiteral("登录 %1").arg(SourceCatalog::instance()->sourceName(sid)));
}

void ShellWindow::buildPages()
{
    m_home = new SourceHomePage(m_pages);
    m_pages->addWidget(m_home);

    m_search = new SearchPage(m_pages);
    m_pages->addWidget(m_search);

    m_pages->addWidget(new QWidget(m_pages));   // PageLyric 页号占位

    // 页面注册顺序决定堆栈位置。
    m_discover = new BrowsePage(m_pages);
    m_pages->addWidget(m_discover);

    m_liked = new LikedPage(m_pages);
    m_pages->addWidget(m_liked);

    m_account = new AccountPage(m_pages);
    m_pages->addWidget(m_account);

    m_browse = new BrowsePage(m_pages);
    m_pages->addWidget(m_browse);

    m_detail = new PlaylistDetailPage(m_pages);
    m_pages->addWidget(m_detail);

    // 请求可能早于入栈，也可能在切走后才回包。始终只投影当前页面。
    const auto syncLoading = [this] {
        const auto *page = qobject_cast<OnlinePage *>(m_pages->currentWidget());
        m_titleBar->setPageLoading(page && page->loading());
    };
    connect(m_pages, &QStackedWidget::currentChanged, this, syncLoading);
    for (auto *page : m_pages->findChildren<OnlinePage *>(Qt::FindDirectChildrenOnly))
        connect(page, &OnlinePage::loadingChanged, this, syncLoading);

    connect(m_discover, &BrowsePage::pageRequested, this,
            [this](const QString &page) { openBrowse(page); });
    connect(m_discover, &BrowsePage::cardOpenRequested, this,
            &ShellWindow::openBrowseCard);
    connect(m_discover, &BrowsePage::artistSearchRequested, this,
            [this](const QString &name) {
                submitSearch(name);
            });
    connect(m_browse, &BrowsePage::pageRequested, this,
            [this](const QString &page) { openBrowse(page); });
    connect(m_browse, &BrowsePage::cardOpenRequested, this,
            &ShellWindow::openBrowseCard);
    connect(m_browse, &BrowsePage::artistSearchRequested, this,
            [this](const QString &name) {
                submitSearch(name);
            });

    // All local routes share a single stacked container.
    m_localContainer = new LocalLibraryContainer(m_pages);
    m_pages->addWidget(m_localContainer);
    m_favoritesPage = new FavoritesPage(m_pages);
    m_pages->addWidget(m_favoritesPage);

    m_webdavPage = makeWebDavPage(m_pages);
    m_pages->addWidget(m_webdavPage);
    m_downloadPage = makeDownloadsPage(m_pages);
    m_pages->addWidget(m_downloadPage);

    // 设置页属于根栈，不占用主视图的页号。
    m_settings = new SettingsPage(m_rootStack);
    new SidebarGestures(m_settings->navList()->parentWidget(), m_titleBar);

    // 歌词宿主与播放条共用覆盖层。

    // 本地模式扫描状态 → 面包屑"正在扫描…"；曲库统计变化 → 面包屑跟随
    connect(m_localContainer, &LocalLibraryContainer::scanningChanged, this,
            [this](bool) { updateBreadcrumb(); });
    connect(m_localContainer, &LocalLibraryContainer::statsChanged, this,
            [this] { updateBreadcrumb(); });
    connect(m_localContainer, &LocalLibraryContainer::viewChanged, this, [this] {
        selectCurrentNavRow();
        updateBreadcrumb();
    });
    connect(m_localContainer, &LocalLibraryContainer::homeViewRequested, this,
            [this](int view) { navigateTo(localPage(view)); });
    connect(m_localContainer, &LocalLibraryContainer::detailOpening, this, &ShellWindow::navPush);
    const auto changeKind = [this](const QString &kind) {
        submitSearch(m_searchRoutes.value(searchScope()).query, kind);
    };
    connect(m_localContainer, &LocalLibraryContainer::searchKindRequested, this, changeKind);
    connect(m_search, &SearchPage::searchKindRequested, this, changeKind);

    connect(m_home, &SourceHomePage::pageRequested, this,
            [this](const QString &page) { openBrowse(page); });
    connect(m_home, &SourceHomePage::cardOpenRequested, this,
            &ShellWindow::openBrowseCard);
    connect(m_home, &SourceHomePage::artistSearchRequested, this,
            [this](const QString &name) {
                submitSearch(name);
            });
    // 我喜欢：播放走 searchSongsResults 管线（MusicApi.playSong）+ 歌手链接
    connect(m_liked, &LikedPage::playRequested, this, [](const QVariantMap &row) {
        MusicApiService::instance()->playSong(row, -1);
    });
    connect(m_liked, &LikedPage::artistOpenRequested, this, &ShellWindow::openArtist);
    connect(m_liked, &LikedPage::artistSearchRequested, this,
            [this](const QString &name) {
                submitSearch(name);
            });
    // 账户页：播放/歌单/歌手路由
    connect(m_account, &AccountPage::playRequested, this, [](const QVariantMap &row) {
        MusicApiService::instance()->playSong(row, -1);
    });
    connect(m_account, &AccountPage::playlistOpenRequested, this,
            [this](const QString &id, const QString &title, const QString &cover, bool mine) {
                navPush();
                m_detail->openPlaylist(id, title, cover, mine, false);
                switchPage(PagePlaylistDetail);
            });
    connect(m_account, &AccountPage::artistOpenRequested, this, &ShellWindow::openArtist);
    connect(m_account, &AccountPage::artistSearchRequested, this,
            [this](const QString &name) {
                submitSearch(name);
            });
    // 详情页行内歌手 → 歌手详情/搜索（行播放由 PlaylistDetailPage 页内分流）
    connect(m_detail, &PlaylistDetailPage::artistOpenRequested, this,
            &ShellWindow::openArtist);
    // 搜索页：播放 + 行内歌手链接
    connect(m_search, &SearchPage::cardOpenRequested, this, &ShellWindow::openBrowseCard);
    connect(m_search, &SearchPage::playRequested, this, [](const QVariantMap &row) {
        MusicApiService::instance()->playSong(row, -1);
    });
    connect(m_search, &SearchPage::artistSearchRequested, this,
            [this](const QString &name) {
                submitSearch(name);
            });
    connect(m_backBtn, &QWButton::clicked, this, &ShellWindow::navGoBack);
    connect(m_forwardBtn, &QWButton::clicked, this, &ShellWindow::navGoForward);
    connect(m_settingsBtn, &QWButton::clicked, this, [this] { openSettingsView(); });
}

void ShellWindow::closeLoginDialog()
{
    if (m_loginDialog) {
        m_loginDialog->finish();
        m_loginDialog.clear();
    }
}

void ShellWindow::openLyricPage()
{
    // 先加载歌词场景，再将播放条移入覆盖层并启动滑入动画。
    if (m_rootStack->currentWidget() == m_settings)
        closeSettingsView();
    // 在 QML 创建背景前注入当前封面的颜色，首帧也能使用正确的配色。
    m_lyricHost->openLyrics({
        {QStringLiteral("hostMainColor"), m_stageColor1},
        {QStringLiteral("hostSecondColor"), m_stageColor2},
        {QStringLiteral("hostThirdColor"), m_stageColor3},
        {QStringLiteral("hostOpenTranslate"), m_lyricTranslateOpen}
    });
    if (m_playBar->parentWidget() != m_lyricOverlay && m_mainRightLayout) {
        m_mainRightLayout->removeWidget(m_playBar);
        setPlayBarLyricOverlayMode(true);   // QSS 半透明 token 底（覆盖态）
    }
    m_lyricOverlay->openPage();   // reparent 播放条 + 贴底几何 + 滑入动画
    syncStageHostState();         // 取色三色/hideHeight/翻译开关 → 舞台注入
    m_playBar->setLyricPageOpen(true);
    // 沉浸模式隐藏左侧导航，保留全屏和设置按钮。
    m_titleBar->setImmersive(true, true);
    qInfo().noquote() << QStringLiteral("[nav] lyric page open (overlay slide 420ms)");
}

void ShellWindow::closeLyricPage()
{
    if (!m_lyricHost->isOpen() && !(m_lyricOverlay && m_lyricOverlay->active()))
        return;
    // 滑出期间保留画面。中途反向展开时复用同一个场景。
    m_lyricHost->setStyleOpen(false);
    m_lyricOverlay->closePage();   // 420ms 滑出；finished → 播放条回位（见 ctor）
    m_playBar->setLyricPageOpen(false);
    // 关闭歌词页时一并关闭附属弹窗。
    if (m_lyricThemeDialog && m_lyricThemeDialog->isVisible())
        m_lyricThemeDialog->reject();
    m_titleBar->setImmersive(false);
    qInfo() << "[nav] lyric page close (slide out 420ms)";
}

void ShellWindow::syncStageHostState()
{
    QObject *root = m_lyricHost ? m_lyricHost->stageRootItem() : nullptr;
    if (!root)
        return;
    root->setProperty("hostHideHeight",
                      m_lyricOverlay ? m_lyricOverlay->hideOffset() : 0);
    root->setProperty("hostOpenTranslate", m_lyricTranslateOpen);
    root->setProperty("hostMainColor", m_stageColor1);
    root->setProperty("hostSecondColor", m_stageColor2);
    root->setProperty("hostThirdColor", m_stageColor3);
}

void ShellWindow::setPlayBarLyricOverlayMode(bool overlay)
{
    // 通过 lyricOverlay 属性切换播放条的半透明背景。
    m_playBar->setProperty("lyricOverlay", overlay);
    m_playBar->style()->unpolish(m_playBar);
    m_playBar->style()->polish(m_playBar);
    m_playBar->update();
}

void ShellWindow::animateStageColors(const QColor &c1, const QColor &c2,
                                     const QColor &c3)
{
    if (!m_stageColorAnime)
        return;
    const QColor from1 = m_stageColor1, from2 = m_stageColor2, from3 = m_stageColor3;
    m_stageColorAnime->stop();
    m_stageColorAnime->setStartValue(0.0);
    m_stageColorAnime->setEndValue(1.0);
    disconnect(m_stageColorLerp);
    m_stageColorLerp = connect(m_stageColorAnime, &QVariantAnimation::valueChanged,
                               this, [this, from1, from2, from3, c1, c2, c3](
                                          const QVariant &value) {
        const qreal t = value.toReal();
        const auto mix = [](const QColor &a, const QColor &b, qreal t) {
            return QColor(int(a.red() + (b.red() - a.red()) * t),
                          int(a.green() + (b.green() - a.green()) * t),
                          int(a.blue() + (b.blue() - a.blue()) * t));
        };
        m_stageColor1 = mix(from1, c1, t);
        m_stageColor2 = mix(from2, c2, t);
        m_stageColor3 = mix(from3, c3, t);
        syncStageHostState();
    });
    m_stageColorAnime->start();
}

void ShellWindow::rebuildNav()
{
    // 从活动音源读取已本地化的导航项。首页和喜欢使用专用页面，
    // 电台映射到 fm，其他页面交给浏览页。固定导航由 buildBottomNav 创建。
    struct NavRow { QString label; QString payload; QString icon; };
    QList<NavRow> rows;
    if (m_localMode) {
        rows = {
            { QStringLiteral("首页"), navRowPayload(PageLocalHome), QStringLiteral("home") },
            { QStringLiteral("歌曲"), navRowPayload(PageLocalSongs), QStringLiteral("music") },
            { QStringLiteral("专辑"), navRowPayload(PageLocalAlbums), QStringLiteral("disc") },
            { QStringLiteral("歌手"), navRowPayload(PageLocalArtists), QStringLiteral("user") },
            { QStringLiteral("我喜欢的音乐"), navRowPayload(PageLocalLiked), QStringLiteral("heart") },
            { QStringLiteral("我的歌单"), navRowPayload(PageLocalPlaylists), QStringLiteral("list-music") },
            { QStringLiteral("文件夹"), navRowPayload(PageLocalFolders), QStringLiteral("folder") },
        };
    } else {
        const QString sid = SourceCatalog::instance()->currentSourceId();
        const QVariantList nav = sid.isEmpty()
            ? QVariantList() : SourceCatalog::instance()->navigationOf(sid);
        bool hasPlaylistsEntry = false;
        for (const QVariant &entry : nav) {
            const QVariantMap item = entry.toMap();
            const QString builtin = item.value(QStringLiteral("builtin")).toString();
            const QString page = item.value(QStringLiteral("page")).toString();
            QString title = item.value(QStringLiteral("title")).toString();
            const auto icon = Browse::navigationIcon(item, QStringLiteral("music"));
            if (builtin == QLatin1String("home")) {
                rows.append({ title.isEmpty() ? QStringLiteral("首页") : title,
                              navRowPayload(PageSourceHome), icon });
            } else if (builtin == QLatin1String("liked")) {
                rows.append({ title.isEmpty() ? QStringLiteral("我喜欢的音乐") : title,
                              navRowPayload(PageLiked), icon });
            } else if (builtin == QLatin1String("stations")) {
                // 私人电台通过插件的 fm 页面加载。
                rows.append({ title.isEmpty() ? QStringLiteral("私人FM") : title,
                              navRowBrowse(QStringLiteral("fm")), icon });
            } else if (!page.isEmpty()) {
                hasPlaylistsEntry = hasPlaylistsEntry || page == QLatin1String("me")
                    || page == QLatin1String("playlists");
                rows.append({ title, navRowBrowse(page), icon });
            } else {
                // 跳过宿主不支持的内置页面。
                qInfo().noquote() << QStringLiteral(
                    "[nav] sidebar builtin=%1 skipped（无对应页）").arg(builtin);
            }
        }
        if (rows.isEmpty() && !sid.isEmpty()) {
            // 目录未提供导航项时使用默认列表。
            rows.append({ QStringLiteral("首页"), navRowPayload(PageSourceHome),
                          QStringLiteral("home") });
        }
        if (!hasPlaylistsEntry && !sid.isEmpty())
            rows.append({ QStringLiteral("我的歌单"),
                          navRowBrowse(QStringLiteral("me")),
                          QStringLiteral("list-music") });
    }

    if (m_searchRoutes.contains(searchScope()))
        rows.append({ tr("搜索结果"), navRowPayload(m_localMode ? PageLocalSearch : PageSearch), "search" });

    const QSignalBlocker blocker(m_navList);
    m_navList->clear();
    for (const NavRow &row : rows) {
        m_navList->addNav(row.label, row.payload, row.icon);
        if (QListWidgetItem *item = m_navList->item(m_navList->count() - 1))
            item->setData(Qt::UserRole + 1, row.label);   // 动态行标题随路由
    }
    m_navList->setCurrentRow(0);
    selectCurrentNavRow();
    m_modeToggle->setIconName(m_localMode ? QStringLiteral("headphones")
                                          : QStringLiteral("server"));
    const auto *catalog = SourceCatalog::instance();
    const bool selected = catalog->isEnabled(catalog->currentSourceId());
    m_modeToggle->setEnabled(!m_localMode || selected);
    m_modeToggle->setToolTip(!m_localMode ? tr("切换到本地音乐库")
                             : selected ? tr("切换到音乐源")
                             : !catalog->ready() ? tr("正在加载音乐源")
                             : catalog->sources().isEmpty() ? tr("请先安装音乐源插件")
                             : catalog->sourceIds().isEmpty() ? tr("请先启用音乐源插件")
                             : tr("请先选择音乐源"));
    // 账号组件只在音源模式可见（账号属音源域；本地库无登录态）
    m_accountRow->setVisible(!m_localMode);
}

// 切换一级导航时清空当前浏览页的下钻路径。
void ShellWindow::openSourceNav(const QString &key, const QString &title)
{
    if (key == QLatin1String("home")) {
        navigateTo(PageSourceHome);
        return;
    }
    if (key == QLatin1String("liked")) {
        navigateTo(PageLiked);
        return;
    }
    const QStringList target{ key };
    if (m_pages->currentIndex() == PageBrowse && m_browseStack == target)
        return;
    navPush();
    m_browseTitles.insert(key, title);
    m_browseStack = target;
    switchPage(PageBrowse);
}

void ShellWindow::openPage(int pageId)
{
    navigateTo(static_cast<PageId>(pageId));
}

// A page id, unlike a stack index, is stable across both navigation modes.
// Folder management was added after the shared bottom tabs and detail slots.
ShellWindow::PageId ShellWindow::localPage(int view)
{
    if (view == LocalLibraryContainer::SearchView)
        return PageLocalSearch;
    if (view == LocalLibraryContainer::FolderView)
        return PageLocalFolders;
    Q_ASSERT(view >= 0 && view <= PageLocalPlaylists - PageLocalHome);
    return static_cast<PageId>(PageLocalHome + view);
}

int ShellWindow::localView(PageId page)
{
    if (page == PageLocalSearch)
        return LocalLibraryContainer::SearchView;
    if (page == PageLocalFolders)
        return LocalLibraryContainer::FolderView;
    return page >= PageLocalHome && page <= PageLocalPlaylists ? page - PageLocalHome : -1;
}

ShellWindow::NavSnap ShellWindow::navSnapshot() const
{
    NavSnap snap;
    // 快照保存 PageId，不能直接使用堆栈位置。本地库多个页面共用同一个控件。
    const int idx = m_pages->currentIndex();
    const bool inLocal = m_localContainer
        && idx == m_pages->indexOf(m_localContainer);
    if (inLocal) {
        snap.page = localPage(m_localContainer->currentView());
        snap.detailKind = m_localContainer->detailKind();
        snap.detailKey = m_localContainer->detailKey();
        snap.detailName = m_localContainer->detailName();
    } else if (m_favoritesPage && idx == m_pages->indexOf(m_favoritesPage))
        snap.page = static_cast<int>(PageFavorites);
    else if (m_webdavPage && idx == m_pages->indexOf(m_webdavPage))
        snap.page = static_cast<int>(PageWebDav);
    else if (m_downloadPage && idx == m_pages->indexOf(m_downloadPage))
        snap.page = static_cast<int>(PageDownloads);
    else
        snap.page = idx;
    snap.browse = m_browseStack;
    if (snap.page == PageSearch || snap.page == PageLocalSearch) {
        const auto route = m_searchRoutes.value(searchScope());
        snap.search = route.query;
        snap.searchKind = route.kind;
    }
    snap.localMode = m_localMode;
    snap.src = SourceCatalog::instance()->currentSourceId();
    return snap;
}

void ShellWindow::navPush()
{
    if (m_navRestoring)
        return;
    const NavSnap snap = navSnapshot();
    // 重复导航到同一状态时不写入历史。
    if (!m_backHist.isEmpty() && m_backHist.last() == snap)
        return;
    m_backHist.append(snap);
    m_fwdHist.clear();
    updateNavButtons();
    qInfo().noquote() << QStringLiteral("[nav] push depth=%1 page=%2")
                             .arg(QString::number(m_backHist.size()),
                                  QString::number(snap.page));
}

void ShellWindow::navApply(const NavSnap &snap)
{
    m_navRestoring = true;
    // 恢复页面前先切回快照中的音源。
    auto *catalog = SourceCatalog::instance();
    if (catalog->isEnabled(snap.src))
        catalog->setCurrentSourceId(snap.src);
    // 切回目标库后再恢复它的搜索词与分类。
    if (snap.localMode != m_localMode) {
        m_localMode = snap.localMode;
        Config::instance()->set_libraryMode(m_localMode ? QStringLiteral("local")
                                                        : QStringLiteral("source"));
        syncSearchInput();
        rebuildNav();
    }
    m_browseStack = snap.browse;
    if (!snap.search.isEmpty()) {
        m_searchRoutes.insert(searchScope(), {snap.search, snap.searchKind});
        rebuildNav();
    }
    switchPage(static_cast<PageId>(snap.page));
    if (!snap.detailKind.isEmpty())
        m_localContainer->restoreDetail(snap.detailKind, snap.detailKey, snap.detailName);
    m_navRestoring = false;
}

void ShellWindow::navGoBack()
{
    if (m_backHist.isEmpty())
        return;
    m_fwdHist.append(navSnapshot());
    const NavSnap snap = m_backHist.takeLast();
    qInfo().noquote() << QStringLiteral("[nav] back depth=%1 fwd=%2 page=%3")
                             .arg(QString::number(m_backHist.size()),
                                  QString::number(m_fwdHist.size()),
                                  QString::number(snap.page));
    navApply(snap);
}

void ShellWindow::navGoForward()
{
    if (m_fwdHist.isEmpty())
        return;
    m_backHist.append(navSnapshot());
    const NavSnap snap = m_fwdHist.takeLast();
    qInfo().noquote() << QStringLiteral("[nav] forward depth=%1 fwd=%2 page=%3")
                             .arg(QString::number(m_backHist.size()),
                                  QString::number(m_fwdHist.size()),
                                  QString::number(snap.page));
    navApply(snap);
}

void ShellWindow::updateNavButtons()
{
    // 后退按钮始终保留位置，不可用时置灰。
    m_backBtn->setEnabled(!m_backHist.isEmpty());
    m_titleBar->setForwardAvailable(!m_fwdHist.isEmpty());
}

void ShellWindow::selectCurrentNavRow()
{
    const QSignalBlocker blocker(m_navList);
    QString payload;
    const int page = m_pages->currentIndex();
    if (page == PageBrowse && !m_browseStack.isEmpty())
        payload = navRowBrowse(m_browseStack.last());
    else if (page == PageDiscover)
        payload = navRowBrowse(QStringLiteral("discover"));
    else if (m_localMode && m_localContainer
             && page == m_pages->indexOf(m_localContainer))
        payload = m_localContainer->isDetailOpen() ? QString()
            : navRowPayload(localPage(m_localContainer->currentView()));
    else if (page == PageSourceHome || page == PageLiked || page == PageSearch)
        payload = navRowPayload(page);
    if (!m_navList->selectNav(payload)) {
        // 无匹配条目（详情页/无对应 browse 条目）：整组不点亮
        m_navList->setCurrentRow(-1);
    }
    // 底部固定 tab 选中（收藏/WebDAV/下载；插件行无选中态）
    const QSignalBlocker bottomBlocker(m_bottomNav);
    QString bottom;
    if (page == m_pages->indexOf(m_favoritesPage))
        bottom = navRowPayload(PageFavorites);
    else if (page == m_pages->indexOf(m_webdavPage))
        bottom = navRowPayload(PageWebDav);
    else if (page == m_pages->indexOf(m_downloadPage))
        bottom = navRowPayload(PageDownloads);
    if (!bottom.isEmpty())
        m_bottomNav->selectNav(bottom);
    else
        m_bottomNav->setCurrentRow(-1);
}

void ShellWindow::switchPage(PageId id)
{
    m_suggestions->dismiss();
    if (id == PageSearch || id == PageLocalSearch)
        showSearch(id);
    // 根据已注册的控件查找堆栈位置，避免把 PageId 当成下标。
    int index = static_cast<int>(id);
    if (const int view = localView(id); view >= 0) {
        m_localContainer->showView(view);
        index = m_pages->indexOf(m_localContainer);
    } else if (id == PageFavorites) {
        index = m_pages->indexOf(m_favoritesPage);
    } else if (id == PageWebDav) {
        index = m_pages->indexOf(m_webdavPage);
    } else if (id == PageDownloads) {
        index = m_pages->indexOf(m_downloadPage);
    }
    // Sidebar, drill-down and history share the same freshness check.
    if (id == PageBrowse && !m_browseStack.isEmpty())
        m_browse->openPage(m_browseStack.last(), m_browseTitles.value(m_browseStack.last()));
    m_pages->setCurrentIndex(index);
    updateBreadcrumb();
    // 侧栏选中态跟随（歌词页可由播放条/其它入口进入；插件行无选中态）
    selectCurrentNavRow();
    updateNavButtons();
    qInfo().noquote() << QStringLiteral("[nav] page=%1 title=%2 browseDepth=%3")
                             .arg(QString::number(static_cast<int>(id)),
                                  pageTitle(id), QString::number(m_browseStack.size()));
    if (!m_localMode) {
        switch (id) {
        case PageSourceHome:
            m_home->open();
            break;
        case PageDiscover:
            m_discover->openPage(QStringLiteral("discover"), tr("发现"));
            break;
        case PageLiked:
            m_liked->refresh();
            break;
        case PageAccount:
            m_account->refresh();
            break;
        default:
            break;
        }
    }
}

void ShellWindow::navigateTo(PageId id)
{
    const NavSnap current = navSnapshot();
    if (current.page == id && current.detailKind.isEmpty())
        return;
    navPush();
    switchPage(id);
}

void ShellWindow::toggleLibraryMode()
{
    const auto *catalog = SourceCatalog::instance();
    if (m_localMode && !catalog->isEnabled(catalog->currentSourceId()))
        return;
    navPush();
    Config::instance()->set_libraryMode(m_localMode ? QStringLiteral("source")
                                                    : QStringLiteral("local"));
}

void ShellWindow::syncLibraryMode()
{
    refreshAccountRow();
    // 启动时目录晚于配置到达，先显示本地库，保留用户偏好直到当前音源就绪。
    const auto *catalog = SourceCatalog::instance();
    const bool local = Config::instance()->libraryMode() != QLatin1String("source")
        || !catalog->isEnabled(catalog->currentSourceId());
    const bool changed = m_localMode != local;
    m_localMode = local;
    syncSearchInput();
    rebuildNav();
    if (m_navRestoring)
        return;
    if (!m_localMode)
        resetOnlineView();
    else if (changed)
        switchPage(PageLocalHome);
}

void ShellWindow::resetOnlineView()
{
    // 切换音源后清空搜索和浏览状态。重置操作无需写入历史。
    m_browseStack.clear();
    m_search->clearResults();
    m_detail->reset();
    updateNavButtons();
    m_browseTitles.clear();
    if (!m_localMode)
        switchPage(PageSourceHome);
}

void ShellWindow::openBrowse(const QString &page, const QString &title)
{
    if (page.isEmpty())
        return;
    // 同路由去重：已在 Browse 页且栈顶就是该页（重复点击同一 morePage 不入栈）
    if (m_pages->currentIndex() == PageBrowse && !m_browseStack.isEmpty()
        && m_browseStack.last() == page)
        return;
    navPush();
    m_browseStack.append(page);
    if (!title.isEmpty())
        m_browseTitles.insert(page, title);
    switchPage(PageBrowse);
}

void ShellWindow::openBrowseCard(const QVariantMap &card)
{
    const QString kind = card.value(QStringLiteral("kind")).toString();
    const QString hash = card.value(QStringLiteral("hash")).toString();
    const QString title = card.value(QStringLiteral("title")).toString();
    const QString cover = card.value(QStringLiteral("cover")).toString();
    if (kind == QLatin1String("links")) {
        openBrowse(hash, title);   // 带封面链接（排行榜等）→ browse 子页
        return;
    }
    const QString detailKind = Browse::detailKind(kind);
    if (detailKind == QLatin1String("playlist")) {
        navPush();
        m_detail->openPlaylist(hash, title, cover,
                               card.value(QStringLiteral("mine")).toBool(),
                               card.value(QStringLiteral("saved")).toBool());
        switchPage(PagePlaylistDetail);
        return;
    }
    navPush();
    m_detail->openBrowseDetail(detailKind, hash, title, cover);
    switchPage(PagePlaylistDetail);
}

void ShellWindow::openArtist(const QString &artistId, const QString &name)
{
    if (artistId.isEmpty()) {
        // 缺 id → 转搜索（保底）
        submitSearch(name);
        return;
    }
    navPush();
    m_detail->openArtist(artistId, name, QString());
    switchPage(PagePlaylistDetail);
}

QString ShellWindow::pageTitle(PageId id) const
{
    switch (id) {
    case PageSourceHome: return QStringLiteral("首页");
    case PageSearch: return QStringLiteral("搜索结果");
    case PageLocalSearch: return QStringLiteral("本地库 · 搜索结果");
    case PageLyric: return QStringLiteral("歌词");
    case PageDiscover: return QStringLiteral("发现");
    case PageLiked: return QStringLiteral("我喜欢的音乐");
    case PageAccount: return QStringLiteral("账户");
    case PageBrowse: return QStringLiteral("浏览");
    case PagePlaylistDetail: return QStringLiteral("详情");
    case PageLocalHome: return QStringLiteral("本地库 · 首页");
    case PageLocalSongs: return QStringLiteral("本地库 · 歌曲");
    case PageLocalAlbums: return QStringLiteral("本地库 · 专辑");
    case PageLocalArtists: return QStringLiteral("本地库 · 歌手");
    case PageLocalLiked: return QStringLiteral("本地库 · 我喜欢的音乐");
    case PageLocalPlaylists: return QStringLiteral("本地库 · 我的歌单");
    case PageLocalFolders: return QStringLiteral("本地库 · 文件夹");
    case PageFavorites: return QStringLiteral("收藏");
    case PageWebDav: return QStringLiteral("WebDAV");
    case PageDownloads: return QStringLiteral("下载");
    default: return QString();
    }
}

void ShellWindow::updateBreadcrumb()
{
    if (!m_breadcrumb)
        return;
    const int current = m_pages->currentIndex();
    QString text;
    // 由实际页面控件反查标题，浏览页使用音源导航项的标题。
    if (m_favoritesPage && current == m_pages->indexOf(m_favoritesPage))
        text = QStringLiteral("收藏");
    else if (m_webdavPage && current == m_pages->indexOf(m_webdavPage))
        text = QStringLiteral("WebDAV");
    else if (m_downloadPage && current == m_pages->indexOf(m_downloadPage))
        text = QStringLiteral("下载");
    else if (current == PageSearch && !m_search->keyword().isEmpty())
        text = QStringLiteral("搜索 · %1").arg(m_search->keyword());
    else if (current == PageBrowse && !m_browseStack.isEmpty())
        text = m_browseTitles.value(m_browseStack.last(), QStringLiteral("浏览"));
    else
        text = pageTitle(static_cast<PageId>(current));
    if (m_localContainer && m_pages->currentWidget() == m_localContainer) {
        text = pageTitle(localPage(m_localContainer->currentView()));
        if (m_localContainer->isDetailOpen())
            text += QStringLiteral(" · ") + m_localContainer->detailName();

        if (m_localContainer->isScanning())
            text += QStringLiteral(" · 正在扫描…");
    }
    m_breadcrumb->setText(text);
}

void ShellWindow::openCurrentFavoritePicker()
{
    if (!isVisible() || isMinimized() || QApplication::activePopupWidget()
        || QWDialogHost::instance()->totalDepth() || m_lyricHost->styleActive())
        return;
    m_playBar->openFavoritePicker();
}

void ShellWindow::keyPressEvent(QKeyEvent *event)
{
    // 对话框优先处理 Esc，其次依次退出歌词、设置和当前导航页。
    if (event->key() == Qt::Key_Escape) {
        if (QWDialogHost::instance()->totalDepth() > 0)
            return QMainWindow::keyPressEvent(event);
        if (m_lyricHost->styleActive()) {
            m_lyricHost->setStyleOpen(false);
            event->accept();
            return;
        }
        if (m_lyricOverlay && m_lyricOverlay->active()) {
            closeLyricPage();
            event->accept();
            return;
        }
        if (m_rootStack->currentWidget() == m_settings) {
            closeSettingsView();
            event->accept();
            return;
        }
        if (!m_backHist.isEmpty()) {
            navGoBack();
            event->accept();
            return;
        }
    }
    QMainWindow::keyPressEvent(event);
}
