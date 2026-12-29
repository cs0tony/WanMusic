// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "api/LocalFavoritesStore.h"
#include "cpp/DbService.h"
#include "cpp/FolderModel.h"
#include "cpp/LocalMusicScanner.h"
#include "cpp/QueueModel.h"
#include <QSqlQuery>
#include "cpp/audio/AudioEngine.h"
#include "cpp/playback/Playback.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/local/FavoritesPage.h"
#include "widgets/local/LocalLibraryModel.h"
#include "widgets/local/LocalLibraryPages.h"
#include "widgets/local/TrackViews.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/ShellWindow.h"
#include "TableChecks.inc"
#include "Local104.inc"

namespace {
// tests/ui/md77.py 生成单频夹具。数据库写入仅在隔离验收模式开放。
void checkLocalMetadata(LibraryAggregator *library)
{
    auto check = [](const QString &name, bool passed) {
        qInfo().noquote() << "[md77] CHECK" << name << "=" << (passed ? "ok" : "FAIL");
    };
    auto waitFor = [](auto predicate) {
        QElapsedTimer elapsed;
        elapsed.start();
        while (!predicate() && elapsed.elapsed() < 4000) {
            QEventLoop loop;
            QTimer::singleShot(15, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return predicate();
    };
    QHash<QString, TrackRow> rows;
    for (const auto &row : library->allModel()->rows()) {
        rows.insert(row.fileName, row);
        qInfo() << "[md77]" << row.fileName << row.title << row.artist << row.album
                << row.duration << QUrl(row.cover).fileName();
    }
    check("all-formats", rows.size() == 8);
    for (const QString &ext : QStringList{ "mp3", "flac", "m4a", "wav", "ogg" }) {
        const auto row = rows.value("样本 #" + ext + "." + ext);
        const bool json = ext == "flac";
        check(ext + "-tags", row.title == (json ? "手工曲名" : "标记曲名 " + ext)
              && row.artist == (json ? "手工歌手" : "合成甲") && row.album == "标签专辑"
              && row.duration == 6);
        const bool embedded = ext == "mp3" || ext == "flac" || ext == "m4a";
        const QString nearby = ext == "wav" ? "无标签 - 白昼.png" : "FrOnT.png";
        const QUrl cover(row.cover);
        check(ext + "-cover", cover.isLocalFile() && QFileInfo::exists(cover.toLocalFile())
              && (embedded ? cover.fileName().startsWith("cover-") : cover.fileName() == nearby));
    }
    const auto raw = rows.value("短波 - 频率.aac");
    check("adts", raw.artist == "短波" && raw.title == "频率" && qAbs(raw.duration - 6) <= 1);
    const auto plain = rows.value("无标签 - 白昼.wav");
    check("filename", plain.artist == "无标签" && plain.title == "白昼" && plain.duration == 6
          && QUrl(plain.cover).fileName() == "无标签 - 白昼.png");
    check("track-number", rows.value("02 - 实验.wav").artist.isEmpty()
          && rows.value("02 - 实验.wav").title == "02 - 实验");
    const auto track = rows.value("样本 #mp3.mp3");
    if (track.path.isEmpty() || qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") != 1
        || qEnvironmentVariableIsEmpty("WANMUSIC_DATA_DIR")) {
        check("isolated-fixtures", false);
        return;
    }

    const auto *scanner = library->findChild<LocalMusicScanner *>();
    int reread = 0;
    QObject scope;
    if (scanner)
        QObject::connect(scanner, &LocalMusicScanner::dataChanged, &scope, [&] { ++reread; });
    library->rescanAll();
    const bool started = library->scanning();
    check("warm-index", scanner && started && waitFor([&] { return !library->scanning(); })
          && reread == 0 && scanner->rowCount() == 8);
    const QString cache = QUrl(track.cover).toLocalFile();
    const bool removed = QFileInfo(cache).absolutePath() == DbService::cacheDir()
                         && QFileInfo(cache).fileName().startsWith("cover-") && QFile::remove(cache);
    library->rescanAll();
    check("recover-pruned-cover", removed && waitFor([&] { return !library->scanning(); })
          && reread == 1 && QFileInfo::exists(cache));
    check("groups-stable", library->searchTracks({"手工歌手"}).size() == 1
          && library->allModel()->rowCount() == 8
          && library->albumCount() == 2 && library->artistCount() == 5);
    auto *favorites = LocalFavoritesStore::instance();
    const QVariantMap meta{{"title", track.title}, {"artist", track.artist}, {"duration", 6000}};
    check("star-independent", favorites->addLocal(track.path, meta) && !library->likedCount());
    check("like-snapshot", favorites->toggleLocalLike(track.path, meta)
          && favorites->localLikes().first().toMap().value("duration").toInt() == 6000);
    const auto liked = library->likedModel()->trackAt(0);
    check("like-repair", liked.album == track.album && liked.cover == track.cover && liked.duration == 6);

    // 在内存库检查建表及重复打开，异常行也不允许开库时被就地改写。
    const QString connection = QStringLiteral("metadata-schema");
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(QStringLiteral(":memory:"));
        const bool created = db.open() && DbService::ensureSchema(db);
        QSqlQuery q(db);
        check("schema-reopen", created
              && q.exec("INSERT INTO folders (name,sort_order) VALUES ('test', -1)")
              && q.exec("INSERT INTO favorites (id,title,source,type) VALUES ('x','x','local','song')")
              && DbService::ensureSchema(db)
              && q.exec("SELECT (SELECT count(*) FROM folders WHERE type='fav'), "
                        "(SELECT sort_order FROM folders WHERE name='test'), folder_id "
                        "FROM favorites WHERE id='x'")
              && q.next() && q.value(0).toInt() == 1 && q.value(1).toInt() == -1 && q.isNull(2));
    }
    QSqlDatabase::removeDatabase(connection);

    // 首次入库只写基本字段。另一首已有扫描结果，空专辑不能触发额外扫描。
    SongModel songs;
    DbService::instance()->submit([model = QPointer(&songs), path = track.path, cached = plain.path](QSqlDatabase &db) {
        QSqlQuery query(db);
        if (!query.exec("INSERT INTO folders (name,type) VALUES ('metadata','my')"))
            return;
        const int id = query.lastInsertId().toInt();
        query.prepare("INSERT INTO songs(folder_id,name,path) VALUES(?, 'fresh', ?)");
        query.addBindValue(id);
        query.addBindValue(path);
        if (!query.exec())
            return;
        query.prepare("INSERT INTO songs(folder_id,name,path,tagged,duration,tag_album) "
                      "VALUES(?, 'cached', ?, 1, 100, NULL)");
        query.addBindValue(id);
        query.addBindValue(cached);
        if (query.exec())
            DbService::post(model, [model, id] { if (model) model->setFolderId(id); });
    });
    check("fresh-playlist", waitFor([&] { return songs.get(0).value("tagAlbum") == track.album; })
          && songs.get(0).value("duration").toInt() == 6
          && songs.get(0).value("tagArtist") == track.artist);
    check("empty-album-stays-tagged", songs.get(1).value("duration").toInt() == 100
          && songs.get(1).value("tagAlbum").toString().isEmpty());

    // 走实际表格双击命中，单独接收信号，不播放。
    TrackTableView table;
    table.resize(720, 96);
    TrackRow clicked;
    QObject::connect(&table, &TrackTableView::playRequested, &scope,
                     [&](const TrackRow &row) { clicked = row; });
    auto checkRow = [&](QAbstractItemModel *model) {
        table.setModel(model);
        table.doItemsLayout();
        clicked = {};
        const QPointF point = table.visualRect(model->index(0, 0)).center();
        QMouseEvent event(QEvent::MouseButtonDblClick, point, point, Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(table.viewport(), &event);
        return clicked.path == track.path && clicked.artist == track.artist
               && clicked.album == track.album && clicked.title == track.title
               && clicked.duration == 6 && clicked.cover == track.cover;
    };
    check("playlist-table", checkRow(&songs));
    songs.startSearch(track.album);
    check("playlist-search", waitFor([&] { return songs.searchResults()->rowCount() == 1; })
          && checkRow(songs.searchResults()));
}
} // namespace

// ─────────────────────────── 验收驱动 ───────────────────────────

void ShellWindow::runB3Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_B3_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QDir::tempPath());
    qInfo() << "[b3] driver start" << mode << dir;

