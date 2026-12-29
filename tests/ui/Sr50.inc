// SPDX-License-Identifier: Apache-2.0
// tests/ui/sr50.js 经真实输入框、服务路由、IPC 和插件会话回填，不给视图播种。
void runSr50Checks(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[sr50] driver start" << dir;
    auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "[sr50] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    auto *api = MusicApiService::instance();
    auto *model = api->searchSongsResults();
    auto *page = shell->findChild<SearchPage *>();
    auto *input = shell->findChild<QWSearchInput *>();
    auto *home = shell->findChild<SourceHomePage *>();
    auto *detail = shell->findChild<PlaylistDetailPage *>();
    auto fixture = [home] { return home->findChild<QLabel *>("pageTitle")->text(); };
    if (!check("fixture", page && home && input && detail && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME")
            && waitForUi([&] { return fixture() == "SR50" || fixture() == "LD31"; })))
        return;
    auto *tabs = page->findChild<QWTabBar *>();
    auto *list = page->findChild<SongListView *>();
    auto *empty = page->findChild<QWEmptyState *>();
    auto *meta = page->findChild<QLabel *>("pageHint");
    auto *more = page->findChild<QWButton *>("searchMore");
    auto *refresh = page->findChild<QWButton *>("searchRefresh");
    auto submit = [&](const QString &query) {
        input->setText(query);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(input, &enter);
    };
    auto id = [model](int row = 0) { return model->get(row).value("hash").toString(); };
    auto ready = [&](int rows) {
        return waitForUi([&] { return !page->loading() && model->rowCount() == rows; }, 2500);
    };
    auto idle = [&] { return waitForUi([&] { return !api->loadState(); }, 2500); };
    auto bottom = [](QScrollBar *bar) { bar->setValue(bar->maximum()); };

    submit("夜航");
    if (fixture() == "LD31") {  // 同一个搜索协议，插件仅提供 album、playlist 详情。
        check("capabilities", ready(1) && waitForUi([&] { return tabs->count() == 3; })
              && tabs->tabData(1) == "albums" && tabs->tabData(2) == "playlists");
        return;
    }
    if (!check("submit", ready(17) && list && list->isVisible() && list->model() == model
                && more && more->isVisible() && refresh && meta && tabs && tabs->count() == 5))
        return;
    check("track", id() == "夜航/tracks/0/0/0" && model->get(0).value("source").toInt() == api->songSource()
          && model->get(0).value("artist") == "林青" && meta->text().contains("17 首")
          && shell->grab().save(dir + "/tracks.png"));
    bottom(list->verticalScrollBar());
    check("auto-page", page->loading() && !more->isEnabled());
    more->click();
    check("offset", ready(19) && id(17) == "夜航/tracks/17/0/0"
          && !more->isVisible() && meta->text().contains("19 首"));
    refresh->click();
    check("refresh", ready(17) && list->verticalScrollBar()->value() == 0);
    const QStringList kinds = {"artists", "albums", "playlists", "shows"};
    for (int i = 0; i < kinds.size(); ++i) {
        const auto kind = kinds.at(i);
        sendMouseClick(tabs, tabs->tabRect(i + 1).center());
        const QString first = "夜航/" + kind + "/0/0/0";
        if (!check(kind, ready(17) && id() == first && !list->isVisible()
                     && page->findChildren<CoverCard *>().size() == 17))
            continue;
        if (i == 0) {
            check("grid-shot", shell->grab().save(dir + "/artists.png"));
            bottom(page->findChild<QScrollArea *>()->verticalScrollBar());
            check("grid-more", ready(19) && id(18) == "夜航/artists/17/1/0"
                  && page->findChildren<CoverCard *>().size() == 19);
        }
        page->findChild<QScrollArea *>()->verticalScrollBar()->setValue(0);
        auto *card = page->findChild<CoverCard *>();
        sendMouseClick(card, card->rect().center());
        check(kind + "-open", waitForUi([&] {
            auto *songs = detail->findChild<SongListView *>();
            return detail->isVisible() && !detail->loading() && songs && songs->isVisible()
                && (songs->model() == api->playlistSong()) == (kind != "shows")
                && songs->rowAt(songs->model()->index(0, 0)).value("hash") == first;
        }, 2000));
        if (kind == "albums")
            page->search("background", "tracks"); // 页面已变化时，返回需按快照恢复类别和关键词。
        shell->findChild<TitleBarWidget *>()->backButton()->click();
        check(kind + "-back", page->isVisible() && page->kind() == kind
              && waitForUi([&] { return id() == first; }, 1200));
    }
    tabs->setCurrentIndex(0);
    submit("old");
    submit("new");
    check("latest", ready(3) && id() == "new/tracks/0/0/0" && api->loadState());
    check("late", idle() && model->rowCount() == 3 && id() == "new/tracks/0/0/0");
    submit("repeat");
    submit("other");
    submit("repeat");
    check("aba", ready(3) && id() == "repeat/tracks/0/0/2" && idle() && model->rowCount() == 3);
    submit("switch");
    tabs->setCurrentIndex(2);
    check("late-kind", ready(3) && idle() && model->rowCount() == 3 && id() == "switch/albums/0/0/0");
    tabs->setCurrentIndex(0);
    submit("escape");
    if (check("page-one", ready(17))) {
        more->click();
        submit("new");
        check("late-page", ready(3) && idle() && model->rowCount() == 3 && id() == "new/tracks/0/0/0");
    }
    auto *vp = list->viewport();
    auto hand = [vp](QPoint pos) {
        QMouseEvent move(QEvent::MouseMove, pos, vp->mapToGlobal(pos),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(vp, &move);
        return vp->cursor().shape() == Qt::PointingHandCursor;
    };
    const QPoint artist(vp->width() / 2 - 26, 30);
    check("artist-bounds", !hand(artist + QPoint(28, 0)) && !hand(artist + QPoint(0, 16))
          && hand(artist));
    sendMouseClick(vp, artist);
    check("artist-search", ready(3) && id() == "林青/tracks/0/0/0");
    submit("old");
    page->clearResults();
    check("clear", idle() && !page->loading() && model->rowCount() == 0 && meta->text().isEmpty()
          && page->keyword().isEmpty() && !tabs->isVisible() && !more->isVisible());
    submit("full");
    check("full-end", ready(20) && !more->isVisible());
    submit("empty");
    check("empty", ready(0) && empty && empty->isVisible() && !more->isVisible()
          && shell->grab().save(dir + "/empty.png"));
    submit("error");
    if (check("error", ready(0) && empty->isVisible() && empty->findChild<QWButton *>()->isVisible()
              && shell->grab().save(dir + "/error.png"))) {
        empty->findChild<QWButton *>()->click();
        check("retry", ready(3) && id() == "error/tracks/0/0/0" && !empty->isVisible());
    }
    submit("retry");
    if (check("retry-start", ready(17))) {
        more->click();
        check("keep-page", ready(17) && id() == "retry/tracks/0/0/0" && more->text().contains("重试"));
        more->click();
        check("retry-offset", ready(19) && id(17) == "retry/tracks/17/0/0");
    }
    submit("blank");
    if (check("blank-start", ready(17))) {
        more->click();
        check("empty-end", ready(17) && !more->isVisible());
    }
}
