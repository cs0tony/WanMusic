// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "TrackMenuProbe.h"
#include "api/LocalFavoritesStore.h"
#include "api/MusicApiService.h"
#include "api/SourceCatalog.h"
#include "cpp/QueueModel.h"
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
#include "widgets/local/FavoritePickerDialog.h"
#include "widgets/local/LocalLibraryModel.h"
#include "widgets/local/LocalLibraryPages.h"
#include "widgets/local/TrackViews.h"
#include "widgets/pages/BrowsePage.h"
#include "widgets/pages/PageKit.h"
#include "widgets/pages/PlaylistDetailPage.h"
#include "widgets/pages/SongListView.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/ShellWindow.h"

// ─────────────────────────── 验收驱动 ───────────────────────────
// WANMUSIC_FV17_DRIVER=fav|star|detail(:目录)
//   fav    = ①本地歌曲列表收藏弹窗链：行星钮 → FavoritePickerDialog → 点
//            「默认收藏夹」→ toast 正确 + 真实落库；再点同夹=移出（往返）；
//            Esc 关窗保收藏
//   star   = ②播放条更多菜单收藏：星钮 → 弹窗 → 选夹落库 → 星标态随
//            store.changed 一致；弹窗「取消收藏」钮回退
//   detail = ③歌单详情（音乐源模式）：共享 playlistSong 模型真实行数>0
//            （非空断言）+ 歌单顶部几何/文本 + 星标
//            选夹只补缺，重开持久（JSON）×深浅实拍。离线使用 RIG_SOURCE=ux121。
void ShellWindow::runFv17Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_FV17_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-fv17-shots"));
    QDir().mkpath(dir);
    qInfo().noquote() << QStringLiteral("[fv17] driver start %1 -> %2").arg(mode, dir);

    // helper 全 static（无捕获）——可被内层 QTimer lambda 无捕获引用
    static const auto check = [](const QString &name, bool ok,
                                 const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("CHECK fv17-%1 = %2%3")
            .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                 detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail));
    };
    static const auto waitMs = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    static const auto waitUntil = [](const std::function<bool()> &cond, int maxMs) {
        QElapsedTimer t;
        t.start();
        while (!cond() && t.elapsed() < maxMs) {
            QEventLoop loop;
            QTimer::singleShot(60, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return cond();
    };
    static const auto sendClick = [](QWidget *w, const QPointF &pos) {
        QMouseEvent press(QEvent::MouseButtonPress, pos, w->mapToGlobal(pos.toPoint()),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(w, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, pos, w->mapToGlobal(pos.toPoint()),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w, &release);
        QApplication::processEvents();
    };
    static const auto visiblePicker = []() -> FavoritePickerDialog * {
        auto *d = qobject_cast<FavoritePickerDialog *>(QWDialogHost::instance()->top());
        return d && d->isVisible() && !d->isWindow() && !d->windowHandle() ? d : nullptr;
    };
    static const auto clickFolderRow = [](FavoritePickerDialog *d,
                                          const QString &name) -> bool {
        for (QLabel *l : d->findChildren<QLabel *>()) {
            if (l->text() != name)
                continue;
            QWidget *row = l->parentWidget();
            if (!row)
                return false;
            const QPoint c = row->rect().center();
            QMouseEvent press(QEvent::MouseButtonPress, c, row->mapToGlobal(c),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(row, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, c, row->mapToGlobal(c),
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(row, &release);
            QApplication::processEvents();
            return true;
        }
        return false;
    };
    static const auto dialogHasButton = [](FavoritePickerDialog *d,
                                           const QString &text) -> bool {
        for (QAbstractButton *b : d->findChildren<QAbstractButton *>())
            if (b->text() == text && b->isVisible())
                return true;
        return false;
    };
    static const auto clickDialogButton = [](FavoritePickerDialog *d,
                                             const QString &text) -> bool {
        for (QAbstractButton *b : d->findChildren<QAbstractButton *>()) {
            if (b->text() == text && b->isVisible()) {
                b->click();
                QApplication::processEvents();
                return true;
            }
        }
        return false;
    };
    static const auto sendEsc = [](FavoritePickerDialog *d) {
        QWidget *target = QApplication::focusWidget();
        if (!target)
            target = d;
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(target, &press);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(target, &release);
        QApplication::processEvents();
    };
    static const auto tipText = [](ShellWindow *shell) -> QString {
        auto *tip = shell->findChild<QWTip *>();
        return tip && !tip->isWindow() && tip->isVisible()
            ? tip->property("qwText").toString() : QString();
    };
    static const auto waitTip = [](ShellWindow *shell, const QString &expect) -> bool {
        return waitUntil([&] { return tipText(shell) == expect; }, 2500)
            && tipText(shell) == expect;
    };

    // —— ①② 本地域共用：进本地模式 → 登记夹具 → 等扫描就绪 ——
    if (mode == QLatin1String("fav") || mode == QLatin1String("star")) {
        QTimer::singleShot(500, this, [this, mode, dir] {
            if (!m_localMode)
                toggleLibraryMode();
            if (m_localContainer) {
                const QStringList dirs =
                    qEnvironmentVariable("WANMUSIC_FV17_MUSIC_DIRS").split(
                        QLatin1Char(';'), Qt::SkipEmptyParts);
                if (!dirs.isEmpty())
                    m_localContainer->registerFolders(dirs);   // 幂等（按路径去重）
            }
            auto *waitReady = new QTimer(this);
            int waited = 0;
            connect(waitReady, &QTimer::timeout, this,
                    [this, waitReady, mode, dir, waited]() mutable {
                waited += 400;
                LocalFavoritesStore *store = LocalFavoritesStore::instance();
                const bool ready = m_localContainer && !m_localContainer->isScanning()
                    && m_localContainer->aggregator()->totalCount() > 0 && waited > 1500;
                if (!ready && waited < 20000)
                    return;
                waitReady->stop();
                waitReady->deleteLater();
                if (!ready) {
                    qInfo().noquote() << "CHECK fv17-library-ready = FAIL (scan timeout)";
                    QTimer::singleShot(300, this, [] { QApplication::quit(); });
                    return;
                }
                qInfo().noquote() << QStringLiteral("[fv17] library ready, tracks=%1")
                        .arg(m_localContainer->aggregator()->totalCount());
                const auto saveGrab = [dir](QWidget *w, const QString &name) {
                    w->grab().save(dir + QStringLiteral("/fv17-%1.png").arg(name));
                };
                const auto quit = [this] {
                    QTimer::singleShot(300, this, [] { QApplication::quit(); });
                };
                const QString defId = store->defaultFolderId();

                if (mode == QLatin1String("fav")) {
                    // —— ① 本地歌曲列表收藏弹窗链 ——
                    m_localContainer->showView(1);   // 歌曲
                    waitMs(400);
                    TrackTableWidget *songs = nullptr;
                    for (TrackTableWidget *t :
                         m_localContainer->findChildren<TrackTableWidget *>())
                        if (t->isVisible() && t->view() && t->view()->model()
                            && t->view()->model()->rowCount() > 0) {
                            songs = t;
                            break;
                        }
                    check("songs-view", songs != nullptr);
                    if (!songs) { quit(); return; }
                    TrackTableView *tv = songs->view();
                    const QString path0 = tv->model()->index(0, 0)
                        .data(LocalLibraryModel::PathRole).toString();
                    check("row0-path", !path0.isEmpty(),
                          path0.section(QLatin1Char('/'), -1));
                    const QString tid0 = store->trackIdForPath(path0);
                    // 基线清态（幂等）+ 计数基线
                    store->removeLocal(path0);
                    waitMs(150);
                    const int baseCount = store->count();
                    check("baseline-clean",
                          !store->isFavoriteIn(defId, QStringLiteral("local"), tid0));
                    // 行星钮真实点击（TrackTableView mousePressEvent 按
                    // actionRect 命中 kActionStar=0，与悬停无关）
                    const QRect rowRect = tv->visualRect(tv->model()->index(0, 0));
                    const QRect starZone = TrackTableView::actionRect(0, rowRect);
                    sendClick(tv->viewport(), starZone.center());
                    const bool dialogUp = waitUntil(visiblePicker, 3000);
                    check("dialog-shown", dialogUp);
                    FavoritePickerDialog *d = visiblePicker();
                    if (!d) { quit(); return; }
                    saveGrab(d, QStringLiteral("fav-dialog"));
                    const auto folders = store->folders();
                    const auto items = store->items();
                    check("cancel-empty", !dialogHasButton(d, QStringLiteral("取消收藏"))
                          && clickDialogButton(d, QStringLiteral("取消")) && !visiblePicker()
                          && store->folders() == folders && store->items() == items);
                    sendClick(tv->viewport(), starZone.center());
                    check("reopen-after-cancel", waitUntil(visiblePicker, 3000));
                    d = visiblePicker();
                    if (!d) { quit(); return; }
                    // 点「默认收藏夹」→ toast 正确 + 真实落库（修复点①）
                    const bool rowHit = clickFolderRow(d, QStringLiteral("默认收藏夹"));
                    check("folder-row-hit", rowHit);
                    check("add-toast",
                          waitTip(this, QStringLiteral("已收藏到「默认收藏夹」")), tipText(this));
                    const bool stored = waitUntil([&] {
                        return store->isFavoriteIn(store->defaultFolderId(),
                                                   QStringLiteral("local"), tid0);
                    }, 2000);
                    check("add-store", stored && store->count() == baseCount + 1,
                          QStringLiteral("count=%1->%2")
                              .arg(baseCount).arg(store->count()));
                    check("dialog-closed", visiblePicker() == nullptr);
                    // Esc 关窗保收藏
                    sendClick(tv->viewport(), starZone.center());
                    waitUntil(visiblePicker, 3000);
                    FavoritePickerDialog *d2 = visiblePicker();
                    check("reopen-dialog", d2 != nullptr);
                    if (d2) {
                        check("cancel-btn-shown",
                              dialogHasButton(d2, QStringLiteral("取消收藏")));
                        sendEsc(d2);
                        waitMs(300);
                        check("esc-closes", visiblePicker() == nullptr);
                        check("esc-keeps-fav",
                              store->isFavoriteIn(store->defaultFolderId(),
                                                  QStringLiteral("local"), tid0)
                              && store->count() == baseCount + 1
                              && tipText(this) != QStringLiteral("已取消收藏"),
                              QStringLiteral("tip=%1").arg(tipText(this)));
                    }
                    // 往返：再点默认夹行（现勾选态）= 移出
                    sendClick(tv->viewport(), starZone.center());
                    waitUntil(visiblePicker, 3000);
                    FavoritePickerDialog *d3 = visiblePicker();
                    if (d3 && clickFolderRow(d3, QStringLiteral("默认收藏夹"))) {
                        check("toggle-off-toast",
                              waitTip(this, QStringLiteral("已从「默认收藏夹」移出")),
                              tipText(this));
                        check("toggle-off-store", waitUntil([&] {
                            return !store->isFavoriteIn(store->defaultFolderId(),
                                                        QStringLiteral("local"), tid0);
                        }, 2000) && store->count() == baseCount,
                              QStringLiteral("count=%1").arg(store->count()));
                    } else {
                        check("toggle-off-dialog", false);
                    }
                    qInfo().noquote() << QStringLiteral("[fv17] fav done");
                    quit();
                } else if (mode == QLatin1String("star")) {
                    // —— ② 播放条更多菜单收藏 ——
                    m_localContainer->playFirstFiltered();
                    Playback *pb = Playback::create(nullptr, nullptr);
                    const bool playing = waitUntil([pb] {
                        return pb->inplay() && !pb->musicHash().isEmpty();
                    }, 8000);
                    check("star-playing", playing,
                          QStringLiteral("inplay=%1 hash=%2")
                              .arg(pb->inplay())
                              .arg(pb->musicHash().section(QLatin1Char('/'), -1)));
                    if (!playing) { quit(); return; }
                    const QString hash = pb->musicHash();
                    const QString tid = store->trackIdForPath(hash);
                    store->removeLocal(hash);
                    waitMs(150);
                    const int baseCount = store->count();
                    QWButton *heart = nullptr;
                    for (auto *b : m_playBar->findChildren<QWButton *>())
                        if (b->toolTip() == "我喜欢") heart = b;
                    if (!heart) { check("local-heart", false); quit(); return; }
                    heart->click();
                    check("local-heart", heart->isChecked() && store->isLocalLiked(hash)
                          && !store->isLocalFavorite(hash));
                    auto pick = [&] { return TrackMenuProbe::open(m_playBar, "收藏到收藏夹"); };
                    auto first = pick();
                    check("star-btn-found", first.labels.contains("收藏到收藏夹") && !first.favorite
                          && !first.labels.contains("下载到本地"));
                    const bool dialogUp = waitUntil(visiblePicker, 3000);
                    check("star-dialog-shown", dialogUp);
                    FavoritePickerDialog *d = visiblePicker();
                    if (!d) { quit(); return; }
                    saveGrab(d, QStringLiteral("star-dialog"));
                    if (clickFolderRow(d, QStringLiteral("默认收藏夹"))) {
                        check("star-add-toast",
                              waitTip(this, QStringLiteral("已收藏到「默认收藏夹」")),
                              tipText(this));
                        check("star-add-store", waitUntil([&] {
                            return store->isFavoriteIn(store->defaultFolderId(),
                                                       QStringLiteral("local"), tid);
                        }, 2000) && store->count() == baseCount + 1,
                              QStringLiteral("count=%1").arg(store->count()));
                        // 星标态随 store.changed 刷新一致
                        check("star-checked",
                              TrackMenuProbe::open(m_playBar).favorite);
                    } else {
                        check("star-folder-row", false);
                    }
                    // 「取消」只关窗，保留已点亮的星标和曲目；「取消收藏」才撤回。
                    pick();
                    waitUntil(visiblePicker, 3000);
                    FavoritePickerDialog *d2 = visiblePicker();
                    const auto items = store->items();
                    check("star-cancel-keeps", d2 && dialogHasButton(d2, QStringLiteral("取消收藏"))
                          && clickDialogButton(d2, QStringLiteral("取消")) && !visiblePicker()
                          && TrackMenuProbe::open(m_playBar).favorite && store->items() == items);
                    pick();
                    waitUntil(visiblePicker, 3000);
                    d2 = visiblePicker();
                    if (d2 && clickDialogButton(d2, QStringLiteral("取消收藏"))) {
                        check("star-unfav-toast",
                              waitTip(this, QStringLiteral("已取消收藏")), tipText(this));
                        check("star-unfav-store", waitUntil([&] {
                            return !store->isFavoriteIn(store->defaultFolderId(),
                                                        QStringLiteral("local"), tid);
                        }, 2000) && store->count() == baseCount);
                        check("star-unchecked",
                              !TrackMenuProbe::open(m_playBar).favorite && heart->isChecked());
                    } else {
                        check("star-cancel-path", false);
                    }
                    qInfo().noquote() << QStringLiteral("[fv17] star done");
                    quit();
                }
            });
            waitReady->start(400);
        });
        return;
    }

    // —— ③ 歌单详情（音乐源模式）：共享模型行数 + 页头 + 星标选夹 ——
    if (mode == QLatin1String("detail")) {
        if (!qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME")) {
            check("detail-isolated", false);
            QTimer::singleShot(0, this, [] { QApplication::quit(); });
            return;
        }
        QTimer::singleShot(500, this, [this, dir] {
            if (m_localMode)
                toggleLibraryMode();
            waitMs(600);
            openPage(PageDiscover);
            const bool loaded = waitUntil([this] {
                for (SongListView *v : m_discover->findChildren<SongListView *>())
                    if (v->isVisible() && v->model() && v->model()->rowCount() > 0)
                        return true;
                return false;
            }, 25000);
            check("detail-discover-loaded", loaded);
            // 真实点击首张可见歌单卡（右栏 §9.2 同路径——修复前此处恒零行）
            CoverCard *firstCard = nullptr;
            for (CoverCard *c : m_discover->findChildren<CoverCard *>())
                if (c->isVisible()) {
                    firstCard = c;
                    break;
                }
            check("detail-card-found", firstCard != nullptr);
            if (!firstCard) { QTimer::singleShot(300, this, [] { QApplication::quit(); }); return; }
            firstCard->click();
            QApplication::processEvents();
            const bool open = waitUntil([this] { return m_detail && m_detail->isVisible(); },
                                        8000);
            check("detail-open", open);
            if (!open) { QTimer::singleShot(300, this, [] { QApplication::quit(); }); return; }
            // 非空断言：共享 playlistSong 模型真实回包 >0 行
            const bool rows = waitUntil([this] {
                for (SongListView *v : m_detail->findChildren<SongListView *>())
                    if (v->isVisible() && v->model() && v->model()->rowCount() > 0)
                        return true;
                return false;
            }, 25000);
            int rowCount = 0;
            for (SongListView *v : m_detail->findChildren<SongListView *>())
                if (v->model())
                    rowCount = qMax(rowCount, v->model()->rowCount());
            check("detail-rows", rows && rowCount > 0,
                  QStringLiteral("rows=%1").arg(rowCount));
            if (!rows) {
                m_detail->grab().save(dir + QStringLiteral("/fv17-detail-zero-rows.png"));
                QTimer::singleShot(300, this, [] { QApplication::quit(); });
                return;
            }
            waitMs(400);   // 统计行「N 首」回填稳定
            // —— 歌单顶部几何/文本 ——
            QLabel *eyebrow = m_detail->findChild<QLabel *>(QStringLiteral("pageEyebrow"));
            QLabel *big = m_detail->findChild<QLabel *>(QStringLiteral("pageTitleBig"));
            check("detail-eyebrow", eyebrow && eyebrow->isVisible()
                  && !eyebrow->text().isEmpty(),
                  eyebrow ? eyebrow->text() : QString());
            const QFontInfo bigFi = big ? QFontInfo(big->font()) : QFontInfo(QFont());
            check("detail-title-big", big && big->isVisible()
                  && !big->text().isEmpty() && bigFi.pixelSize() >= 26
                  && bigFi.weight() >= QFont::Bold,
                  QStringLiteral("px=%1 w=%2").arg(bigFi.pixelSize()).arg(bigFi.weight()));
            QLabel *meta = nullptr;
            for (QLabel *l : m_detail->findChildren<QLabel *>(QStringLiteral("pageHint")))
                if (l->isVisible()
                    && QRegularExpression(QStringLiteral("^\\d+ 首$"))
                        .match(l->text()).hasMatch())
                    meta = l;
            check("detail-meta-count", meta != nullptr
                  && meta->text() == tr("%1 首").arg(rowCount),
                  meta ? meta->text() : QStringLiteral("no count label"));
            const QWCoverBox *cover = m_detail->findChild<QWCoverBox *>();
            check("detail-cover-212", cover && cover->size() == QSize(212, 212),
                  cover ? QStringLiteral("%1x%2").arg(cover->width())
                          .arg(cover->height()) : QString());
            // 预先将一首放入另一自建夹。点页头星标只能补缺，不能整表移出或迁移。
            auto *star = m_detail->findChild<QWChipButton *>();
            const auto sourceId = SourceCatalog::instance()->currentSourceId();
            const auto *model = MusicApiService::instance()->playlistSong();
            QSet<QString> ids;
            for (int i = 0; i < model->rowCount(); ++i)
                ids.insert(model->get(i).value("hash").toString());
            ids.remove(QString());
            check("detail-usable-rows", ids.size() >= 2 && model->rowCount() == rowCount);
            check("detail-star", star && !star->isCheckable() && star->isVisible()
                  && star->isEnabled() && star->text() == "收藏");
            if (!star || ids.size() < 2) { QApplication::quit(); return; }
            auto *store = LocalFavoritesStore::instance();
            const auto oldFolder = store->createFolder("旧收藏");
            const auto newFolder = store->createFolder("旅途");
            const auto preserved = *ids.cbegin();
            ids.remove(preserved);
            check("detail-seed", !oldFolder.isEmpty() && !newFolder.isEmpty()
                  && store->addToFolder(oldFolder, sourceId, preserved, {{"title", "原有收藏"}}));
            const auto before = store->items();
            const auto likes = store->localLikes();
            const auto defaults = store->itemsIn(store->defaultFolderId());
            const auto openPicker = [star] {
                sendClick(star, star->rect().center());
                return visiblePicker();
            };
            auto *picker = openPicker();
            check("detail-picker", picker && picker->window() == this && store->items() == before
                  && !dialogHasButton(picker, "取消收藏") && dialogHasButton(picker, "取消"));
            if (!picker) { QApplication::quit(); return; }
            check("detail-grab", grab().save(dir + "/fv17-detail-picker.png"));
            sendEsc(picker);
            check("detail-cancel", !visiblePicker() && store->items() == before);
            auto *selected = openPicker();
            int writes = 0;
            const auto watch = connect(store, &LocalFavoritesStore::changed, this, [&] { ++writes; });
            check("detail-selected", selected && clickFolderRow(selected, "旅途") && !visiblePicker());
            disconnect(watch);
            check("detail-single-change", writes == 1);
            check("detail-store", store->count() == before.size() + ids.size()
                  && store->countIn(newFolder) == ids.size()
                  && store->itemsIn(store->defaultFolderId()) == defaults
                  && store->isFavoriteIn(oldFolder, sourceId, preserved)
                  && store->localLikes() == likes);
            check("detail-toast", waitTip(this, tr("已收藏 %1 首到「旅途」").arg(ids.size())), tipText(this));
            const auto saved = store->items();
            check("detail-complete", !star->isEnabled() && star->text() == "已收藏");
            star->click();
            check("detail-no-bulk-remove", !visiblePicker() && store->items() == saved);
            LocalFavoritesStore fromDisk(nullptr);
            bool allSaved = fromDisk.isFavoriteIn(oldFolder, sourceId, preserved);
            for (const auto &id : std::as_const(ids))
                allSaved &= fromDisk.isFavoriteIn(newFolder, sourceId, id);
            check("detail-on-disk", allSaved);
            // 重开保留状态。
            openPage(PageDiscover);
            waitMs(800);
            CoverCard *again = nullptr;
            for (CoverCard *c : m_discover->findChildren<CoverCard *>())
                if (c->isVisible()) {
                    again = c;
                    break;
                }
            if (again) {
                again->click();
                const bool reopen = waitUntil(
                    [this] { return m_detail && m_detail->isVisible(); }, 8000);
                waitUntil([this] {
                    for (SongListView *v : m_detail->findChildren<SongListView *>())
                        if (v->isVisible() && v->model() && v->model()->rowCount() > 0)
                            return true;
                    return false;
                }, 25000);
                auto *reopened = m_detail->findChild<QWChipButton *>();
                check("detail-persist", reopen && reopened && reopened->isVisible()
                      && !reopened->isEnabled() && reopened->text() == "已收藏"
                      && store->items() == saved);
                // 只移出指定一首，再补收依旧要选夹。
                const auto removed = *ids.cbegin();
                check("detail-single-remove", store->removeFromFolder(newFolder, sourceId, removed)
                      && reopened && reopened->isEnabled() && reopened->text() == "收藏");
                auto *one = openPicker();
                check("detail-one-missing", one && !dialogHasButton(one, "取消收藏")
                      && clickFolderRow(one, "旅途") && store->isFavoriteIn(newFolder, sourceId, removed)
                      && store->isFavoriteIn(oldFolder, sourceId, preserved)
                      && store->itemsIn(store->defaultFolderId()) == defaults);
            } else {
                check("detail-persist", false, QStringLiteral("no card to reopen"));
            }
            // 深浅实拍（顶部实拍×深浅）
            QWTheme::instance()->setDark(true);
            waitMs(350);
            m_detail->grab().save(dir + QStringLiteral("/fv17-detail-dark.png"));
            QWTheme::instance()->setDark(false);
            waitMs(350);
            m_detail->grab().save(dir + QStringLiteral("/fv17-detail-light.png"));
            qInfo().noquote() << QStringLiteral("[fv17] detail done");
            QTimer::singleShot(300, this, [] { QApplication::quit(); });
        });
        return;
    }
    qWarning().noquote() << QStringLiteral("[fv17] unknown mode %1").arg(mode);
}