    // 进本地模式（六视图/收藏都在本地域）
    QTimer::singleShot(500, this, [this, mode, dir] {
        if (!m_localMode)
            toggleLibraryMode();
        if (mode == "table" && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1) {
            openPage(PageLocalSongs);
            QTimer::singleShot(250, this, [this, dir] {
                TrackTableWidget *songs = nullptr;
                for (auto *table : m_localContainer->findChildren<TrackTableWidget *>())
                    if (table->isVisible())
                        songs = table;
                checkTables(this, songs, m_localContainer->aggregator(), dir);
                QApplication::quit();
            });
            return;
        }
        // 夹具登记（隔离 HOME 首跑）：WANMUSIC_B3_MUSIC_DIRS="dir1;dir2"
        if (m_localContainer) {
            const QStringList dirs =
                qEnvironmentVariable("WANMUSIC_B3_MUSIC_DIRS").split(
                    QLatin1Char(';'), Qt::SkipEmptyParts);
            qInfo() << "[b3] fixture dirs env:" << dirs
                    << "already registered =" << m_localContainer->registeredFolderCount();
            if (!dirs.isEmpty())
                m_localContainer->registerFolders(dirs);   // 幂等（按路径去重）
        }
        // 等扫描落定（scanning false 且曲库计数稳定）再进各模式序列
        auto waitReady = new QTimer(this);
        int waitedMs = 0;
        connect(waitReady, &QTimer::timeout, this, [this, waitReady, mode, dir, waitedMs]() mutable {
            waitedMs += 400;
            // 就绪 = 曲库已有行且不在扫描（首跑夹具登记+扫描约 2-4s）；
            // 20s 兜底防空夹死等
            const bool ready = m_localContainer && m_localContainer->isScanning() == false
                && m_localContainer->aggregator()->totalCount() > 0 && waitedMs > 2000;
            if (!ready && waitedMs < 20000)
                return;
            if (waitedMs >= 20000)
                qWarning() << "[b3] wait ready timeout, proceeding anyway";
            waitReady->stop();
            waitReady->deleteLater();
            qInfo() << "[b3] library ready, tracks =" << m_localContainer->aggregator()->totalCount()
                    << "albums =" << m_localContainer->aggregator()->albumCount()
                    << "artists =" << m_localContainer->aggregator()->artistCount();

            const auto shot = [this, dir](const QString &name) {
                const QString path = dir + QStringLiteral("/%1.png").arg(name);
                if (grab().save(path))
                    qInfo() << "[b3] shot" << name;
                else
                    qWarning() << "[b3] shot FAILED" << path;
            };

            if (mode == "local104" && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1
                && !qEnvironmentVariableIsEmpty("WANMUSIC_DATA_DIR")) {
                openPage(PageLocalSongs);
                QTimer::singleShot(250, this, [this, dir] {
                    checkLocalLikes(m_localContainer, dir);
                    QApplication::quit();
                });
                return;
            }

            if (mode == QLatin1String("metadata")) {
                openPage(PageLocalSongs);
                QTimer::singleShot(300, this, [this, shot] {
                    shot("metadata");
                    checkLocalMetadata(m_localContainer->aggregator());
                    QApplication::quit();
                });
                return;
            }

            if (mode == QLatin1String("shots")) {
                // 六视图 + 两类详情 + 收藏页截图序列
                const QList<QPair<int, QString>> seq = {
                    { 0, QStringLiteral("view0-home") },
                    { 1, QStringLiteral("view1-songs") },
                    { 2, QStringLiteral("view2-albums") },
                    { 3, QStringLiteral("view3-artists") },
                    { 4, QStringLiteral("view4-liked") },
                    { 5, QStringLiteral("view5-playlists") },
                };
                int t = 200;
                for (const auto &step : seq) {
                    QTimer::singleShot(t, this, [this, step] {
                        m_localContainer->showView(step.first);
                        updateBreadcrumb();
                    });
                    QTimer::singleShot(t + 350, this, [shot, s = step.second] { shot(s); });
                    t += 800;
                }
                // 歌单内容准备（建歌单 + 导入前 3 首；DB 线程异步，rowsInserted 接续）
                QTimer::singleShot(t - 900, this,
                                   [this] { m_localContainer->preparePlaylistFixture(); });
                // 专辑详情（首卡）→ 歌手详情（首卡）→ 收藏页
                QTimer::singleShot(t, this, [this] {
                    const int albums = m_localContainer->aggregator()->albumsModel()->rowCount();
                    if (albums > 0)
                        m_localContainer->openGroupDetail(QStringLiteral("album"),
                            m_localContainer->aggregator()->albumsModel()
                                ->cardAt(0).value(QStringLiteral("name")).toString());
                    updateBreadcrumb();
                });
                QTimer::singleShot(t + 350, this, [shot] { shot(QStringLiteral("detail-album")); });
                QTimer::singleShot(t + 800, this, [this] {
                    const int artists = m_localContainer->aggregator()->artistsModel()->rowCount();
                    if (artists > 0)
                        m_localContainer->openGroupDetail(QStringLiteral("artist"),
                            m_localContainer->aggregator()->artistsModel()
                                ->cardAt(0).value(QStringLiteral("name")).toString());
                    updateBreadcrumb();
                });
                QTimer::singleShot(t + 1150, this, [shot] { shot(QStringLiteral("detail-artist")); });
                // 歌单详情：打开首页新建的「司机测试歌单」（点击行同路径）
                QTimer::singleShot(t + 1600, this, [this] {
                    m_localContainer->handleBack();
                    m_localContainer->showView(0);
                    m_localContainer->openPlaylistFixtureDetail();
                    updateBreadcrumb();
                });
                QTimer::singleShot(t + 2100, this, [shot] { shot(QStringLiteral("detail-playlist")); });
                QTimer::singleShot(t + 2400, this, [this] {
                    m_localContainer->handleBack();
                    openPage(PageFavorites);
                });
                QTimer::singleShot(t + 2750, this, [shot] { shot(QStringLiteral("favorites-page")); });
                // 本地搜索页
                QTimer::singleShot(t + 3200, this, [this] {
                    submitSearch(QStringLiteral("a"));
                });
                QTimer::singleShot(t + 3550, this, [shot] { shot(QStringLiteral("songs-filter")); });
                QTimer::singleShot(t + 4000, this, [this] {
                    m_searchInput->clear();
                    qInfo() << "[b3] shots sequence done";
                    QApplication::quit();
                });
                return;
            }

            if (mode == QLatin1String("fav")) {
                // 收藏夹操作链 E2E：建夹 → 收歌 → 移歌 → 默认夹保护 → 删夹（收藏不丢）
                QTimer::singleShot(200, this, [this, shot] {
                    LocalFavoritesStore *store = LocalFavoritesStore::instance();
                    // 0. 基线截图（收藏页）
                    openPage(PageFavorites);
                    shot(QStringLiteral("fav-0-baseline"));
                    // 1. 默认夹保护核验（不可删/不可改名）
                    const bool delDefault = store->deleteFolder(store->defaultFolderId());
                    const bool renDefault = store->renameFolder(store->defaultFolderId(),
                                                                QStringLiteral("改名尝试"));
                    qInfo() << "[b3] CHECK protected-folder =" << (!delDefault && !renDefault ? "ok" : "FAIL");
                    // 2. 建夹（UI 同路径）
                    m_favoritesPage->createFolderNamed(QStringLiteral("测试收藏夹A"));
                    QString folderA;
                    const QVariantList folders = store->folders();
                    for (const QVariant &f : folders) {
                        const QVariantMap fm = f.toMap();
                        if (fm.value(QStringLiteral("name")).toString()
                            == QStringLiteral("测试收藏夹A"))
                            folderA = fm.value(QStringLiteral("id")).toString();
                    }
                    qInfo() << "[b3] folder created:" << !folderA.isEmpty();
                    // 3. 收歌进夹 A（取曲库第一行；同选择器点夹即收路径）
                    const QVector<TrackRow> tracks = m_localContainer->aggregator()
                                                         ->allModel()->rows();
                    if (!tracks.isEmpty() && !folderA.isEmpty()) {
                        const TrackRow &t0 = tracks.first();
                        const bool added = store->addLocalToFolder(folderA, t0.path, {
                            { "title", t0.displayTitle() },
                            { "artist", t0.artist },
                            { "album", t0.album },
                            { "duration", t0.duration * 1000 },
                            { "cover", t0.cover },
                        });
                        qInfo() << "[b3] add to folder A:" << added
                                << "countInA =" << store->countIn(folderA)
                                << "countInDefault =" << store->countIn(store->defaultFolderId());
                        // 4. 收藏页切到 A（夹内视图 + 过程截图）
                        m_favoritesPage->openFolder(folderA);
                        QTimer::singleShot(300, this, [shot] { shot(QStringLiteral("fav-1-folderA")); });
                        // 5. 删夹 A → 条目移回默认夹（收藏不丢；
                        //    removeFromFolder 是全库移除）
                        QTimer::singleShot(600, this, [this, shot, folderA, store] {
                            const QString trackId = store->trackIdForPath(
                                m_localContainer->aggregator()->allModel()
                                    ->rows().first().path);
                            const bool deleted = store->deleteFolder(folderA);
                            const int inDefault = store->countIn(store->defaultFolderId());
                            const bool favStill = store->isFavorite(QStringLiteral("local"), trackId);
                            qInfo() << "[b3] delete folder A:" << deleted
                                    << "favorites preserved:" << (favStill && inDefault >= 1);
                            m_favoritesPage->openFolder(store->defaultFolderId());
                            QTimer::singleShot(300, this, [shot] {
                                shot(QStringLiteral("fav-2-after-delete"));
                                qInfo() << "[b3] fav sequence done";
                                QApplication::quit();
                            });
                            // 6. 全库移出（行右键"移出收藏"同语义）
                            const bool removedAll = store->remove(QStringLiteral("local"), trackId);
                            qInfo() << "[b3] remove from library:" << removedAll
                                    << "countInDefault ="
                                    << store->countIn(store->defaultFolderId());
                            qInfo() << "[b3] CHECK favorite-transfer ="
                                    << (deleted && favStill && inDefault >= 1 && removedAll
                                        && store->countIn(store->defaultFolderId()) == 0 ? "ok" : "FAIL");
                        });
                    } else {
                        qWarning() << "[b3] no tracks or folder — fav sequence skipped";
                    }
                });
                return;
            }

            if (mode == QLatin1String("play")) {
                // 播放联动 E2E：歌曲视图双击首行路径（playRequested 同语义）→
                // 2s 后核验 Playback 状态并入列第二首
                QTimer::singleShot(200, this, [this, shot] {
                    openPage(PageLocalSongs);
                    const QVector<TrackRow> tracks = m_localContainer->aggregator()
                                                         ->allModel()->rows();
                    if (tracks.isEmpty()) {
                        qWarning() << "[b3] no tracks to play";
                        return;
                    }
                    m_localContainer->playFirstFiltered();
                    qInfo() << "[b3] play requested:" << tracks.first().displayTitle();
                    QTimer::singleShot(2500, this, [this, shot] {
                        Playback *pb = Playback::create(nullptr, nullptr);
                        qInfo() << "[b3] playback verify: inplay =" << pb->inplay()
                                << "title =" << pb->musicTitle()
                                << "queue =" << pb->count()
                                << "position =" << pb->player()->position();
                        qInfo() << "[b3] CHECK playing =" << (pb->inplay() && pb->count() > 0 ? "ok" : "FAIL");
                        shot(QStringLiteral("play-1-playing"));
                        // 入列一首（"添加到播放列表"语义）
                        const QVector<TrackRow> tracks2 =
                            m_localContainer->aggregator()->allModel()->rows();
                        if (tracks2.size() > 1) {
                            const TrackRow &t1 = tracks2.at(1);
                            const bool enq = pb->enqueue(t1.displayTitle(), t1.path,
                                                         t1.artist, -1);
                            qInfo() << "[b3] CHECK enqueued =" << (enq && pb->count() >= 2 ? "ok" : "FAIL");
                            qInfo() << "[b3] enqueue second:" << enq
                                    << "queue now =" << pb->count();
                        }
                        QTimer::singleShot(500, this, [shot] {
                            shot(QStringLiteral("play-2-enqueued"));
                            qInfo() << "[b3] play sequence done";
                            QApplication::quit();
                        });
                    });
                });
                return;
            }
            qWarning() << "[b3] unknown driver mode" << mode;
        });
        waitReady->start(400);
    });
}

