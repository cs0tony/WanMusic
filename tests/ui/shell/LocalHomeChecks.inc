// SPDX-License-Identifier: Apache-2.0
#include "cpp/FolderModel.h"
#include "cpp/playback/Playback.h"
#include "widgets/local/LocalLibraryPages.h"
#include "widgets/pages/PageKit.h"

// WANMUSIC_LH76_DRIVER=assert:<output> with the isolated fixtures.
static void checkLocalHome(LocalLibraryContainer *library, const QString &output)
{
    qInfo() << "[lh76] driver start";
    const auto check = [](const char *name, bool pass) {
        qInfo().noquote() << "[lh76] CHECK" << name << "=" << (pass ? "ok" : "FAIL");
        return pass;
    };
    const auto waitFor = [](auto ready, int timeout = 3000) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < timeout) {
            QEventLoop loop;
            QTimer::singleShot(30, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return ready();
    };
    auto *stack = library->findChild<QStackedWidget *>(Qt::FindDirectChildrenOnly);
    if (!check("local-pages", stack && stack->count() == 9))
        return;
    auto *home = stack->widget(0);
    auto *folders = stack->widget(8);
    auto *hero = home->findChild<DailyFeatureCard *>();
    auto *added = home->findChild<TrackTableWidget *>();
    auto *pb = Playback::create(nullptr, nullptr);
    pb->setMuted(true);
    const auto dirs = qEnvironmentVariable("WANMUSIC_B3_MUSIC_DIRS").split(';', Qt::SkipEmptyParts);
    library->registerFolders(dirs);
    auto *agg = library->aggregator();
    if (!check("scan-ready", waitFor([&] {
            return !library->isScanning() && agg->totalCount() >= 4;
        }, 15000)))
        return;
    library->preparePlaylistFixture();
    CoverCard *playlist = nullptr;
    if (!check("playlist-preview", waitFor([&] {
            for (auto *card : home->findChildren<CoverCard *>()) {
                if (card->accessibleName() == QStringLiteral("司机测试歌单")) {
                    playlist = card;
                    return card->accessibleDescription() == QStringLiteral("3 首");
                }
            }
            return false;
        })))
        return;
    const auto tracks = agg->allModel()->rows();
    if (!check("no-history-fallback", hero && !hero->isVisible() && added && added->isVisible()
            && added->view()->model() && added->view()->model()->rowCount() == qMin<int>(12, tracks.size())
            && added->height() == TrackTableView::kRowHeight * added->view()->model()->rowCount()))
        return;
    const auto *title = home->findChild<QLabel *>("pageTitle");
    check("home-title-padding", title && title->x() == 24 && title->y() == 12);
    const auto cards = home->findChildren<CoverCard *>();
    check("album-cards", cards.first()->accessibleName() == agg->albumsModel()
          ->index(0).data(GroupListModel::NameRole).toString());
    library->grab().save(output + "/without-history.png");
    for (int i = 1; i <= 5; ++i) {
        auto *button = home->findChild<QAbstractButton *>(QStringLiteral("localHomeView%1").arg(i));
        if (button)
            button->click();
        check("category-link", stack->currentIndex() == i);
        emit library->homeViewRequested(0);
    }
    emit library->homeViewRequested(8);
    check("folders-only-on-folders-page", folders->isVisible() && !home->findChild<QWidget *>("libFolderRow")
          && folders->findChildren<QWidget *>("libFolderRow").size() == dirs.size());
    library->grab().save(output + "/folders.png");
    emit library->homeViewRequested(0);

    const auto path = [&](int i) { return QUrl(tracks.at(i).path).toLocalFile(); };
    QVector<HistoryEntry> recent;
    for (int i : {2, 1, 0}) {
        HistoryEntry entry;
        entry.path = path(i);
        recent.append(entry);
    }
    HistoryEntry online;
    online.path = path(3);
    online.source = 1;
    recent.prepend(online);
    HistoryEntry gone;
    gone.path = output + "/removed.mp3";
    recent.prepend(gone);
    HistoryEntry duplicate;
    duplicate.path = tracks.at(1).path;
    recent.append(duplicate);
    auto reordered = recent;
    std::swap(reordered[2], reordered[4]);
    pb->history()->applyRemoteReset(reordered);
    pb->history()->applyRemoteReset(recent);
    auto *first = hero->findChild<QAbstractButton *>("dailyPick0");
    auto *pick = hero->findChild<QAbstractButton *>("dailyPick2");
    auto *play = hero->findChild<QAbstractButton *>("dailyPlay");
    auto *chip = home->findChild<QAbstractButton *>("localHomeView1");
    if (!check("history-order", first && pick && play && waitFor([&] {
            return first->isVisible() && pick->isVisible() && !added->isVisible()
                && first->text() == tracks.at(2).displayTitle() && pick->text() == tracks.at(0).displayTitle();
        })))
        return;
    check("recent-only", hero->accessibleName() == QStringLiteral("最近播放")
          && play->height() == 38 && play->isVisible() && play->iconSize().height() == 14);
    TrackRow duet;
    duet.artist = "AC/DC / A Ft. B; a、Earth, Wind & Fire";
    check("artist-tag-boundaries", duet.artistNames()
          == QStringList{"AC/DC", "A", "B", "Earth, Wind & Fire"});
    check("shadow-room", chip && waitFor([&] {
        return hero->x() == 24 && hero->parentWidget()->width() - hero->geometry().right() - 1 == 24
            && chip->y() - hero->geometry().bottom() - 1 >= 36;
    }));
    library->grab().save(output + "/with-history.png");
    const auto click = [](QWidget *target, const QPoint &pt) {
        for (auto kind : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(kind, pt, target->mapToGlobal(pt), Qt::LeftButton,
                              kind == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                              Qt::NoModifier);
            QApplication::sendEvent(target, &event);
        }
    };
    click(hero, {16, 96});
    check("blank-keeps-queue", !pb->inplay() && pb->count() == 0
          && library->detailKind() == "recent" && library->currentDetailRows().size() == 3);
    pb->history()->applyRemoteReset(reordered);
    check("recent-live", library->currentDetailRows().value(0).path == path(0));
    pb->history()->applyRemoteReset(recent);
    library->handleBack();
    pb->enqueue(tracks[3].displayTitle(), path(3), tracks[3].artist, -1);
    click(play, play->rect().center());
    check("only-recent-appended", waitFor([&] {
        const auto queue = pb->queue()->tracks();
        return hero->isVisible() && !library->isDetailOpen() && queue.size() == 4 && queue[0].path == path(3) && queue[1].path == path(2)
            && queue[2].path == path(1) && queue[3].path == path(0) && pb->musicHash() == path(2);
    }));
    click(pick, {55, 14});
    check("single-pick", waitFor([&] {
        return hero->isVisible() && !library->isDetailOpen() && pb->count() == 4 && pb->musicHash() == path(0);
    }));
    pb->history()->applyRemoteClear();
    check("clear-restores-fallback", !hero->isVisible() && added->isVisible());
    auto *songs = library->findChild<SongModel *>(Qt::FindDirectChildrenOnly);
    playlist->click();
    if (check("playlist-opens", songs && library->isDetailOpen() && waitFor([&] { return songs->rowCount() == 3; }))) {
        songs->deleteSong(songs->get(0).value("songId").toInt());
        check("playlist-preview-after-removal", waitFor([&] {
            return playlist->accessibleDescription() == QStringLiteral("2 首");
        }));
    }
}
