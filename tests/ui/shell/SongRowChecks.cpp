// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "api/LocalFavoritesStore.h"
#include "api/MusicApiService.h"
#include "api/OnlineListModel.h"
#include "api/SourceCatalog.h"
#include "cpp/QueueModel.h"
#include "cpp/audio/AudioEngine.h"
#include "cpp/playback/Playback.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWListItem.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWToolTip.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/local/FavoritesPage.h"
#include "widgets/local/FavoritePickerDialog.h"
#include "widgets/pages/BrowsePage.h"
#include "widgets/pages/SearchPage.h"
#include "widgets/pages/SongListView.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/PlayQueuePanel.h"
#include "widgets/shell/ShellWindow.h"
#include "../Ell82.inc"
#include "../Img67.inc"
#include "../Menu83.inc"
#include "../Cells84.inc"

// ─────────────────────────── 右栏：列表行布局重构验收驱动 ───────────────────────────
// WANMUSIC_RW16_DRIVER=assert|shots|smoke|row63|img67|ell82|menu83|cells84（[:目录]）：
//   assert — 三面行布局断言（队列面板/收藏列表/音乐源歌曲列表，右栏同源行方案）：
//     ① 队列面板（真实队列链）：行内 bbox 不重叠（标题区右限 ≤ 信息链左缘）/
//        来源+时长右对齐（时长右缘 = 行宽−12，信息链间距 12）/ 悬停交换
//        （信息链矩形清空 + 钮组右对齐显 + 悬停撤还原）/ 截断 tooltip /
//        当前行高亮 / 时长列真值（收藏快照域查证）
//     ② 收藏列表（真实收藏快照）：同上同口径 + 右滑移出链路回归
//     ③ 音乐源歌曲列表（双行行=发现页 / 列行=搜索页）：序号列在场（悬停换
//        play 角标）/ 行悬停垫（hoveredIndex 真态）/ 截断 tooltip（可判才断）
//   shots — 三面 × 深浅 × 悬停（常态行 + 悬停行）实拍，逐张人工 Read 核验
//   smoke — 真屏最终取证（同 shots 序列，可见窗口）
void ShellWindow::runRw16Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_RW16_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-rw16-shots"));
    QDir().mkpath(dir);
    qInfo().noquote() << QStringLiteral("[rw16] driver start %1 -> %2").arg(mode, dir);

    if (mode == "ell82") {
        QTimer::singleShot(750, this, [this, dir] {
            checkElidedFields(this, dir);
            QApplication::quit();
        });
        return;
    }
    const auto log = [](const QString &what) {
        qInfo().noquote() << QStringLiteral("[rw16]") << what;
    };
    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("CHECK rw16-%1 = %2%3")
            .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                 detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail));
    };
    const auto skip = [](const QString &name, const QString &why) {
        qInfo().noquote() << QStringLiteral("CHECK rw16-%1 = SKIP (%2)").arg(name, why);
    };
    const auto waitMs = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitUntil = [](const std::function<bool()> &cond, int maxMs) {
        QElapsedTimer t;
        t.start();
        while (!cond() && t.elapsed() < maxMs) {
            QEventLoop loop;
            QTimer::singleShot(60, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return cond();
    };
    // 行内真实鼠标/悬停路径
    const auto sendEnter = [](QWidget *w) {
        const QPointF g = w->mapToGlobal(QPoint(10, 10));
        QEnterEvent enter(QPointF(10, 10), g, g);
        QApplication::sendEvent(w, &enter);
        QApplication::processEvents();
    };
    const auto sendLeave = [](QWidget *w) {
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(w, &leave);
        QApplication::processEvents();
    };
    const auto sendHover = [](QWidget *vp, const QPoint &pos) {
        QMouseEvent move(QEvent::MouseMove, pos, vp->mapToGlobal(pos),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(vp, &move);
        QApplication::processEvents();
    };
    // 向应用窗口发送事件，让 Qt 实际选择接收控件，并核对没有被遮挡。
    const auto moveInWindow = [this](QWidget *vp, QPoint pos) {
        const QPoint scene = vp->mapTo(this, pos);
        if (childAt(scene) != vp)
            return false;
        QMouseEvent move(QEvent::MouseMove, scene, mapToGlobal(scene),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(windowHandle(), &move);
        QApplication::processEvents();
        return true;
    };
    const auto sendClick = [](QWidget *w, const QPointF &pos) {
        QMouseEvent press(QEvent::MouseButtonPress, pos, w->mapToGlobal(pos.toPoint()),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(w, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, pos, w->mapToGlobal(pos.toPoint()),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w, &release);
        QApplication::processEvents();
    };
    if (mode == "cells84") {
        QTimer::singleShot(600, this, [this, dir] {
            checkDelegateTips(this, dir);
            QApplication::quit();
        });
        return;
    }
    if (mode == "menu83") {
        QTimer::singleShot(600, this, [this, dir] {
            checkSongMenu(this, dir);
            QApplication::quit();
        });
        return;
    }
    if (mode == "img67") {
        QTimer::singleShot(1000, this, [this, dir] {
            runImg67(this, dir);
            QApplication::quit();
        });
        return;
    }
    // 歌曲行：固定短、长、空及多歌手。模拟 macOS viewport 只有 MouseMove 的路径。
    if (mode == "row63") {
        if (!qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME")) {
            check("isolated", false);
            QTimer::singleShot(0, this, [] { QApplication::quit(); });
            return;
        }
        QTimer::singleShot(1000, this, [this, dir, check, sendHover, sendClick, sendLeave] {
            for (bool stacked : {true, false}) {
                const QString prefix = stacked ? "stacked-" : "columns-";
                const int h = stacked ? 54 : 60;
                OnlineListModel data;
                const QString longName = QStringLiteral("长歌手和专辑名称").repeated(10);
                const QString hash = "row63-" + prefix;
                data.append(QVariantMap{{"hash", hash}, {"title", "远山"}, {"artist", "林青"},
                                        {"album", "夜航"}, {"duration", 123000}});
                data.append(QVariantMap{{"title", "空值"}, {"artist", "  "}, {"albumId", "empty"}});
                data.append(QVariantMap{{"title", "截断"}, {"artist", longName}, {"album", longName}});
                data.append(QVariantMap{{"title", "合唱"}, {"artist", "白昼, 远航"},
                    {"artists", QVariantList{QVariantMap{{"name", "白昼"}}, QVariantMap{{"name", "远航"}}}}});
                for (int i = 0; i < 6; ++i)
                    data.append(QVariantMap{{"title", "散步"}});
                QScrollArea outer(this);
                outer.setGeometry(40, 110, 780, 4 * h + 4);
                outer.setFrameShape(QFrame::NoFrame);
                // 真实页面由宿主绘制不透明背景，给独立夹具相同的底色，避免透出首页。
                outer.viewport()->setObjectName("row63Host");
                outer.viewport()->setAttribute(Qt::WA_StyledBackground);
                outer.viewport()->setStyleSheet(QString("#row63Host { background: %1; }")
                    .arg(QWTheme::instance()->colorName(QWTheme::Role::WindowBg)));
                auto *view = new SongListView;
                view->setStackedLayout(stacked);
                view->setLikedMode(true);
                view->setModel(&data);
                view->resize(748, (stacked ? 10 : 4) * h);
                outer.setWidget(view);
                outer.show();
                outer.raise();
                QApplication::processEvents();
                auto *vp = view->viewport();
                vp->setAttribute(Qt::WA_Hover, false);
                const int w = vp->width();
                const int ax = stacked ? 92 : w / 2 - 32;
                const int ay = stacked ? 37 : 30;
                const int album = w * 52 / 100;
                const int first = w - (stacked ? 206 : 248);
                const int step = stacked ? 34 : 38;
                const int r = stacked ? 15 : 18;
                QString link;
                int plays = 0;
                connect(view, &SongListView::artistClicked, view, [&](const QString &name) { link = name; });
                connect(view, &SongListView::playRequested, view, [&] { ++plays; });
                auto hover = [&](QPoint pos) {
                    sendHover(vp, pos);
                    return vp->cursor().shape() == Qt::PointingHandCursor;
                };
                auto click = [&](QPoint pos, const QString &name) {
                    link.clear();
                    const bool hand = hover(pos);
                    sendClick(vp, pos);
                    return hand == !name.isEmpty() && link == name;
                };
                check(prefix + "tracking", vp->hasMouseTracking() && childAt(vp->mapTo(this, QPoint(20, h / 2))) == vp);
                sendLeave(vp);
                const auto grabRows = [&] {
                    return grab(QRect(vp->mapTo(this, QPoint()), QSize(w, 4 * h))).toImage();
                };
                const auto normal = grabRows();
                check(prefix + "move", hover({20, h / 2}) && view->hoveredIndex().row() == 0);
                const auto frame = grabRows();
                const qreal scale = frame.devicePixelRatio();
                auto ink = [&](const QImage &image, int x) {
                    QRect bounds;
                    for (int y = (h / 2 - 10) * scale; y < (h / 2 + 10) * scale; ++y)
                        for (int i = (x - 10) * scale; i < (x + 10) * scale; ++i)
                            if (qAbs(image.pixelColor(i, y).lightness()
                                      - image.pixelColor(38 * scale, y).lightness()) > 45)
                                bounds |= QRect(i, y, 1, 1);
                    return bounds.width() / scale;
                };
                check(prefix + "play-icon", frame.save(dir + "/" + prefix + "hover.png")
                      && ink(frame, 20) >= 10 && ink(frame, 20) > ink(normal, 20),
                      QString("number=%1 play=%2").arg(ink(normal, 20)).arg(ink(frame, 20)));
                sendClick(vp, QPoint(20, h / 2));
                check(prefix + "play", plays == 1);
                for (int i = 0; i < 4; ++i) {
                    const int x = first + i * step + r;
                    check(prefix + "action" + QString::number(i),
                          ink(normal, x) == 0 && ink(frame, x) >= 9 && hover({x, h / 2}) && !hover({x, 1}),
                          QString("idle=%1 active=%2").arg(ink(normal, x)).arg(ink(frame, x)));
                }
                check(prefix + "duration", !hover({w - 46, h / 2}));
                check(prefix + "artist", click({ax + 5, ay}, "林青") && click({ax + 40, ay}, {})
                      && click({ax + 5, ay - 12}, {}) && click({ax + 5, ay + 12}, {}));
                check(prefix + "empty", click({ax + 4, ay + h}, {})
                      && (!stacked || click({album + 4, h + h / 2}, {})));
                check(prefix + "elision", click({ax + 6, ay + 2 * h}, longName)
                      && !hover({stacked ? album - 2 : first - 2, ay + 2 * h}));
                if (stacked) {
                    check(prefix + "album", click({album + 5, h / 2}, "夜航") && click({album + 40, h / 2}, {})
                          && click({album + 5, 8}, {}) && click({album + 5, h - 8}, {})
                          && click({album + 6, 2 * h + h / 2}, longName));
                    check(prefix + "duet", click({ax + 33, ay + 3 * h}, "远航")
                           && click({ax + 24, ay + 3 * h}, {}));
                    const int before = plays;
                    sendClick(vp, QPoint(first + 2 * step + r, h / 2));
                    check(prefix + "trailing-play", plays == before + 1);
                }
                hover({ax + 5, ay});
                auto *bar = stacked ? outer.verticalScrollBar() : view->verticalScrollBar();
                bar->setValue(h);
                QApplication::processEvents();
                check(prefix + "scroll", view->hoveredIndex().row() == 1
                      && vp->cursor().shape() != Qt::PointingHandCursor);
                bar->setValue(0);
                hover({ax + 5, ay});
                sendLeave(vp);
                check(prefix + "leave", !view->hoveredIndex().isValid()
                      && vp->cursor().shape() != Qt::PointingHandCursor
                      && ink(grabRows(), 20) == ink(normal, 20));
                auto *store = LocalFavoritesStore::instance();
                auto *queue = Playback::create(nullptr, nullptr)->queue();
                const auto source = SourceCatalog::instance()->currentSourceId();
                const int oldCount = queue->count();
                const auto folder = store->createFolder(prefix);
                const auto before = store->items();
                const auto likes = store->localLikes();
                auto picker = [&] {
                    const QPoint star(first + (stacked ? 0 : step) + r, h / 2);
                    hover(star);
                    sendClick(vp, star);
                    return qobject_cast<FavoritePickerDialog *>(QWDialogHost::instance()->top());
                };
                auto *d = picker();
                check(prefix + "star-picker", d && d->isVisible() && d->window() == this
                      && !folder.isEmpty() && store->items() == before);
                if (d) {
                    d->reject();
                    QApplication::processEvents();
                }
                check(prefix + "star-cancel", !QWDialogHost::instance()->top() && store->items() == before);
                if (auto *selected = picker()) {
                    for (auto *label : selected->findChildren<QLabel *>())
                        if (label->text() == prefix) {
                            auto *row = label->parentWidget();
                            sendClick(row, row->rect().center());
                            break;
                        }
                }
                const auto saved = store->itemsIn(folder).value(0).toMap();
                check(prefix + "star", !QWDialogHost::instance()->top()
                      && store->isFavoriteIn(folder, source, hash)
                      && !store->isFavoriteIn(store->defaultFolderId(), source, hash)
                      && store->items().size() == before.size() + 1 && store->localLikes() == likes
                      && saved.value("title") == "远山" && saved.value("artist") == "林青"
                      && saved.value("album") == "夜航" && saved.value("duration").toLongLong() == 123000);
                if (auto *savedPicker = picker()) {
                    auto *hint = savedPicker->findChild<QLabel *>("pageHint");
                    check(prefix + "star-move-hint", hint && hint->text().contains("移动")
                          && store->isFavoriteIn(folder, source, hash));
                    savedPicker->reject();
                    QApplication::processEvents();
                } else {
                    check(prefix + "star-move-hint", false);
                }
                check(prefix + "star-kept", store->isFavoriteIn(folder, source, hash));
                sendClick(vp, QPoint(first + 3 * step + r, h / 2));
                check(prefix + "enqueue", queue->count() == oldCount + 1 && queue->tracks().last().path == hash);
                hover({ax + 5, ay});
                data.clear();
                QApplication::processEvents();
                check(prefix + "reset", !view->hoveredIndex().isValid()
                      && vp->cursor().shape() != Qt::PointingHandCursor);
                data.append(QVariantMap{{"title", "下一首"}, {"artist", "飞鸟"}});
                QApplication::processEvents();
                check(prefix + "reload", view->hoveredIndex().row() == 0
                      && vp->cursor().shape() == Qt::PointingHandCursor);
            }
            QApplication::quit();
        });
        return;
    }
    // 行悬停钮定位（tooltip 匹配；queue 行钮组在 zone、收藏行同构）
    const auto rowButton = [](QWidget *row, const QString &tip) -> QWButton * {
        for (QWButton *b : row->findChildren<QWButton *>())
            if (b->toolTip() == tip)
                return b;
        return nullptr;
    };
    const auto tipVisible = []() -> QWToolTip * {
        for (QWidget *w : QApplication::topLevelWidgets())
            if (auto *tip = qobject_cast<QWToolTip *>(w))
                if (tip->isVisible())
                    return tip;
        return nullptr;
    };
    const auto saveGrab = [dir](QWidget *w, const QString &name) -> QString {
        const QString path = dir + QStringLiteral("/rw16-%1.png").arg(name);
        w->grab().save(path);
        return path;
    };
    // 队列夹具（60s tone 复制；异路径防去重）
    const auto ensureFixture = [](const QString &tag, int i) -> QString {
        const QString src = qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE",
            QStringLiteral("/Users/Shared/wanmusic-b6d-fixture/b6d-tone-60s.wav"));
        const QDir out(QDir::tempPath() + QStringLiteral("/wanmusic-rw16-rig"));
        out.mkpath(QStringLiteral("."));
        const QString dst = out.filePath(QStringLiteral("rw16-%1-%2.wav").arg(tag).arg(i));
        if (!QFileInfo::exists(dst))
            QFile::copy(src, dst);
        return dst;
    };
    // 序号列墨点探针（吞数字治理实证）：页面级取帧扫行 0 序号盒（视图内
    // x+6..+34）与背景亮度差 >60 的墨点计数
    const auto indexInk = [](QAbstractItemView *view, QWidget *host, int rowH) {
        const QPoint tl = view->viewport()->mapTo(host, QPoint(0, 0));
        const QImage img = host->grab().toImage();
        int ink = 0;
        const int bgX = qBound(0, tl.x() + 40, img.width() - 1);
        const int bgLum = QColor(img.pixel(bgX, qBound(0, tl.y() + 2,
                              img.height() - 1))).lightness();
        for (int y = 4; y < qMin(rowH - 4, img.height() - tl.y()); ++y)
            for (int x = 6; x < 34; ++x) {
                const int px = tl.x() + x;
                const int py = tl.y() + y;
                if (px < 0 || py < 0 || px >= img.width() || py >= img.height())
                    continue;
                if (qAbs(QColor(img.pixel(px, py)).lightness() - bgLum) > 60)
                    ++ink;
            }
        return ink;
    };
    // 截断判定口径复算（QWListItem 13px 文本主族；13px DemiBold 列行）
    const auto advance13 = [](const QString &text, bool demiBold) {
        QFont f;
        f.setPixelSize(13);
        f.setWeight(demiBold ? QFont::DemiBold : QFont::Normal);
        return QFontMetrics(f).horizontalAdvance(text);
    };

    QTimer::singleShot(3500, this, [this, log, check, skip, waitMs, waitUntil, sendEnter,
                                    sendLeave, sendHover, moveInWindow, sendClick, rowButton, tipVisible,
                                    saveGrab, ensureFixture, advance13, indexInk, dir, mode] {
        const bool shots = (mode == QLatin1String("shots") || mode == QLatin1String("smoke"));

        // ══════════════ ① 队列面板（真实队列链） ══════════════
        Playback *pb = Playback::create(nullptr, nullptr);
        LocalFavoritesStore *store = LocalFavoritesStore::instance();
        // 长名行（省略+tooltip 判定样本）+ 普通行 ×3；行 1 预先收藏（时长真值入快照）
        const QString longTitle = QStringLiteral(
            "这是一条特别特别特别长的歌曲标题用来验证列表行超宽省略与悬停全文提示"
            "机制是否生效顺带验证信息链右对齐与操作钮组交换零位移aaaaabbbbbcccccddddd");
        const QString normalTitle = QStringLiteral("rw16-正常曲");
        const qint64 knownDurMs = 187000;   // 3:07 真值（收藏快照携带）
        const QString favPath = ensureFixture(QStringLiteral("fav"), 1);
        store->addLocal(favPath, {
            { "title", normalTitle },
            { "artist", QStringLiteral("rw16-歌手") },
            { "album", QStringLiteral("rw16-专辑") },
            { "duration", knownDurMs },
            { "cover", QString() },
        });
        const int favCountBefore = store->count();

        QStringList paths;
        paths << ensureFixture(QStringLiteral("q"), 0)   // 行 0：长名（无收藏 → 无时长）
              << favPath                                 // 行 1：收藏快照有时长真值（同 path 才可查证）
              << ensureFixture(QStringLiteral("q"), 2)
              << ensureFixture(QStringLiteral("q"), 3);
        const QStringList names = { longTitle, normalTitle,
                                    QStringLiteral("rw16-曲二"), QStringLiteral("rw16-曲三") };
        for (int i = 0; i < paths.size(); ++i)
            pb->enqueue(names.at(i), paths.at(i), QStringLiteral("rw16-歌手"), -1);
        check("queue-filled", waitUntil([pb] { return pb->count() == 4; }, 5000),
              QStringLiteral("count=%1").arg(pb->count()));
        pb->playIndex(1);
        check("queue-current", waitUntil([pb] { return pb->queue()->playListIndex() == 1; }, 5000),
              QStringLiteral("idx=%1").arg(pb->queue()->playListIndex()));
        waitMs(400);

        PlayQueuePanel *pq = nullptr;
        if (m_playBar && m_playBar->queueButton()) {
            m_playBar->queueButton()->click();
            QApplication::processEvents();
            pq = m_playBar->queuePanel();
        }
        if (!pq || !pq->isVisible()) {
            check("queue-panel", false, QStringLiteral("open fail"));
        } else {
            waitMs(500);
            QList<QWListItem *> rows = pq->queueRows();
            check("queue-rows", rows.size() == 4,
                  QStringLiteral("rows=%1").arg(rows.size()));
            if (rows.size() == 4) {
                check("queue-geometry", rows.at(0)->height() == 60 && rows.at(0)->width() >= 300,
                      QStringLiteral("h=%1 w=%2").arg(rows.at(0)->height()).arg(rows.at(0)->width()));
                check("queue-current-flag", rows.at(1)->isCurrent() && !rows.at(0)->isCurrent(),
                      QStringLiteral("idx=%1").arg(pb->queue()->playListIndex()));
                check("queue-title", rows.at(1)->title() == normalTitle,
                      rows.at(1)->title());

                // —— bbox 不重叠 + 右对齐（常态信息链在画）——
                bool noOverlap = true, rightAligned = true, chainValues = true;
                QString detail;
                // 右缘坐标口径 = rect.x()+rect.width()（QRect::right() 是
                // 含端点 x+w-1，与几何右缘差 1）
                for (int i = 0; i < 4; ++i) {
                    QWListItem *row = rows.at(i);
                    const QRect titleR = row->lastTitleRect();
                    const QRect infoR = row->lastInfoRect();
                    const QRect durR = row->lastDurationRect();
                    const int titleRt = titleR.x() + titleR.width();
                    const int infoRt = infoR.x() + infoR.width();
                    const int infoLf = infoR.x();
                    const int durRt = durR.x() + durR.width();
                    if (titleR.isValid() && durR.isValid() && titleRt >= infoLf)
                        noOverlap = false;
                    // 时长右缘 = 行宽-12（kPadRight）；来源右缘 = 时长左-12
                    if (durR.isValid() && durRt != row->width() - 12) {
                        rightAligned = false;
                        detail += QStringLiteral(" r%1.dur.right=%2/%3")
                                      .arg(i).arg(durRt).arg(row->width() - 12);
                    }
                    if (infoR.isValid() && durR.isValid()
                        && durR.x() - infoRt != 12) {
                        rightAligned = false;
                        detail += QStringLiteral(" r%1.gap=%2")
                                      .arg(i).arg(durR.x() - infoRt);
                    }
                    // 信息链值：来源=本地；行 1 时长=收藏快照真值，其余留空
                    if (row->infoText() != Playback::create(nullptr, nullptr)->sourceText(-1))
                        chainValues = false;
                    const QString dur = row->durationText();
                    if (i == 1)
                        chainValues = chainValues && !dur.isEmpty()
                            && dur == Playback::create(nullptr, nullptr)->fmt(knownDurMs);
                    else
                        chainValues = chainValues && dur.isEmpty();
                }
                check("queue-no-overlap", noOverlap);
                check("queue-right-aligned", rightAligned, detail);
                check("queue-chain-values", chainValues,
                      QStringLiteral("r1.dur=%1")
                          .arg(rows.at(1)->durationText()));
                check("queue-title-elided",
                      rows.at(0)->lastTitleRect().width()
                          < advance13(longTitle, false),
                      QStringLiteral("rectW=%1 textW=%2")
                          .arg(rows.at(0)->lastTitleRect().width())
                          .arg(advance13(longTitle, false)));

                if (shots) {
                    // 主题切换 → refreshTheme → rebuildQueueRows：行对象全量换新，
                    // 每次切换后必须重取行列表（旧指针 deleteLater 悬垂）
                    QWTheme::instance()->setDark(true);
                    waitMs(400);
                    rows = pq->queueRows();
                    saveGrab(pq, QStringLiteral("queue-normal-dark"));
                    sendEnter(rows.at(0));
                    waitMs(300);
                    saveGrab(pq, QStringLiteral("queue-hover-dark"));
                    sendLeave(rows.at(0));
                    QWTheme::instance()->setDark(false);
                    waitMs(400);
                    rows = pq->queueRows();
                    saveGrab(pq, QStringLiteral("queue-normal-light"));
                    sendEnter(rows.at(0));
                    waitMs(300);
                    saveGrab(pq, QStringLiteral("queue-hover-light"));
                    sendLeave(rows.at(0));
                    waitMs(200);
                }

                // —— 悬停交换：信息链矩形清空 + 钮组右对齐在场 ——
                sendEnter(rows.at(0));
                waitMs(200);
                check("queue-swap-state", rows.at(0)->isTrailingSwapped());
                check("queue-swap-info-hidden", rows.at(0)->lastInfoRect().isNull()
                      && rows.at(0)->lastDurationRect().isNull());
                QWButton *nextBtn = rowButton(rows.at(0), QStringLiteral("下一首播放"));
                QWButton *delBtn = rowButton(rows.at(0), QStringLiteral("移除"));
                check("queue-swap-buttons", nextBtn && nextBtn->isVisible()
                      && delBtn && delBtn->isVisible());
                bool btnRight = false;
                if (delBtn)
                    btnRight = delBtn->mapTo(rows.at(0), QPoint(0, 0)).x()
                        + delBtn->width() == rows.at(0)->width() - 12;
                check("queue-swap-buttons-right", btnRight,
                      QStringLiteral("right=%1 row=%2x%3 zone=%4,%5 %6x%7")
                          .arg(delBtn ? delBtn->mapTo(rows.at(0), QPoint(0, 0)).x()
                                         + delBtn->width() : -1)
                          .arg(rows.at(0)->width()).arg(rows.at(0)->height())
                          .arg(delBtn ? delBtn->parentWidget()->x() : -1)
                          .arg(delBtn ? delBtn->parentWidget()->y() : -1)
                          .arg(delBtn ? delBtn->parentWidget()->width() : -1)
                          .arg(delBtn ? delBtn->parentWidget()->height() : -1));

                // —— 截断 tooltip（长名行悬停 550ms 判定）——
                sendHover(rows.at(0), rows.at(0)->lastTitleRect().center());
                waitMs(700);   // tip 延时 550ms 收敛
                QWToolTip *tip = tipVisible();
                check("queue-tip-elide", tip && tip->accessibleName() == longTitle);
                sendHover(rows.at(0), QPoint(3, 3));
                check("queue-tip-blank", !tipVisible() && rows.at(0)->isTrailingSwapped());
                sendHover(rows.at(0), rows.at(0)->lastTitleRect().center());
                check("queue-tip-restore", waitUntil([&] {
                    return tipVisible() && tipVisible()->accessibleName() == longTitle;
                }, 1200));
                sendLeave(rows.at(0));
                waitMs(200);
                check("queue-tip-gone", tipVisible() == nullptr);
                check("queue-swap-restore", !rows.at(0)->isTrailingSwapped()
                      && rows.at(0)->lastInfoRect().isValid());

                if (!shots) {
                    // 悬停钮动作链已在播放队列全套覆盖（下一首/移除/收藏星）；此处
                    // 只补「交换后点行跳播不串位」——交换态点行 = 正常跳播
                    sendEnter(rows.at(3));
                    waitMs(100);
                    sendClick(rows.at(3), QPointF(rows.at(3)->width() / 2.0,
                                                  rows.at(3)->height() / 2.0));
                    check("queue-click-while-swapped",
                          waitUntil([pb] { return pb->queue()->playListIndex() == 3; }, 5000),
                          QStringLiteral("idx=%1").arg(pb->queue()->playListIndex()));
                    sendLeave(rows.at(3));
                }
            }
            pq->close();
            waitMs(400);
        }

        // ══════════════ ② 收藏列表（真实收藏快照） ══════════════
        openPage(PageFavorites);
        check("fav-page", waitUntil([this] {
            return m_favoritesPage && m_favoritesPage->isVisible()
                && m_favoritesPage->favoriteRows().size() >= 1;
        }, 5000), QStringLiteral("rows=%1")
            .arg(m_favoritesPage ? m_favoritesPage->favoriteRows().size() : -1));
        const QList<SwipeRowWidget *> favRows = m_favoritesPage->favoriteRows();
        if (favRows.size() < 1) {
            check("fav-rows", false, QStringLiteral("empty"));
        } else {
            waitMs(400);   // 首轮 paint 冲刷（lastPaintRects 断言前置条件）
            check("fav-rows", favRows.size() == favCountBefore,
                  QStringLiteral("rows=%1 store=%2")
                      .arg(favRows.size()).arg(favCountBefore));
            // 行内同口径断言（收藏行 = QWListItem 本体）
            QWListItem *item = favRows.at(0)->item();
            check("fav-geometry", item->height() == 56 && item->width() >= 300,
                  QStringLiteral("h=%1 w=%2").arg(item->height()).arg(item->width()));
            check("fav-chain-values", item->infoText() == QStringLiteral("本地")
                  && item->durationText() == Playback::create(nullptr, nullptr)->fmt(knownDurMs),
                  QStringLiteral("info=%1 dur=%2")
                      .arg(item->infoText(), item->durationText()));
            bool favNoOverlap = item->lastTitleRect().isValid()
                && item->lastDurationRect().isValid()
                && item->lastTitleRect().x() + item->lastTitleRect().width()
                    < item->lastInfoRect().x()
                && item->lastDurationRect().x() + item->lastDurationRect().width()
                    == item->width() - 12;
            check("fav-no-overlap-right", favNoOverlap,
                  QStringLiteral("title=%1,%2 %3x%4 info=%5,%6 %7x%8 dur=%9,%10 %11x%12 w=%13")
                      .arg(item->lastTitleRect().x()).arg(item->lastTitleRect().y())
                      .arg(item->lastTitleRect().width()).arg(item->lastTitleRect().height())
                      .arg(item->lastInfoRect().x()).arg(item->lastInfoRect().y())
                      .arg(item->lastInfoRect().width()).arg(item->lastInfoRect().height())
                      .arg(item->lastDurationRect().x()).arg(item->lastDurationRect().y())
                      .arg(item->lastDurationRect().width()).arg(item->lastDurationRect().height())
                      .arg(item->width()));

            if (shots) {
                QWTheme::instance()->setDark(true);
                waitMs(400);
                saveGrab(m_favoritesPage, QStringLiteral("fav-normal-dark"));
                sendEnter(item);
                waitMs(300);
                saveGrab(m_favoritesPage, QStringLiteral("fav-hover-dark"));
                sendLeave(item);
                QWTheme::instance()->setDark(false);
                waitMs(400);
                saveGrab(m_favoritesPage, QStringLiteral("fav-normal-light"));
                sendEnter(item);
                waitMs(300);
                saveGrab(m_favoritesPage, QStringLiteral("fav-hover-light"));
                sendLeave(item);
                waitMs(200);
            }

            // 悬停交换（收藏行钮组：播放/下一首播放/加入播放列表/移出收藏）
            sendEnter(item);
            waitMs(200);
            QWButton *favDel = rowButton(item, QStringLiteral("移出收藏"));
            check("fav-swap", item->isTrailingSwapped() && favDel && favDel->isVisible());
            check("fav-swap-info-hidden", item->lastInfoRect().isNull());
            if (favDel)
                check("fav-swap-buttons-right",
                      favDel->mapTo(item, QPoint(0, 0)).x() + favDel->width()
                          == item->width() - 12,
                      QStringLiteral("right=%1 item=%2x%3 zone=%4,%5 %6x%7")
                          .arg(favDel->mapTo(item, QPoint(0, 0)).x() + favDel->width())
                          .arg(item->width()).arg(item->height())
                          .arg(favDel->parentWidget()->x())
                          .arg(favDel->parentWidget()->y())
                          .arg(favDel->parentWidget()->width())
                          .arg(favDel->parentWidget()->height()));
            sendLeave(item);
            waitMs(150);

            // 右滑移出链路回归（行本体事件过滤拦按/拖/放；真实落库）
            const int countBefore = store->count();
            QWListItem *swipeItem = favRows.last()->item();
            const int swipeW = swipeItem->width();
            QMouseEvent sPress(QEvent::MouseButtonPress, QPointF(swipeW / 2.0, 28),
                               swipeItem->mapToGlobal(QPoint(swipeW / 2, 28)),
                               Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(swipeItem, &sPress);
            const int dragTo = int(swipeW * 0.9);   // 拖 40% 宽（过 35% 移出阈值）
            QMouseEvent sMove(QEvent::MouseMove, QPointF(dragTo, 28),
                              swipeItem->mapToGlobal(QPoint(dragTo, 28)),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(swipeItem, &sMove);
            QApplication::processEvents();
            check("fav-swipe-progress", favRows.last()->dragX() > swipeW * 0.35,
                  QStringLiteral("dragX=%1 max=%2")
                      .arg(favRows.last()->dragX())
                      .arg(swipeW * 0.6));
            QMouseEvent sRelease(QEvent::MouseButtonRelease, QPointF(dragTo, 28),
                                 swipeItem->mapToGlobal(QPoint(dragTo, 28)),
                                 Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(swipeItem, &sRelease);
            QApplication::processEvents();
            check("fav-swipe-remove",
                  waitUntil([store, countBefore] { return store->count() == countBefore - 1; },
                            5000),
                  QStringLiteral("before=%1 after=%2")
                      .arg(countBefore).arg(store->count()));
        }

        // ══════════════ ③ 音乐源歌曲列表 ══════════════
        // —— 双行行（stacked）= 发现页 ——
        openPage(PageDiscover);
        check("discover-loaded", waitUntil([this] {
            for (SongListView *v : m_discover->findChildren<SongListView *>())
                if (v->model() && v->model()->rowCount() > 0)
                    return true;
            return false;
        }, 20000));
        SongListView *stView = nullptr;
        for (SongListView *v : m_discover->findChildren<SongListView *>())
            if (v->model() && v->model()->rowCount() > 0) {
                stView = v;
                break;
            }
        if (!stView) {
            skip("discover-rows", QStringLiteral("source browse no rows (offline?)"));
            skip("discover-hover", QStringLiteral("no view"));
        } else {
            waitMs(600);
            check("discover-rows", stView->model()->rowCount() > 0,
                  QStringLiteral("rows=%1").arg(stView->model()->rowCount()));
            QWidget *svp = stView->viewport();
            // 序号列数字在画（吞数字治理实证）：分区页多视图（含 deleteLater
            // 旧分区），全视图取最大墨点——任一真实在画视图成立即过
            QApplication::processEvents();
            int bestInk = 0;
            for (SongListView *v : m_discover->findChildren<SongListView *>())
                if (v->isVisible() && v->model() && v->model()->rowCount() > 0)
                    bestInk = qMax(bestInk, indexInk(v, m_discover, 54));
            check("discover-index-ink", bestInk >= 12,
                  QStringLiteral("ink=%1").arg(bestInk));
            check("discover-target", moveInWindow(svp, QPoint(20, 27)));
            waitMs(250);
            check("discover-hover-tracked",
                  stView->hoveredIndex().isValid() && stView->hoveredIndex().row() == 0,
                  QStringLiteral("row=%1").arg(stView->hoveredIndex().row()));
            // 序号列在画：悬停角标/常态数字都是行首 34px 带的绘制（实拍核验）；
            // 这里断言悬停态整视口重绘后 hover 真态仍在
            if (shots) {
                // 先撤悬停再取常态帧（hover-tracked 检查的悬停仍在场）
                sendLeave(svp);
                QWTheme::instance()->setDark(true);
                waitMs(300);
                saveGrab(m_discover, QStringLiteral("songs-stacked-normal-dark"));
                sendHover(svp, QPoint(svp->width() / 2, 27));
                waitMs(250);
                saveGrab(m_discover, QStringLiteral("songs-stacked-hover-dark"));
                sendLeave(svp);
                QWTheme::instance()->setDark(false);
                waitMs(300);
                saveGrab(m_discover, QStringLiteral("songs-stacked-normal-light"));
                sendHover(svp, QPoint(svp->width() / 2, 27));
                waitMs(250);
                saveGrab(m_discover, QStringLiteral("songs-stacked-hover-light"));
                // 留住悬停行供下方截断检测，检测结束后统一撤销。
            }
            // 截断 tooltip（行 0 标题/歌手真超宽才断）
            const QVariantMap row0 = stView->rowAt(stView->hoveredIndex());
            const QString t0 = row0.value(QStringLiteral("title")).toString();
            const bool elided = advance13(t0, true)
                > qMax(40, svp->width() * 40 / 100);
            if (elided) {
                // 通过 QWindow 移动，Qt 的延迟 Help 事件也会更新为标题坐标。
                check("discover-tip-elide", moveInWindow(svp, QPoint(120, 18)) && waitUntil([&] {
                    return tipVisible() && tipVisible()->accessibleName() == t0;
                }, 1200));
                sendLeave(svp);
                waitMs(150);
                check("discover-tip-gone", tipVisible() == nullptr);
            } else {
                skip("discover-tip-elide", QStringLiteral("row0 not elided"));
            }
            sendLeave(svp);
        }

        // 搜索结果只能来自 SearchSongs 路由。零回填即回归失败。
        openPage(PageSearch);
        m_search->search(QStringLiteral("林青岚"), QStringLiteral("tracks"));
        auto *colView = m_search->findChild<SongListView *>();
        QWidget *colHost = m_search;
        const QString colFace = QStringLiteral("search");
        check("search-rows", waitUntil([=] {
            return colView && colView->isVisible()
                && colView->model() == MusicApiService::instance()->searchSongsResults()
                && colView->model()->rowCount() > 0;
        }, 15000));
        if (colView && colView->isVisible()) {
            waitMs(600);
            check(colFace + QStringLiteral("-rows-count"), colView->model()->rowCount() > 0,
                  QStringLiteral("rows=%1").arg(colView->model()->rowCount()));
            QWidget *cvp = colView->viewport();
            // 序号列数字在画（列行补序号 + 吞数字治理实证；页面级取帧扫行 0
            // 序号盒 x+6..+34，行高 60）
            {
                int colInk = 0;
                for (SongListView *v : colHost->findChildren<SongListView *>())
                    if (v->isVisible() && v->model() && v->model()->rowCount() > 0)
                        colInk = qMax(colInk, indexInk(v, colHost, 60));
                check(colFace + QStringLiteral("-index-ink"), colInk >= 12,
                      QStringLiteral("ink=%1").arg(colInk));
            }
            check("search-target", moveInWindow(cvp, QPoint(20, 30)));
            waitMs(250);
            check(colFace + QStringLiteral("-hover-tracked"),
                  colView->hoveredIndex().isValid() && colView->hoveredIndex().row() == 0,
                  QStringLiteral("row=%1").arg(colView->hoveredIndex().row()));
            if (shots) {
                // 先撤悬停再取常态帧（hover-tracked 检查的悬停仍在场）
                sendLeave(cvp);
                QWTheme::instance()->setDark(true);
                waitMs(300);
                saveGrab(colHost, QStringLiteral("songs-column-normal-dark"));
                sendHover(cvp, QPoint(155, 30));
                waitMs(250);
                saveGrab(colHost, QStringLiteral("songs-column-hover-dark"));
                sendLeave(cvp);
                QWTheme::instance()->setDark(false);
                waitMs(300);
                saveGrab(colHost, QStringLiteral("songs-column-normal-light"));
                sendHover(cvp, QPoint(155, 30));
                waitMs(250);
                saveGrab(colHost, QStringLiteral("songs-column-hover-light"));
            }
            // 截断 tooltip（列行口径：标题 13px DemiBold > 标题可用宽才判）
            const QVariantMap colRow0 = colView->rowAt(colView->hoveredIndex());
            const QString colT0 = colRow0.value(QStringLiteral("title")).toString();
            const int colAvail = qMax(40, cvp->width() / 2 - 32 - 106 - 24);
            if (advance13(colT0, true) > colAvail) {
                check(colFace + QStringLiteral("-tip-elide"), moveInWindow(cvp, QPoint(155, 30)) && waitUntil([&] {
                    return tipVisible() && tipVisible()->accessibleName() == colT0;
                }, 1200));
                sendLeave(cvp);
                waitMs(150);
                check(colFace + QStringLiteral("-tip-gone"), tipVisible() == nullptr);
            } else {
                skip(colFace + QStringLiteral("-tip-elide"),
                     QStringLiteral("row0 not elided"));
            }
            sendLeave(cvp);
        }

        log(QStringLiteral("%1 done").arg(mode));
        QTimer::singleShot(300, this, [] { QApplication::quit(); });
    });
}
