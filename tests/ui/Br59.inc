// SPDX-License-Identifier: Apache-2.0
// Isolated source only. Click real navigation, title actions and media cards.
void runBr59Checks(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[br59] driver start" << dir;
    auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "[br59] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    auto shot = [&](const QString &tag) { check("grab-" + tag, shell->grab().save(dir + "/" + tag + ".png")); };
    auto *home = shell->findChild<SourceHomePage *>();
    auto *catalog = SourceCatalog::instance();
    auto *cache = PageCache::instance();
    shell->resize(1150, 805);
    if (!check("fixture", qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && waitForUi([&] {
        return home && home->isVisible() && home->findChild<QLabel *>("pageTitle")->text() == "BR59 首页"
            && catalog->sourceName(catalog->currentSourceId()) == "BR59 离线测试";
    }))) return;
    const auto source = catalog->currentSourceId();
    auto *pb = Playback::create(nullptr, nullptr);
    auto *queue = pb->queue();
    auto card = [](QWidget *root, const QString &title) -> CoverCard * {
        for (auto *c : root->findChildren<CoverCard *>())
            if (c->isVisible() && c->accessibleName() == title)
                return c;
        return nullptr;
    };
    auto button = [](QWidget *root, const QString &name) -> QWButton * {
        for (auto *b : root->findChildren<QWButton *>())
            if (b->isVisible() && (b->text() == name || b->accessibleName() == name))
                return b;
        return nullptr;
    };
    auto *login = home->findChild<QWButton *>("dailyLogin");
    auto *dailyPlay = home->findChild<QWButton *>("dailyPlay");
    if (!check("login", login && dailyPlay && login->isVisible() && login->height() == 38
               && login->iconSize() == QSize(18, 14) && dailyPlay->iconSize() == login->iconSize())) return;
    auto iconInk = [](QWButton *b) {
        const auto ink = b->QAbstractButton::icon().pixmap(b->iconSize(), b->devicePixelRatioF()).toImage();
        QRect pixels;
        for (int y = 0; y < ink.height(); ++y)
            for (int x = 0; x < ink.width(); ++x)
                if (ink.pixelColor(x, y).alpha() >= 80)
                    pixels |= QRect(x, y, 1, 1);
        const qreal dpr = ink.devicePixelRatio();
        return QRectF(QPointF(pixels.topLeft()) / dpr, QSizeF(pixels.size()) / dpr);
    };
    const auto loginInk = iconInk(login);
    const auto playInk = iconInk(dailyPlay);
    qInfo() << "[br59] logical icon ink login / play" << loginInk << playInk;
    check("login-ink", loginInk.height() >= 11 && playInk.height() >= 10
          && qAbs(loginInk.height() - playInk.height()) <= 2 && qAbs(loginInk.width() - playInk.width()) <= 2);
    check("login-gap", loginInk.right() <= 14 && playInk.right() <= 14
          && qAbs(loginInk.right() - playInk.right()) <= 2);
    const auto cards = home->findChildren<CoverCard *>();
    if (!check("home-grid", cards.size() == 4 && cards.first()->contentWidth() >= 150)) return;
    shot("home");

    BrowsePage *page = nullptr;
    auto route = [&](const QString &key) {
        return check("route-" + key, waitForUi([&] {
            for (auto *p : shell->findChildren<BrowsePage *>())
                if (p->isVisible() && !p->loading() && p->currentPage() == key) {
                    page = p;
                    return true;
                }
            return false;
        }));
    };
    auto open = [&](const QString &title, const QString &key) {
        shell->openPage(0);
        auto *c = card(home, title);
        if (!check("home-" + key, c && c->isVisible())) return false;
        sendMouseClick(c, {c->contentWidth() - 30., c->contentWidth() - 24.});
        return route(key);
    };
    auto wheelOverRows = [&](SongListView *list, QScrollBar *bar) {
        const QPoint pos = list->visualRect(list->model()->index(0, 0)).center();
        const int start = bar->value();
        auto *target = shell->childAt(list->viewport()->mapTo(shell, pos));
        qInfo() << "[br59] wheel" << pos << target << list->viewport()
                << "outer" << start << bar->maximum() << "inner" << list->verticalScrollBar()->maximum();
        if (target != list->viewport())
            return false;
        QWheelEvent event(list->viewport()->mapTo(shell, pos), list->viewport()->mapToGlobal(pos),
                          {}, {0, -120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(shell->windowHandle(), &event);
        const bool moved = waitForUi([&] { return bar->value() > start; }, 350);
        bar->setValue(start);
        return moved;
    };
    auto detail = [&](const QString &key, int rows) {
        if (!route(key)) return false;
        QWButton *play = nullptr, *add = nullptr;
        // Route changes can precede the queued refresh that installs the section widgets.
        if (!check(key + "-buttons", waitForUi([&] {
                play = button(page, "播放");
                add = button(page, "全部加入播放列表");
                return play && add;
            }) && play->isPill() && add->isPill()
                && play->height() == 26 && add->size() == QSize(26, 26)
                && play->iconSize() == QSize(16, 16) && add->iconSize() == QSize(16, 16))) return false;
        auto *title = play->parentWidget()->findChild<QLabel *>("pageTitle");
        check(key + "-right", title && title->font().pixelSize() == 22 && play->height() <= title->height()
            && play->x() > title->geometry().right()
            && add->x() > play->geometry().right() && add->y() == play->y()
            && qAbs(title->geometry().center().y() - play->geometry().center().y()) <= 1);
        auto views = page->findChildren<SongListView *>();
        views.removeIf([](auto *v) { return !v->isVisible(); });
        if (!check(key + "-full", !views.isEmpty() && views.first()->model()->rowCount() == rows
                   && views.first()->height() == rows * views.first()->sizeHintForRow(0))) return false;
        if (key == "ai")
            check("ai-related", views.size() == 2 && views.last()->model()->rowCount() == 7);
        shot(key);
        auto *bar = page->findChild<QScrollArea *>()->verticalScrollBar();
        check(key + "-wheel", wheelOverRows(views.first(), bar));
        const int before = queue->count();
        const auto first = views.first()->rowAt(views.first()->model()->index(0, 0)).value("hash").toString();
        const auto old = pb->musicHash();
        add->click();
        check(key + "-append", waitForUi([&] {
            return queue->count() == before + rows && pb->musicHash() == old
                && queue->tracks().at(before).path == first;
        }));
        play->click();
        check(key + "-play", waitForUi([&] {
            return pb->musicHash() == first && queue->count() == before + rows;
        }));
        return true;
    };
    {
        QVariantMap related{{"title", "类似最近播放"}, {"tracks", QVariantList{
            QVariantMap{{"id", "related"}, {"name", "附属推荐"}}}}};
        QVariantMap primary{{"title", "AI 推荐"}, {"tracks", QVariantList{}}, {"empty", "暂无推荐"}};
        auto data = Browse::normalize(QVariantMap{{"title", "AI 推荐"},
            {"sections", QVariantList{related, primary}}}, "ai");
        BrowseSections panel;
        panel.render(data, source, "ai");
        check("empty-ai", panel.leadTrackRows().isEmpty() && data.meta.isEmpty()
              && data.sections.first().empty == "暂无推荐");
        auto *view = panel.findChild<SongListView *>();
        check("empty-ai-related", view && view->model()->rowCount() == 1
              && panel.findChildren<QWButton *>().isEmpty());
    }
    auto *feature = home->findChild<DailyFeatureCard *>();
    sendMouseClick(feature, {80, 70});
    if (!detail("daily", 30) || !open("发现音乐", "discover")) return;
    auto *artists = card(page, "全部歌手");
    if (!check("singer-link", artists != nullptr)) return;
    artists->click();
    if (!route("singers:0:0")) return;
    auto *filter = card(page, "男歌手");
    auto *portrait = card(page, "林夏");
    if (!check("artist-categories", filter && filter->contentWidth() >= 150 && !filter->isPortrait()
        && card(page, "女歌手") && card(page, "组合"))) return;
    check("portrait", portrait && portrait->isPortrait() && portrait->contentWidth() == filter->contentWidth());
    shot("artists");
    sendMouseClick(filter, {filter->contentWidth() - 30., filter->contentWidth() - 24.});
    if (!route("singers:0:1")) return;
    check("all-artists", card(page, "全部") && card(page, "林夏"));
    if (!open("发现音乐", "discover")) return;
    SectionTitle *more = nullptr;
    if (!check("ai-preview", waitForUi([&] {
        // deleteLater leaves the previous page's hidden children in the tree.
        for (auto *title : page->findChildren<SectionTitle *>())
            if (title->isVisible()) more = title;
        for (auto *view : page->findChildren<SongListView *>())
            if (view->isVisible()) return more && view->model()->rowCount() == 10;
        return false;
    }, 1000))) return;
    sendMouseClick(more, {more->width() - 24., 15});
    if (!detail("ai", 30) || !open("排行榜", "charts")) return;
    CoverCard *rank = nullptr;
    if (!check("rank-card", waitForUi([&] {
        rank = card(page, "热歌榜");
        return rank && rank->isVisible();
    }))) return;
    rank->click();
    if (!detail("rank:7", 100) || !open("有声书", "audiobooks")) return;
    CoverCard *book = nullptr;
    if (!check("book-card", waitForUi([&] {
        book = card(page, "山间来信");
        return book && book->isVisible();
    }))) return;
    auto playBook = [](CoverCard *book) {
        book->setLift(1);
        sendMouseClick(book, {book->contentWidth() - 30., book->contentWidth() - 27.});
    };
    const int before = queue->count();
    playBook(book);
    auto *show = shell->findChild<PlaylistDetailPage *>();
    auto *list = show->findChild<SongListView *>();
    auto *bar = show->findChild<QScrollArea *>()->verticalScrollBar();
    book->click(); // Join the card's in-flight first request.
    if (!check("book-cold", waitForUi([&] {
        return show->isVisible() && list->model()->rowCount() == 30 && queue->count() == before + 30
            && pb->musicHash() == "book0" && bar->maximum() > 800;
    }))) return;
    auto *play = button(show, "播放");
    auto *add = button(show, "全部加入播放列表");
    auto noBookFavorite = [show] {
        for (auto *b : show->findChildren<QAbstractButton *>())
            if (b->isVisible() && (b->text().contains("收藏") || b->accessibleName().contains("收藏")))
                return false;
        return true;
    };
    check("book-buttons", play && add && play->height() == 28 && add->size() == QSize(28, 28)
          && add->y() == play->y() && add->x() > play->geometry().right() && noBookFavorite());
    const auto hints = show->findChildren<QLabel *>("pageHint");
    auto description = [&]() -> QLabel * {
        for (auto *label : hints)
            if (label->isVisible() && !label->accessibleName().isEmpty())
                return label;
        return nullptr;
    };
    auto preview = [&] {
        auto *label = description();
        if (!label || !label->accessibleName().endsWith("简介末尾。"))
            return false;
        auto lines = label->text().split('\n');
        const auto fm = label->fontMetrics();
        return lines.size() == 2 && lines.at(1).endsWith(QChar(0x2026))
            && fm.horizontalAdvance(lines.at(0)) <= label->contentsRect().width()
            && fm.horizontalAdvance(lines.at(1)) <= label->contentsRect().width()
            && label->height() >= label->sizeHint().height()
            && label->height() < 3 * fm.lineSpacing();
    };
    if (!check("book-description", waitForUi(preview))) return;
    const auto firstLine = description()->text().section('\n', 0, 0);
    auto tooltip = []() -> QWidget * {
        for (auto *w : QApplication::topLevelWidgets())
            if (w->inherits("QWToolTip") && w->isVisible())
                return w;
        return nullptr;
    };
    auto hoverDescription = [](QLabel *label) {
        const auto pt = label->rect().center();
        QHelpEvent help(QEvent::ToolTip, pt, label->mapToGlobal(pt));
        QApplication::sendEvent(label, &help);
    };
    hoverDescription(description());
    check("book-full-tip", waitForUi([&] {
        auto *tip = tooltip();
        return tip && tip->accessibleName() == description()->accessibleName()
            && tip->accessibleName().contains('\n') && tip->grab().save(dir + "/book-tip.png");
    }, 750));
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(description(), &leave);
    check("book-tip-cleared", !tooltip());
    // 量实际像素，缺日期的一行不得有幽灵副标题。前两行均使用同一个主播。
    auto textInk = [&](int n, bool artist) {
        const auto row = list->visualRect(list->model()->index(n, 0));
        const int x = artist ? row.width()/2 - 32 : 106;
        auto box = QRect(row.x() + x, row.y() + (artist ? 19 : 39), 90, artist ? 22 : 11);
        auto img = list->viewport()->grab(box).toImage();
        if (img.isNull())
            return -1;
        int ink = 0;
        const int bg = qGray(img.pixel(img.width() - 1, 0));
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                ink += qAbs(qGray(img.pixel(x, y)) - bg) > 30;
        return ink;
    };
    check("book-date", list->rowAt(list->model()->index(0, 0)).value("published") == "2024-02-29"
          && textInk(0, false) > 32);
    check("book-no-date", textInk(1, false) == 0 && textInk(2, false) == 0);
    auto artistCursor = [&] {
        auto *vp = list->viewport();
        const auto pos = list->visualRect(list->model()->index(0, 0)).center() - QPoint(24, 0);
        QMouseEvent move(QEvent::MouseMove, pos, vp->mapToGlobal(pos), Qt::NoButton,
                         Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(vp, &move);
        const auto shape = vp->cursor().shape();
        QApplication::sendEvent(vp, &leave);
        return shape;
    };
    check("book-no-repeat", textInk(0, true) == 0 && artistCursor() == Qt::ArrowCursor);
    // The silent source reports an unsupported stream. Wait for its temporary
    // message to leave the actual header before taking the evidence.
    waitForUi([&] {
        auto *tip = shell->findChild<QWTip *>();
        return !tip || !tip->isVisible();
    }, 3600);
    shot("book");
    auto *vp = list->viewport();
    auto action = [&](int index) {
        const auto row = list->visualRect(list->model()->index(0, 0));
        const QPoint pos(row.x() + row.width() - 248 + 38 * index + 18, row.center().y());
        QMouseEvent move(QEvent::MouseMove, pos, vp->mapToGlobal(pos), Qt::NoButton,
                         Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(vp, &move);
        sendMouseClick(vp, pos);
    };
    {
        auto *store = LocalFavoritesStore::instance();
        const auto likes = store->localLikes();
        const auto items = store->items();
        auto *host = QWDialogHost::instance();
        action(1);
        auto *picker = host->top();
        auto *cancel = picker ? button(picker, "取消") : nullptr;
        if (!check("book-star-picker", cancel && picker->window() == shell
                   && store->items() == items && store->localLikes() == likes)) return;
        shot("book-picker");
        cancel->click();
        check("book-star-cancel", !host->top() && store->items() == items);
        QList<bool> changes;
        QObject observer;
        QObject::connect(catalog, &SourceCatalog::trackLikedChanged, &observer,
                         [&](const QString &id, const QString &track, bool liked) {
            if (id == source && track == "book0") changes.append(liked);
        });
        action(2);
        auto *prompt = host->top();
        auto *dismiss = prompt ? button(prompt, "取消") : nullptr;
        if (!check("guest-like-login", dismiss && button(prompt, "登录")
                   && prompt->window() == shell && !catalog->isSignedIn(source))) return;
        shot("guest-like");
        dismiss->click();
        check("guest-cancel", !host->top() && changes.isEmpty() && !catalog->signingIn()
              && store->items() == items && store->localLikes() == likes);
        auto hits = std::make_shared<QString>();
        catalog->request(source, "browse", {{"page", "heartRequests"}}, 1200,
                         [hits](const SourceCatalog::Reply &r) {
            if (r.ok) *hits = r.value.toMap().value("title").toString();
        });
        check("guest-no-plugin-call", waitForUi([&] { return *hits == "0"; }, 1500));
        QApplication::sendEvent(vp, &leave);
    }
    shell->resize(875, 720);
    check("book-narrow", waitForUi([&] {
        return preview() && description()->text().section('\n', 0, 0).size() < firstLine.size();
    }, 900));
    shot("narrow");
    check("book-wheel", wheelOverRows(list, bar));
    bar->setValue(bar->maximum() - 700);
    if (!check("retry", waitForUi([&] {
        return button(show, "加载失败，重试") && list->model()->rowCount() == 30;
    }))) return;
    button(show, "加载失败，重试")->click();
    for (int n : {60, 90, 120, 150, 180, 210, 211}) {
        if (n > 60) bar->setValue(bar->maximum());
        const bool ready = waitForUi([&] {
            return list->model()->rowCount() == n && !show->loading()
                && list->height() >= n * list->sizeHintForRow(0)
                && bar->maximum() + bar->pageStep() >= list->height() + list->y();
        }, 2000);
        qInfo() << "[br59] episodes" << list->model()->rowCount() << "height" << list->height()
                << "scroll" << bar->value() << bar->maximum() << "loading" << show->loading();
        if (!check("episodes-" + QString::number(n), ready)) return;
    }
    bar->setValue(bar->maximum());
    check("book-end", waitForUi([&] {
        return list->visibleRegion().contains(list->visualRect(list->model()->index(210, 0)).center());
    }, 600));
    shot("end");
    shell->findChild<TitleBarWidget *>()->backButton()->click();
    if (!route("audiobooks") || !check("book-back", (book = card(page, "山间来信")))) return;
    playBook(book);
    check("loaded-card", waitForUi([&] {
        return queue->count() == before + 211 && queue->tracks().last().path == "book210"
            && queue->playListIndex() == before && pb->musicHash() == "book0";
    }));
    book->click();
    check("book-reopen", waitForUi([&] {
        return show->isVisible() && list->model()->rowCount() == 211 && noBookFavorite();
    }));
    check("book-mixed", waitForUi([&] { return textInk(0, true) > 32; })
          && artistCursor() == Qt::PointingHandCursor);
    auto offsets = std::make_shared<QString>();
    catalog->request(source, "browse", {{"page", "offsets"}}, 3000, [offsets](const auto &r) {
        *offsets = r.value.toMap().value("title").toString();
    });
    check("offsets", waitForUi([&] { return !offsets->isEmpty(); })
          && *offsets == "0,30,30,60,90,120,150,180,210");
    qInfo() << "[br59] plugin offsets" << *offsets;
    show->openBrowseDetail("show", "filtered", "后补简介", {});
    if (!check("filtered-first", waitForUi([&] {
        return list->model()->rowCount() == 29 && !show->loading() && bar->maximum() > 800;
    }))) return;
    check("filtered-missing", !description());
    bool publisherVisible = false;
    for (auto *label : hints)
        publisherVisible |= label->isVisible() && label->text().startsWith("朗读工作室");
    check("filtered-single", publisherVisible && textInk(0, true) == 0);
    bar->setValue(bar->maximum());
    check("filtered-page2", waitForUi([&] {
        return list->model()->rowCount() == 35
            && list->rowAt(list->model()->index(34, 0)).value("hash") == "part35";
    }));
    check("filtered-description", waitForUi(preview) && bar->value() > 0);
    check("filtered-guest", list->rowAt(list->model()->index(30, 0)).value("artist") == "特邀嘉宾"
          && textInk(30, true) > 32);
    bar->setValue(bar->maximum());
    shot("filtered");
    show->openBrowseDetail("show", "plain", "短简介", {});
    if (!check("book-short", waitForUi([&] {
        return description() && description()->text() == "无作者和日期。" && list->model()->rowCount() == 2;
    }))) return;
    hoverDescription(description());
    check("book-short-no-tip", !waitForUi([&] { return tooltip() != nullptr; }, 90));
    // Check the exact episode order seen by a card after loading each type
    // of show through the same cache used by the detail view.
    auto cachedShow = [&](const QString &id, int pages, int count) {
        const auto key = PageCache::showKey(id);
        for (int i = 0; i < pages; ++i) {
            cache->load(source, key, i ? PageCache::More : PageCache::Open);
            if (!waitForUi([&] {
                const auto *e = cache->lookup(source, key);
                return e && !e->request;
            })) return false;
            const auto *e = cache->lookup(source, key);
            if (!e->error.isEmpty() || !e->revision || e->more != (i + 1 < pages))
                return false;
        }
        auto played = std::make_shared<QVariantList>();
        cache->forPlayback(source, id, [played](const PageCache::Entry &entry) {
            *played = entry.value.toList();
        });
        if (played->size() != count)
            return false;
        for (int i = 0; i < count; ++i)
            if (played->at(i).toMap().value("hash").toString() != id + QString::number(i))
                return false;
        return true;
    };
    check("show-small-offsets", cachedShow("tiny", 3, 8));
    check("show-explicit-overlap", cachedShow("cursor", 4, 7));
    check("show-repeat-stop", cachedShow("repeat", 2, 16));
    check("show-empty-stop", cachedShow("empty", 2, 2));
    check("show-small-filtered", cachedShow("compact", 3, 12));
    check("show-filtered-series", cachedShow("serial", 4, 92));
    auto calls = std::make_shared<QString>();
    catalog->request(source, "browse", {{"page", "pageCalls"}}, 3000, [calls](const auto &r) {
        *calls = r.value.toMap().value("title").toString();
    });
    check("show-cursor-trace", waitForUi([&] { return !calls->isEmpty(); })
          && *calls == "filtered0,filtered29,filtered30,tiny0,tiny3,tiny5,cursor0,cursor7,cursor11,cursor13,"
                       "repeat0,repeat16,repeat17,repeat19,repeat23,repeat31,repeat47,empty0,empty2,"
                       "compact0,compact4,compact5,compact9,compact10,"
                       "serial0,serial27,serial28,serial30,serial58,serial59,serial61,serial91");
    qInfo() << "[br59] show cursor trace" << *calls;
    // A cold image reply must not replace a different, already cached book.
    const auto cold = dir + "/cold.png", hot = dir + "/hot.png";
    QImage sample(32, 32, QImage::Format_RGB32);
    sample.fill(Qt::red);
    if (!check("cold-image", sample.save(cold))) return;
    sample.fill(Qt::blue);
    if (!check("hot-image", sample.save(hot))) return;
    auto *covers = CoverLoader::instance();
    const CoverSize detailSize{CoverSize::Detail, 212};
    covers->fetch(hot, detailSize, show, [](const QPixmap &) {});
    if (!check("hot-cached", waitForUi([&] { return !covers->cached(hot, detailSize, show).isNull(); }))) return;
    show->openBrowseDetail("show", "book", "旧书", cold);
    show->openBrowseDetail("show", "filtered", "新书", hot);
    auto *art = show->findChild<QWCoverBox *>();
    check("late-cover", waitForUi([&] { return !covers->cached(cold, detailSize, show).isNull(); })
          && art && !art->isLoading() && !art->coverPixmap().isNull()
          && art->coverPixmap().toImage().pixelColor(0, 0) == Qt::blue);
    shell->openPage(0);
    catalog->signIn(source);
    check("account-clears-show", waitForUi([&] {
        return catalog->isSignedIn(source) && !cache->lookup(source, PageCache::showKey("book"))
            && list->model()->rowCount() == 0;
    }));
    if (!check("logged-home", waitForUi([&] { return card(home, "有声书") != nullptr; }))
        || !open("有声书", "audiobooks")) return;
    if (!check("logged-book", waitForUi([&] { return (book = card(page, "山间来信")) != nullptr; }))) return;
    book->click();
    if (!check("logged-episodes", waitForUi([&] {
        return show->isVisible() && list->model()->rowCount() == 30 && !show->loading();
    }))) return;
    {
        auto *store = LocalFavoritesStore::instance();
        const auto likes = store->localLikes();
        const auto items = store->items();
        auto *host = QWDialogHost::instance();
        QList<bool> changes;
        QObject observer;
        QObject::connect(catalog, &SourceCatalog::trackLikedChanged, &observer,
                         [&](const QString &id, const QString &track, bool liked) {
            if (id == source && track == "book0") changes.append(liked);
        });
        action(2);
        check("book-source-like", waitForUi([&] { return changes == QList<bool>{true}; }, 1600)
              && !host->top() && store->items() == items && store->localLikes() == likes);
        action(2);
        check("book-source-unlike", waitForUi([&] { return changes == QList<bool>{true, false}; }, 1600)
              && !host->top() && store->items() == items && store->localLikes() == likes);
        QApplication::sendEvent(vp, &leave);
    }
}
