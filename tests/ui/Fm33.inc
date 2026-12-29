// SPDX-License-Identifier: Apache-2.0
// Included alongside Dc32.inc for waitForUi and sendMouseClick.
void runFm33Checks(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[fm33] driver start" << dir;
    auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "[fm33] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    auto *home = shell->findChild<SourceHomePage *>();
    if (!check("fixture", qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && waitForUi([&] {
        return home && home->findChild<QLabel *>("pageTitle")->text() == "FM33";
    })))
        return;
    shell->resize(1220, 800);
    QWTheme::instance()->setDark(true);
    for (auto *list : shell->findChildren<QWNavList *>()) {
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->data(Qt::UserRole).toString() == "browse:fm")
                sendMouseClick(list->viewport(), list->visualItemRect(list->item(i)).center());
        }
    }
    BrowsePage *page = nullptr;
    for (auto *p : shell->findChildren<BrowsePage *>())
        if (p->isVisible() && p->currentPage() == "fm") page = p;
    if (!check("sidebar", page && page->loading()))
        return;
    auto shot = [&](const QString &tag) { check("grab-" + tag, shell->grab().save(dir + "/" + tag + ".png")); };
    auto idle = [&] { return !page->loading(); };
    auto retry = [&]() -> QWButton * {
        for (auto *b : page->findChildren<QWButton *>())
            if (b->isVisible() && b->text() == QStringLiteral("重试")) return b;
        return nullptr;
    };
    auto hasText = [&](const QString &text) {
        for (auto *l : page->findChildren<QLabel *>())
            if (l->isVisible() && l->text().contains(text)) return true;
        return false;
    };
    auto button = [&](const QString &name) -> QWButton * {
        for (auto *b : page->findChildren<QWButton *>(name))
            if (b->isVisible()) return b;
        return nullptr;
    };
    auto waitRetry = [&](const QString &message) {
        return waitForUi([&] { return idle() && retry() && hasText(message); });
    };
    const bool failed = waitRetry("电台暂时离线");
    shot("initial");
    if (!check("station-error", failed)) return;
    retry()->click();
    if (!check("empty", waitRetry("暂无电台"))) return;
    retry()->click();
    auto *catalog = SourceCatalog::instance();
    const QString source = catalog->currentSourceId();
    if (!check("ready", waitForUi([&] {
        return idle() && button("radioStart") && catalog->isSignedIn(source)
            && catalog->sourceInfo(source).value("exports").toStringList().contains("stationNext");
    }))) return;
    auto *tabs = page->findChild<QWTabBar *>();
    auto *pb = Playback::create(nullptr, nullptr);
    auto *queue = pb->queue();
    if (!check("two-modes", tabs && tabs->isVisible() && tabs->count() == 2
               && hasText("听听新歌") && !button("radioToggle"))) return;
    shot("ready");
    auto select = [&](int i) { sendMouseClick(tabs, tabs->tabRect(i).center()); };
    select(1);
    check("select-before-play", hasText("少有人知") && queue->count() == 0);
    select(0);
    auto *start = button("radioStart");
    start->click();
    check("tuning", !start->isEnabled() && start->text() == QStringLiteral("正在调台…"));
    check("feed-error", waitForUi([&] { return start->isEnabled() && hasText("稍后再来"); })
          && !queue->count());
    select(1);
    check("description-after-error", hasText("少有人知") && !hasText("稍后再来"));
    start->click();
    auto playing = [&](const QString &id) {
        return pb->musicHash() == id && pb->inplay() && pb->isLoaded() && button("radioToggle");
    };
    const bool started = waitForUi([&] { return playing("small2-0"); });
    shot("playing");
    if (!check("playable-retry", started && queue->count() == 3 && hasText("沿海公路")
               && hasText("白昼") && button("radioNext"))) return;
    auto *toggle = button("radioToggle");
    toggle->click();
    check("pause", waitForUi([&] { return !pb->inplay() && toggle->accessibleName() == QStringLiteral("播放"); }));
    QWTheme::instance()->setDark(false);
    shell->resize(860, 784);
    check("narrow", waitForUi([&] {
        return shell->width() <= 878 && page->width() < 700 && page->rect().contains(button("radioNext")->mapTo(
            page, button("radioNext")->rect().bottomRight()));
    }));
    shot("paused");
    toggle->click();
    check("resume", waitForUi([&] { return pb->inplay() && toggle->accessibleName() == QStringLiteral("暂停"); }));
    if (check("like-capability", waitForUi([&] { return button("radioLike"); }, 800))) {
        auto *like = button("radioLike");
        like->click();
        check("like", waitForUi([&] { return like->isEnabled() && like->isChecked(); }));
        auto *bar = shell->findChild<QWidget *>("playBar");
        auto hearts = bar ? bar->findChildren<QWButton *>() : QList<QWButton *>();
        hearts.removeIf([](QWButton *b) { return b->toolTip() != QStringLiteral("平台喜欢"); });
        check("like-sync", hearts.size() == 1 && hearts.first()->isChecked());
    }
    button("radioNext")->click();
    check("next-and-refill", waitForUi([&] {
        return playing("small2-1") && hasText("海岸线") && queue->count() == 6
            && queue->trackAt(3).path == "small3-0" && button("radioLike")
            && !button("radioLike")->isChecked();
    }));
    if (auto *like = button("radioLike")) {
        like->click();
        check("like-rollback", waitForUi([&] { return like->isEnabled() && !like->isChecked(); }));
    }
    pb->previous();
    check("external-previous", waitForUi([&] {
        return playing("small2-0") && hasText("沿海公路") && button("radioLike")
            && button("radioLike")->isChecked();
    }));
    auto *artists = page->findChild<QLabel *>("radioInfo");
    if (check("artist-link", artists && artists->text().contains("href"))) {
        sendMouseClick(artists, QPoint(10, artists->height() / 2));
        check("artist-detail", waitForUi([&] { return !page->isVisible(); }, 1000));
        if (!page->isVisible()) {
            shell->findChild<TitleBarWidget *>()->backButton()->click();
            if (!check("artist-return", waitForUi([&] { return page->isVisible() && button("radioNext"); })))
                return;
        }
    }
    select(0);
    check("switch-while-playing", waitForUi([&] { return playing("normal2-0"); }));
    select(1);
    select(0);
    waitForUi([] { return false; }, 400);
    check("cancel-switch", pb->musicHash() == "normal2-0" && tabs->currentIndex() == 0);
    page->loadPage("fm");
    if (!check("station-grid", waitForUi([&] {
        return idle() && button("radioToggle") && page->findChildren<CoverCard *>().size() == 5;
    }))) return;
    shell->resize(1210, 964);
    waitForUi([&] { return page->width() > 800; });
    shot("grid");
    auto *device = page->findChildren<CoverCard *>().at(2);
    sendMouseClick(device, device->rect().center());
    check("device-error", waitForUi([&] {
        return pb->musicHash() == "other02-0" && !pb->inplay() && hasText("设备未就绪");
    }, 2200));
    // 设备拒绝可能先于“尝试播放”的快照到达。重放在途快照和最终停止，
    // 只有下一首真正载入后，界面才应该清掉这次失败。
    pb->applyRemoteState(QCborMap{{QStringLiteral("inplay"), true},
                                  {QStringLiteral("isLoaded"), false},
                                  {QStringLiteral("isLoading"), true}});
    pb->applyRemoteState(QCborMap{{QStringLiteral("inplay"), false},
                                  {QStringLiteral("isLoading"), false}});
    check("device-error-survives-transient", hasText("设备未就绪"));
    if (!check("device-controls-ready", waitForUi([&] { return button("radioNext") != nullptr; })))
        return;
    button("radioNext")->click();
    check("device-recovery", waitForUi([&] { return playing("other02-1") && !hasText("设备未就绪"); }));
    auto *last = page->findChildren<CoverCard *>().last();
    sendMouseClick(last, last->rect().center());
    check("station-card", waitForUi([&] { return playing("other22-0") && hasText("雨声"); }));
    const int count = queue->count();
    queue->moveTo(count - 1, count - 2);
    if (!check("reorder-cancels", waitForUi([&] { return button("radioStart") && !button("radioToggle"); })
               && queue->count() == count)) return;
    button("radioStart")->click();
    queue->clear();
    waitForUi([] { return false; }, 400);
    check("clear-cancels", queue->count() == 0 && button("radioStart"));
    button("radioStart")->click();
    catalog->setCurrentSourceId("fm33-disabled");
    waitForUi([] { return false; }, 400);
    check("cancel-source", queue->count() == 0 && !button("radioStart") && !button("radioToggle"));
    catalog->setCurrentSourceId(source);
    check("return-source-cache", waitForUi([&] {
        auto cards = page->findChildren<CoverCard *>();
        cards.removeIf([](auto *c) { return !c->isVisible(); });
        return idle() && button("radioStart") && cards.size() == 5;
    }));
    page->loadPage("fm");
    check("return-source-browse-fallback", waitForUi([&] { return idle() && button("radioStart"); }));
    // Only the local, permissionless simulated device may change account state.
    if (catalog->sourceName(source) == QStringLiteral("离线电台")) {
        catalog->signOut(source);
        check("explicit-login", waitForUi([&] {
            return !catalog->isSignedIn(source) && button("radioStart")
                && button("radioStart")->text() == QStringLiteral("登录")
                && !catalog->signingIn() && !queue->count();
        }));
    }
}
