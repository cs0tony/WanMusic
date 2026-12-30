// SPDX-License-Identifier: Apache-2.0
// RIG_SOURCE=sr50 WANMUSIC_B6A_DRIVER=suggest:@OUT.
#include "widgets/Config.h"
#include <utility>

static void checkSearchFocus(ShellWindow *shell)
{
    const auto check = [](const char *name, bool ok) {
        qInfo().noquote() << "[focus119] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    auto *input = shell->findChild<QWSearchInput *>("sidebarSearch");
    auto *panel = shell->findChild<QWidget *>("searchSuggestions");
    if (!check("widgets", input && panel))
        return;
    const auto pause = [] {
        QEventLoop loop;
        QTimer::singleShot(20, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto open = [panel] { return panel->isVisible(); };
    auto *outside = shell->centralWidget();
    const QPoint outsidePoint = outside->rect().center();
    const auto outsideClick = [&] {
        QMouseEvent press(QEvent::MouseButtonPress, outsidePoint,
                          outside->mapToGlobal(outsidePoint), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(outside, &press);
    };
    const auto escape = [input] {
        QKeyEvent key(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(input, &key);
    };
    input->setFocus(Qt::TabFocusReason);
    QInputMethodEvent commit;
    commit.setCommitString(QStringLiteral("焦点测试"));
    QApplication::sendEvent(input, &commit);
    check("typing-opens", open() && input->hasFocus());
    outsideClick();
    check("outside-ends-search", !open() && !input->hasFocus());
    input->setFocus(Qt::PopupFocusReason);
    pause();
    check("popup-restore-ignored", !open() && !input->hasFocus());
    input->setFocus(Qt::TabFocusReason);
    check("tab-reopens", open());
    input->clearFocus();
    outsideClick();
    input->setFocus(Qt::PopupFocusReason);
    pause();
    check("focusout-before-click", !open() && !input->hasFocus());
    input->setFocus(Qt::TabFocusReason);
    check("tab-after-popup", open());
    escape();
    check("escape-dismiss", !open() && input->hasFocus() && input->text() == QStringLiteral("焦点测试"));
    const QPoint inputPoint = input->rect().center();
    QMouseEvent inputPress(QEvent::MouseButtonPress, inputPoint,
                           input->mapToGlobal(inputPoint), Qt::LeftButton,
                           Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(input, &inputPress);
    check("click-reopens", open());
    escape();
    escape();
    check("escape-clear", input->text().isEmpty());
}

static void checkSearchSuggestions(ShellWindow *shell, QWButton *mode, const QString &dir)
{
    const auto check = [](const char *name, bool ok) {
        qInfo().noquote() << "[ux119] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    const auto pause = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto wait = [&](auto ready) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < 4000)
            pause(20);
        return ready();
    };
    auto *catalog = SourceCatalog::instance();
    auto *input = shell->findChild<QWSearchInput *>("sidebarSearch");
    auto *lib = shell->findChild<LocalLibraryContainer *>();
    auto *online = shell->findChild<SearchPage *>();
    if (!check("isolated", QStandardPaths::isTestModeEnabled() && !qEnvironmentVariableIsEmpty("WANMUSIC_DATA_DIR")
               && input && lib && online && mode && wait([&] { return !catalog->currentSourceId().isEmpty(); })))
        return;
    if (lib->isVisible())
        mode->click();
    auto *cfg = Config::instance();
    const auto open = [&] {
        auto *panel = shell->findChild<QWidget *>("searchSuggestions");
        return panel && panel->isVisible();
    };
    const auto rows = [&](const QString &role) {
        auto buttons = shell->findChildren<QAbstractButton *>(role);
        buttons.removeIf([](auto *b) { return !b->isVisible(); });
        return buttons;
    };
    const auto texts = [&](const QString &role) {
        QStringList labels;
        for (auto *button : rows(role))
            labels.append(button->text());
        return labels;
    };
    const auto first = [&] { return texts("searchSuggestion").value(0); };
    const auto checked = [&](const QString &role, int index = 0) {
        auto *button = rows(role).value(index);
        return button && button->isChecked();
    };
    const auto click = [&](const QString &role) {
        auto *button = rows(role).value(0);
        if (!button)
            return false;
        const auto pt = button->rect().center();
        QPointer<QAbstractButton> target(button);
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            if (!target)
                break;
            QMouseEvent event(type, pt, target->mapToGlobal(pt), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(target, &event);
        }
        return true;
    };
    const auto key = [&](int code) {
        QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
        QApplication::sendEvent(input, &event);
    };
    const auto type = [&](const QString &value) {
        input->setFocus();
        if (!input->text().isEmpty())
            input->selectAll();
        QInputMethodEvent commit;
        commit.setCommitString(value);
        QApplication::sendEvent(input, &commit);
    };
    const auto shot = [&](const QString &file) {
        QApplication::processEvents();
        return open() && shell->grab().save(dir + "/" + file + ".png");
    };

    input->setFocus();
    QInputMethodEvent preedit("yehang", {});
    QApplication::sendEvent(input, &preedit);
    pause(320);
    check("preedit-hidden", !open() && !online->isVisible() && input->text().isEmpty());
    type("夜航");
    check("commit-deferred", input->text() == "夜航" && !online->isVisible() && first().isEmpty());
    if (!check("source-suggestions", wait([&] {
            return open() && texts("searchSuggestion") == QStringList{"夜航星", "夜航员"};
        }) && rows("searchQuery").size() == 1 && !online->isVisible()))
        return;
    key(Qt::Key_Down);
    check("query-selected", checked("searchQuery"));
    key(Qt::Key_Up);
    check("up-wrap", checked("searchSuggestion", 1));
    key(Qt::Key_Down);
    key(Qt::Key_Down);
    check("down-select", checked("searchSuggestion") && shot("source"));
    key(Qt::Key_Return);
    check("enter-submit", wait([&] {
        return !open() && online->isVisible() && online->keyword() == "夜航星" && cfg->searchList().value(0) == "夜航星";
    }));
    type("旧词");
    pause(480);
    type("新词");
    check("replacement", wait([&] { return first() == "新词推荐"; }));
    pause(1050);
    check("late-result", first() == "新词推荐" && online->keyword() == "夜航星");
    check("click-submit", click("searchSuggestion") && wait([&] {
        return !open() && online->keyword() == "新词推荐" && cfg->searchList().value(0) == "新词推荐";
    }));
    type("多条");
    check("source-limit", wait([&] { return rows("searchSuggestion").size() == 10; }));
    key(Qt::Key_Escape);
    check("escape-dismiss", !open() && input->text() == "多条" && online->isVisible());
    key(Qt::Key_Escape);
    check("escape-clear", input->text().isEmpty() && !online->isVisible());

    QObject scope;
    int prompts = 0;
    QObject::connect(catalog, &SourceCatalog::loginRequested, &scope, [&] { ++prompts; });
    QObject::connect(catalog, &SourceCatalog::signInPrompt, &scope, [&] { ++prompts; });
    type("登录失效");
    pause(750);
    check("no-login", !prompts && !catalog->signingIn() && rows("searchQuery").size() == 1 && first().isEmpty());
    type("重试联想");
    check("suggest-retry", wait([&] { return first() == "重试成功"; }) && !prompts);
    key(Qt::Key_Escape);

    QStringList recent;
    for (int i = 0; i < 20; ++i)
        recent.append(QStringLiteral("历史%1").arg(i));
    cfg->set_searchList(recent);
    type("新搜索");
    key(Qt::Key_Return);
    recent.removeLast();
    recent.prepend("新搜索");
    check("history-cap", wait([&] { return cfg->searchList() == recent; }));
    type("历史7");
    key(Qt::Key_Return);
    recent.removeOne("历史7");
    recent.prepend("历史7");
    check("history-promote", wait([&] { return cfg->searchList() == recent; }));
    input->setFocus();
    input->selectAll();
    key(Qt::Key_Backspace);
    check("history-panel", wait([&] { return open() && texts("searchHistory") == recent; }));
    check("history-grab", shot("history"));
    check("history-click", click("searchHistory") && input->text() == "历史7" && !open());
    check("clear-button", click("searchClear") && input->text().isEmpty() && !online->isVisible());
    input->clearFocus();
    input->setFocus(Qt::TabFocusReason);
    check("clear-history", wait([&] { return !rows("searchClearHistory").isEmpty(); })
          && click("searchClearHistory") && wait([&] { return cfg->searchList().isEmpty() && !open(); }));

    type("切换");
    pause(480);
    mode->click();
    pause(1050);
    check("switch-cancels-source", lib->isVisible() && !open() && input->text().isEmpty());
    lib->registerFolders(qEnvironmentVariable("WANMUSIC_B3_MUSIC_DIRS").split(';', Qt::SkipEmptyParts));
    if (!check("local-library", wait([&] { return !lib->isScanning() && lib->aggregator()->totalCount() == 13; })))
        return;
    lib->preparePlaylistFixture();
    check("local-playlist", wait([&] { return lib->searchSuggestions("司机").contains("司机测试歌单"); }));
    check("local-title", lib->searchSuggestions("ferry").contains("Last Ferry"));
    check("local-album", lib->searchSuggestions("CITY").contains("City Lights"));
    check("local-words", lib->searchSuggestions("  north   FERRY  ").contains("Last Ferry"));
    type("nOrTh");
    check("local-artist", wait([&] { return first() == "North Echo"; }) && shot("local"));
    check("local-submit", click("searchSuggestion") && input->text() == "North Echo"
          && lib->currentView() == LocalLibraryContainer::SearchView && !open());

    // 仅在隔离的内存模型中构造超量和重复项，验证跨大小写去重及准确词排序。
    auto *model = lib->aggregator()->allModel();
    const auto saved = model->rows();
    QVector<TrackRow> test(16);
    for (int i = 0; i < test.size(); ++i)
        test[i].title = QStringLiteral("needle%1").arg(i);
    test[0].title = "a needle";
    test[1].title = "NEEDLE2";
    test.last().title = "needle";
    model->setRows(std::move(test));
    const auto ranked = lib->searchSuggestions("needle");
    model->setRows(saved);
    QSet<QString> unique;
    for (const auto &term : ranked)
        unique.insert(term.toCaseFolded());
    check("local-ranking", ranked.size() == 10 && unique.size() == 10
          && ranked.first() == "needle" && !ranked.contains("a needle"));
    mode->click();
    check("switch-back", !lib->isVisible() && !open());
}