// —— 验收驱动：播放条 loading 重构布局稳定性断言 ——
// 断言：同一曲目的「加载中」与「加载完成」两时刻，播放条全部子孙控件的
// geometry+可见性逐一相同（旋转弧线覆盖层是纯绘制，零布局参与；旧文本
// chip 显隐挤动布局的回归断言）。切歌由 enqueue+next 驱动第二轨再断言一次。
// 注：空态与播放态的 geometry 差异是内容变化（标题文本），不属断言范围。
void ShellWindow::runB7Driver()
{
    const QString dir = qEnvironmentVariable("WANMUSIC_B7_DRIVER");
    if (dir.isEmpty())
        return;
    qInfo() << "[b7] driver start" << dir;
    QTimer::singleShot(500, this, [this, dir] {
        if (!m_localMode)
            toggleLibraryMode();
        if (m_localContainer) {
            const QStringList dirs =
                qEnvironmentVariable("WANMUSIC_B3_MUSIC_DIRS").split(
                    QLatin1Char(';'), Qt::SkipEmptyParts);
            if (!dirs.isEmpty())
                m_localContainer->registerFolders(dirs);   // 幂等（按路径去重）
        }
        auto waitReady = new QTimer(this);
        int waitedMs = 0;
        connect(waitReady, &QTimer::timeout, this,
                [this, waitReady, dir, waitedMs]() mutable {
            waitedMs += 400;
            const bool ready = m_localContainer && !m_localContainer->isScanning()
                && m_localContainer->aggregator()->totalCount() > 0 && waitedMs > 2000;
            if (!ready && waitedMs < 20000)
                return;
            if (waitedMs >= 20000)
                qWarning() << "[b7] wait ready timeout, proceeding anyway";
            waitReady->stop();
            waitReady->deleteLater();
            qInfo() << "[b7] library ready, tracks ="
                    << m_localContainer->aggregator()->totalCount();

            const auto shot = [this, dir](const QString &name) {
                const QString path = dir + QStringLiteral("/%1.png").arg(name);
                if (grab().save(path))
                    qInfo() << "[b7] shot" << name;
                else
                    qWarning() << "[b7] shot FAILED" << path;
            };
            // 播放条全子孙控件快照（指针 id + geometry + 可见性），排序后逐行可比
            const auto snap = [this]() {
                QStringList lines;
                const QList<QWidget *> kids = m_playBar->findChildren<QWidget *>();
                lines.reserve(kids.size());
                for (const QWidget *w : kids) {
                    const QRect g = w->geometry();
                    lines << QStringLiteral("%1|%2,%3,%4,%5|%6")
                        .arg(QString::number(reinterpret_cast<quintptr>(w), 16),
                             QString::number(g.x()), QString::number(g.y()),
                             QString::number(g.width()), QString::number(g.height()),
                             w->isVisible() ? QStringLiteral("1")
                                            : QStringLiteral("0"));
                }
                lines.sort();
                return lines;
            };
            const auto diff = [](const QStringList &a, const QStringList &b) {
                const QSet<QString> sa(a.cbegin(), a.cend());
                const QSet<QString> sb(b.cbegin(), b.cend());
                QStringList d;
                for (const QString &s : a)
                    if (!sb.contains(s))
                        d << QStringLiteral("loading-only %1").arg(s);
                for (const QString &s : b)
                    if (!sa.contains(s))
                        d << QStringLiteral("loaded-only  %1").arg(s);
                return d;
            };
            struct B7State {
                QMetaObject::Connection conn;
                QStringList loading, loaded;
                int track = 0;
                bool loadingSeen = false;
                bool fail = false;
                QString replayPath, replayTitle;   // 相位 3：同轨重载（内容零变化）
            };
            auto *st = new B7State;

            Playback *pb = Playback::create(nullptr, nullptr);
            st->conn = connect(pb, &Playback::isLoadedChanged, this,
                [this, pb, dir, st, shot, snap, diff]() {
                if (pb->isLoading()) {
                    st->loading = snap();
                    st->loadingSeen = true;
                    shot(QStringLiteral("b7-%1-loading").arg(st->track));
                    return;
                }
                st->loaded = snap();
                shot(QStringLiteral("b7-%1-playing").arg(st->track));
                if (!st->loadingSeen || st->loading.isEmpty()) {
                    st->fail = true;
                    qWarning() << "[b7] geom SKIP track" << st->track
                               << "(loading edge not observed)";
                } else {
                    const QStringList d = diff(st->loading, st->loaded);
                    if (d.isEmpty()) {
                        qInfo() << "[b7] geom PASS track" << st->track
                                << "widgets =" << st->loaded.size();
                    } else {
                        st->fail = true;
                        for (const QString &line : d)
                            qWarning() << "[b7] geom DIFF track" << st->track << line;
                    }
                }
                st->loading.clear();
                st->loaded.clear();
                st->loadingSeen = false;
                if (st->track == 1) {
                    st->track = 2;
                    // 切歌驱动：入列第二首并 next（真实切轨 → 再次触发 loading 边沿）
                    QTimer::singleShot(400, this, [this, pb, st] {
                        const QVector<TrackRow> tracks =
                            m_localContainer->aggregator()->allModel()->rows();
                        if (tracks.size() < 2) {
                            qWarning() << "[b7] no second track, switch skipped";
                            return;
                        }
                        const TrackRow &t = tracks.at(1);
                        const bool enq = pb->enqueue(t.displayTitle(), t.path,
                                                     t.artist, -1);
                        qInfo() << "[b7] switch to" << t.displayTitle()
                                << "enqueue =" << enq << "queue =" << pb->count();
                        st->replayPath = t.path;
                        st->replayTitle = t.displayTitle();
                        pb->next(false);
                    });
                    return;
                }
                if (st->track == 2) {
                    // 相位 3：同轨重载——标题等全部内容不变，隔离出「纯 loading
                    // 态」的布局断言（相位 2 切歌两轨标题恰好等宽，此相位排除
                    // 巧合）；此时 geometry 若有丝毫差异即为本组件布局缺陷
                    st->track = 3;
                    QTimer::singleShot(400, this, [this, pb, st] {
                        qInfo() << "[b7] replay same track" << st->replayTitle;
                        pb->playLocalSong(st->replayPath, st->replayTitle);
                    });
                    return;
                }
                qInfo() << "[b7] sequence done"
                        << (st->fail ? "FAIL" : "PASS");
                disconnect(st->conn);
                const auto cleanup = [st] { delete st; };
                QTimer::singleShot(300, this, [this, cleanup, shot] {
                    cleanup();
                    shot(QStringLiteral("b7-final"));
                    QApplication::quit();
                });
            });

            shot(QStringLiteral("b7-0-empty"));
            qInfo() << "[b7] empty snapshot widgets =" << snap().size();
            st->track = 1;
            openPage(PageLocalSongs);
            const QVector<TrackRow> tracks =
                m_localContainer->aggregator()->allModel()->rows();
            if (tracks.isEmpty()) {
                qWarning() << "[b7] no tracks to play";
                return;
            }
            m_localContainer->playFirstFiltered();
            qInfo() << "[b7] play requested:" << tracks.first().displayTitle();
        });
        waitReady->start(400);
    });
}

