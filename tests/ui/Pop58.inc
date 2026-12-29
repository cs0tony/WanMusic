// SPDX-License-Identifier: Apache-2.0
// 本地音频打开真实详情，随后从队列镜像入口确定性模拟切歌、保存与同首数重排。
void runPop58Checks(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[pop58] driver start" << dir;
    auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "[pop58] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    auto *bar = shell->findChild<PlayBarWidget *>();
    if (!check("isolated", bar && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1
               && QDir().mkpath(dir)))
        return;
    auto button = [](QWidget *root, const QString &tip) -> QWButton * {
        for (auto *b : root->findChildren<QWButton *>())
            if (b->toolTip() == tip)
                return b;
        return nullptr;
    };
    auto click = [](QWidget *w) { sendMouseClick(w, w->rect().center()); };
    auto escape = [](QWidget *w) {
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(w, &esc);
    };
    auto inlinePanel = [shell](QWidget *w) {
        return w && w->isVisible() && !w->isWindow() && w->window() == shell && !w->windowHandle()
            && shell->rect().contains(QRect(w->mapTo(shell, QPoint()), w->size()));
    };
    shell->move(4, 4);
    auto *pb = Playback::create(nullptr, nullptr);
    auto *q = pb->queue();
    auto *dialogs = QWDialogHost::instance();
    const auto fixture = qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE");
    if (!check("fixture", QFileInfo::exists(fixture) && pb->enqueue("本地试听", fixture, "测试音频", -1)))
        return;
    pb->playIndex(0);
    if (!check("hash", waitForUi([&] { return pb->musicHash() == fixture; })))
        return;
    auto *detail = button(bar, "歌曲详情");
    if (!check("detail-button", detail != nullptr))
        return;
    click(detail);
    auto *info = qobject_cast<MusicInfoDialog *>(dialogs->top());
    if (!check("detail", inlinePanel(info) && info->findChild<QWTabBar *>()
               && info->findChild<QWTabBar *>()->count() == 1
               && shell->grab().save(dir + "/detail.png")))
        return;
    CloudPlaylists::showSongInfo(info, {{"title", "远山"}, {"artist", "测试歌手"},
                                       {"hash", "pop58"}, {"duration", 125}});
    auto *song = dialogs->top();
    if (!check("song", inlinePanel(song) && song != info && dialogs->escDepth() == 2
               && shell->grab().save(dir + "/song.png")))
        return;
    escape(song);
    check("esc-top", dialogs->top() == info && inlinePanel(info));
    sendMouseClick(info->parentWidget(), QPoint(8, 8));
    check("veil", !dialogs->top() && !info->isVisible());

    QVector<QueueTrack> tracks = q->tracks();
    for (int i = 1; i <= 20; ++i)
        tracks.append({QString("试听 %1").arg(i), QString("pop58-%1").arg(i), "测试音频", -1});
    q->applyRemoteReset(tracks, 1);
    q->savedPlaylists()->applyRemoteRows({{10, "收藏", 21, {}}});
    click(bar->queueButton());
    auto *pq = bar->queuePanel();
    auto pinned = [&](int width) {
        const auto bubble = pq->bubbleRect().translated(pq->pos());
        auto *trigger = bar->queueButton();
        const int right = trigger->mapTo(shell, trigger->rect().topRight()).x();
        return shell->rect().contains(pq->geometry()) && bubble.width() == width
            && bubble.right() == right && bubble.bottom() + 9 == bar->mapTo(shell, QPoint()).y()
            && pq->mainPane()->width() == 360
            && pq->mainPane()->mapTo(shell, QPoint()).x() == right + 1 - 360;
    };
    if (!check("queue", pq && waitForUi([&] { return inlinePanel(pq) && pinned(360); })
               && pq->queueRows().size() == tracks.size()))
        return;
    // 子控件 grab 会合成宿主底色。单独绘制前景才能沿用原顶层窗 alpha 断言。
    const qreal dpr = pq->devicePixelRatioF();
    QPixmap raw(pq->size() * dpr);
    raw.setDevicePixelRatio(dpr);
    raw.fill(Qt::transparent);
    pq->render(&raw, QPoint(), QRegion(), QWidget::DrawChildren);
    const QImage panel = raw.toImage();
    const int mid = panel.height() / 2;
    const int shadow = panel.pixelColor(qRound((pq->contentMargin() - 3) * dpr), mid).alpha();
    check("child-paint", panel.pixelColor(0, 0).alpha() == 0 && shadow > 0 && shadow < 80
          && panel.pixelColor(panel.width() / 2, mid).alpha() == 255);
    auto *edit = button(pq, "管理播放列表");
    if (!check("manage-button", edit != nullptr))
        return;
    click(edit);
    check("expanded", waitForUi([&] { return pinned(660) && pq->savedRows().size() == 1; })
          && shell->grab().save(dir + "/expanded.png"));
    const auto origin = pq->mapToGlobal(pq->bubbleRect().topLeft());
    check("global-anchor", pq->mainPane()->mapToGlobal(QPoint()).x() - origin.x() == 300
          && pq->anchor() == bar->queueButton()
          && pq->anchor()->mapToGlobal(pq->anchor()->rect().topRight()).x() - origin.x() == 660 - 1);
    const auto rows = pq->queueRows();
    const auto saved = pq->savedRows();
    q->applyRemotePlayListIndex(3);
    check("index-reuse", waitForUi([&] { return pq->queueRows() == rows && pq->savedRows() == saved
        && !rows[1]->isCurrent() && rows[3]->isCurrent(); }, 400));
    shell->resize(914, 650);
    check("resize", waitForUi([&] { return pinned(660) && pq->bubbleRect().height() == shell->height() - 180; }));
    click(bar->queueButton());
    if (!check("toggle-close", waitForUi([&] { return pq->isHidden(); })))
        return;
    q->applyRemotePlayListIndex(5);
    tracks.swapItemsAt(1, 2);
    q->applyRemoteReset(tracks, 5);
    q->savedPlaylists()->applyRemoteRows({{10, "改名后", 21, {}}});
    check("hidden-idle", waitForUi([&] { return pq->queueRows() == rows && pq->savedRows() == saved; }, 200));
    click(bar->queueButton());
    check("reopen", waitForUi([&] { return pinned(360) && !pq->editMode() && pq->editPane()->isHidden(); })
          && pq->queueRows().at(1)->title() == tracks.at(1).name && pq->queueRows().at(5)->isCurrent()
          && shell->grab().save(dir + "/reopen.png"));
    click(edit);
    if (!check("saved-refresh", waitForUi([&] { return pinned(660) && !pq->savedRows().isEmpty()
        && pq->savedRows().first()->title() == "改名后"; })))
        return;
    for (int i = 0; i < 5; ++i) {
        tracks.swapItemsAt(1, 2);
        q->applyRemoteReset(tracks, 5);
        q->savedPlaylists()->applyRemoteRows({{10, QString("歌单%1").arg(i), 21, {}}});
        QApplication::processEvents();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    auto *host = pq->queueScroll()->widget();
    check("bounded-rows", host->layout()->count() == tracks.size() + 1
          && host->findChildren<QWListItem *>().size() == tracks.size()
          && pq->savedRows().first()->parentWidget()->layout()->count() == 2
          && pq->editPane()->findChildren<QWListItem *>().size() == 1);
    CloudPlaylists::showSongInfo(shell, {{"title", "已保存"}});
    escape(shell);
    check("nested-esc", !dialogs->top() && pq->isVisible());
    escape(shell);
    check("queue-esc", waitForUi([&] { return pq->isHidden(); }));
    const auto stable = pq->queueRows();
    q->applyRemotePlayListIndex(7);
    check("hidden-index", waitForUi([&] { return pq->queueRows() == stable
        && stable.at(5)->isCurrent() && !stable.at(7)->isCurrent(); }, 200));
    click(bar->queueButton());
    check("reopen-again", waitForUi([&] { return pinned(360); }) && pq->queueRows() == stable
          && !stable.at(5)->isCurrent() && stable.at(7)->isCurrent());
    sendMouseClick(shell, QPoint(20, 160));
    check("outside", waitForUi([&] { return pq->isHidden(); }));
    click(bar->queueButton());
    bar->hide();
    check("anchor-hide", waitForUi([&] { return pq->isHidden(); }));
    bar->show();
    QApplication::processEvents();
    click(bar->queueButton());
    shell->hide();
    shell->show();
    check("host-hide", waitForUi([&] { return pq->isHidden(); }));

    auto *trigger = bar->optionsButton();
    const auto screen = shell->screen()->availableGeometry();
    shell->move(shell->pos() + screen.bottomRight() - QPoint(65, 60)
                - trigger->mapToGlobal(trigger->rect().topRight()));
    click(trigger);
    auto *po = bar->optionsPopup();
    if (!check("options", po && waitForUi([&] { return po->isVisible() && po->windowOpacity() == 1; })))
        return;
    const auto bubble = po->bubbleRect().translated(po->mapToGlobal(QPoint()));
    check("aligned", bubble.bottomRight() + QPoint(0, 9) == trigger->mapToGlobal(trigger->rect().topRight())
          && screen.contains(bubble));
    for (int i = 0; i < 3; ++i) {
        po->setCurrentPage(i);
        auto *scroll = po->pageScroll(i);
        auto *overlay = QWOverlayScrollBar::attachedBar(scroll);
        auto *page = po->pageBody(i);
        scroll->verticalScrollBar()->setValue(5);
        QApplication::processEvents();
        check(QString("rail-%1").arg(i), overlay && page->width() == 600 && overlay->x() == 600
              && scroll->viewport()->width() == 610 && scroll->width() == 610
              && (i != 0 || (overlay->isVisible() && po->grab().save(dir + "/options.png"))));
    }
    click(trigger);
    po->close();   // 同一轮重复关闭，防止提前回到不透明态。
    check("fade", po->isVisible() && waitForUi([&] { return po->isHidden(); })
          && po->windowOpacity() == 0);
}
