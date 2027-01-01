// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "TrackMenuProbe.h"
#include "cpp/FolderModel.h"
#include "cpp/playback/Playback.h"
#include "widgets/pages/PageKit.h"
#include "widgets/shell/LyricOverlayWidget.h"
#include "api/SourceCatalog.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/local/FavoritesPage.h"
#include "widgets/local/LocalLibraryPages.h"
#include "widgets/pages/AccountPage.h"
#include "widgets/pages/BrowsePage.h"
#include "widgets/pages/LikedPage.h"
#include "widgets/pages/PlaylistDetailPage.h"
#include "widgets/pages/SongListView.h"
#include "widgets/pages/settings/SettingsPage.h"
#include "widgets/shell/LyricDialogs.h"
#include "widgets/shell/LyricPageHost.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/ShellWindow.h"
#include "widgets/shell/TitleBarWidget.h"
#include <QWKWidgets/widgetwindowagent.h>
#include "widgets/controls/QWToolTip.h"
#include "../Dlg85.inc"
#include "SearchChecks.inc"
#include "SuggestionChecks.inc"

// ─────────────────────────── 验收驱动 ───────────────────────────

void ShellWindow::runB6aDriver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_B6A_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-b6a-shots"));
    qInfo() << "[b6a] driver start" << mode << dir;

    // 断言糖：[b6a] CHECK name=ok/FAIL 落日志（截图外的事实核）
    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << QStringLiteral("[b6a] CHECK %1 = %2")
                                 .arg(name, ok ? QStringLiteral("ok")
                                               : QStringLiteral("FAIL"));
    };

    const auto shot = [this, dir, check](const QString &name) {
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        const bool saved = grab().save(path);
        check(name + QStringLiteral("-saved"), saved);
        if (saved)
            qInfo() << "[b6a] shot" << name;
        else
            qWarning() << "[b6a] shot FAILED" << path;
    };

    // 目录与滑入动画均异步就绪。超时照常取证并执行断言，不能静默跳过。
    const auto afterReady = [this](int minMs, int maxMs, auto ready, auto run) {
        auto *poll = new QTimer(this);
        QElapsedTimer elapsed;
        elapsed.start();
        connect(poll, &QTimer::timeout, this, [=] {
            const auto ms = elapsed.elapsed();
            if (ms < minMs || (ms < maxMs && !ready()))
                return;
            poll->stop();
            poll->deleteLater();
            run();
        });
        poll->start(100);
    };
    const auto catalogReady = [this] { return m_navList->count() > 0; };
    const auto routes = [](const QWNavList *list) {
        QStringList ids;
        for (int i = 0; i < list->count(); ++i)
            ids << list->item(i)->data(Qt::UserRole).toString();
        return ids;
    };

    if (mode == "search" || mode == "suggest" || mode == "focus") {
        afterReady(500, 3500, catalogReady, [this, dir, mode] {
            if (mode == "focus")
                checkSearchFocus(this);
            else if (mode == "suggest")
                checkSearchSuggestions(this, m_modeToggle, dir);
            else
                checkSidebarSearch(this, m_navList, m_modeToggle, dir);
            QApplication::quit();
        });
        return;
    }

    if (mode == "titles") {
        afterReady(500, 3500, catalogReady, [this, check, shot] {
            const auto probe = [check](QWidget *page, const QString &name,
                                       const QString &object = "pageTitle") {
                QWidget *label = nullptr;
                QElapsedTimer elapsed;
                elapsed.start();
                do {
                    QEventLoop loop;
                    QTimer::singleShot(20, &loop, &QEventLoop::quit);
                    loop.exec();
                    for (auto *child : page->findChildren<QWidget *>(object)) {
                        if (child->isVisible()) {
                            label = child;
                            break;
                        }
                    }
                } while (!label && elapsed.elapsed() < 1500);
                const int y = label ? label->mapTo(page, QPoint()).y() : -1;
                qInfo() << "[pad79]" << name << y << (label ? label->height() : -1);
                const auto *text = qobject_cast<QLabel *>(label);
                check(name + "-top", y == 12 && (object == "downloadTabs"
                        || (text && text->alignment().testFlag(Qt::AlignTop))));
            };
            probe(m_pages->currentWidget(), "home");
            openBrowse("daily");
            probe(m_pages->currentWidget(), "daily");
            for (auto id : {PageSearch, PageLiked, PageAccount, PageFavorites, PageWebDav, PageDownloads}) {
                switchPage(id);
                probe(m_pages->currentWidget(), pageTitle(id),
                      id == PageDownloads ? "downloadTabs" : "pageTitle");
            }
            toggleLibraryMode();
            for (int i = PageLocalHome; i <= PageLocalPlaylists; ++i) {
                switchPage(PageId(i));
                probe(m_localContainer, QStringLiteral("local-%1").arg(i));
            }
            switchPage(PageLocalFolders);
            probe(m_localContainer, "folders");
            shot("local-header");
            openSettingsView(0);
            for (int i = 0; i < 8; ++i) {
                m_settings->showSection(i);
                probe(m_settings, QStringLiteral("settings-%1").arg(i));
            }
            QApplication::quit();
        });
        return;
    }

    if (mode == "layers" && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1) {
        afterReady(600, 3500, catalogReady, [this, dir] {
            checkDialogLayers(this, dir);
            checkPluginLayers(this, dir);
            QApplication::quit();
        });
        return;
    }
    if (mode == "history" || mode == "history-core") {
        if (qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") != 1)
            return;
        QTimer::singleShot(500, this, [this, check, shot, mode, routes] {
            if (!m_localMode)
                toggleLibraryMode();
            auto *lib = m_localContainer;
            auto wait = [](auto ready) {
                QElapsedTimer time;
                time.start();
                while (!ready() && time.elapsed() < 4500) {
                    QEventLoop loop;
                    QTimer::singleShot(20, &loop, &QEventLoop::quit);
                    loop.exec();
                }
                return ready();
            };
            lib->registerFolders(qEnvironmentVariable("WANMUSIC_B3_MUSIC_DIRS").split(';', Qt::SkipEmptyParts));
            const auto *rows = lib->aggregator()->allModel();
            const bool haveRows = wait([&] { return !lib->isScanning() && rows->rowCount() >= 2; });
            check("library", haveRows);
            if (!haveRows)
                return QApplication::quit();
            const auto track = rows->rows().first();
            const auto initial = m_backHist.size();
            for (int view = 1; view <= 5; ++view) {
                if (mode == "history") {
                    auto *link = lib->findChild<QWChipButton *>("localHomeView" + QString::number(view));
                    check("link-" + QString::number(view), link && link->isVisible());
                    if (link)
                        link->click();
                } else {
                    emit lib->homeViewRequested(view);
                }
                check("push-" + QString::number(view), m_backHist.size() == initial + 1
                      && lib->currentView() == view && m_fwdHist.isEmpty());
                m_backBtn->click();
                check("back-home-" + QString::number(view), lib->currentView() == 0);
                m_forwardBtn->click();
                check("forward-" + QString::number(view), lib->currentView() == view);
                m_backBtn->click();
            }
            if (mode == "history") {
                const int folders = routes(m_navList).indexOf(navRowPayload(PageLocalFolders));
                m_navList->setCurrentRow(folders);
                check("folder-nav", folders >= 0 && lib->currentView() == LocalLibraryContainer::FolderView);
                m_backBtn->click();
                m_forwardBtn->click();
                check("folder-forward", lib->currentView() == LocalLibraryContainer::FolderView);
                shot("folders");
                m_backBtn->click();
            }
            for (auto kind : {QStringLiteral("album"), QStringLiteral("artist")}) {
                auto id = kind == "artist" ? PageLocalArtists : PageLocalAlbums;
                navigateTo(id);
                auto name = kind == "artist" ? track.artistNames().first() : track.groupAlbum();
                const auto depth = m_backHist.size();
                lib->openGroupDetail(kind, name);
                check(kind + "-entered", lib->isDetailOpen() && lib->detailKey() == name
                      && m_backHist.size() == depth + 1 && QWDialogHost::instance()->totalDepth() == 0);
                bool extra = false;
                for (auto *b : lib->findChildren<QAbstractButton *>())
                    extra |= b->isVisible() && b->toolTip().contains("返回");
                check(kind + "-one-back", !extra);
                if (kind == "album")
                    shot("album");
                QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                QApplication::sendEvent(this, &esc);
                check(kind + "-esc", !lib->isDetailOpen() && navSnapshot().page == id);
                m_forwardBtn->click();
                check(kind + "-forward", lib->detailKey() == name && lib->detailKind() == kind);
                navigateTo(PageFavorites);
                m_backBtn->click();
                check(kind + "-restore", m_pages->currentWidget() == lib && lib->detailKey() == name);
                navigateTo(id);
                check(kind + "-parent", !lib->isDetailOpen() && m_fwdHist.isEmpty());
                navigateTo(PageLocalHome);
            }
            QVector<HistoryEntry> history;
            for (const auto &row : rows->rows()) {
                HistoryEntry entry;
                entry.path = row.path;
                history.append(entry);
            }
            auto *pb = Playback::create(nullptr, nullptr);
            pb->history()->applyRemoteReset(history);
            auto *hero = lib->findChild<DailyFeatureCard *>();
            auto *artists = hero ? hero->findChild<QWidget *>("dailyArtists") : nullptr;
            check("recent-hero", artists && wait([&] { return artists->isVisible(); }));
            if (!artists)
                return QApplication::quit();
            const QPoint point(5, 10);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, point, artists->mapToGlobal(point), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                                  Qt::NoModifier);
                QApplication::sendEvent(artists, &event);
            }
            const auto artistName = track.artistNames().first();
            check("hero-artist-detail", lib->detailKind() == "artist" && lib->detailKey() == artistName
                  && !lib->currentDetailRows().isEmpty() && m_searchInput->text().isEmpty()
                  && !m_breadcrumb->text().contains("过滤") && !pb->count());
            QApplication::processEvents();
            shot("hero-artist");
            m_backBtn->click();
            check("hero-artist-back", hero->isVisible() && !lib->isDetailOpen());
            m_forwardBtn->click();
            check("hero-artist-forward", lib->detailKind() == "artist" && lib->detailKey() == artistName);
            m_backBtn->click();
            hero->click();
            check("recent-all", lib->detailKind() == "recent" && history.size() > LibraryAggregator::kHomeRows
                  && lib->currentDetailRows().size() == history.size()
                  && lib->currentDetailRows().constLast().path == history.constLast().path && !pb->count());
            QApplication::processEvents();
            shot("recent");
            m_searchInput->setText(track.displayTitle());
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(m_searchInput, &enter);
            check("recent-search", lib->currentView() == LocalLibraryContainer::SearchView
                  && !lib->isDetailOpen() && navSnapshot().search == track.displayTitle());
            navigateTo(PageLocalSongs);
            check("search-scoped", !m_breadcrumb->text().contains("过滤") && rows->rowCount() == history.size());
            m_backBtn->click();
            check("search-restore", lib->currentView() == LocalLibraryContainer::SearchView
                  && m_searchInput->text() == track.displayTitle());
            m_backBtn->click();
            check("recent-back", lib->detailKind() == "recent" && lib->currentDetailRows().size() == history.size());
            m_forwardBtn->click();
            check("recent-forward", lib->currentView() == LocalLibraryContainer::SearchView);
            m_searchInput->clear();
            check("search-clear-home", hero->isVisible() && !lib->isDetailOpen() && m_searchInput->text().isEmpty());
            navigateTo(PageLocalSongs);
            QApplication::processEvents();
            auto context = [&](int row, const QString &label) {
                TrackTableView *list = nullptr;
                for (auto *v : lib->findChildren<TrackTableView *>())
                    if (v->isVisible())
                        list = v;
                if (!list || !list->model() || list->model()->rowCount() <= row)
                    return false;
                const auto pos = list->visualRect(list->model()->index(row, 0)).center();
                auto *vp = list->viewport();
                QContextMenuEvent e(QContextMenuEvent::Mouse, pos, vp->mapToGlobal(pos));
                QApplication::sendEvent(vp, &e);
                QPointer<QWContextMenu> popup = TrackMenuProbe::active();
                if (!popup)
                    return false;
                auto *menu = popup->menu();
                for (int i = 0; i < menu->count(); ++i) {
                    auto *item = menu->item(i);
                    if (item->title() != "添加到我的歌单" || !item->isEnabled())
                        continue;
                    menu->setCurrentRow(i);
                    QKeyEvent right(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
                    QApplication::sendEvent(menu, &right);
                    auto *child = TrackMenuProbe::active();
                    if (!popup || !popup->isVisible() || !child || child->parentWidget() != popup.data())
                        break;
                    if (TrackMenuProbe::select(child, label) && (!popup || !popup->isVisible()))
                        return true;
                    break;
                }
                if (popup)
                    popup->close();
                return false;
            };
            const bool newList = context(0, "新建歌单…");
            check("new-playlist", newList);
            auto *input = QWDialogHost::instance()->top();
            auto *edit = input ? input->findChild<QWLineEdit *>() : nullptr;
            check("playlist-editor", edit);
            if (!edit)
                return QApplication::quit();
            edit->setText("司机测试歌单");
            emit edit->returnPressed();
            auto *songs = lib->findChild<SongModel *>();
            FolderModel *mine = nullptr;
            for (auto *f : lib->findChildren<FolderModel *>())
                if (f->filterType() == "my") mine = f;
            check("created-name", wait([&] {
                if (!mine || QWDialogHost::instance()->top())
                    return false;
                for (int i = 0; i < mine->rowCount(); ++i)
                    if (mine->index(i, 0).data(FolderModel::NameRole) == "司机测试歌单")
                        return true;
                return false;
            }));
            check("existing-playlist", context(1, "司机测试歌单"));
            check("duplicate-request", context(0, "司机测试歌单"));
            navigateTo(PageLocalPlaylists);
            lib->openPlaylistFixtureDetail();
            check("distinct-rows", wait([&] { return songs && songs->rowCount() == 2; }));
            const auto id = lib->detailKey();
            check("playlist-source", lib->detailKind() == "playlist" && !id.isEmpty());
            shot("playlist");
            m_backBtn->click();
            check("playlist-back", lib->currentView() == 5 && !lib->isDetailOpen());
            m_forwardBtn->click();
            check("playlist-redo", lib->detailKey() == id && lib->detailKind() == "playlist"
                  && wait([&] { return songs && songs->rowCount() == 2; }));
            toggleLibraryMode();
            m_backBtn->click();
            check("cross-mode-back", m_localMode && lib->detailKey() == id && lib->detailKind() == "playlist");
            QApplication::quit();
        });
        return;
    }

    // 导航：源设置声明了音源，但没有任何 navigation 项。
    if (mode == QLatin1String("empty")) {
        afterReady(1200, 8000, catalogReady, [this, routes, check] {
            auto *catalog = SourceCatalog::instance();
            const QString id = catalog->currentSourceId();
            check("empty-nav-input", catalog->isEnabled(id) && !id.isEmpty()
                  && catalog->navigationOf(id).isEmpty());
            check("empty-nav-fallback", routes(m_navList) == QStringList{
                      navRowPayload(PageSourceHome), navRowBrowse("me")}
                  && m_navList->currentRow() == 0 && m_navList->item(0)->text() == "首页"
                  && m_navList->item(1)->text() == "我的歌单");
            QApplication::quit();
        });
        return;
    }

    // 导航：首页使用原始云盘导航声明，按真实页面检查外层滚动区。
    if (mode == QLatin1String("layout")) {
        afterReady(1800, 8000, catalogReady, [this, check, routes, shot] {
            const int cloud = routes(m_navList).indexOf("browse:cloud");
            check("cloud-icon", cloud >= 0 && QWIcon::glyph("cloud") == QChar(0xe088)
                  && m_navList->item(cloud)->data(QWNavList::NavIconRole).toString() == "cloud");
            auto *vp = m_navList->viewport();
            check("sidebar-insets", vp->width() == m_searchInput->width()
                  && vp->mapTo(m_sidebar, QPoint()).x() == m_searchInput->x()
                  && vp->width() == m_bottomNav->viewport()->width());
            const auto probe = [this, check](const QString &name, bool storage = false) {
                QApplication::processEvents();
                QWidget *page = m_pages->currentWidget();
                QAbstractScrollArea *area = nullptr;
                for (auto *a : page->findChildren<QAbstractScrollArea *>()) {
                    if (a->isVisible() && QWOverlayScrollBar::isAttached(a)) {
                        area = a;
                        break;
                    }
                }
                check(name + "-scroll", area && page->layout()->contentsMargins().isNull());
                if (!area)
                    return;
                const QRect r(area->mapTo(page, QPoint()), area->size());
                auto *bar = QWOverlayScrollBar::attachedBar(area);
                const QRect strip(bar->mapTo(page, QPoint()), bar->size());
                check(name + "-edges", r.x() == 0 && r.width() == page->width()
                      && r.bottom() == page->rect().bottom() && r.right() == strip.right()
                      && strip.top() == r.top() && strip.height() == r.height()
                      && area->verticalScrollBarPolicy() == Qt::ScrollBarAlwaysOff);
                if (auto *sa = qobject_cast<QScrollArea *>(area)) {
                    const bool detail = qobject_cast<PlaylistDetailPage *>(page);
                    if (detail) {
                        auto *list = page->findChild<SongListView *>();
                        auto *rail = list ? QWOverlayScrollBar::attachedBar(list) : nullptr;
                        check("detail-inner-rail", rail && list->width() == page->width()
                              && rail->mapTo(page, rail->rect().topRight()).x() == page->width() - 1);
                        check("detail-insets", list && list->viewport()->geometry() == list->rect().adjusted(24, 0, -24, 0)
                              && page->findChild<QWCoverBox *>()->mapTo(page, QPoint()).x() == 24);
                    }
                    check(name + "-body", sa->viewport()->rect() == sa->rect()
                          && sa->widget()->layout()->contentsMargins() == (detail ? QMargins{} : QMargins(24, 0, 24, 0))
                          && (name == "favorites" || r.top() == 0));
                } else {
                    const QRect rows = area->viewport()->geometry();
                    check(name + "-rows", storage ? rows == area->rect()
                          : rows == area->rect().adjusted(24, 0, -24, 0)
                                && rows.right() < strip.left());
                }
            };
            probe("home");
            shot("nav65-home");
            openBrowse("daily");
            probe("daily");
            openBrowse("charts");
            probe("charts");
            for (auto id : {PageSearch, PageLiked, PageAccount, PagePlaylistDetail,
                            PageFavorites, PageWebDav, PageDownloads}) {
                switchPage(id);
                probe(id == PageFavorites ? "favorites" : pageTitle(id),
                      id == PageWebDav || id == PageDownloads);
            }
            toggleLibraryMode();
            for (int i = PageLocalHome; i <= PageLocalPlaylists; ++i) {
                switchPage(PageId(i));
                probe(QStringLiteral("local-%1").arg(i));
            }
            switchPage(PageLocalFolders);
            probe("local-folders");
            toggleLibraryMode();
            check("back-to-source", !m_localMode && routes(m_navList).indexOf("browse:cloud") == cloud
                  && m_pages->currentIndex() == PageSourceHome);
            QApplication::quit();
        });
        return;
    }

    if (mode == QLatin1String("shots")) {
        // ① 歌词铺满全窗（盖侧栏/顶栏/播放条）→ ② 主视图侧栏新构成 →
        // ③ 设置视图（齿轮入口/左列 tab/无播放条）→ ④ 详情页返回钮
        QDir().mkpath(dir);
        afterReady(2500, 8000, catalogReady, [this, shot, check, routes, afterReady] {
            shot(QStringLiteral("b6a-0-main"));
            check("topbar-gear-visible", m_settingsBtn && m_settingsBtn->isVisible());
            // 按活动源声明顺序核对侧栏，单独检查首页、发现、喜欢和底部常驻组。
            const auto *catalog = SourceCatalog::instance();
            const auto nav = catalog->navigationOf(catalog->currentSourceId());
            QStringList expected;
            for (const auto &entry : nav) {
                const auto row = entry.toMap();
                const auto builtin = row.value(QStringLiteral("builtin")).toString();
                const auto page = row.value(QStringLiteral("page")).toString();
                if (builtin == QLatin1String("home"))
                    expected << navRowPayload(PageSourceHome);
                else if (builtin == QLatin1String("liked"))
                    expected << navRowPayload(PageLiked);
                else if (builtin == QLatin1String("stations"))
                    expected << QStringLiteral("browse:fm");
                else if (!page.isEmpty())
                    expected << navRowBrowse(page);
            }
            if (expected.isEmpty() && !catalog->currentSourceId().isEmpty())
                expected << navRowPayload(PageSourceHome);
            if (!expected.contains(QStringLiteral("browse:me"))
                && !expected.contains(QStringLiteral("browse:playlists")))
                expected << QStringLiteral("browse:me");
            const auto source = routes(m_navList);
            const auto bottom = routes(m_bottomNav);
            qInfo() << "[b6a] sidebar" << source << "expected" << expected << "bottom" << bottom;
            check("sidebar-source-ids", !m_localMode && m_navList->isVisible()
                  && source == expected && source.contains(navRowPayload(PageSourceHome))
                  && source.value(m_navList->currentRow()) == navRowPayload(PageSourceHome)
                  && source.contains(QStringLiteral("browse:discover"))
                  && source.contains(navRowPayload(PageLiked)));
            check("sidebar-bottom-ids", m_bottomNav->isVisible()
                  && bottom == QStringList{navRowPayload(PageFavorites), navRowPayload(PageWebDav),
                                           navRowPayload(PageDownloads), QStringLiteral("plugins")}
                  && m_bottomNav->item(0)->text() == QStringLiteral("收藏")
                  && m_bottomNav->item(1)->text() == QStringLiteral("WebDAV")
                  && m_bottomNav->item(2)->text() == QStringLiteral("下载")
                  && m_bottomNav->item(3)->text() == QStringLiteral("插件"));
            check("sidebar-no-brand", !m_sidebar->findChild<QLabel *>("brand")
                  && !m_sidebar->findChild<QLabel *>("brandSub")
                  && m_sourceBox->mapTo(m_sidebar, QPoint()).y() < 24);
            check("theme-toggle-removed",
                  m_navList->findItems(QStringLiteral("切换主题"), Qt::MatchExactly).isEmpty()
                  && m_bottomNav->findItems(QStringLiteral("切换主题"), Qt::MatchExactly).isEmpty());
            openLyricPage();
            const auto open = [this] { return m_lyricOverlay && m_lyricOverlay->isOpen(); };
            afterReady(500, 1500, open, [this, shot, check] {
                shot(QStringLiteral("b6a-1-lyric-full"));
                // 歌词覆盖整个中央区域
                check("lyric-covers-window",
                      m_lyricOverlay && m_lyricOverlay->isOpen()
                      && m_lyricOverlay->geometry()
                         == QRect(QPoint(0, 0), centralWidget()->size()));
                check("playbar-floats-at-bottom", m_playBar->isVisible()
                      && m_playBar->mapTo(window(), QPoint(0, m_playBar->height())).y()
                         >= height() - 4);
                check("sidebar-covered-by-lyric", m_lyricOverlay && m_lyricOverlay->isOpen()
                      && QRect(m_sidebar->mapTo(window(), QPoint(0, 0)), m_sidebar->size())
                             .intersects(m_lyricOverlay->geometry()));
                closeLyricPage();
            });
            const auto closed = [this] { return m_lyricOverlay && !m_lyricOverlay->active(); };
            afterReady(1800, 2600, closed, [this, shot, check, closed] {
                check("lyric-closed", closed());
                shot(QStringLiteral("b6a-2-main-return"));
                openSettingsView(1);   // 界面分区（齿轮入口语义；分区内容复用）
            });
            QTimer::singleShot(3100, this, [this, shot, check] {
                shot(QStringLiteral("b6a-3-settings-view"));
                check("settings-view-on-top", m_rootStack->currentWidget() == m_settings);
                check("playbar-absent-in-settings", !m_playBar->isVisible());
                check("sidebar-absent-in-settings", !m_sidebar->isVisible());
                closeSettingsView();
            });
            QTimer::singleShot(3700, this, [this, shot, check] {
                check("back-to-main-after-settings", m_rootStack->currentWidget() == m_mainView);
                // 详情页返回钮：歌单详情（真实卡片路由同款：navPush + openPlaylist + 切页）
                navigateTo(PagePlaylistDetail);
                m_detail->openPlaylist(QStringLiteral("b6a-demo-playlist"),
                                       QStringLiteral("导航验证歌单"), QString(), false, false);
                switchPage(PagePlaylistDetail);
                QTimer::singleShot(600, this, [this, shot, check] {
                    shot(QStringLiteral("b6a-4-detail-back"));
                    check("detail-back-enabled", m_backBtn->isVisible()
                                                 && m_backBtn->isEnabled());
                    navGoBack();   // ⑤ 导航后退实测：详情 → 主视图首页
                    QTimer::singleShot(400, this, [this, shot, check] {
                        shot(QStringLiteral("b6a-5-nav-back"));
                        check("nav-back-to-main", m_pages->currentIndex() == PageSourceHome);
                        navGoForward();
                        QTimer::singleShot(400, this, [this, shot, check] {
                            shot(QStringLiteral("b6a-6-nav-forward"));
                            check("nav-forward-to-detail",
                                  m_pages->currentIndex() == PagePlaylistDetail);
                            navGoBack();
                            qInfo() << "[b6a] shots sequence done";
                            QTimer::singleShot(400, this, [] { QApplication::quit(); });
                        });
                    });
                });
            });
        });
        return;
    }

    if (mode == QLatin1String("nav")) {
        // 导航历史全链实测：tab 入栈 → browse 下钻 → 详情 → 后退×N → 前进
        afterReady(2500, 8000, catalogReady, [this, check, routes] {
            navigateTo(PageDiscover);
            check("nav-1-discover", m_pages->currentIndex() == PageDiscover);
            const QStringList drill{QStringLiteral("top")};
            openBrowse(drill.first(), QStringLiteral("榜单"));
            check("nav-2-browse", m_pages->currentIndex() == PageBrowse
                                  && m_browseStack == drill);
            navPush();
            m_detail->openArtist(QStringLiteral("b6a-artist"), QStringLiteral("验证歌手"),
                                 QString());
            switchPage(PagePlaylistDetail);
            check("nav-3-detail", m_pages->currentIndex() == PagePlaylistDetail);
            navGoBack();
            check("nav-4-back-browse", m_pages->currentIndex() == PageBrowse
                                       && m_browseStack == drill);
            navGoBack();
            check("nav-5-back-discover", m_pages->currentIndex() == PageDiscover);
            navGoBack();
            check("nav-6-back-home", m_pages->currentIndex() == PageSourceHome);
            navGoForward();
            check("nav-7-fwd-discover", m_pages->currentIndex() == PageDiscover);
            navGoForward();
            check("nav-8-fwd-browse", m_pages->currentIndex() == PageBrowse
                                      && m_browseStack == drill);
            // 保留 PageDiscover 兼容入口的八步历史链，再经两组真实行验证侧栏路由。
            const QStringList discover{QStringLiteral("discover")};
            const int row = routes(m_navList).indexOf(QStringLiteral("browse:discover"));
            m_navList->setCurrentRow(row);
            check("nav-9-sidebar-discover", row >= 0 && m_pages->currentIndex() == PageBrowse
                  && m_browseStack == discover && m_navList->currentRow() == row);
            m_bottomNav->setCurrentRow(0);
            check("nav-10-sidebar-favorites", m_pages->currentWidget() == m_favoritesPage
                  && m_navList->currentRow() == -1 && m_bottomNav->currentRow() == 0);
            m_bottomNav->setCurrentRow(3);
            check("nav-11-sidebar-plugins", settingsViewVisible()
                  && m_settings->navList()->currentRow() == 5 && m_bottomNav->currentRow() == 0);
            closeSettingsView();
            navGoBack();
            check("nav-12-back-discover", m_pages->currentIndex() == PageBrowse
                  && m_browseStack == discover && m_navList->currentRow() == row
                  && m_bottomNav->currentRow() == -1);
            qInfo() << "[b6a] nav sequence done";
            QTimer::singleShot(400, this, [] { QApplication::quit(); });
        });
        return;
    }
    qWarning() << "[b6a] unknown driver mode" << mode;
}