// ─────────────────────────── 验收驱动（启动文件播放链） ───────────────────────────
// 用 --ui 打开文件后只读播放状态，核对当前标题和进度，避免主动播放掩盖启动参数丢失。
// 从文件打开时可直接播放，不强制加入队列。
// 期望标题经 WANMUSIC_M11_EXPECT_TITLE 传入（驱动侧拿不到 launch.startupFile）。
void ShellWindow::runM11Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_M11_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-m11-rig/shots"));
    qInfo() << "[m11] driver start" << parts.value(0) << dir;

    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << QStringLiteral("[m11] CHECK %1 = %2")
                                 .arg(name, ok ? QStringLiteral("ok")
                                               : QStringLiteral("FAIL"));
    };

    QTimer::singleShot(2000, this, [this, dir, check] {
        const QString expectTitle = qEnvironmentVariable("WANMUSIC_M11_EXPECT_TITLE");
        // 轮询读态（500ms 步进，上限 10s）：启动文件链命中后 inplay/queue 应在
        // 快照水合后数百 ms 内到位；轮询区分「晚到」与「从未播」
        auto poll = new QTimer(this);
        int tries = 0;
        connect(poll, &QTimer::timeout, this, [this, dir, check, expectTitle, poll, tries]() mutable {
            ++tries;
            Playback *pb = Playback::create(nullptr, nullptr);
            const bool inplay = pb->inplay();
            const int queue = pb->count();
            const qint64 pos = pb->player()->position();
            const QString title = pb->musicTitle();
            qInfo().noquote() << QStringLiteral(
                "[m11] poll#%1 inplay=%2 queue=%3 pos=%4 title=%5")
                .arg(QString::number(tries),
                     inplay ? QStringLiteral("true") : QStringLiteral("false"),
                     QString::number(queue), QString::number(pos), title);
            const bool pass = inplay
                && (expectTitle.isEmpty() || title == expectTitle);
            if (!pass && tries < 20)
                return;   // 继续轮询
            poll->stop();
            check("startup-inplay", inplay);
            // 新库队列可以为空，已有库可以恢复历史条目。播放状态、标题和位置才是判断依据。
            qInfo().noquote() << QStringLiteral(
                "[m11] queue-count=%1 (文件可直接播放，仅记录队列长度)")
                .arg(QString::number(queue));
            if (!expectTitle.isEmpty())
                check("startup-title-matches", title == expectTitle);
            // 位置二读：1.5s 后必须推进（或已自然播完重置——短音频兜底判定），
            // 证明引擎真实出声而非停在 0
            QTimer::singleShot(1500, this, [this, dir, check, pos] {
                Playback *pb2 = Playback::create(nullptr, nullptr);
                const qint64 pos2 = pb2->player()->position();
                qInfo().noquote() << QStringLiteral(
                    "[m11] position %1 -> %2").arg(QString::number(pos),
                                                   QString::number(pos2));
                check("startup-position-advanced", pos2 > pos);
                if (grab().save(dir + QStringLiteral("/m11-startup-playing.png")))
                    qInfo() << "[m11] shot m11-startup-playing";
                else
                    qWarning() << "[m11] shot FAILED";
                qInfo() << "[m11] startup sequence done";
                QTimer::singleShot(400, this, [] { QApplication::quit(); });
            });
        });
        poll->start(500);
    });
}
