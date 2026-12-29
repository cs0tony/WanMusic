// SPDX-License-Identifier: Apache-2.0
// Use only with the isolated, permissionless tc44.js source.
void runTc44Checks(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[tc44] driver start" << dir;
    auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "[tc44] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    auto *catalog = SourceCatalog::instance();
    auto *cache = PageCache::instance();
    auto *home = shell->findChild<SourceHomePage *>();
    auto *bar = shell->findChild<TitleBarWidget *>();
    auto *spinner = bar->findChild<QWLoadingOverlay *>();
    auto label = [](QWidget *page, const QString &name = "pageTitle") {
        for (auto *l : page->findChildren<QLabel *>(name))
            if (l->isVisible()) return l->text();
        return QString();
    };
    if (!check("fixture", qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && waitForUi([&] {
        return home && label(home).startsWith("TC44 首页")
            && catalog->sourceName(catalog->currentSourceId()) == "TC44 离线测试";
    }))) return;
    const auto source = catalog->currentSourceId();
    auto counts = [&] {
        auto out = std::make_shared<QVariantMap>();
        catalog->request(source, "browse", {{"page", "__counts"}}, 3000, [out](const auto &r) {
            *out = r.value.toMap().value("counts").toMap();
        });
        waitForUi([&] { return !out->isEmpty(); }, 3500);
        qInfo() << "[tc44] plugin" << *out;
        return *out;
    };
    auto nav = [&](const QString &key, bool click = true) {
        for (auto *list : shell->findChildren<QWNavList *>()) {
            for (int i = 0; i < list->count(); ++i) {
                auto *item = list->item(i);
                if (item->data(Qt::UserRole).toString() != key)
                    continue;
                if (click)
                    sendMouseClick(list->viewport(), list->visualItemRect(item).center());
                return list->currentRow() == i;
            }
        }
        return false;
    };
    auto reload = [&] {
        QKeyEvent key(QEvent::KeyPress, Qt::Key_F5, Qt::NoModifier);
        QApplication::sendEvent(shell, &key);
    };
    auto shot = [&](const QString &tag) { check("grab-" + tag, shell->grab().save(dir + "/" + tag + ".png")); };
    auto *homeY = home->findChild<QScrollArea *>()->verticalScrollBar();
    // The source can publish its title before Qt lays out the new sections.
    if (!check("home-scroll-ready", waitForUi([&] { return homeY->maximum() >= 145; })))
        return;
    homeY->setValue(145);
    check("discover-nav", nav("browse:discover"));
    BrowsePage *page = nullptr;
    for (auto *p : shell->findChildren<BrowsePage *>())
        if (p->isVisible()) page = p;
    if (!check("first-discover", page && page->loading() && page->currentPage() == "discover")) return;
    auto isIdle = [&](CachedPage *target) { return target->isVisible() && !target->loading() && !spinner->isLoading(); };
    auto idle = [&] { return isIdle(page); };
    // Loading can end before Qt shows the rebuilt header. Re-read the visible label on each poll.
    auto waitForLabel = [&](CachedPage *target, const QString &expected, const QString &name = "pageTitle") {
        bool reported = false;
        const bool ready = waitForUi([&] {
            if (!isIdle(target)) return false;
            const auto actual = label(target, name);
            if (actual == expected) return true;
            if (!reported)
                qInfo() << "[tc44] idle before label" << name << actual << "expected" << expected;
            reported = true;
            return false;
        });
        if (!ready)
            qWarning() << "[tc44] label timeout" << name << label(target, name) << "expected" << expected
                       << "visible" << target->isVisible() << "loading" << target->loading()
                       << "spinner" << spinner->isLoading();
        return ready;
    };
    auto checkF5 = [&](const QString &test, CachedPage *target, const QString &expected,
                       const QString &route, int requests) {
        reload();
        const bool started = target->loading();
        const bool shown = waitForLabel(target, expected);
        const auto actual = counts().value(route);
        if (!check(test, started && shown && actual == requests))
            qWarning() << "[tc44] F5" << route << "immediate loading" << started << "title shown" << shown
                       << "requests" << actual << "expected" << requests;
    };
    auto *y = page->findChild<QScrollArea *>()->verticalScrollBar();
    check("inflight-home", nav("page:0") && home->isVisible() && !home->loading() && homeY->value() == 145);
    check("inflight-join", nav("browse:discover") && page->loading() && waitForUi(idle));
    y->setValue(132);
    auto *first = page->findChild<BrowseSections *>()->findChild<CoverCard *>();
    check("home-hit", nav("page:0") && homeY->value() == 145 && !home->loading());
    check("discover-hit", nav("browse:discover") && idle() && y->value() == 132
        && first && first == page->findChild<BrowseSections *>()->findChild<CoverCard *>());
    auto result = counts();
    check("one-each", result.value("discover") == 1 && result.value("home") == 1);
    check("charts-top", nav("browse:charts") && waitForUi(idle) && y->value() == 0);
    y->setValue(186);
    bar->backButton()->click();
    check("back-scroll", idle() && nav("browse:discover", false)
          && waitForUi([&] { return y->value() == 132; }, 500));
    qInfo() << "[tc44] discover offset" << y->value() << y->maximum();
    shot("discover");
    bar->forwardButton()->click();
    check("forward-scroll", idle() && nav("browse:charts", false)
          && waitForUi([&] { return y->value() == 186; }, 500));
    page->pageRequested("rank:1");
    check("detail", waitForLabel(page, "rank:1 1 游客") && y->value() == 0);
    bar->backButton()->click();
    check("parent", idle() && waitForUi([&] { return y->value() == 186; }, 500));
    qInfo() << "[tc44] charts offset" << y->value() << y->maximum();
    check("fm", nav("browse:fm") && waitForUi(idle));
    auto *tabs = page->findChild<QWTabBar *>();
    if (!check("station-tabs", tabs && tabs->count() == 2)) return;
    tabs->setCurrentIndex(1);
    check("station-other", nav("browse:charts") && idle());
    check("station-selection", nav("browse:fm") && idle() && waitForUi([&] {
        return label(page, "radioStation") == "小众FM";
    }, 500));
    shot("fm");
    result = counts();
    check("one-per-route", result.value("charts") == 1 && result.value("discover") == 1
          && result.value("stations") == 1 && result.value("rank:1") == 1);
    auto *fm = cache->lookup(source, "stations");
    auto *charts = cache->lookup(source, "browse:charts");
    auto *root = cache->lookup(source, "home");
    if (!check("lifetimes", fm && charts && root && fm->fresh.isForever()
        && root->fresh.remainingTime() > 3500000 && root->fresh.remainingTime() <= 3600000
        && charts->fresh.remainingTime() > 15000 && charts->fresh.remainingTime() <= 30000)) return;
    charts->fresh.setRemainingTime(0);
    check("stale-visible", nav("browse:charts") && page->loading() && waitForUi([&] {
        return label(page).startsWith("排行榜 1") && page->loading();
    }, 220));
    check("expiry", waitForLabel(page, "排行榜 2 游客") && counts().value("charts") == 2);
    checkF5("f5-browse", page, "排行榜 3 游客", "charts", 3);
    nav("page:0");
    checkF5("f5-home", home, "TC44 首页 2", "home", 2);
    auto *cachedHome = cache->lookup(source, "home");
    if (!cachedHome) return;
    cachedHome->fresh.setRemainingTime(0);
    qApp->applicationStateChanged(Qt::ApplicationActive);
    check("focus-reload", home->loading() && label(home) == "TC44 首页 2"
        && waitForLabel(home, "TC44 首页 2"));
    shell->openPage(3);
    check("shared-discover", nav("browse:discover", false) && !spinner->isLoading()
        && counts().value("discover") == 1);
    nav("page:0");
    check("refresh-retry", home->loading() && waitForLabel(home, "TC44 空首页"));
    shell->openPage(3);
    nav("page:0");
    check("empty-hit", !home->loading() && home->findChild<BrowseSections *>()->isVisible()
          && counts().value("home") == 4);
    home->pageRequested("retry");
    check("first-failure", waitForLabel(page, "测试失败", "pageHint"));
    nav("page:0");
    bar->backButton()->click();
    check("failed-retry", waitForLabel(page, "retry 2 游客"));
    page->pageRequested("slow");
    check("slow-depart", page->loading() && nav("browse:charts") && idle());
    bar->backButton()->click();
    check("slow-rejoin", page->loading() && waitForLabel(page, "slow 1 游客")
          && counts().value("slow") == 1);
    page->pageRequested("auth");
    if (!check("account-change", page->loading() && counts().value("auth") == 1)) return;
    catalog->signIn(source);
    if (!check("login", waitForUi([&] {
        return catalog->isSignedIn(source) && idle() && label(page) == "auth 2 登录";
    }))) return;
    waitForUi([] { return false; }, 880);
    check("old-reply", label(page) == "auth 2 登录" && !cache->lookup(source, "stations"));
    check("new-home", nav("page:0") && home->loading() && waitForUi([&] { return !home->loading(); }));
    auto *liked = shell->findChild<LikedPage *>();
    auto *songs = liked->findChild<SongListView *>();
    auto count = [&] { return songs->model()->rowCount(); };
    check("liked", nav("page:4") && waitForUi([&] { return count() == 20; }));
    songs->loadMore();
    check("pagination", waitForUi([&] { return count() == 22; }));
    shell->openPage(5);
    auto *account = shell->findChild<AccountPage *>();
    auto *fav = account->findChild<SongListView *>();
    auto *accountTabs = account->findChild<QWTabBar *>();
    check("shared-liked", !account->loading() && fav->model()->rowCount() == 22);
    for (int i : {1, 2, 1, 2, 0}) {
        accountTabs->setCurrentIndex(i);
        waitForUi([&] { return !account->loading(); });
    }
    result = counts();
    check("account-tabs", result.value("liked0") == 1 && result.value("liked20") == 1
        && result.value("playlists") == 1 && result.value("following") == 1 && fav->model()->rowCount() == 22);
    catalog->like(source, "liked0-1-0", false, [](const auto &) {});
    check("mutation", waitForUi([&] {
        return count() == 20 && fav->model()->rowCount() == 20
            && songs->rowAt(songs->model()->index(0, 0)).value("hash") == "liked0-2-0";
    }) && counts().value("liked0") == 2);
    catalog->signOut(source);
    check("logout", waitForUi([&] { return !catalog->isSignedIn(source) && !count()
        && !fav->model()->rowCount() && !cache->lookup(source, "liked"); }));
    nav("browse:discover");
    if (!check("fresh-after-logout", waitForLabel(page, "发现音乐 2 游客"))) return;
    shot("signed-out");
    page->pageRequested("source");
    catalog->setCurrentSourceId("tc44-disabled");
    check("source-cleared", !page->loading() && label(page).isEmpty());
    catalog->setCurrentSourceId(source);
    check("source-restore", waitForUi([&] { return idle() && label(page).startsWith("source 2"); }));
    waitForUi([] { return false; }, 880);
    check("source-late", label(page).startsWith("source 2") && counts().value("source") == 2);
    for (int i = 0; i < 25; ++i) {
        page->pageRequested("item" + QString::number(i));
        if (!waitForUi(idle)) break;
    }
    check("bounded", !cache->lookup(source, "browse:item0") && cache->lookup(source, "browse:item1")
          && cache->lookup(source, "browse:item24"));
    page->pageRequested("item0");
    check("evicted-refetch", waitForLabel(page, "item0 2 游客"));
}
