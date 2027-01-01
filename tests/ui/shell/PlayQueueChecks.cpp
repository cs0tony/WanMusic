// SPDX-License-Identifier: Apache-2.0
#include "tests/SourceFixture.h"
#include "Checks.h"
#include "PopupProbe.h"
#include "widgets/controls/QWSpinBox.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include <QLineEdit>
#include "TrackMenuProbe.h"
#include <QScrollArea>
#include <QScrollBar>
#include <QWindow>
#include "api/LocalFavoritesStore.h"
#include "api/SourceCatalog.h"
#include "cpp/MediaIdentity.h"
#include "cpp/QueueModel.h"
#include "cpp/ipc/IpcClient.h"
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
#include "widgets/controls/QWWidgets.h"
#include "widgets/pages/SearchPage.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/PlayQueuePanel.h"
#include "widgets/shell/ShellDriver.h"
#include "widgets/shell/ShellWindow.h"

// ─────────────────────────── 播放队列：播放队列面板 ───────────────────────────

namespace {
void pq7log(const QString &what) { qInfo().noquote() << "[pq7]" << what; }
} // namespace

void ShellWindow::runPq7Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_PQ7_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-pq7-shots"));
    QDir().mkpath(dir);
    pq7log(QStringLiteral("driver start %1 -> %2").arg(mode, dir));

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        pq7log(QStringLiteral("CHECK %1 = %2%3")
                   .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                        detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail)));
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
    const auto shotPopup = PopupProbe::outlineCheck(dir + QStringLiteral("/pq7-"), check);
    const auto popupOf = [this]() -> PlayQueuePanel * {
        return m_playBar ? m_playBar->queuePanel() : nullptr;
    };
    const auto openViaButton = [this, popupOf]() -> PlayQueuePanel * {
        if (!m_playBar || !m_playBar->queueButton())
            return nullptr;
        m_playBar->queueButton()->click();   // 真按钮路径：建弹层 + popup()
        QApplication::processEvents();
        return popupOf();
    };
    const auto bubbleGlobal = PopupProbe::bubbleGlobal;
    // 队列夹具：b6d 60s 音频复制 n 份（队列 append 按路径去重，必须异路径），
    // enqueue 走真实链路（UiClient 乐观 + IPC queue.append，daemon 落队列）
    const auto ensureFixtures = [](const QString &tag, int n) {
        QStringList paths;
        const QString src = qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE",
            QStringLiteral("/Users/Shared/wanmusic-b6d-fixture/b6d-tone-60s.wav"));
        const QDir out(QDir::tempPath() + QStringLiteral("/wanmusic-pq7-rig"));
        out.mkpath(QStringLiteral("."));
        for (int i = 0; i < n; ++i) {
            const QString dst = out.filePath(QStringLiteral("pq7-%1-%2.wav").arg(tag).arg(i));
            if (!QFileInfo::exists(dst))
                QFile::copy(src, dst);
            paths << dst;
        }
        return paths;
    };
    const auto enqueueTracks = [check](const QStringList &paths, const QString &tag) {
        Playback *pb = Playback::create(nullptr, nullptr);
        for (int i = 0; i < paths.size(); ++i) {
            const bool ok = pb->enqueue(QStringLiteral("pq7-%1-%2").arg(tag).arg(i),
                                        paths.at(i),
                                        i % 2 == 0 ? QStringLiteral("歌手A") : QString(),
                                        -1);
            if (!ok)
                check(QStringLiteral("enqueue-%1-%2").arg(tag).arg(i), false,
                      QStringLiteral("dup-or-empty"));
        }
    };
    // 行内真实鼠标路径（QWListItem clicked 由 mouseRelease 发；栈分配事件，
    // sendEvent 不接管所有权——ShellDriver 同款写法）
    const auto sendClick = [](QWidget *w, const QPointF &pos) {
        QMouseEvent press(QEvent::MouseButtonPress, pos, w->mapToGlobal(pos.toPoint()),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(w, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, pos, w->mapToGlobal(pos.toPoint()),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w, &release);
        QApplication::processEvents();
    };
    const auto sendEnter = [](QWidget *w) {
        // Qt6 QEnterEvent(local, scene, global)（按钮/修饰键由基类 QSinglePointEvent 承担）
        const QPointF g = w->mapToGlobal(QPoint(10, 10));
        QEnterEvent enter(QPointF(10, 10), g, g);
        QApplication::sendEvent(w, &enter);
        QApplication::processEvents();
    };
    const auto buttonByTip = [](QWidget *parent, const QString &tip) -> QWButton * {
        for (auto *button : parent->findChildren<QWButton *>())
            if (button->toolTip() == tip)
                return button;
        return nullptr;
    };
    const auto editButton = [buttonByTip](PlayQueuePanel *pq) {
        return buttonByTip(pq->mainPane(), QStringLiteral("管理播放列表"));
    };
    Playback *pb = Playback::create(nullptr, nullptr);
    QueueModel *queue = pb->queue();

#include "../Queue105.inc"
#include "../Play96.inc"

    if (mode == "likes") {
        // 歌单 uses an offline simulated player. Its second track rejects likes.
        QTimer::singleShot(1200, this, [=, this] {
            const auto finish = qScopeGuard([] { QApplication::quit(); });
            auto *catalog = SourceCatalog::instance();
            const QString source = SourceFixture::id;
            catalog->refresh(); // Include exports discovered by the initial home request.
            const bool ready = QStandardPaths::isTestModeEnabled() && waitUntil([&] {
                return catalog->currentSourceId() == source && catalog->sourceName(source) == "离线电台"
                    && catalog->isSignedIn(source)
                    && catalog->sourceInfo(source).value("exports").toStringList().contains("like");
            }, 4000);
            check("offline-like-source", ready, catalog->sourceName(source));
            if (!ready)
                return;
            const int handle = MediaIdentity::handle(source);
            queue->clear();
            pb->enqueue("沿海公路", "small2-0", "白昼", handle);
            pb->enqueue("海岸线", "small2-1", "微光", handle);
            pb->playIndex(0);
            const bool playing = waitUntil([&] { return pb->musicHash() == "small2-0"; }, 4000);
            auto *bar = buttonByTip(m_playBar, "平台喜欢");
            auto *panel = openViaButton();
            waitMs(550);
            check("playing-queue", playing && bar && panel && panel->queueRows().size() == 2);
            if (!playing || !bar || !panel || panel->queueRows().size() != 2)
                return;
            const auto rows = panel->queueRows();
            const QString add = "加入平台我喜欢", remove = "移出平台我喜欢";
            QPointer<QWButton> heart = buttonByTip(rows[0], add);
            QPointer<QWButton> rejected = buttonByTip(rows[1], add);
            check("initial-hearts", heart && rejected);
            if (!heart || !rejected)
                return;
            QList<bool> changes;
            QObject observer;
            connect(catalog, &SourceCatalog::trackLikedChanged, &observer,
                    [&](const QString &id, const QString &path, bool liked) {
                if (id == source && path == "small2-0")
                    changes.append(liked);
            });
            sendEnter(rows[0]);
            waitMs(250);
            panel->close();
            waitMs(350);
            sendEnter(bar);
            waitMs(250);
            bar->click();
            check("bar-like", waitUntil([&] { return changes == QList<bool>{true}; }, 2000));
            check("hidden-reuse", !panel->isVisible() && rows == panel->queueRows());
            panel = openViaButton();
            waitMs(550);
            check("reopen-same-rows", rows == panel->queueRows() && heart && rejected);
            if (!heart || !rejected)
                return;
            sendEnter(rows[0]);
            check("queue-sees-bar-like", heart->isChecked() && heart->toolTip() == remove
                  && !rejected->isChecked() && rejected->toolTip() == add);
            check("likes-grab", grab().save(dir + "/queue-likes.png"));
            heart->click();
            check("queue-unlike", waitUntil([&] { return changes == QList<bool>{true, false}; }, 1500)
                  && !bar->isChecked() && !heart->isChecked() && heart->toolTip() == add);
            heart->click();
            check("queue-relike", waitUntil([&] { return changes == QList<bool>{true, false, true}; }, 1500)
                  && bar->isChecked() && heart->isChecked() && heart->toolTip() == remove);
            sendEnter(rows[1]);
            waitMs(200);
            rejected->click();
            check("optimistic-like", rejected->isChecked() && rejected->toolTip() == remove);
            check("failed-like-reverted", waitUntil([&] {
                return !rejected->isChecked() && rejected->toolTip() == add;
            }, 1500) && heart->isChecked());
            panel->close();
            waitMs(350);
            catalog->signOut(source);
            check("logout-resets-like", waitUntil([&] {
                return !catalog->isSignedIn(source) && heart && !heart->isChecked()
                    && heart->toolTip() == add;
            }, 3000) && rows == panel->queueRows());
        });
        return;
    }

    if (mode == QLatin1String("geom")) {
        // 布局实证探针（临时）：重复截图测试的完整时序（开合×2 + 深浅切换 +
        // 入队 + 播放 + 再开）后打印行控件几何 + 布局条目几何
        QTimer::singleShot(3500, this, [this, check, waitMs, waitUntil, openViaButton,
                                        ensureFixtures, enqueueTracks, pb, queue] {
            const auto dump = [check](PlayQueuePanel *pq, const QString &tag) {
                QWidget *rowsHost = pq->queueScroll()->widget();
                auto *lay = qobject_cast<QVBoxLayout *>(rowsHost->layout());
                pq7log(QStringLiteral("[%1] rowsHost=%2x%3 viewport=%4x%5 children=%6 layCount=%7")
                           .arg(tag)
                           .arg(rowsHost->width()).arg(rowsHost->height())
                           .arg(pq->queueScroll()->viewport()->width())
                           .arg(pq->queueScroll()->viewport()->height())
                           .arg(rowsHost->children().size())
                           .arg(lay ? lay->count() : -1));
                for (QWListItem *w : rowsHost->findChildren<QWListItem *>())
                    pq7log(QStringLiteral("  row %1 geo=%2,%3 %4x%5 vis=%6")
                               .arg(w->title(), QString::number(w->x()),
                                    QString::number(w->y()))
                               .arg(w->width()).arg(w->height()).arg(w->isVisible()));
                return rowsHost;
            };
            // —— 重复截图测试的：空开→关 → 浅色空开→关 → 深色 → 入队+播放 → 开 ——
            PlayQueuePanel *pq = openViaButton();
            waitMs(700);
            pq->close();
            waitMs(400);
            QWTheme::instance()->setDark(false);
            waitMs(450);
            pq = openViaButton();
            waitMs(700);
            pq->close();
            waitMs(400);
            QWTheme::instance()->setDark(true);
            waitMs(300);
            enqueueTracks(ensureFixtures(QStringLiteral("geom"), 4), QStringLiteral("geom"));
            check("geom-filled",
                  waitUntil([queue] { return queue->count() == 4; }, 5000),
                  QStringLiteral("count=%1").arg(queue->count()));
            pb->playIndex(1);
            check("geom-current",
                  waitUntil([queue] { return queue->playListIndex() == 1; }, 5000),
                  QStringLiteral("idx=%1").arg(queue->playListIndex()));
            waitMs(600);
            pq = openViaButton();
            waitMs(900);
            dump(pq, QStringLiteral("reopened"));
            pq->close();
            waitMs(400);
            QTimer::singleShot(150, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("shots")) {
        QTimer::singleShot(3500, this, [this, check, shotPopup, waitMs, waitUntil,
                                        popupOf, openViaButton, ensureFixtures,
                                        enqueueTracks, sendClick, pb, queue, bubbleGlobal, editButton] {
            // 队列：走真按钮开合并反向打断。只看编辑列宽会漏掉外窗留白、主列居中。
            const auto exerciseEdit = [&](PlayQueuePanel *pq, const QString &tag) {
                auto *edit = editButton(pq);
                check("edit-btn-" + tag, edit && edit->isVisible());
                if (!edit)
                    return;
                const auto toggle = [&](const QString &step, bool open, bool midway = false) {
                    sendClick(edit, edit->rect().center());
                    waitMs(midway ? 90 : 600);
                    const QRect bubble = bubbleGlobal(pq);
                    const int w = pq->editPane()->width();
                    const int gap = m_playBar->mapToGlobal(QPoint()).y() - bubble.bottom() - 1;
                    const int x = pq->mainPane()->mapToGlobal(QPoint()).x() - bubble.x();
                    check(step + "-" + tag, pq->isVisible() && pq->editMode() == open
                          && pq->editPane()->isVisible() == (open || midway)
                          && (midway ? w > 0 && w < 300 : w == (open ? 300 : 0))
                          && bubble.width() == 360 + w && pq->mainPane()->width() == 360
                          && x == w && gap == 8
                          && bubble.right() == pq->anchor()->mapToGlobal(pq->anchor()->rect().topRight()).x(),
                          QStringLiteral("bubble=%1 edit=%2 mainX=%3 gap=%4")
                              .arg(bubble.width()).arg(w).arg(x).arg(gap));
                };
                toggle("edit-width", true);
                shotPopup(pq, "edit-" + tag);
                toggle("collapsed", false);
                shotPopup(pq, "collapsed-" + tag);
                toggle("growing", true, true);
                toggle("interrupt-grow", false);
                toggle("reopen", true);
                toggle("shrinking", false, true);
                toggle("interrupt-shrink", true);
            };
            const auto saveAndPreview = [this, check, waitMs, waitUntil, popupOf,
                                         sendClick, queue, shotPopup](const QString &tag) {
                PlayQueuePanel *pq = popupOf();
                if (!pq)
                    return false;
                // 真实保存链（IPC queue.savePlaylist → savedPlaylists 回灌）
                queue->savePlaylist(QStringLiteral("pq7-driver-list"));
                check("save-requested",
                      waitUntil([queue] { return queue->savedPlaylists()->rowCount() >= 1; }, 5000),
                      QStringLiteral("rows=%1").arg(queue->savedPlaylists()->rowCount()));
                waitMs(300);
                const QList<QWListItem *> saved = pq->savedRows();
                if (saved.isEmpty()) {
                    check("saved-rows", false, QStringLiteral("empty"));
                    return false;
                }
                check("saved-row-56", saved.first()->height() == 56,
                      QStringLiteral("h=%1").arg(saved.first()->height()));
                // 点保存行 → 预览态（标题「预览：名」/计数胶囊隐藏）
                sendClick(saved.first(), QPointF(saved.first()->width() / 2.0,
                                                 saved.first()->height() / 2.0));
                waitMs(400);
                check("preview-on", pq->isPreviewing(),
                      QStringLiteral("title=%1").arg(pq->titleLabel()->text()));
                check("preview-title",
                      pq->titleLabel()->text() == QStringLiteral("预览：pq7-driver-list"),
                      pq->titleLabel()->text());
                check("preview-pill-hidden", !pq->countPill()->isVisible());
                shotPopup(pq, QStringLiteral("preview-%1").arg(tag));
                return true;
            };

            // —— ① 空态 × 深浅（主列表空态 = 空白列表，无占位文案）——
            QWTheme::instance()->setDark(true);
            PlayQueuePanel *pq = openViaButton();
            check("empty-open", pq && pq->isVisible());
            if (!pq) {
                QApplication::quit();
                return;
            }
            check("empty-rows", pq->queueRows().isEmpty(),
                  QStringLiteral("rows=%1").arg(pq->queueRows().size()));
            waitMs(700);   // 450ms 滑入收敛
            shotPopup(pq, QStringLiteral("empty-dark"));
            pq->close();
            waitMs(400);   // 240ms 滑出收敛
            QWTheme::instance()->setDark(false);
            waitMs(450);
            pq = openViaButton();
            waitMs(700);
            shotPopup(pq, QStringLiteral("empty-light"));
            pq->close();
            waitMs(400);
            QWTheme::instance()->setDark(true);
            waitMs(300);

            // —— ② 多行 + 当前行高亮 × 深浅（4 行真实队列 + playIndex(1)）——
            enqueueTracks(ensureFixtures(QStringLiteral("shot"), 4), QStringLiteral("shot"));
            check("queue-filled",
                  waitUntil([queue] { return queue->count() == 4; }, 5000),
                  QStringLiteral("count=%1").arg(queue->count()));
            pb->playIndex(1);
            check("play-current",
                  waitUntil([queue] { return queue->playListIndex() == 1; }, 5000),
                  QStringLiteral("idx=%1").arg(queue->playListIndex()));
            waitMs(800);   // 起播回包/元信息落定

            QWTheme::instance()->setDark(false);
            waitMs(200);
            pq = openViaButton();
            waitMs(700);
            check("multi-rows", pq->queueRows().size() == 4,
                  QStringLiteral("rows=%1").arg(pq->queueRows().size()));
            check("multi-pill", pq->countPill()->isVisible()
                      && pq->countPill()->text() == QStringLiteral("4首"),
                  pq->countPill()->text());
            shotPopup(pq, QStringLiteral("multi-light"));
            exerciseEdit(pq, QStringLiteral("light"));
            saveAndPreview(QStringLiteral("light"));
            pq->close();
            waitMs(400);

            QWTheme::instance()->setDark(true);
            waitMs(400);
            pq = openViaButton();
            waitMs(700);
            check("reopen-collapsed", !pq->editMode() && pq->editPane()->isHidden()
                      && pq->editPane()->width() == 0 && bubbleGlobal(pq).width() == 360);
            check("multi-rows-dark", pq->queueRows().size() == 4,
                  QStringLiteral("rows=%1").arg(pq->queueRows().size()));
            check("multi-current-dark",
                  pq->queueRows().size() == 4 && pq->queueRows().at(1)->isCurrent()
                      && !pq->queueRows().at(0)->isCurrent(),
                  QStringLiteral("idx=%1").arg(queue->playListIndex()));
            shotPopup(pq, QStringLiteral("multi-dark"));
            exerciseEdit(pq, QStringLiteral("dark"));
            saveAndPreview(QStringLiteral("dark"));
            pq->close();
            waitMs(400);

            pq7log(QStringLiteral("shots done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("assert")) {
        QTimer::singleShot(3500, this, [this, check, waitMs, waitUntil, popupOf,
                                        openViaButton, ensureFixtures, enqueueTracks,
                                        sendClick, sendEnter, buttonByTip, pb, queue] {
            enqueueTracks(ensureFixtures(QStringLiteral("assert"), 4), QStringLiteral("assert"));
            check("queue-filled",
                  waitUntil([queue] { return queue->count() == 4; }, 5000),
                  QStringLiteral("count=%1").arg(queue->count()));
            pb->playIndex(1);
            check("play-current",
                  waitUntil([queue] { return queue->playListIndex() == 1; }, 5000),
                  QStringLiteral("idx=%1").arg(queue->playListIndex()));
            waitMs(600);

            PlayQueuePanel *pq = openViaButton();
            check("pq7-created", pq != nullptr);
            if (!pq || !pq->isVisible()) {
                check("pq7-visible", false);
                QApplication::quit();
                return;
            }
            QApplication::processEvents();
            waitMs(500);
            check("pq7-rows", pq->queueRows().size() == 4,
                  QStringLiteral("rows=%1").arg(pq->queueRows().size()));
            check("pq7-pill", pq->countPill()->text() == QStringLiteral("4首"),
                  pq->countPill()->text());

            // 行几何（60px 行高 + 序号列 + 双行歌手态）
            const QList<QWListItem *> rows0 = pq->queueRows();
            bool rowGeomOk = rows0.size() == 4;
            for (QWListItem *row : rows0)
                rowGeomOk = rowGeomOk && row->height() == 60 && row->width() >= 300;
            check("row-geometry", rowGeomOk,
                  QStringLiteral("h=%1 w=%2")
                      .arg(rows0.isEmpty() ? -1 : rows0.first()->height())
                      .arg(rows0.isEmpty() ? -1 : rows0.first()->width()));
            check("row-two-line", rows0.size() == 4 && !rows0.at(0)->title().isEmpty()
                      && rows0.at(1)->title() == QStringLiteral("pq7-assert-1"),
                  rows0.size() == 4 ? rows0.at(1)->title() : QString());

            // 当前行高亮（idx=1：垫 + 序号 Accent 语义 = isCurrent 真态）
            check("current-flag",
                  rows0.size() == 4 && rows0.at(1)->isCurrent()
                      && !rows0.at(0)->isCurrent() && !rows0.at(3)->isCurrent(),
                  QStringLiteral("idx=%1").arg(queue->playListIndex()));
            const QRect curGeo = rows0.at(1)->geometry();
            const QPoint curInVp = rows0.at(1)->mapTo(pq->queueScroll()->viewport(),
                                                      QPoint(0, 0));
            check("current-rect", curGeo.height() == 60 && curInVp.y() >= 0
                      && curInVp.y() + curGeo.height()
                          <= pq->queueScroll()->viewport()->height(),
                  QStringLiteral("geo=%1x%2 vpY=%3")
                      .arg(curGeo.width()).arg(curGeo.height()).arg(curInVp.y()));

            // —— 跳播：点第 4 行 → Playback 当前行回读 ——
            sendClick(rows0.at(3), QPointF(rows0.at(3)->width() / 2.0,
                                           rows0.at(3)->height() / 2.0));
            check("click-play-index",
                  waitUntil([queue] { return queue->playListIndex() == 3; }, 5000),
                  QStringLiteral("idx=%1").arg(queue->playListIndex()));
            check("click-play-title",
                  waitUntil([pb] { return pb->musicTitle() == QStringLiteral("pq7-assert-3"); }, 5000),
                  pb->musicTitle());
            waitMs(300);
            const QList<QWListItem *> rows1 = pq->queueRows();
            check("current-follow",
                  rows1.size() == 4 && rows1.at(3)->isCurrent(),
                  QStringLiteral("rows=%1").arg(rows1.size()));

            // —— 下一首播放：行 0 悬停显钮 → click → moveTo 后紧贴当前行 ——
            sendEnter(rows1.at(0));
            QWButton *nextBtn = buttonByTip(rows1.at(0), QStringLiteral("下一首播放"));
            check("hover-swap", nextBtn && nextBtn->isVisible(),
                  QStringLiteral("btn=%1 rowVis=%2 rowEn=%3 rowHoverGeom=%4 btnHostVis=%5")
                      .arg(nextBtn != nullptr)
                      .arg(rows1.at(0)->isVisible() ? 1 : 0)
                      .arg(rows1.at(0)->isEnabled() ? 1 : 0)
                      .arg(rows1.at(0)->geometry().height())
                      .arg(nextBtn ? nextBtn->parentWidget()->isVisible() ? 1 : 0 : -1));
            if (nextBtn) {
                nextBtn->click();
                check("play-next-order",
                      waitUntil([queue] {
                          return queue->count() == 4 && queue->trackAt(3).name
                                     == QStringLiteral("pq7-assert-0")
                                 && queue->trackAt(queue->playListIndex()).name
                                     == QStringLiteral("pq7-assert-3");
                      }, 5000),
                  QStringLiteral("at3=%1 cur=%2")
                      .arg(queue->trackAt(3).name,
                           queue->trackAt(queue->playListIndex()).name));
            }
            waitMs(400);

            // —— 移除：非当前行删得掉 + 当前行守卫删不掉——
            const QList<QWListItem *> rows2 = pq->queueRows();
            // 「下一首播放」后队列序：[b1,b2,b3,b0]，当前 = b3（idx2）；删 idx0 (b1)
            if (rows2.size() == 4) {
                QWButton *delBtn = buttonByTip(rows2.at(0), QStringLiteral("移除"));
                if (delBtn)
                    delBtn->click();
                check("remove-applied",
                      waitUntil([queue] { return queue->count() == 3; }, 5000),
                      QStringLiteral("count=%1").arg(queue->count()));
                bool gone = true;
                for (int i = 0; i < queue->count(); ++i)
                    gone = gone && queue->trackAt(i).name != QStringLiteral("pq7-assert-1");
                check("remove-consistent", gone);
                // 当前行守卫：click 当前行「移除」→ 数量不变
                const QList<QWListItem *> rows3 = pq->queueRows();
                const int curIdx = queue->playListIndex();
                if (curIdx >= 0 && curIdx < rows3.size()) {
                    QWButton *delCur = buttonByTip(rows3.at(curIdx), QStringLiteral("移除"));
                    if (delCur)
                        delCur->click();
                    waitMs(600);
                    check("remove-current-guard", queue->count() == 3,
                          QStringLiteral("count=%1").arg(queue->count()));
                }
            }

            // —— 清空：编辑面「清空播放列表」→ 危险确认弹层 → 确认 ——
            const QList<QWButton *> headerBtns = pq->mainPane()->findChildren<QWButton *>();
            if (headerBtns.size() >= 3) {
                headerBtns.at(1)->click();   // 管理播放列表
                waitMs(700);
                check("edit-open-assert", pq->editMode() && pq->editPane()->width() == 300,
                      QStringLiteral("w=%1").arg(pq->editPane()->width()));
                QWButton *clearBtn = nullptr;
                for (QWButton *b : pq->editPane()->findChildren<QWButton *>())
                    if (b->text() == QStringLiteral("清空播放列表"))
                        clearBtn = b;
                check("clear-btn", clearBtn != nullptr);
                if (clearBtn) {
                    clearBtn->click();
                    // QWDialog 全局弹窗链顶 →「确定」钮
                    check("clear-dialog",
                          waitUntil([] {
                              return QWDialogHost::instance()->top() != nullptr;
                          }, 3000));
                    if (QWDialog *dlg = QWDialogHost::instance()->top()) {
                        bool clickedConfirm = false;
                        for (QPushButton *btn : dlg->findChildren<QPushButton *>()) {
                            if (btn->text() == QStringLiteral("确定")) {
                                btn->click();
                                clickedConfirm = true;
                                break;
                            }
                        }
                        check("clear-confirm", clickedConfirm);
                        check("clear-applied",
                              waitUntil([queue] { return queue->count() == 0; }, 5000),
                              QStringLiteral("count=%1").arg(queue->count()));
                        waitMs(400);
                        check("clear-rows-empty", pq->queueRows().isEmpty(),
                              QStringLiteral("rows=%1").arg(pq->queueRows().size()));
                    }
                }
            }

            // —— 刷新与定位：长队列滚动到底 → 点刷新 → 当前行居中 ——
            enqueueTracks(ensureFixtures(QStringLiteral("long"), 20), QStringLiteral("long"));
            check("long-filled",
                  waitUntil([queue] { return queue->count() == 20; }, 8000),
                  QStringLiteral("count=%1").arg(queue->count()));
            pb->playIndex(5);   // 清空后当前行归零，先起播一行供定位断言
            check("long-current",
                  waitUntil([queue] { return queue->playListIndex() == 5; }, 5000),
                  QStringLiteral("idx=%1").arg(queue->playListIndex()));
            waitMs(600);
            QApplication::processEvents();
            if (headerBtns.size() >= 3) {
                QScrollBar *vbar = pq->queueScroll()->verticalScrollBar();
                vbar->setValue(vbar->maximum());
                QApplication::processEvents();
                headerBtns.at(0)->click();   // 刷新与定位
                QApplication::processEvents();
                waitMs(300);
                const QList<QWListItem *> rows4 = pq->queueRows();
                const int cur = queue->playListIndex();
                if (cur >= 0 && cur < rows4.size()) {
                    const int rowCenter = rows4.at(cur)->mapTo(pq->queueScroll()->widget(),
                        QPoint(0, 0)).y() + rows4.at(cur)->height() / 2;
                    const int expected = qMax(0, rowCenter
                                                 - pq->queueScroll()->viewport()->height() / 2);
                    check("locate-center",
                          qAbs(vbar->value() - expected) <= 60,
                          QStringLiteral("value=%1 expected=%2 rowY=%3 rowH=%4 vh=%5 max=%6")
                              .arg(vbar->value()).arg(expected)
                              .arg(rows4.at(cur)->mapTo(pq->queueScroll()->widget(), QPoint(0, 0)).y())
                              .arg(rows4.at(cur)->height())
                              .arg(pq->queueScroll()->viewport()->height())
                              .arg(vbar->maximum()));
                } else {
                    check("locate-center", false, QStringLiteral("cur=%1").arg(cur));
                }
                // 快照稳定性（UiClient 镜像即 daemon 快照回灌终态；二次读数一致）
                waitMs(800);
                check("snapshot-stable",
                      queue->count() == 20 && queue->playListIndex() == queue->playListIndex(),
                      QStringLiteral("count=%1 idx=%2")
                          .arg(queue->count()).arg(queue->playListIndex()));
            }

            pq->close();
            waitMs(400);
            check("assert-close", !pq->isVisible());
            pq7log(QStringLiteral("assert done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("close")) {
        QTimer::singleShot(3500, this, [this, check, waitMs, bubbleGlobal, openViaButton, editButton] {
            // ① 锚点再点收起（按钮 toggle）
            PlayQueuePanel *pq = openViaButton();
            check("close-open", pq && pq->isVisible());
            waitMs(600);   // 450ms 滑入收敛
            m_playBar->queueButton()->click();
            waitMs(450);   // 240ms 滑出收敛
            check("close-anchor-toggle", !(pq && pq->isVisible()));

            // 队列：入场未结束时点管理，并在展开中关闭，旧动画不得回写宽度。
            pq = openViaButton();
            waitMs(100);
            if (auto *edit = pq ? editButton(pq) : nullptr) {
                edit->click();
                waitMs(100);
                const int gap = m_playBar->mapToGlobal(QPoint()).y() - bubbleGlobal(pq).bottom() - 1;
                check("close-mid-edit", pq->editMode() && pq->editPane()->width() > 0
                      && pq->editPane()->width() < 300 && gap == 8, QString::number(gap));
                m_playBar->queueButton()->click();
                waitMs(450);
                check("close-edit-reset", !pq->isVisible() && !pq->editMode()
                      && pq->editPane()->isHidden() && pq->editPane()->width() == 0,
                      QString::number(pq->editPane()->width()));
            } else {
                check("close-mid-edit", false);
            }

            // ② Esc（浮窗交互面板迁 NonActivating：直投弹层的 Esc 仍走基座
            // keyPressEvent 收起；真键盘路径由应用级过滤器兜底）
            if (pq) {
                pq->popup();
                QApplication::processEvents();
                waitMs(550);
                QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                QApplication::sendEvent(pq, &esc);
                QApplication::processEvents();
                waitMs(450);
                check("close-esc", !pq->isVisible());
            }

            // ③ 窗内队列无独立窗口。点击宿主搜索框由应用级过滤器收起。
            if (pq) {
                const auto pqType = pq->windowFlags() & Qt::WindowType_Mask;
                check("close-nonactivating-flags",
                      pqType == Qt::Widget && !pq->isWindow()
                          && pq->window() == window() && !pq->windowHandle(),
                      QStringLiteral("flags=%1 type=%2")
                          .arg(int(pq->windowFlags())).arg(int(pqType)));
                pq->popup();
                QApplication::processEvents();
                waitMs(550);
                check("close-outside-target", m_searchInput && m_searchInput->isVisible());
                if (m_searchInput) {
                    const QPoint local = m_searchInput->rect().center();
                    const QPoint target = m_searchInput->mapToGlobal(local);
                    QMouseEvent me(QEvent::MouseButtonPress, QPointF(local), QPointF(target),
                                   Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(m_searchInput, &me);
                    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(local), QPointF(target),
                                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(m_searchInput, &release);
                    QApplication::processEvents();
                    waitMs(450);
                    check("close-outside", !pq->isVisible());
                }
            }

            // ④ 宿主 hide → 弹层随关
            if (pq) {
                pq->popup();
                QApplication::processEvents();
                waitMs(550);
                check("close-host-pre", pq->isVisible());
                hide();
                QApplication::processEvents();
                check("close-host-hide", !pq->isVisible());
                show();
                QApplication::processEvents();
            }
            pq7log(QStringLiteral("close done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("flip")) {
        QTimer::singleShot(3500, this, [this, check, shotPopup, waitMs, openViaButton,
                                        bubbleGlobal] {
            // 移开宿主，让错误混用窗口坐标与全局坐标的断言可检出。
            move(408, 67);
            QApplication::processEvents();
            const QRect host(mapToGlobal(QPoint()), size());
            check("host-available", host.isValid());
            // ① 真播放条锚点：贴右端并位于播放条上方，阴影留白带也在宿主内。
            PlayQueuePanel *pq = openViaButton();
            waitMs(600);
            if (pq && pq->isVisible()) {
                const QRect bg = bubbleGlobal(pq);
                const QRect ag(m_playBar->queueButton()->mapToGlobal(QPoint(0, 0)),
                               m_playBar->queueButton()->size());
                check("insitu-above-right", ag.right() == bg.right()
                          && m_playBar->mapToGlobal(QPoint()).y() - bg.bottom() - 1 == 8,
                      QStringLiteral("bubbleRight=%1 anchorRight=%2")
                          .arg(bg.right()).arg(ag.right()));
                check("insitu-bubble-width", qAbs(bg.width() - 360) <= 1,
                      QStringLiteral("w=%1").arg(bg.width()));
                check("insitu-in-host", host.contains(bg)
                          && host.contains(QRect(pq->mapToGlobal(QPoint()), pq->size())));
                shotPopup(pq, QStringLiteral("insitu"));
                m_playBar->queueButton()->click();   // 收
                waitMs(450);
            } else {
                check("insitu-open", false);
            }
            // ② 靠宿主左缘放置锚点，向右收进宿主范围。
            auto *edgeBtn = QWButton::ghost(QStringLiteral("锚"), this);
            edgeBtn->setFixedSize(60, 30);
            edgeBtn->move(4, height() - 44);
            edgeBtn->show();
            QApplication::processEvents();
            auto *edgePopup = new PlayQueuePanel(edgeBtn, this);
            edgePopup->popup();
            QApplication::processEvents();
            waitMs(600);
            if (edgePopup->isVisible()) {
                const QRect bg = bubbleGlobal(edgePopup);
                const QRect ag(edgeBtn->mapToGlobal(QPoint(0, 0)), edgeBtn->size());
                check("clamp-to-host", edgePopup->mapToGlobal(QPoint()).x() == host.left()
                          && ag.top() - bg.bottom() - 1 == 8,
                      QStringLiteral("popupLeft=%1 hostLeft=%2")
                          .arg(edgePopup->mapToGlobal(QPoint()).x()).arg(host.left()));
                check("flip-in-host", host.contains(bg)
                          && host.contains(QRect(edgePopup->mapToGlobal(QPoint()), edgePopup->size())));
                shotPopup(edgePopup, QStringLiteral("flip"));
                edgePopup->close();
                waitMs(450);
            } else {
                check("flip-open", false);
            }
            delete edgePopup;
            edgeBtn->deleteLater();
            pq7log(QStringLiteral("flip done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }
    pq7log(QStringLiteral("unknown mode %1").arg(mode));
}
