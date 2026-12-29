// SPDX-License-Identifier: Apache-2.0
// Search with an online source and the isolated local library.
#include "widgets/pages/SearchPage.h"

static void checkSidebarSearch(ShellWindow *shell, QWNavList *nav, QWButton *mode, const QString &dir)
{
    const auto check = [](const char *name, bool ok) {
        qInfo().noquote() << "[search117] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    const auto wait = [](auto ready) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < 6000) {
            QEventLoop loop;
            QTimer::singleShot(25, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return ready();
    };
    auto *input = shell->findChild<QWSearchInput *>();
    auto *title = shell->findChild<TitleBarWidget *>();
    auto *lib = shell->findChild<LocalLibraryContainer *>();
    auto *online = shell->findChild<SearchPage *>();
    auto *catalog = SourceCatalog::instance();
    if (!check("isolated", input && title && lib && online && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME")
               && wait([&] { return !catalog->currentSourceId().isEmpty(); })))
        return;
    auto row = [nav](const QString &name) {
        for (int i = 0; i < nav->count(); ++i)
            if (nav->item(i)->data(Qt::UserRole + 1) == name)
                return i;
        return -1;
    };
    const auto selected = [&] { return row("搜索结果") >= 0 && nav->currentRow() == row("搜索结果"); };
    const auto key = [input](int code) {
        QKeyEvent e(QEvent::KeyPress, code, code == Qt::Key_Enter ? Qt::KeypadModifier : Qt::NoModifier);
        QApplication::sendEvent(input, &e);
    };
    const auto submit = [&](const QString &q) { input->setText(q); key(Qt::Key_Return); };
    auto *back = title->backButton();
    auto *forward = title->forwardButton();
    if (lib->isVisible())
        mode->click();
    input->setFocus();
    QInputMethodEvent preedit("yehang", {});
    QApplication::sendEvent(input, &preedit);
    check("preedit", !online->isVisible() && row("搜索结果") < 0);
    QInputMethodEvent commit;
    commit.setCommitString("夜航");
    QApplication::sendEvent(input, &commit);
    check("commit", !online->isVisible() && input->text() == "夜航");
    key(Qt::Key_Return);
    auto *list = online->findChild<SongListView *>();
    auto *onlineTabs = online->findChild<QWTabBar *>();
    if (!check("online-submit", wait([&] {
        return selected() && online->isVisible() && online->keyword() == "夜航"
            && list && list->model()->rowCount() == 17 && !online->loading()
            && onlineTabs && onlineTabs->count() == 5;
    })))
        return;
    check("online-grab", shell->grab().save(dir + "/online.png"));
    const int count = nav->count();
    onlineTabs->setCurrentIndex(1);
    check("online-kind", online->kind() == "artists" && nav->count() == count);
    back->click();
    check("online-kind-back", online->kind() == "tracks" && selected());
    forward->click();
    check("online-kind-forward", online->kind() == "artists" && selected());
    nav->setCurrentRow(row("首页"));
    check("online-leave", !online->isVisible() && row("搜索结果") >= 0);
    nav->setCurrentRow(row("搜索结果"));
    check("online-revisit", online->isVisible() && online->kind() == "artists" && selected());
    mode->click();
    check("local-separate", lib->isVisible() && row("搜索结果") < 0 && input->text().isEmpty());
    lib->registerFolders(qEnvironmentVariable("WANMUSIC_B3_MUSIC_DIRS").split(';', Qt::SkipEmptyParts));
    if (!check("library", wait([&] { return !lib->isScanning() && lib->aggregator()->totalCount() == 13; })))
        return;
    lib->preparePlaylistFixture();
    nav->setCurrentRow(row("歌曲"));
    input->setText("  north   FERRY ");
    QEventLoop pause;
    QTimer::singleShot(330, &pause, &QEventLoop::quit);
    pause.exec();
    auto table = [lib]() -> TrackTableView * {
        for (auto *v : lib->findChildren<TrackTableView *>())
            if (v->isVisible()) return v;
        return nullptr;
    };
    check("typing-no-filter", row("搜索结果") < 0 && table() && table()->model()->rowCount() == 13);
    key(Qt::Key_Enter);
    if (!check("local-keypad", selected() && lib->currentView() == LocalLibraryContainer::SearchView
               && table() && table()->model()->rowCount() == 1
               && table()->model()->index(0, 0).data(LocalLibraryModel::TitleRole) == "Last Ferry"))
        return;
    QApplication::processEvents();
    check("local-grab", shell->grab().save(dir + "/local.png"));
    key(Qt::Key_Return);
    back->click();
    check("repeat-no-duplicate", lib->currentView() == 1 && table() && table()->model()->rowCount() == 13);
    forward->click();
    check("local-forward", selected() && table() && table()->model()->rowCount() == 1);
    submit("North");
    auto *tabs = lib->findChild<QWTabBar *>("localSearchTabs");
    auto grid = [lib]() -> CardGridView * {
        for (auto *v : lib->findChildren<CardGridView *>())
            if (v->isVisible()) return v;
        return nullptr;
    };
    auto open = [&](int tab, const QString &query, const QString &kind, const QString &name) {
        submit(query);
        tabs->setCurrentIndex(tab);
        if (!wait([&] { return grid() && grid()->model()->rowCount() == 1; }))
            return false;
        auto *cards = grid();
        const auto index = cards->model()->index(0, 0);
        if (index.data(GroupListModel::NameRole) != name)
            return false;
        emit cards->clicked(index);
        const bool opened = lib->detailKind() == kind && lib->detailName() == name;
        back->click();
        return opened && selected() && grid() && tabs->currentIndex() == tab && input->text() == query;
    };
    if (!check("local-tabs", tabs && tabs->count() == 4))
        return;
    check("artist-detail", open(1, "North", "artist", "North Echo"));
    check("album-detail", open(2, "City", "album", "City Lights"));
    check("playlist-detail", open(3, "司机", "playlist", "司机测试歌单"));
    submit("无匹配内容");
    check("local-empty", selected() && grid() && !grid()->model()->rowCount());
    back->click();
    check("query-back", input->text() == "司机" && selected() && grid() && grid()->model()->rowCount() == 1);
    mode->click();
    check("online-remembered", input->text() == "夜航" && row("搜索结果") >= 0);
    const auto source = catalog->currentSourceId();
    catalog->setCurrentSourceId("search117-unused");
    check("source-isolated", input->text().isEmpty() && row("搜索结果") < 0);
    catalog->setCurrentSourceId(source);
    check("source-restored", input->text() == "夜航" && row("搜索结果") >= 0);
    mode->click();
    nav->setCurrentRow(row("搜索结果"));
    check("local-remembered", selected() && input->text() == "司机" && tabs->currentIndex() == 3);
    key(Qt::Key_Escape);
    check("escape-home", row("搜索结果") < 0 && input->text().isEmpty() && lib->currentView() == 0);
    mode->click();
    nav->setCurrentRow(row("搜索结果"));
    auto *clear = input->findChild<QAbstractButton *>("searchClear");
    if (clear)
        clear->click();
    check("clear-home", clear && input->text().isEmpty() && !online->isVisible() && row("搜索结果") < 0);
}
