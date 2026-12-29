// SPDX-License-Identifier: Apache-2.0
// Included in ShellDriver's anonymous namespace for waitForUi and sendMouseClick.
void runDc32Checks(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[dc32] driver start" << dir;
    auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "[dc32] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    auto *home = shell->findChild<SourceHomePage *>();
    if (!check("fixture", qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && waitForUi([&] {
        return home && home->findChild<QLabel *>("pageTitle")->text() == "DC32";
    })))
        return;
    {
        // Opaque routes: pick the named track section, never an unrelated
        // artist panel. A missing route denotes the home page's original order.
        const QVariantMap related{{"title", "关联"}, {"tracks", QVariantList{
            QVariantMap{{"id", "r"}, {"name", "第二首"}}}}};
        const QVariantMap named{{"title", "专题"}, {"tracks", QVariantList{
            QVariantMap{{"id", "p"}, {"name", "第一首"}}}}};
        const QVariantMap filter{{"links", QVariantList{
            QVariantMap{{"page", "north-bridge"}, {"title", "乐队"}}}}};
        const QVariantMap artists{{"title", "专题"}, {"artists", QVariantList{
            QVariantMap{{"id", "a"}, {"name", "组合"}}}}};
        const auto normalize = [](const QVariantList &sections, const QString &key) {
            return Browse::normalize(QVariantMap{{"title", "专题"}, {"sections", sections}}, key);
        };
        auto first = [](const Browse::BrowseData &data) {
            return Browse::firstTrackRows(data).value(0).toMap().value("hash").toString();
        };
        check("custom-primary", first(normalize({related, named}, "route-X")) == "p");
        check("home-order", first(normalize({related, named}, {})) == "r");
        check("ambiguous-order", first(normalize({related, named, named}, "route-Y")) == "r");
        check("non-track-title", first(normalize({related, artists}, "route-Z")) == "r");
        BrowseSections panel;
        panel.render(normalize({filter, artists}, "directory"), {}, "directory");
        check("custom-artist-grid", panel.findChildren<CoverCard *>().size() == 2);
        check("declared-icon", Browse::navigationIcon({{"page", "opaque"}, {"icon", "chart"}}, {}) == "chart-bar");
        check("custom-icon-fallback", Browse::navigationIcon({{"page", "opaque"}}, "music") == "music");
    }
    auto active = [shell](const QString &key) -> BrowsePage * {
        for (auto *page : shell->findChildren<BrowsePage *>())
            if (page->isVisible() && page->currentPage() == key && !page->loading())
                return page;
        return nullptr;
    };
    auto select = [&](const QString &key) -> BrowsePage * {
        for (auto *list : shell->findChildren<QWNavList *>()) {
            for (int i = 0; i < list->count(); ++i) {
                auto *item = list->item(i);
                if (item->data(Qt::UserRole).toString() != "browse:" + key)
                    continue;
                sendMouseClick(list->viewport(), list->visualItemRect(item).center());
                if (waitForUi([&] { return active(key); }))
                    return active(key);
            }
        }
        return nullptr;
    };
    auto hasPlayAll = [](BrowsePage *page) {
        bool play = false, add = false;
        for (auto *b : page->findChildren<QWButton *>()) {
            if (!b->isVisible())
                continue;
            play |= b->text() == QStringLiteral("播放") && b->isPill();
            add |= b->accessibleName() == QStringLiteral("全部加入播放列表") && b->isPill();
        }
        return play && add;
    };
    auto visibleCards = [](BrowseSections *sections) {
        auto cards = sections->findChildren<CoverCard *>();
        cards.removeIf([](CoverCard *card) { return !card->isVisible(); });
        return cards;
    };
    auto grid = [](BrowseSections *sections, int expected) {
        int n = 0;
        for (auto *layout : sections->findChildren<AdaptiveCardGrid *>()) {
            auto *host = layout->parentWidget();
            if (!host->isVisible())
                continue;
            const int cols = qMax(2, (host->width() + 16) / 166);
            const int side = (host->width() + 16) / cols - 16;
            for (int i = 0; i < layout->count(); ++i) {
                auto *card = qobject_cast<CoverCard *>(layout->itemAt(i)->widget());
                if (!card || card->contentWidth() != side || card->x() != i % cols * (side + 16)
                    || card->y() != i / cols * (card->height() + 16)
                    || card->x() + side > host->width() || card->geometry().bottom() >= host->height()
                    || card->mapTo(sections, card->rect().bottomLeft()).y() >= sections->height())
                    return false;
                ++n;
            }
        }
        return n == expected;
    };
    for (const QString key : {QStringLiteral("discover"), QStringLiteral("charts")}) {
        const bool discover = key == "discover";
        shell->resize(1280, 840);
        auto *page = select(key);
        if (!check(key + " sidebar", page))
            return;
        auto *sections = page->findChild<BrowseSections *>();
        if (discover) {
            auto *view = sections->findChild<SongListView *>();
            check("AI rows", view && view->model()->rowCount() == 10);
            check("no count", !sections->findChild<QLabel *>("pageHint"));
            check("no play all", !hasPlayAll(page));
            check("header", shell->grab().save(dir + "/header.png"));
        }
        for (bool narrow : {false, true}) {
            QWTheme::instance()->setDark(!narrow);
            shell->resize(narrow ? 860 : 1280, 840);
            const QString name = key + (narrow ? "-narrow" : "-wide");
            check(name, waitForUi([&] {
                return grid(sections, discover ? 7 : 13)
                    && (narrow ? sections->width() < 700 : sections->width() > 800);
            }, 800));
            const auto cards = visibleCards(sections);
            qInfo() << "[dc32]" << name << sections->size() << "cards" << cards.size()
                    << "side" << (cards.isEmpty() ? 0 : cards.first()->contentWidth());
            check(name + " grab", sections->grab().save(dir + "/" + name + ".png"));
        }
        auto cards = visibleCards(sections);
        if (discover) {
            if (cards.size() != 7)
                continue;
            const QStringList routes = {"scene:1", "scene:2", "theme:1", "singers:7:0",
                                        "singers:0m:0", "hot", "custom"};
            for (int i = 0; i < routes.size(); ++i) {
                auto *card = cards.at(i);
                const int side = card->contentWidth();
                // Plain links must navigate even where playable media has a play button.
                sendMouseClick(card, QPoint(side - 30, side - 24));
                check(routes.at(i), waitForUi([&] { return active(routes.at(i)); })
                      && hasPlayAll(active(routes.at(i))));
                page = select(key);
                if (!check("return", page))
                    return;
                cards = visibleCards(page->findChild<BrowseSections *>());
                if (cards.size() != 7)
                    return;
            }
        } else if (!cards.isEmpty()) {
            auto *card = cards.first();
            const int side = card->contentWidth();
            card->setLift(1);
            sendMouseClick(card, QPoint(side - 30, side - 27));
            auto *pb = Playback::create(nullptr, nullptr);
            check("rank-play", waitForUi([&] {
                return active(key) && pb->queue()->count() == 7 && pb->musicHash() == "rank:0-0";
            }));
            sendMouseClick(card, card->rect().center());
            check("rank-open", waitForUi([&] { return active("rank:0"); }));
        }
    }
}