// ─────────────────────────── 验收驱动 ───────────────────────────
// ①音源侧栏完整 10 tab ②底部 4 固定 tab+登录组件 ③源选择器下拉弹出
//（合成鼠标点击 + showPopup 编程双探针）④登录浮窗（未登录点击）⑤歌词页
//（舞台+全宽播放条+顶栏返回钮）⑥导航历史/返回钮回归。
bool ShellWindow::probeComboShowPopup()
{
    if (!m_sourceBox || m_sourceBox->count() == 0)
        return false;
    m_sourceBox->showPopup();
    QApplication::processEvents();
    // 登录窗口：弹层 = QWPopup，判据换 isPopupOpen()（原判据走私有容器 view）
    const bool open = m_sourceBox->isPopupOpen();
    if (open)
        m_sourceBox->hidePopup();
    QApplication::processEvents();
    return open;
}

bool ShellWindow::probeComboMouseClick()
{
    if (!m_sourceBox || m_sourceBox->count() == 0)
        return false;
    const QPoint center = m_sourceBox->rect().center();
    const QPointF local(center);
    const QPoint g = m_sourceBox->mapToGlobal(center);
    QMouseEvent press(QEvent::MouseButtonPress, local, QPointF(g), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(m_sourceBox, &press);
    QApplication::processEvents();
    const bool open = m_sourceBox->isPopupOpen();
    if (open)
        m_sourceBox->hidePopup();
    QApplication::processEvents();
    return open;
}

void ShellWindow::runB8aDriver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_B8A_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-b8a-shots"));
    qInfo() << "[b8a] driver start" << mode << dir;

    const auto shot = [this, dir](const QString &name) {
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        if (grab().save(path))
            qInfo() << "[b8a] shot" << name;
        else
            qWarning() << "[b8a] shot FAILED" << path;
    };
    const auto check = [](const QString &name, bool ok,
                          const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("[b8a] CHECK %1 = %2%3")
                                 .arg(name, ok ? QStringLiteral("ok")
                                               : QStringLiteral("FAIL"),
                                      detail.isEmpty()
                                          ? QString()
                                          : QStringLiteral(" (%1)").arg(detail));
    };

    if (mode == QLatin1String("combo")) {
        // 任务 3 专项：两种弹出路径 + 打开期间目录刷新不再吞弹层
        QTimer::singleShot(3500, this, [this, check] {
            check("combo-items", m_sourceBox->count() > 0);
            check("combo-enabled", m_sourceBox->isEnabled());
            // 选择器与切换钮同高 30（侧栏
            // 36/32 曾回归 B8c2 家族 30 口径——此断言防再漂移）
            check("combo-toggle-height-parity",
                  m_sourceBox->height() == m_modeToggle->height()
                      && m_sourceBox->height() == 30,
                  QStringLiteral("combo=%1 toggle=%2")
                      .arg(QString::number(m_sourceBox->height()),
                           QString::number(m_modeToggle->height())));
            check("combo-showpopup", probeComboShowPopup());
            check("combo-mouse-click", probeComboMouseClick());
            // 打开着下拉时灌目录刷新事件：弹层必须存活（task3 根因回归）
            m_sourceBox->showPopup();
            QApplication::processEvents();
            const bool openBefore = m_sourceBox->isPopupOpen();
            SourceCatalog::instance()->refresh();   // 模拟 daemon sourceChanged 链
            QApplication::processEvents();
            const bool openAfter = m_sourceBox->isPopupOpen();
            check("combo-popup-survives-refresh", openBefore && openAfter);
            if (openAfter)
                m_sourceBox->hidePopup();
            qInfo() << "[b8a] combo probe done";
            QTimer::singleShot(400, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("shots")) {
        // ① 侧栏 tab + ② 底部 4 tab + 登录组件
        QTimer::singleShot(3200, this, [=] {
            // 10 行 × ~44px 在默认 760 高度溢出（我的歌单被滚出视口）：
            // 验收证据照拉高到 900，让 10 tab 完整入镜
            resize(1140, 900);
            // source 侧栏行数随远端目录/插件 manifest
            // 漂移——数据依赖断言（恰好 10 行）在双侧基线均 FAIL，天生脆。
            // 改断言「行已填充且行结构完整（标题+图标非空）」，行数归零/图标
            // 丢失仍 FAIL，防回归价值保留。目录导航异步加载（远端 RPC 回包
            // 时刻不定，启动文件实测 3.2s 时可为空、~4s 才就绪），轮询至结构就绪
            // （≤8s）再断言+补证据照——顺带消掉旧断言的隐含时序脆性。
            auto sidebarPoll = new QTimer(this);
            int waited = 0;
            connect(sidebarPoll, &QTimer::timeout, this, [=, this]() mutable {
                waited += 400;
                const int allRows = m_navList->count();
                bool rowsStructured = allRows >= 1;
                for (int i = 0; rowsStructured && i < allRows; ++i) {
                    const QListWidgetItem *item = m_navList->item(i);
                    // 委托按主题绘制图标。NavIconRole 必须非空，且 QWIcon 能解析。
                    // 价值不变
                    rowsStructured = item && !item->text().isEmpty()
                        && !item->data(QWNavList::NavIconRole).toString().isEmpty()
                        && !QWIcon::glyph(
                               item->data(QWNavList::NavIconRole).toString())
                               .isEmpty();
                }
                if (!rowsStructured && waited < 8000)
                    return;   // 目录导航未就绪，继续轮询
                sidebarPoll->stop();
                sidebarPoll->deleteLater();
                qInfo().noquote() << QStringLiteral(
                    "[b8a] sidebar rows=%1 structured=%2 waitedMs=%3")
                    .arg(QString::number(allRows),
                         rowsStructured ? QStringLiteral("true")
                                        : QStringLiteral("false"),
                         QString::number(waited));
                shot(QStringLiteral("b8a-1-sidebar-tabs"));
                check("sidebar-rows-populated", rowsStructured);
                check("sidebar-bottom-rows-4", m_bottomNav->count() == 4);
                // 账户行可见性随库模式环境态翻转（本地
                // 模式 rebuildNav 里 setVisible(!m_localMode)）——改断言「可见性
                // 与库模式不变量一致」，任何模式下都成立且仍防「行被无条件
                // 藏掉」回归。
                check("account-row-mode-invariant",
                      m_accountRow->isVisible() == !m_localMode);
                // 选择器与切换钮同高 30
                check("combo-toggle-height-parity",
                      m_sourceBox->height() == m_modeToggle->height()
                          && m_sourceBox->height() == 30,
                      QStringLiteral("combo=%1 toggle=%2")
                          .arg(QString::number(m_sourceBox->height()),
                               QString::number(m_modeToggle->height())));
                // ③ 下拉弹出（编程 + 合成点击）+ 全屏照（弹层是独立顶层窗）
                check("combo-showpopup", probeComboShowPopup());
            QTimer::singleShot(300, this, [=] {
                // 弹层是独立顶层窗：直接抓弹层窗（全屏照会拍到用户前台其它应用）
                if (probeComboShowPopup() && m_sourceBox->popupWindow()) {
                    m_sourceBox->popupWindow()->grab().save(
                        dir + QStringLiteral("/b8a-2-combo-popup.png"));
                    qInfo() << "[b8a] shot combo-popup-window";
                }
                check("combo-mouse-click", probeComboMouseClick());
                // ④ 登录浮窗（未登录点击，走 onAccountRowClicked 真实入口）
                QTimer::singleShot(400, this, [=] {
                    onAccountRowClicked();
                    QTimer::singleShot(200, this, [=] {
                        // 只检查首层确认，后续登录由离线首页驱动覆盖。
                        auto *confirm = QWDialogHost::instance()->top();
                        check("login-dialog-open", confirm && !confirm->isWindow() && !confirm->windowHandle() && confirm->window() == this
                            && !SourceCatalog::instance()->signingIn()
                            && confirm->grab().save(dir + QStringLiteral("/b8a-3-login-dialog.png")));
                        if (confirm)
                            confirm->reject();
                        // ⑥ 导航历史回归：动态 tab 下钻两跳 → 后退×2
                        QTimer::singleShot(500, this, [=] {
                            openSourceNav(QStringLiteral("daily"),
                                          QStringLiteral("每日推荐"));
                            check("nav-daily", m_pages->currentIndex() == PageBrowse
                                && m_browseStack.last() == QLatin1String("daily"));
                            QTimer::singleShot(1200, this, [=] {
                                openSourceNav(QStringLiteral("charts"),
                                              QStringLiteral("排行榜"));
                                check("nav-charts", m_browseStack.last()
                                    == QLatin1String("charts"));
                                navGoBack();
                                check("nav-back-daily", m_browseStack.last()
                                    == QLatin1String("daily"));
                                navGoBack();
                                check("nav-back-home",
                                      m_pages->currentIndex() == PageSourceHome);
                                // ⑤ 歌词页（歌词界面：覆盖层滑入终态）
                                QTimer::singleShot(600, this, [=] {
                                    openLyricPage();
                                    QTimer::singleShot(1500, this, [=] {
                                        shot(QStringLiteral("b8a-4-lyric"));
                                        check("lyric-playbar-full-width",
                                              m_playBar->isVisible()
                                              && m_playBar->width() >= width() - 4
                                              // 窗口栏：窗口顶新增 60px 自绘 title 栏行，
                                              // 底沿断言走窗口绝对坐标（mapTo window）
                                              && m_playBar->mapTo(window(),
                                                 QPoint(0, m_playBar->height())).y()
                                                 >= height() - 4);
                                        check("lyric-stage-on-top",
                                              m_lyricOverlay && m_lyricOverlay->isOpen()
                                              && m_lyricHost->isVisible()
                                              && m_lyricHost->mapTo(window(),
                                                 QPoint(0, 0)).y() == 0);
                                        check("lyric-close-btn-visible",
                                              m_lyricOverlay
                                              && !m_lyricOverlay->chromeButtons().isEmpty()
                                              && m_lyricOverlay->chromeButtons().first()
                                                     ->isVisible());
                                        closeLyricPage();
                                        QTimer::singleShot(600, this, [=] {
                                            shot(QStringLiteral("b8a-5-main-return"));
                                            check("playbar-restored-main",
                                                  m_playBar->parentWidget() != m_lyricOverlay
                                                  && m_playBar->isVisible());
                                            // 底部 tab 路由抽查（WebDAV 占位页）
                                            navigateTo(PageWebDav);
                                            check("webdav-page",
                                                  m_pages->currentWidget() == m_webdavPage);
                                            qInfo() << "[b8a] shots sequence done";
                                            QTimer::singleShot(600, this, [] {
                                                QApplication::quit();
                                            });
                                        });
                                    });
                                });
                            });
                        });
                    });
                });
            });
            });
            sidebarPoll->start(400);
        });
        return;
    }
    if (mode == QLatin1String("local")) {
        // 通过侧栏在本地首页和各个子视图间往返，确保导航同步更新。
        QTimer::singleShot(3000, this, [=] {
            if (!m_localMode)
                toggleLibraryMode();
            openPage(PageLocalSongs);
            check("local-songs", m_pages->currentIndex() == m_pages->indexOf(m_localContainer)
                && m_localContainer->currentView() == 1);
            navigateTo(PageLocalHome);
            check("local-home-tab", m_localContainer->currentView() == 0);
            openPage(PageLocalSongs);
            check("local-songs-return", m_localContainer->currentView() == 1);
            bool allOk = true;
            for (int v = 0; v <= 5; ++v) {
                openPage(static_cast<int>(PageLocalHome) + v);
                if (m_localContainer->currentView() != v) {
                    allOk = false;
                    qWarning() << "[b8a] local view" << v << "stuck at"
                               << m_localContainer->currentView();
                }
            }
            check("local-all-views-roundtrip", allOk);
            QTimer::singleShot(400, this, [=] {
                shot(QStringLiteral("b8a-6-local-roundtrip"));
                qInfo() << "[b8a] local sequence done";
                QTimer::singleShot(400, this, [] { QApplication::quit(); });
            });
        });
        return;
    }
    qWarning() << "[b8a] unknown driver mode" << mode;
}

// ─────────────────────────── 验收驱动 ───────────────────────────

void ShellWindow::runB8gDriver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_B8G_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-b8g-shots"));
    qInfo() << "[b8g] driver start" << mode << dir;

    const auto shot = [this, dir](const QString &name) {
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        if (grab().save(path))
            qInfo() << "[b8g] shot" << name;
        else
            qWarning() << "[b8g] shot FAILED" << path;
    };
    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << QStringLiteral("[b8g] CHECK %1 = %2")
                                 .arg(name, ok ? QStringLiteral("ok")
                                               : QStringLiteral("FAIL"));
    };

    if (mode == QLatin1String("sidebar")) {
        QTimer::singleShot(700, this, [this, check] {
            const auto mouse = [](QWidget *target, QEvent::Type type, QPoint pos) {
                QMouseEvent event(type, pos, target->mapToGlobal(pos),
                                  type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                                  type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                                  Qt::NoModifier);
                QApplication::sendEvent(target, &event);
            };
            const auto tap = [&](QWidget *target, QPoint pos, bool twice = false) {
                mouse(target, QEvent::MouseButtonPress, pos);
                mouse(target, QEvent::MouseButtonRelease, pos);
                if (twice) {
                    mouse(target, QEvent::MouseButtonDblClick, pos);
                    mouse(target, QEvent::MouseButtonRelease, pos);
                }
            };
            const auto row = [](QWNavList *nav, int i) {
                return nav->visualItemRect(nav->item(i)).center();
            };
            const auto sweep = [&](QWNavList *nav, int from, int to, bool back) {
                auto *vp = nav->viewport();
                mouse(vp, QEvent::MouseButtonPress, row(nav, from));
                for (int i = from + 1; i <= to; ++i)
                    mouse(vp, QEvent::MouseMove, row(nav, i));
                if (back)
                    mouse(vp, QEvent::MouseMove, row(nav, from));
                mouse(vp, QEvent::MouseButtonRelease, row(nav, back ? from : to));
            };

            showNormal();
            if (!m_localMode)
                tap(m_modeToggle, m_modeToggle->rect().center());
            QApplication::processEvents();
            check("sidebar-mode-button", m_localMode && navSnapshot().page == PageLocalHome);
            const auto depth = m_backHist.size();
            int changes = 0;
            QObject monitor;
            for (auto *nav : {m_navList, m_bottomNav, m_settings->navList()})
                connect(nav, &QListWidget::currentRowChanged, &monitor, [&](int) { ++changes; });
            auto *vp = m_navList->viewport();
            const auto songs = row(m_navList, 1);
            mouse(vp, QEvent::MouseButtonPress, songs);
            check("sidebar-defer-until-release", !changes && navSnapshot().page == PageLocalHome);
            mouse(vp, QEvent::MouseButtonRelease, row(m_navList, 2));
            sweep(m_navList, 1, 4, true);
            sweep(m_bottomNav, 0, 3, false);
            check("sidebar-sweep-no-route", !changes && !settingsViewVisible()
                  && m_backHist.size() == depth && navSnapshot().page == PageLocalHome);

            const auto origin = frameGeometry().topLeft();
            const QPoint blank(vp->width() / 2, vp->height() - 5);
            check("sidebar-blank-hit", !m_navList->indexAt(blank).isValid());
            if (!nativeWindowPlatform()) {
                // The headless backend has no system move. Exercise the manual fallback.
                const QPoint end = row(m_navList, 6);
                mouse(vp, QEvent::MouseButtonPress, blank);
                mouse(vp, QEvent::MouseMove, end);
                mouse(vp, QEvent::MouseButtonRelease, end);
                check("sidebar-drag-from-blank", frameGeometry().topLeft() == origin + end - blank
                      && !changes && m_backHist.size() == depth);
                move(origin);
            }
            tap(vp, blank, true);
            check("sidebar-blank-maximize", isMaximized() && !changes);
            tap(m_sidebar, QPoint(5, m_sidebar->height() - 4), true);
            check("sidebar-bottom-restore", !isMaximized() && !changes);
            tap(m_navList, QPoint(4, 20), true);
            check("sidebar-gutter-maximize", isMaximized() && !changes);
            showNormal();

            mouse(vp, QEvent::MouseButtonPress, songs);
            mouse(vp, QEvent::MouseMove, songs + QPoint(1, 0));
            mouse(vp, QEvent::MouseButtonRelease, songs + QPoint(1, 0));
            check("sidebar-small-motion-click", changes == 1 && navSnapshot().page == PageLocalSongs
                  && m_backHist.size() == depth + 1);
            QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
            QApplication::sendEvent(m_navList, &down);
            check("sidebar-keyboard", navSnapshot().page == PageLocalAlbums);
            tap(m_bottomNav->viewport(), row(m_bottomNav, 0), true);
            check("sidebar-bottom-click", !isMaximized() && m_pages->currentWidget() == m_favoritesPage);
            tap(m_bottomNav->viewport(), row(m_bottomNav, 3));
            auto *settings = m_settings->navList();
            const int before = changes;
            sweep(settings, 0, 3, false);
            check("sidebar-settings-sweep", settingsViewVisible() && settings->currentRow() == 5
                  && changes == before);
            closeSettingsView();

            for (int i = 0; i < 16; ++i)
                m_navList->addNav(QString::number(i), {});
            m_navList->doItemsLayout();
            auto *bar = m_navList->verticalScrollBar();
            bar->setValue(0);
            QWheelEvent wheel(songs, vp->mapToGlobal(songs), QPoint(0, -24), {},
                              Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(vp, &wheel);
            check("sidebar-wheel", bar->value() == 24);
            auto *overlay = QWOverlayScrollBar::attachedBar(m_navList);
            const auto pos = frameGeometry().topLeft();
            if (overlay) {
                const auto thumb = overlay->thumbRect().center();
                mouse(overlay, QEvent::MouseButtonPress, thumb);
                mouse(overlay, QEvent::MouseMove, thumb + QPoint(0, 16));
                mouse(overlay, QEvent::MouseButtonRelease, thumb + QPoint(0, 16));
            }
            check("sidebar-scrollbar-drag", bar->value() > 24 && frameGeometry().topLeft() == pos
                  && m_pages->currentWidget() == m_favoritesPage);
            QApplication::quit();
        });
        return;
    }

    if (mode == QLatin1String("chrome")) {
        // ① QWK 挂载结构断言 + ② 全屏切换程序化回归 + ③ 齿轮设置入口
        QTimer::singleShot(3000, this, [=] {
            // QWK 三查仅原生平台可取证（offscreen/minimal 不装载 QWK，
            // attachWindowChrome 直接跳过）：非原生记 SKIP 不计 FAIL——
            // 原生窗口行为需在桌面环境验证。
            if (m_windowAgent) {
                check("qwk-attached", m_windowAgent->titleBar() == m_titleBar);
                check("qwk-back-hit-test-visible", m_windowAgent
                    && m_windowAgent->isHitTestVisible(m_titleBar->backButton()));
                check("qwk-settings-hit-test-visible", m_windowAgent
                    && m_windowAgent->isHitTestVisible(m_titleBar->settingsButton()));
            } else {
                qInfo() << "[b8g] CHECK qwk-attached = SKIP (non-native platform)";
                qInfo() << "[b8g] CHECK qwk-back-hit-test-visible = SKIP (non-native platform)";
                qInfo() << "[b8g] CHECK qwk-settings-hit-test-visible = SKIP (non-native platform)";
            }
            check("fullscreen-start-normal", !isFullScreen()
                && !m_titleBar->fullScreenButton()->isChecked());
            m_titleBar->toggleFullScreen();   // 使用全屏按钮路径
            QTimer::singleShot(900, this, [=] {
                check("fullscreen-enter-checked", isFullScreen()
                    && m_titleBar->fullScreenButton()->isChecked());
                shot(QStringLiteral("b8g-5-fullscreen"));
                m_titleBar->toggleFullScreen();
                QTimer::singleShot(700, this, [=] {
                    check("fullscreen-exit-restore", !isFullScreen()
                        && !m_titleBar->fullScreenButton()->isChecked());
                    // 双击 title 栏最大化：macOS 走系统原生「双击标题栏缩放」，
                    // 合成 Qt 事件到不了 AppKit，程序化断言归 CGEvent 外部
                    // 实测（非 mac 平台由 TitleBarWidget 显式处理）
                    m_settingsBtn->click();
                    QTimer::singleShot(400, this, [=] {
                        check("gear-opens-settings", settingsViewVisible()
                            && m_settingsBtn->isChecked());
                        closeSettingsView();
                        check("gear-unchecks-on-close", !m_settingsBtn->isChecked());
                        qInfo() << "[b8g] chrome sequence done";
                        QTimer::singleShot(400, this, [] { QApplication::quit(); });
                    });
                });
            });
        });
        return;
    }

    if (mode == QLatin1String("shots")) {
        // ① 深色 title 栏全貌 ② 浅色 ③ 设置视图协同（齿轮点亮+左行隐）
        // ④ 沉浸模式隐藏左侧导航和分割线，保留右侧控件。
        const auto immersiveLeftHidden = [this, &check](const char *tag) {
            check(QStringLiteral("%1-left-row-hidden").arg(tag),
                  !m_titleBar->backButton()->isVisible()
                  && !m_titleBar->breadcrumbLabel()->isVisible()
                  && !m_titleBar->forwardButton()->isVisible());
        };
        QTimer::singleShot(3000, this, [=] {
            resize(1140, 760);
            shot(QStringLiteral("b8g-1-titlebar-dark"));
            check("immersive-off-at-start", !m_titleBar->immersive());
            check("main-left-row-visible",
                  m_titleBar->backButton()->isVisible()
                  && m_titleBar->breadcrumbLabel()->isVisible());
            QWTheme::instance()->setDark(false);
            QTimer::singleShot(600, this, [=] {
                shot(QStringLiteral("b8g-2-titlebar-light"));
                QWTheme::instance()->setDark(true);
                QTimer::singleShot(400, this, [=] {
                    openSettingsView();
                    QTimer::singleShot(900, this, [=] {
                        shot(QStringLiteral("b8g-3-settings-view"));
                        check("gear-checked-in-settings", m_settingsBtn->isChecked());
                        check("settings-immersive-non-stage",
                              m_titleBar->immersive() && !m_titleBar->stageMode());
                        immersiveLeftHidden("settings");
                        check("settings-right-row-kept",
                              m_titleBar->fullScreenButton()->isVisible()
                              && m_titleBar->settingsButton()->isVisible());
                        closeSettingsView();
                        check("settings-closed-immersive-off",
                              !m_titleBar->immersive() && !m_titleBar->stageMode());
                        QTimer::singleShot(400, this, [=] {
                            openLyricPage();
                            QTimer::singleShot(1800, this, [=] {
                                shot(QStringLiteral("b8g-4-lyric-immersive"));
                                check("lyric-immersive-stage",
                                      m_titleBar->immersive()
                                      && m_titleBar->stageMode());
                                immersiveLeftHidden("lyric");
                                check("lyric-right-row-kept",
                                      m_titleBar->fullScreenButton()->isVisible()
                                      && m_titleBar->settingsButton()->isVisible());
                                closeLyricPage();
                                QTimer::singleShot(600, this, [=] {
                                    check("immersive-off-after-lyric",
                                          !m_titleBar->immersive()
                                          && !m_titleBar->stageMode());
                                    qInfo() << "[b8g] shots sequence done";
                                    QTimer::singleShot(400, this, [] {
                                        QApplication::quit();
                                    });
                                });
                            });
                        });
                    });
                });
            });
        });
        return;
    }

    if (mode == QLatin1String("nav")) {
        // title 栏导航钮回归（NavHistory 双栈和侧栏导航）：启动
        // 无历史后退调暗 → 入栈两跳 → 点 title 栏后退钮 → 前进钮出现 → 点前进
        QTimer::singleShot(3000, this, [=] {
            check("back-dimmed-at-start", !m_backBtn->isEnabled());
            openPage(PageLiked);
            QTimer::singleShot(500, this, [=] {
                openPage(PageFavorites);
                QTimer::singleShot(900, this, [=] {
                    check("forward-hidden-at-bottom", !m_forwardBtn->isVisible());
                    m_backBtn->click();   // 走 title 栏按钮，非直调 navGoBack
                    QTimer::singleShot(700, this, [=] {
                        check("titlebar-back-works",
                              m_pages->currentWidget() == m_liked);
                        check("forward-shown-enabled",
                              m_forwardBtn->isVisible() && m_forwardBtn->isEnabled());
                        m_forwardBtn->click();
                        QTimer::singleShot(700, this, [=] {
                            check("titlebar-forward-works",
                                  m_pages->currentWidget() == m_favoritesPage);
                            qInfo() << "[b8g] nav sequence done";
                            QTimer::singleShot(400, this, [] { QApplication::quit(); });
                        });
                    });
                });
            });
        });
        return;
    }
    qWarning() << "[b8g] unknown driver mode" << mode;
}
