// SPDX-License-Identifier: Apache-2.0
// Included from runPq7Driver. Only the isolated offscreen host may move its cursor.
    if (mode == "queue105") {
        QTimer::singleShot(1400, this, [=, this] {
            const auto finish = qScopeGuard([] { QApplication::quit(); });
            if (!QStandardPaths::isTestModeEnabled() || QApplication::platformName() != "offscreen")
                return;
            queue->clear();
            const auto paths = ensureFixtures("queue105", 6);
            enqueueTracks(paths, "queue105");
            pb->playIndex(3);
            const bool ready = waitUntil([&] {
                return queue->playListIndex() == 3 && pb->musicTitle() == "pq7-queue105-3";
            }, 4000);
            auto *panel = openViaButton();
            waitMs(550);
            check("queue105-open", ready && panel && panel->isVisible() && panel->queueRows().size() == 6);
            if (!ready || !panel || panel->queueRows().size() != 6)
                return;

            auto *row = panel->queueRows().first();
            const auto image = row->grab(QRect(32, 8, 44, 44)).toImage();
            const auto scale = image.devicePixelRatio();
            const auto bg = image.pixel(qRound(6 * scale), qRound(22 * scale));
            QRect ink;
            for (int y = qRound(5 * scale); y < image.height() - 5 * scale; ++y)
                for (int x = qRound(5 * scale); x < image.width() - 5 * scale; ++x)
                    if (image.pixel(x, y) != bg)
                        ink |= QRect(x, y, 1, 1);
            check("queue105-small-glyph", ink.width() >= 6 * scale && ink.width() <= 16 * scale
                  && ink.height() <= 16 * scale && (ink.center() - image.rect().center()).manhattanLength() <= 4 * scale,
                  QString("%1x%2 @ %3").arg(ink.width()).arg(ink.height()).arg(scale));

            sendEnter(row);
            auto *heart = buttonByTip(row, "添加到我喜欢的");
            auto *trash = buttonByTip(row, "移除");
            check("queue105-local-actions", heart && heart->isVisible() && trash && trash->isVisible());
            if (!heart || !trash)
                return;
            auto *store = LocalFavoritesStore::instance();
            const auto favorites = store->items();
            heart->click();
            check("queue105-local-like", heart->isChecked() && store->isLocalLiked(paths[0])
                  && store->localLikes().value(0).toMap().value("title") == row->title()
                  && store->items() == favorites);
            check("queue105-external-unlike", !store->toggleLocalLike(paths[0], {})
                  && !heart->isChecked() && !store->isLocalLiked(paths[0]));
            const auto pos = trash->mapToGlobal(trash->rect().center());
            QCursor::setPos(pos);
            waitMs(70);
            check("queue105-actions-shot", panel->grab().save(dir + "/actions.png"));
            sendClick(trash, trash->rect().center());
            const bool removed = waitUntil([&] { return panel->queueRows().size() == 5; }, 1500);
            check("queue105-single-remove", removed && queue->trackAt(0).path == paths[1]);
            if (!removed)
                return;
            const auto rows = panel->queueRows();
            auto *replacement = buttonByTip(rows.first(), "移除");
            const bool transferred = waitUntil([&] {
                return replacement && replacement->isVisible() && rows.first()->isTrailingSwapped();
            }, 500);
            check("queue105-stationary-hover", transferred && QCursor::pos() == pos
                  && replacement->rect().contains(replacement->mapFromGlobal(pos)),
                  QString("from=%1,%2 to=%3,%4 swapped=%5").arg(pos.x()).arg(pos.y())
                      .arg(QCursor::pos().x()).arg(QCursor::pos().y()).arg(transferred));
            if (!transferred)
                qWarning() << "stationary hit" << QApplication::widgetAt(pos)
                           << window()->childAt(window()->mapFromGlobal(pos))
                           << rows.first() << rows.first()->mapFromGlobal(pos);

            auto *batch = buttonByTip(panel->mainPane(), "批量管理");
            auto *all = buttonByTip(panel->mainPane(), "全选或取消全选（保留当前播放歌曲）");
            auto *remove = buttonByTip(panel->mainPane(), "移除已选歌曲");
            auto *cancel = buttonByTip(panel->mainPane(), "退出批量管理");
            check("queue105-header", batch && batch->isVisible() && all && remove && cancel);
            if (!batch || !all || !remove || !cancel || !replacement)
                return;
            batch->click();
            check("queue105-select-mode", rows.first()->isCheckable() && !replacement->isVisible()
                  && !remove->isEnabled() && !batch->isVisible() && all->isVisible());
            all->click();
            sendClick(rows[2], rows[2]->rect().center());
            check("queue105-keeps-current", !rows[2]->isChecked() && rows[2]->isCurrent()
                  && panel->titleLabel()->text() == "已选 4 首" && all->text() == "取消全选");
            all->click();
            check("queue105-unselect-all", !remove->isEnabled() && all->text() == "全选");
            sendClick(rows[0], rows[0]->rect().center());
            cancel->click();
            check("queue105-cancel", !rows[0]->isChecked() && !rows[0]->isCheckable() && batch->isVisible());
            batch->click();
            sendClick(rows[0], rows[0]->rect().center());
            sendClick(rows[3], rows[3]->rect().center());
            check("queue105-nonadjacent-selection", rows[0]->isChecked() && rows[3]->isChecked()
                  && panel->titleLabel()->text() == "已选 2 首" && queue->playListIndex() == 2);
            pb->playIndex(0);
            check("queue105-follow-playback", waitUntil([&] {
                return rows[0]->isCurrent() && !rows[0]->isChecked() && panel->titleLabel()->text() == "已选 1 首";
            }, 1500));
            pb->playIndex(2);
            waitUntil([&] { return rows[2]->isCurrent() && pb->musicTitle() == "pq7-queue105-3"; }, 1500);
            sendClick(rows[0], rows[0]->rect().center());
            check("queue105-selection-shot", panel->grab().save(dir + "/selection.png"));
            int resets = 0, changes = 0;
            QObject context;
            connect(queue, &QAbstractItemModel::modelReset, &context, [&] { ++resets; });
            connect(queue, &QueueModel::contentsChanged, &context, [&] { ++changes; });
            remove->click();
            const bool done = waitUntil([&] { return panel->queueRows().size() == 3; }, 1600);
            check("queue105-atomic-delete", done && resets == 1 && changes == 1 && batch->isVisible());
            check("queue105-order-index", done && queue->trackAt(0).path == paths[2]
                  && queue->trackAt(1).path == paths[3] && queue->trackAt(2).path == paths[5]
                  && queue->indexOfPath(paths[5], -1) == 2 && queue->playListIndex() == 1
                  && pb->musicTitle() == "pq7-queue105-3" && panel->queueRows()[1]->isCurrent());
            if (!done)
                return;
            batch->click();
            all->click();
            panel->close();
            waitMs(330);
            panel = openViaButton();
            waitMs(500);
            check("queue105-close-resets-selection", panel && batch->isVisible() && !remove->isVisible()
                  && !panel->queueRows()[0]->isChecked() && !panel->queueRows()[0]->isCheckable());

            // 模拟点击后、daemon 收包前的重排/切歌，整批拒绝而非先删合法部分。
            auto rejected = [&](int index, const QString &path) {
                const QCborArray input{QCborArray{0, -1, paths[2]}, QCborArray{index, -1, path}};
                const auto result = IpcClient::instance()->call(IpcMethod::QueueRemoveSelected,
                                                               {{QStringLiteral("rows"), input}});
                return !result.ok && result.error.contains("播放列表已变化") && queue->count() == 3
                       && resets == 1 && changes == 1;
            };
            check("queue105-daemon-reject-stale-row", rejected(2, paths[4]));
            check("queue105-daemon-protect-current", rejected(1, paths[3]));

            // At the bottom, each removal also moves the scrollbar. Keep the cursor fixed.
            const auto many = ensureFixtures("stationary", 16);
            enqueueTracks(many, "stationary");
            auto *scroll = panel->queueScroll()->verticalScrollBar();
            if (!waitUntil([&] { return panel->queueRows().size() == 19 && scroll->maximum() > 0; }, 2000)) {
                check("queue105-scroll-ready", false);
                return;
            }
            scroll->setValue(scroll->maximum());
            waitMs(100);
            auto *last = panel->queueRows().last();
            sendEnter(last);
            auto *del = buttonByTip(last, "移除");
            if (!del) { check("queue105-bottom-button", false); return; }
            const QPoint fixed = del->mapToGlobal(del->rect().center());
            QCursor::setPos(fixed);
            waitMs(60);
            for (int i = 0; i < 3; ++i) {
                sendClick(del, del->mapFromGlobal(fixed));
                const bool hovered = waitUntil([&] {
                    const auto updated = panel->queueRows();
                    if (updated.size() != 18 - i) return false;
                    del = buttonByTip(updated.last(), "移除");
                    return del && del->isVisible() && del->rect().contains(del->mapFromGlobal(fixed))
                        && scroll->value() == scroll->maximum() && QCursor::pos() == fixed;
                }, 1400);
                check(QString("queue105-stationary-bottom-%1").arg(i), hovered);
                if (!hovered) return;
            }
        });
        return;
    }
