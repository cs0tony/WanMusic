// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "cpp/QueueModel.h"
#include "cpp/audio/AudioEngine.h"
#include "cpp/playback/Playback.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWListItem.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWMenu.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/local/LocalLibraryPages.h"
#include "widgets/local/TrackViews.h"
#include "widgets/pages/settings/SettingsPage.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/PlayQueuePanel.h"
#include "widgets/shell/PlayerOptionsPopup.h"
#include "widgets/shell/ShellWindow.h"

// ─────────────────────────── 侧栏：overlay 滚动条 ───────────────────────────

void sb8log(const QString &what) { qInfo().noquote() << "[sb8]" << what; }

#include "../Sb49.inc"
#include "../Scroll112.inc"

void ShellWindow::runSb8Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_SB8_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-sb8-rig/shots"));
    QDir().mkpath(dir);
    sb8log(QStringLiteral("driver start %1 -> %2").arg(mode, dir));

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        sb8log(QStringLiteral("CHECK %1 = %2%3")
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
    const auto sendClick = [](QWidget *w, const QPointF &pos) {
        QMouseEvent press(QEvent::MouseButtonPress, pos, w->mapToGlobal(pos.toPoint()),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(w, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, pos, w->mapToGlobal(pos.toPoint()),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w, &release);
        QApplication::processEvents();
    };
    // 队列夹具：60s tone 复制 n 份（enqueue 按路径去重必须异路径；真实链）
    const auto ensureFixtures = [check](const QString &tag, int n) {
        QStringList paths;
        const QString src = qEnvironmentVariable("WANMUSIC_SB8_FIXTURE",
            qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE",
                QStringLiteral("/Users/Shared/wanmusic-b6d-fixture/b6d-tone-60s.wav")));
        const QDir out(QDir::tempPath() + QStringLiteral("/wanmusic-sb8-rig"));
        out.mkpath(QStringLiteral("."));
        for (int i = 0; i < n; ++i) {
            const QString dst = out.filePath(QStringLiteral("sb8-%1-%2.wav").arg(tag).arg(i));
            if (!QFileInfo::exists(dst))
                QFile::copy(src, dst);
            paths << dst;
        }
        check(QStringLiteral("fixture-%1").arg(tag), QFileInfo::exists(src),
              QStringLiteral("src=%1 n=%2").arg(src).arg(n));
        return paths;
    };
    const auto fixtureDir = [] {
        const QDir out(QDir::tempPath() + QStringLiteral("/wanmusic-sb8-rig"));
        out.mkpath(QStringLiteral("."));
        return out.absolutePath();
    };
    const auto enqueueTracks = [check](const QStringList &paths, const QString &tag) {
        Playback *pb = Playback::create(nullptr, nullptr);
        for (int i = 0; i < paths.size(); ++i) {
            const bool ok = pb->enqueue(QStringLiteral("sb8-%1-%2").arg(tag).arg(i),
                                        paths.at(i),
                                        i % 2 == 0 ? QStringLiteral("歌手A") : QString(),
                                        -1);
            if (!ok)
                check(QStringLiteral("enqueue-%1-%2").arg(tag).arg(i), false,
                      QStringLiteral("dup-or-empty"));
        }
    };
    // 滚动面 attach 覆盖扫描：给定根（主窗/弹层）下所有 QAbstractScrollArea
    // 必须已挂 overlay（全量枚举实证——漏迁即 FAIL）
    const auto coverageScan = [check](const QList<const QObject *> &roots, const QString &tag) {
        int total = 0;
        QStringList missed;
        for (const QObject *root : roots) {
            if (!root)
                continue;
            const QList<QAbstractScrollArea *> areas =
                root->findChildren<QAbstractScrollArea *>();
            for (QAbstractScrollArea *a : areas) {
                if (!a->viewport())
                    continue;
                // QComboBoxListView = Qt 私有 QComboBox 内部容器（每个 combo
                // 自带一个、永不显示；QWComboBox 弹层走 QWMenu 不用它）——
                // 非业务滚动面，排除
                if (QLatin1String(a->metaObject()->className())
                    == QLatin1String("QComboBoxListView"))
                    continue;
                ++total;
                if (!QWOverlayScrollBar::isAttached(a))
                    missed << QStringLiteral("%1@%2")
                                  .arg(a->metaObject()->className(),
                                       a->objectName().isEmpty()
                                           ? QStringLiteral("?")
                                           : a->objectName());
            }
        }
        check(tag, missed.isEmpty(),
              QStringLiteral("areas=%1 missed=%2")
                  .arg(total).arg(missed.join(QLatin1Char(','))));
        sb8log(QStringLiteral("[%1] scroll areas=%2").arg(tag).arg(total));
    };
    // 可见 QScrollArea 收集（设置页分区堆叠：只探当前可见分区）
    const auto visibleScrolls = [](const QObject *root) {
        QList<QScrollArea *> out;
        if (!root)
            return out;
        const QList<QScrollArea *> all = root->findChildren<QScrollArea *>();
        for (QScrollArea *sa : all)
            if (sa->isVisible() && sa->widget() && sa->widget()->layout())
                out << sa;
        return out;
    };
    // 恒定间距断言探针：垫片造溢出（滚动条可见态）前后，viewport 宽 / 内容宽 /
    // 内容首列左缘全局 x 必须逐像素一致；原生条恒隐；overlay 活动即显
    const auto squeezeProbe = [this, check](QScrollArea *scroll, const QString &tag) {
        if (!scroll || !scroll->widget())
            return;
        QWOverlayScrollBar *ov = QWOverlayScrollBar::attachedBar(scroll);
        check(tag + "-attached", ov != nullptr);
        if (!ov)
            return;
        QWidget *content = scroll->widget();
        QBoxLayout *lay = qobject_cast<QBoxLayout *>(content->layout());
        if (!lay)
            return;
        auto *bar = scroll->verticalScrollBar();
        const int vpA = scroll->viewport()->width();
        const int cwA = content->width();
        const int cxA = content->mapToGlobal(QPoint(0, 0)).x();
        const int valA = bar->value();
        // 垫片 1200px 插到内容布局首（仅下移行，不改任何 x/宽度——两态差异
        // 有且只有「滚动条出现」，被断言的不变量因此成立/失败都归因干净）
        auto *spacer = new QWidget(content);
        spacer->setFixedHeight(1200);
        spacer->setStyleSheet(QStringLiteral("background: transparent;"));
        lay->insertWidget(0, spacer);
        content->adjustSize();
        QApplication::processEvents();
        check(tag + "-overflow", bar->maximum() > 0,
              QStringLiteral("max=%1").arg(bar->maximum()));
        bar->setValue(0);   // 先归零：保证 setValue(1) 必发 valueChanged → wake
        QApplication::processEvents();
        bar->setValue(1);   // 滚动活动 → overlay 浮现
        QApplication::processEvents();
        const int vpB = scroll->viewport()->width();
        const int cwB = content->width();
        const int cxB = content->mapToGlobal(QPoint(0, 0)).x();
        check(tag + "-viewport-const", vpA == vpB,
              QStringLiteral("A=%1 B=%2").arg(vpA).arg(vpB));
        check(tag + "-content-width-const", cwA == cwB,
              QStringLiteral("A=%1 B=%2").arg(cwA).arg(cwB));
        check(tag + "-first-col-x-const", cxA == cxB,
              QStringLiteral("A=%1 B=%2").arg(cxA).arg(cxB));
        check(tag + "-native-hidden", !bar->isVisible(),
              QStringLiteral("visible=%1").arg(bar->isVisible()));
        check(tag + "-overlay-shown", ov->isVisible()
                  && ov->overlayOpacity() >= 1.0,
              QStringLiteral("visible=%1 op=%2")
                  .arg(ov->isVisible()).arg(ov->overlayOpacity()));
        // overlay 必须是 viewport 最顶层 child（浮在内容之上 = overlay 语义）
        check(tag + "-overlay-topmost",
              ov->parentWidget() == scroll->viewport()
                  && scroll->viewport()->children().constLast() == ov);
        sb8log(QStringLiteral("[%1] viewport=%2 content=%3 firstColX=%4 nativeMax=%5")
                   .arg(tag).arg(vpB).arg(cwB).arg(cxB).arg(bar->maximum()));
        lay->removeWidget(spacer);
        spacer->deleteLater();
        content->adjustSize();
        QApplication::processEvents();
        bar->setValue(valA);
        QApplication::processEvents();
    };
    // 主窗实拍
    const auto shot = [this, check, dir](const QString &name) {
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        const bool saved = grab().save(path);
        check(name + QStringLiteral("-grab"), saved, path);
    };
    // 弹层窗实拍（登录窗口/播放器选项/播放队列同口径 grab）
    const auto shotPopup = [check, dir](QWidget *popup, const QString &tag) {
        const QString path = dir + QStringLiteral("/sb8-%1.png").arg(tag);
        const bool saved = popup && popup->grab().save(path);
        check(tag + QStringLiteral("-grab"), saved, path);
    };

    if (mode == QLatin1String("scroll112")) {
        QTimer::singleShot(1500, this, [this, check, waitMs] {
            runScroll112Checks(this, check, waitMs);
            QApplication::quit();
        });
        return;
    }

    if (mode == QLatin1String("sidebar")) {
        QTimer::singleShot(2000, this, [this, dir, check, waitMs] {
            runSb49Checks(m_navList, dir, check, waitMs);
            QApplication::quit();
        });
        return;
    }

    if (mode == QLatin1String("assert")) {
        QTimer::singleShot(3500, this, [this, check, waitMs, waitUntil, coverageScan,
                                        visibleScrolls, squeezeProbe, ensureFixtures,
                                        fixtureDir, enqueueTracks] {
            resize(1140, 900);
            waitMs(400);
            coverageScan({this}, QStringLiteral("coverage-shell"));

            // ① 设置页（makeScroll 六分区之一：通用）
            openSettingsView(0);
            waitMs(500);
            for (QScrollArea *sa : visibleScrolls(m_settings))
                squeezeProbe(sa, QStringLiteral("settings"));

            // ② 插件中心（已安装/社区两滚动体所在分区）
            openSettingsView(5);
            waitMs(500);
            for (QScrollArea *sa : visibleScrolls(m_settings))
                squeezeProbe(sa, QStringLiteral("plugins"));

            // ③ 本地歌曲列表（QWListView 系；真实扫描链造溢出：空库 A 态 →
            //    登记夹具目录扫描出 ≥12 行 B 态）
            Playback *pb = Playback::create(nullptr, nullptr);
            ensureFixtures(QStringLiteral("scan"), 26);
            closeSettingsView();   // 设置视图（rootStack）→ 主视图（歌曲页在主视图）
            switchPage(PageLocalSongs);
            m_localContainer->showView(1);
            waitMs(400);
            QWListView *songsView = nullptr;
            for (TrackTableWidget *tt : m_localContainer->findChildren<TrackTableWidget *>())
                if (tt->isVisible() && tt->view()) {
                    songsView = tt->view();
                    break;
                }
            check(QStringLiteral("songs-view"), songsView != nullptr);
            if (songsView) {
                QScrollBar *bar = songsView->verticalScrollBar();
                const int vpA = songsView->viewport()->width();
                const int vxA = songsView->mapToGlobal(QPoint(0, 0)).x();
                check(QStringLiteral("songs-attached"),
                      QWOverlayScrollBar::isAttached(songsView));
                check(QStringLiteral("songs-native-hidden"), !bar->isVisible());
                m_localContainer->registerFolders({fixtureDir()});
                check(QStringLiteral("songs-scanned"),
                      waitUntil([this] { return !m_localContainer->isScanning(); }, 20000));
                check(QStringLiteral("songs-rows"),
                      waitUntil([songsView] {
                          return songsView->model()
                              && songsView->model()->rowCount() >= 12;
                      }, 8000),
                      QStringLiteral("rows=%1")
                          .arg(songsView->model() ? songsView->model()->rowCount() : 0));
                QApplication::processEvents();
                bar->setValue(0);
                QApplication::processEvents();
                bar->setValue(1);
                QApplication::processEvents();
                const int vpB = songsView->viewport()->width();
                const int vxB = songsView->mapToGlobal(QPoint(0, 0)).x();
                check(QStringLiteral("songs-viewport-const"), vpA == vpB,
                      QStringLiteral("A=%1 B=%2").arg(vpA).arg(vpB));
                check(QStringLiteral("songs-view-x-const"), vxA == vxB,
                      QStringLiteral("A=%1 B=%2").arg(vxA).arg(vxB));
                // 首行首列左缘证据（visualRect 全局 x；行 x 相对 viewport 的
                // 偏移由 delegate 决定，恒定间距由 viewport 宽/位置不变保证）
                if (songsView->model() && songsView->model()->rowCount() > 0) {
                    const int rxB = songsView
                        ->visualRect(songsView->model()->index(0, 0))
                        .translated(songsView->viewport()->mapToGlobal(QPoint(0, 0)))
                        .x();
                    sb8log(QStringLiteral("[songs] row0 global x=%1 viewport x=%2")
                               .arg(rxB).arg(vxB));
                }
                QWOverlayScrollBar *ov = QWOverlayScrollBar::attachedBar(songsView);
                check(QStringLiteral("songs-overlay-shown"),
                      ov && ov->isVisible() && ov->overlayOpacity() >= 1.0,
                      QStringLiteral("op=%1").arg(ov ? ov->overlayOpacity() : -1));
            }

            // ④ 播放队列面板（播放队列面板：真实队列链造溢出 + 垫片两态）
            const QStringList paths = ensureFixtures(QStringLiteral("queue"), 24);
            enqueueTracks(paths, QStringLiteral("queue"));
            check(QStringLiteral("queue-filled"),
                  waitUntil([pb] { return pb->queue()->count() >= 24; }, 8000),
                  QStringLiteral("count=%1").arg(pb->queue()->count()));
            PlayQueuePanel *pq = nullptr;
            if (m_playBar && m_playBar->queueButton()) {
                m_playBar->queueButton()->click();
                QApplication::processEvents();
                pq = m_playBar->queuePanel();
            }
            check(QStringLiteral("queue-open"), pq != nullptr);
            if (pq) {
                waitMs(700);
                coverageScan({this, pq}, QStringLiteral("coverage-queue"));
                squeezeProbe(pq->queueScroll(), QStringLiteral("queue"));
                pq->close();
                waitMs(400);
            }

            // ⑤ 播放器选项弹层（播放器选项三页滚动体第一页；页宽钉 600 两态恒定）
            PlayerOptionsPopup *po = nullptr;
            if (m_playBar && m_playBar->optionsButton()) {
                m_playBar->optionsButton()->click();
                QApplication::processEvents();
                po = m_playBar->optionsPopup();
            }
            check(QStringLiteral("options-open"), po != nullptr);
            if (po) {
                waitMs(600);
                coverageScan({this, po}, QStringLiteral("coverage-options"));
                QScrollArea *poScroll = po->pageScroll(0);
                check(QStringLiteral("options-page-scroll"), poScroll != nullptr);
                if (poScroll) {
                    // 页 1 行数在 900 高窗口可能已溢出：先回顶记录 A 态
                    // （溢出与否不影响断言——垫片前后差异只有条的出现）
                    squeezeProbe(poScroll, QStringLiteral("options"));
                }
                po->close();
                waitMs(300);
            }

            sb8log(QStringLiteral("assert done"));
            QTimer::singleShot(400, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("timing")) {
        QTimer::singleShot(3500, this, [this, check, waitMs, waitUntil,
                                        ensureFixtures, fixtureDir] {
            // 本地歌曲表当宿主（真实数据链造溢出；时序断言与业务内容无关，
            // 设置页滚动体亦可——歌曲表行数多、range 稳定）
            ensureFixtures(QStringLiteral("scan2"), 26);
            closeSettingsView();
            switchPage(PageLocalSongs);
            m_localContainer->showView(1);
            waitMs(400);
            m_localContainer->registerFolders({fixtureDir()});
            waitUntil([this] { return !m_localContainer->isScanning(); }, 20000);
            waitMs(300);
            QWListView *songsView = nullptr;
            for (TrackTableWidget *tt : m_localContainer->findChildren<TrackTableWidget *>())
                if (tt->isVisible() && tt->view()) {
                    songsView = tt->view();
                    break;
                }
            check(QStringLiteral("timing-host"), songsView != nullptr);
            if (!songsView)
                return QApplication::quit();
            QScrollBar *bar = songsView->verticalScrollBar();
            QWOverlayScrollBar *ov = QWOverlayScrollBar::attachedBar(songsView);
            check(QStringLiteral("timing-attached"), ov != nullptr);
            if (!ov)
                return QApplication::quit();
            // 导航视口留白也属于滚动区，模拟 Qt 先发往祖先外框的 Enter/Leave。
            QWidget *vp = songsView;
            QEvent leave(QEvent::Leave);
            QApplication::sendEvent(vp, &leave);
            // 侧栏：无指针驻留时仍按滚动活动计时。
            // 初始静止：等可能的初始化期瞬时活动收敛完（扫描/布局期最多一次
            // wake → 650ms 内走完整淡出链）再断言
            waitUntil([ov] { return ov->overlayOpacity() <= 0.001; }, 2500);
            QApplication::processEvents();
            check(QStringLiteral("timing-initial-idle"),
                  ov->overlayOpacity() <= 0.001 && !ov->isVisible(),
                  QStringLiteral("op=%1 visible=%2")
                      .arg(ov->overlayOpacity()).arg(ov->isVisible()));

            // —— 浮现即时满显——
            bar->setValue(1);
            QApplication::processEvents();
            check(QStringLiteral("timing-wake-instant"),
                  ov->overlayOpacity() == 1.0 && ov->isVisible(),
                  QStringLiteral("op=%1").arg(ov->overlayOpacity()));
            // —— 450ms 静止窗内保持满显 ——
            waitMs(280);
            check(QStringLiteral("timing-hold-280ms"),
                  ov->overlayOpacity() == 1.0);
            waitMs(260);
            // t0≈540ms：取 450+200ms 淡出段中部，避开首帧调度边界。
            check(QStringLiteral("timing-fade-in-progress"),
                  ov->overlayOpacity() > 0.0 && ov->overlayOpacity() < 1.0,
                  QStringLiteral("op=%1").arg(ov->overlayOpacity()));
            // —— 淡出中活动复活：立即回满显 ——
            bar->setValue(2);
            QApplication::processEvents();
            check(QStringLiteral("timing-revive-instant"),
                  ov->overlayOpacity() == 1.0,
                  QStringLiteral("op=%1").arg(ov->overlayOpacity()));
            // —— 淡出完成（450+200=650ms；+150ms 余量）——
            waitMs(QWOverlayScrollBar::kFadeDelayMs + QWOverlayScrollBar::kFadeMs + 150);
            check(QStringLiteral("timing-fade-complete"),
                  ov->overlayOpacity() <= 0.001 && !ov->isVisible(),
                  QStringLiteral("op=%1").arg(ov->overlayOpacity()));

            // 侧栏：从内容中央进入即可显条，停留超出完整淡出窗仍须满显。
            const QPoint pos = vp->rect().center();
            QEnterEvent enter(pos, vp->mapTo(window(), pos), vp->mapToGlobal(pos));
            QApplication::sendEvent(vp, &enter);
            QApplication::processEvents();
            check(QStringLiteral("timing-hover-wake"),
                  ov->overlayOpacity() == 1.0 && ov->isVisible());
            waitMs(QWOverlayScrollBar::kFadeDelayMs + QWOverlayScrollBar::kFadeMs + 150);
            check(QStringLiteral("timing-hover-holds"),
                  ov->overlayOpacity() == 1.0,
                  QStringLiteral("op=%1").arg(ov->overlayOpacity()));
            QApplication::sendEvent(vp, &leave);
            QApplication::processEvents();
            waitMs(QWOverlayScrollBar::kFadeDelayMs + QWOverlayScrollBar::kFadeMs + 150);
            check(QStringLiteral("timing-after-leave-fade"),
                  ov->overlayOpacity() <= 0.001,
                  QStringLiteral("op=%1").arg(ov->overlayOpacity()));

            // —— 按下保活：按住 thumb 静止超淡出窗仍满显 ——
            // （setValue 取异值保证必发 valueChanged → wake）
            bar->setValue(qMax(0, bar->maximum() / 2));
            QApplication::processEvents();
            const QRect tr = ov->thumbRect();
            QMouseEvent press(QEvent::MouseButtonPress,
                              QPointF(tr.center()),
                              ov->mapToGlobal(tr.center()), Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(ov, &press);
            QApplication::processEvents();
            waitMs(QWOverlayScrollBar::kFadeDelayMs + 120);
            check(QStringLiteral("timing-press-holds"),
                  ov->overlayOpacity() == 1.0,
                  QStringLiteral("op=%1").arg(ov->overlayOpacity()));
            QMouseEvent release(QEvent::MouseButtonRelease,
                                QPointF(tr.center()),
                                ov->mapToGlobal(tr.center()), Qt::LeftButton,
                                Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(ov, &release);
            QApplication::processEvents();
            waitMs(QWOverlayScrollBar::kFadeDelayMs + QWOverlayScrollBar::kFadeMs + 150);
            check(QStringLiteral("timing-after-release-fade"),
                  ov->overlayOpacity() <= 0.001);

            sb8log(QStringLiteral("timing done"));
            QTimer::singleShot(400, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("drag")) {
        QTimer::singleShot(3500, this, [this, check, waitMs, waitUntil, ensureFixtures,
                                        enqueueTracks] {
            Playback *pb = Playback::create(nullptr, nullptr);
            enqueueTracks(ensureFixtures(QStringLiteral("drag"), 24), QStringLiteral("drag"));
            check(QStringLiteral("drag-queue-filled"),
                  waitUntil([pb] { return pb->queue()->count() >= 24; }, 8000));
            PlayQueuePanel *pq = nullptr;
            if (m_playBar && m_playBar->queueButton()) {
                m_playBar->queueButton()->click();
                QApplication::processEvents();
                pq = m_playBar->queuePanel();
            }
            check(QStringLiteral("drag-open"), pq != nullptr);
            if (!pq)
                return;
            waitMs(700);
            QScrollArea *qs = pq->queueScroll();
            QScrollBar *bar = qs->verticalScrollBar();
            QWOverlayScrollBar *ov = QWOverlayScrollBar::attachedBar(qs);
            check(QStringLiteral("drag-attached"), ov != nullptr);
            if (!ov)
                return;
            check(QStringLiteral("drag-overflow"), bar->maximum() > 0,
                  QStringLiteral("max=%1").arg(bar->maximum()));
            // 独立复算 thumb 几何（对照组件实现，公式不共享 = 真校验）
            const auto thumbMath = [ov, bar]() -> QPair<int, int> {
                const int trackLen = ov->height() - 4;
                const int total = bar->maximum() - bar->minimum() + bar->pageStep();
                const int len = qBound(30,
                                       int(qint64(trackLen) * bar->pageStep() / total),
                                       trackLen);
                const int maxPos = qMax(0, trackLen - len);
                const int span = bar->maximum() - bar->minimum();
                const int pos = span > 0
                    ? qBound(0, int(qint64(maxPos) * (bar->value() - bar->minimum()) / span),
                             maxPos) : 0;
                return { pos, len };
            };

            // —— thumb 拖拽：+80px → value 按几何映射精确换算、thumb 1:1 跟手 ——
            // （先取异值再回零：两步都必发 valueChanged → wake 浮现）
            bar->setValue(qMax(1, bar->maximum() / 2));
            QApplication::processEvents();
            bar->setValue(0);
            QApplication::processEvents();
            check(QStringLiteral("drag-shown"),
                  ov->isVisible() && ov->overlayOpacity() == 1.0,
                  QStringLiteral("visible=%1 op=%2")
                      .arg(ov->isVisible()).arg(ov->overlayOpacity()));
            const int vpW0 = qs->viewport()->width();
            const QRect t0 = ov->thumbRect();
            check(QStringLiteral("drag-thumb-width"), t0.width() == 6,
                  QStringLiteral("w=%1").arg(t0.width()));
            const auto [expPos0, expLen0] = thumbMath();
            check(QStringLiteral("drag-thumb-geometry"),
                  qAbs(t0.top() - 2 - expPos0) <= 1 && t0.height() == expLen0,
                  QStringLiteral("top=%1 exp=%2 len=%3 expLen=%4")
                      .arg(t0.top() - 2).arg(expPos0).arg(t0.height()).arg(expLen0));
            const QPoint grabPt(t0.center().x(), t0.top() + 3);
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(grabPt),
                              ov->mapToGlobal(grabPt), Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(ov, &press);
            QApplication::processEvents();
            check(QStringLiteral("drag-press-no-jump"),
                  ov->thumbRect().top() == t0.top());
            const int v0 = bar->value();
            // 首行全局 y 基线（拖前）：联动断言用
            QWidget *rowsHost = qs->widget();
            const auto rows = rowsHost->findChildren<QWListItem *>();
            const int rowY0 = rows.isEmpty()
                ? 0 : rows.first()->mapToGlobal(QPoint(0, 0)).y();
            QPoint movePt = grabPt + QPoint(0, 80);
            QMouseEvent move(QEvent::MouseMove, QPointF(movePt),
                             ov->mapToGlobal(movePt), Qt::NoButton,
                             Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(ov, &move);
            QApplication::processEvents();
            const int span = bar->maximum() - bar->minimum();
            const int maxPos = qMax(1, ov->height() - 4 - t0.height());
            const int expectedV = v0 + qRound(qreal(span) * 80 / maxPos);
            check(QStringLiteral("drag-value-map"),
                  qAbs(bar->value() - expectedV) <= 1,
                  QStringLiteral("v=%1 expected=%2").arg(bar->value()).arg(expectedV));
            check(QStringLiteral("drag-thumb-follows"),
                  qAbs(ov->thumbRect().top() - (t0.top() + 80)) <= 2,
                  QStringLiteral("top=%1 expected=%2")
                      .arg(ov->thumbRect().top()).arg(t0.top() + 80));
            check(QStringLiteral("drag-native-hidden"), !bar->isVisible());
            check(QStringLiteral("drag-viewport-const"),
                  qs->viewport()->width() == vpW0);
            // 拖拽后内容首行联动：行全局 y 位移 == -value 位移（内容被滚上）
            if (!rows.isEmpty()) {
                const int dy = rows.first()->mapToGlobal(QPoint(0, 0)).y() - rowY0;
                const int dv = bar->value() - v0;
                check(QStringLiteral("drag-first-row-follows"),
                      qAbs(dy + dv) <= 1,
                      QStringLiteral("dy=%1 dv=%2").arg(dy).arg(dv));
            }
            QMouseEvent release(QEvent::MouseButtonRelease, QPointF(movePt),
                                ov->mapToGlobal(movePt), Qt::LeftButton,
                                Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(ov, &release);
            QApplication::processEvents();

            // —— 点轨道跳位：thumb 中心吸附点击点（Qt Quick 缺省语义）——
            bar->setValue(0);
            QApplication::processEvents();
            const int trackClickY = ov->height() - 6;
            const QRect t1 = ov->thumbRect();
            const int expPos1 = qMin(trackClickY - 2 - t1.height() / 2,
                                     ov->height() - 4 - t1.height());
            const int expV1 = bar->minimum()
                + qRound(qreal(span) * qMax(0, expPos1)
                         / qMax(1, ov->height() - 4 - t1.height()));
            QMouseEvent press2(QEvent::MouseButtonPress,
                               QPointF(QPoint(t1.center().x(), trackClickY)),
                               ov->mapToGlobal(QPoint(t1.center().x(), trackClickY)),
                               Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(ov, &press2);
            QApplication::processEvents();
            check(QStringLiteral("jump-value-map"),
                  qAbs(bar->value() - expV1) <= 1,
                  QStringLiteral("v=%1 expected=%2").arg(bar->value()).arg(expV1));
            QMouseEvent release2(QEvent::MouseButtonRelease,
                                 QPointF(QPoint(t1.center().x(), trackClickY)),
                                 ov->mapToGlobal(QPoint(t1.center().x(), trackClickY)),
                                 Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(ov, &release2);
            QApplication::processEvents();

            sb8log(QStringLiteral("drag done value=%1 max=%2 thumbTop=%3")
                       .arg(bar->value()).arg(bar->maximum()).arg(ov->thumbRect().top()));
            pq->close();
            waitMs(300);
            QTimer::singleShot(400, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("shots")) {
        QTimer::singleShot(3500, this, [this, shot, shotPopup, waitMs, waitUntil,
                                        visibleScrolls, ensureFixtures, fixtureDir,
                                        enqueueTracks] {
            resize(1140, 900);
            waitMs(400);
            ensureFixtures(QStringLiteral("scan3"), 26);
            m_localContainer->registerFolders({fixtureDir()});
            waitUntil([this] { return !m_localContainer->isScanning(); }, 20000);
            enqueueTracks(ensureFixtures(QStringLiteral("queue2"), 24),
                          QStringLiteral("queue2"));
            waitUntil([pb = Playback::create(nullptr, nullptr)] {
                return pb->queue()->count() >= 24;
            }, 8000);

            // 滚动条可见态 = 活动后立刻拍（450ms 窗内）；静止态 = 淡出后拍
            const auto wakeBar = [](QAbstractScrollArea *sa) {
                if (sa && sa->verticalScrollBar()->maximum() > 0)
                    sa->verticalScrollBar()->setValue(1);
                QApplication::processEvents();
            };
            // 垫片（空库/空列表面造溢出保证条在场；拍完即撤）。追加到布局尾
            // （stretch 之后）：真实行留在视口顶部可见，仅向底部扩出溢出——
            // 截图须同时呈现「内容 + 条」，顶部插入会把行推出视口（首轮实证）
            const auto addSpacer = [](QScrollArea *sa) -> QWidget * {
                if (!sa || !sa->widget() || !sa->widget()->layout())
                    return nullptr;
                auto *sp = new QWidget(sa->widget());
                sp->setFixedHeight(1200);
                sp->setStyleSheet(QStringLiteral("background: transparent;"));
                if (auto *lay = qobject_cast<QBoxLayout *>(sa->widget()->layout()))
                    lay->insertWidget(lay->count(), sp);
                sa->widget()->adjustSize();
                QApplication::processEvents();
                return sp;
            };
            const auto dropSpacer = [](QWidget *sp) {
                if (!sp || !sp->parentWidget())
                    return;
                if (auto *lay = qobject_cast<QBoxLayout *>(sp->parentWidget()->layout()))
                    lay->removeWidget(sp);
                sp->parentWidget()->adjustSize();
                sp->deleteLater();
                QApplication::processEvents();
            };

            for (int pass = 0; pass < 2; ++pass) {
                const bool dark = pass == 0;
                QWTheme::instance()->setDark(dark);
                waitMs(500);
                const QString th = dark ? QStringLiteral("dark") : QStringLiteral("light");

                // ① 设置页（通用分区）可见/静止双态
                openSettingsView(0);
                waitMs(500);
                QWidget *settingsSpacer = nullptr;
                const QList<QScrollArea *> settingsScrolls = visibleScrolls(m_settings);
                if (!settingsScrolls.isEmpty()) {
                    settingsScrolls.first()->verticalScrollBar()->setValue(0);
                    settingsSpacer = addSpacer(settingsScrolls.first());
                }
                for (QScrollArea *sa : settingsScrolls)
                    wakeBar(sa);
                shot(QStringLiteral("sb8-settings-bar-%1").arg(th));
                dropSpacer(settingsSpacer);
                waitMs(QWOverlayScrollBar::kFadeDelayMs + QWOverlayScrollBar::kFadeMs + 200);
                shot(QStringLiteral("sb8-settings-idle-%1").arg(th));

                // ② 插件中心（空库面：垫片保证条在场）
                openSettingsView(5);
                waitMs(500);
                QWidget *pluginsSpacer = nullptr;
                const QList<QScrollArea *> pluginScrolls = visibleScrolls(m_settings);
                if (!pluginScrolls.isEmpty()) {
                    pluginScrolls.first()->verticalScrollBar()->setValue(0);
                    pluginsSpacer = addSpacer(pluginScrolls.first());
                }
                for (QScrollArea *sa : pluginScrolls)
                    wakeBar(sa);
                shot(QStringLiteral("sb8-plugins-bar-%1").arg(th));
                dropSpacer(pluginsSpacer);

                // ③ 本地歌曲列表（真实扫描行）
                closeSettingsView();
                switchPage(PageLocalSongs);
                m_localContainer->showView(1);
                waitMs(500);
                for (TrackTableWidget *tt :
                     m_localContainer->findChildren<TrackTableWidget *>())
                    if (tt->isVisible())
                        wakeBar(tt->view());
                shot(QStringLiteral("sb8-songs-bar-%1").arg(th));
                waitMs(QWOverlayScrollBar::kFadeDelayMs + QWOverlayScrollBar::kFadeMs + 200);
                shot(QStringLiteral("sb8-songs-idle-%1").arg(th));

                // ④ 播放队列面板（弹层内滚动）
                PlayQueuePanel *pq = nullptr;
                if (m_playBar && m_playBar->queueButton()) {
                    m_playBar->queueButton()->click();
                    QApplication::processEvents();
                    pq = m_playBar->queuePanel();
                }
                if (pq) {
                    waitMs(700);
                    wakeBar(pq->queueScroll());
                    shotPopup(pq, QStringLiteral("queue-bar-%1").arg(th));
                    pq->close();
                    waitMs(400);
                }

                // ⑤ 播放器选项弹层页 1（弹层内滚动；页可能不满屏 → 垫片）
                PlayerOptionsPopup *po = nullptr;
                if (m_playBar && m_playBar->optionsButton()) {
                    m_playBar->optionsButton()->click();
                    QApplication::processEvents();
                    po = m_playBar->optionsPopup();
                }
                if (po) {
                    waitMs(600);
                    QWidget *optionsSpacer = nullptr;
                    if (QScrollArea *s = po->pageScroll(0)) {
                        s->verticalScrollBar()->setValue(0);
                        optionsSpacer = addSpacer(s);
                        wakeBar(s);
                    }
                    shotPopup(po, QStringLiteral("options-bar-%1").arg(th));
                    dropSpacer(optionsSpacer);
                    po->close();
                    waitMs(400);
                }
            }
            QWTheme::instance()->setDark(true);
            sb8log(QStringLiteral("shots done"));
            QTimer::singleShot(500, this, [] { QApplication::quit(); });
        });
        return;
    }

    sb8log(QStringLiteral("unknown mode %1").arg(mode));
}
