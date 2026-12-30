// SPDX-License-Identifier: Apache-2.0

#include "tests/SourceFixture.h"
#include "ShellDriver.h"

#include "ShellWindow.h"
#include "PlayBarWidget.h"
#include "PlayerOptionsPopup.h"
#include "PlayQueuePanel.h"
#include "TitleBarWidget.h"
#include "controls/QWListItem.h"
#include "controls/QWCoverBox.h"
#include "controls/QWOverlayScrollBar.h"
#include "../pages/CloudPlaylists.h"
#include "controls/QWDialogs.h"
#include "tests/ui/shell/PopupProbe.h"
#include "tests/ui/shell/TrackMenuProbe.h"
#include "controls/QWEmptyState.h"
#include "controls/QWLists.h"
#include "webdav/WebDavStore.h"
#include "webdav/WebDavModel.h"
#include "DownloadedMusicModel.h"
#include "DownloadFiles.h"
#include "module/CoverHelper.h"
#include "LocalLyricsReader.h"
#include "LocalMedia.h"
#include <QBuffer>
#include "ipc/IpcClient.h"
#include <QBuffer>
#include <QTabBar>
#include "api/LocalMedia.h"
#include "Config.h"
#include "cpp/FolderModel.h"
#include "cpp/sources/SourceStream.h"
#include "widgets/local/LocalLibraryModel.h"
#include "widgets/local/LocalDialogs.h"
#include "../pages/SourceDownloads.h"
#include "../pages/StorageList.h"
#include <QTcpServer>
#include <QTcpSocket>
#include "controls/QWLoadingOverlay.h"
#include "../pages/AccountPage.h"
#include "../pages/LikedPage.h"
#include "../pages/MusicInfoDialog.h"
#include "../pages/SearchPage.h"
#include "../pages/settings/PluginCenterPage.h"

#include "controls/QWSliders.h"
#include "controls/QWSpinBox.h"
#include "controls/QWTheme.h"
#include "controls/QWWidgets.h"
#include "../pages/SourceHomePage.h"
#include "cpp/MediaIdentity.h"
#include "cpp/QueueModel.h"
#include "../../cpp/desktopwidgets/DesktopMiniPlayerWindow.h"
#include "../pages/BrowsePage.h"
#include "../pages/PlaylistDetailPage.h"
#include "../pages/SongListView.h"
#include "../pages/PageKit.h"
#include "api/MusicApiService.h"
#include "api/LocalFavoritesStore.h"
#include "api/OnlineListModel.h"
#include "api/SourceCatalog.h"
#include "AppFont.h"
#include "playback/Playback.h"

#include <memory>
#include <QApplication>
#include <QDir>
#include <QHBoxLayout>
#include <QFileInfo>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScrollArea>
#include <QScreen>
#include <QScrollBar>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariantMap>
#include <QCursor>
#include <QWheelEvent>
#include <QWidget>
#include <QWindow>

namespace ShellDriver {

namespace {

constexpr int kE2eTimeoutMs = 20000;
const char *kTag = "[b2e2e]";

QString rigDir() { return QStringLiteral("/Users/Shared/wanmusic-b2-rig"); }

void log(const QString &what) { qInfo().noquote() << kTag << what; }

// —— 透传调用糖：回包落日志 + 结果回调 ——
void srequest(const QString &sourceId, const QString &method, const QVariantMap &args,
              const QString &step, const std::function<void(bool, const QVariant &)> &onDone)
{
    SourceCatalog::instance()->request(
        sourceId, method, args, kE2eTimeoutMs,
        [step, onDone](const SourceCatalog::Reply &r) {
            log(QStringLiteral("%1 → %2 code=%3 msg=%4")
                    .arg(step, r.ok ? QStringLiteral("OK") : QStringLiteral("FAIL"),
                         r.code, r.message));
            onDone(r.ok, r.value);
        });
}

// 搜索第一首曲目的 id（评论/加歌的曲源）。
void searchFirstTrack(const QString &sourceId, const QString &query,
                      const std::function<void(const QString &)> &onTrack)
{
    SourceCatalog::instance()->request(
        sourceId, QStringLiteral("search"),
        {{QStringLiteral("query"), query}, {QStringLiteral("kind"), QStringLiteral("tracks")},
         {QStringLiteral("offset"), 0}},
        kE2eTimeoutMs, [onTrack, query](const SourceCatalog::Reply &r) {
            QVariantList rows = r.value.toList();
            if (rows.isEmpty())
                rows = r.value.toMap().value(QStringLiteral("tracks")).toList();
            if (!r.ok || rows.isEmpty()) {
                log(QStringLiteral("search(%1) %2")
                        .arg(query, r.ok ? QStringLiteral("EMPTY")
                                         : QStringLiteral("FAIL ") + r.code));
                onTrack(QString());
                return;
            }
            const QVariantMap track = rows.first().toMap();
            const QString id = track.value(QStringLiteral("id")).toString();
            log(QStringLiteral("search(%1) → first=%2 %3")
                    .arg(query, id, track.value(QStringLiteral("name")).toString()));
            onTrack(id);
        });
}

// 页面截图（grab 落 PNG）。
void shot(ShellWindow *shell, int pageId, const QString &name)
{
    shell->openPage(pageId);
    QTimer::singleShot(2200, shell, [shell, name] {
        // QWDialog 是窗内浮层：弹窗在场时优先抓弹窗
        QWidget *target = QWDialogHost::instance()->top();
        const QPixmap pm = (target ? target->grab() : shell->grab());
        const QString path = rigDir() + QStringLiteral("/shot-%1.png").arg(name);
        log(QStringLiteral("shot %1 → %2 (%3x%4 %5) %6")
                .arg(name, path, QString::number(pm.width()),
                     QString::number(pm.height()),
                     target ? QStringLiteral("modal") : QStringLiteral("window"),
                     pm.save(path) ? QStringLiteral("saved") : QStringLiteral("SAVE-FAIL")));
    });
}

QString targetSource()
{
    const QString overrideId = qEnvironmentVariable("WANMUSIC_SHELL_E2E_SRC");
    return overrideId.isEmpty() ? SourceCatalog::instance()->currentSourceId() : overrideId;
}

QString targetQuery()
{
    return qEnvironmentVariable("WANMUSIC_SHELL_E2E_QUERY", QStringLiteral("Fixture"));
}

// 前置声明（时间轴互相衔接）
void runCrud(ShellWindow *shell);
void runComments(ShellWindow *shell);

// ---------------------------------------------------------- 评论链（含读回校验）

void runComments(ShellWindow *shell)
{
    const QString sid = targetSource();
    searchFirstTrack(sid, targetQuery(), [shell, sid](const QString &trackId) {
        if (trackId.isEmpty()) {
            log(QStringLiteral("comments SKIPPED（无曲目）"));
            log(QStringLiteral("E2E FINISH"));
            return;
        }
        // 1. 读链路：getComments（老动作 → comments 透传映射）
        MusicApiService::instance()->getComments(trackId, 1, 30, -1);
        QTimer::singleShot(3000, shell, [shell, sid, trackId] {
            const int read = MusicApiService::instance()->comments()->rowCount();
            log(QStringLiteral("comments/1.read rows=%1 hasMore=%2")
                    .arg(read)
                    .arg(MusicApiService::instance()->commentsHasMore()));

            // 2. 发（真实写一次）
            const QString text = QStringLiteral("E2E 测试评论（自动清理）");
            srequest(sid, QStringLiteral("postComment"),
                     {{QStringLiteral("trackId"), trackId}, {QStringLiteral("text"), text}},
                     QStringLiteral("comments/2.post"),
                     [shell, sid, trackId](bool ok, const QVariant &v) {
                         if (!ok) {
                             log(QStringLiteral("comments STOP（发评失败：登录门控/链路故障）"));
                             log(QStringLiteral("E2E FINISH"));
                             return;
                         }
                         const QString commentId = v.toMap().value(QStringLiteral("id")).toString();
                         log(QStringLiteral("comments/2.post id=%1").arg(commentId));

                         // 3. 赞（UI 乐观置位的透传语义 on=true）
                         srequest(sid, QStringLiteral("likeComment"),
                                  {{QStringLiteral("trackId"), trackId},
                                   {QStringLiteral("commentId"), commentId},
                                   {QStringLiteral("on"), true}},
                                  QStringLiteral("comments/3.like"),
                                  [shell, sid, trackId, commentId](bool ok2, const QVariant &v2) {
                                      log(QStringLiteral("comments/3.like ok=%1 state=%2")
                                              .arg(ok2)
                                              .arg(v2.toMap()
                                                       .value(QStringLiteral("likedByMe"))
                                                       .toString()));

                                      // 4. 读回校验（头部=刚发的评论 + 点赞计数持久化）
                                      srequest(sid, QStringLiteral("comments"),
                                               {{QStringLiteral("trackId"), trackId},
                                                {QStringLiteral("offset"), 0}},
                                               QStringLiteral("comments/4.verify"),
                                               [shell, sid, trackId, commentId](bool,
                                                                                const QVariant &v3) {
                                                   QVariantList rows = v3.toList();
                                                   if (rows.isEmpty())
                                                       rows = v3.toMap()
                                                                  .value(QStringLiteral("comments"))
                                                                  .toList();
                                                   bool headFound = false;
                                                   int likes = -1;
                                                   if (!rows.isEmpty()) {
                                                       const QVariantMap head = rows.first().toMap();
                                                       headFound =
                                                           head.value(QStringLiteral("id"))
                                                               .toString() == commentId;
                                                       likes = head.value(QStringLiteral("likes")).toInt();
                                                   }
                                                   log(QStringLiteral("comments/4.verify head=%1 likes=%2 rows=%3")
                                                           .arg(headFound ? QStringLiteral("yes")
                                                                          : QStringLiteral("no"))
                                                           .arg(likes)
                                                           .arg(rows.size()));

                                                   // 5. 删（痕迹清理）
                                                   srequest(sid,
                                                            QStringLiteral("deleteComment"),
                                                            {{QStringLiteral("trackId"), trackId},
                                                             {QStringLiteral("commentId"), commentId}},
                                                            QStringLiteral("comments/5.delete"),
                                                            [shell, sid, trackId, commentId](
                                                                bool ok4, const QVariant &) {
                                                                // 6. 删后校验
                                                                srequest(sid,
                                                                         QStringLiteral("comments"),
                                                                         {{QStringLiteral("trackId"), trackId},
                                                                          {QStringLiteral("offset"), 0}},
                                                                         QStringLiteral(
                                                                             "comments/6.verify-clean"),
                                                                         [commentId](bool,
                                                                                     const QVariant &v5) {
                                                                             QVariantList rows = v5.toList();
                                                                             if (rows.isEmpty())
                                                                                 rows = v5.toMap()
                                                                                            .value(QStringLiteral(
                                                                                                "comments"))
                                                                                            .toList();
                                                                             bool still = false;
                                                                             for (const QVariant &e : rows)
                                                                                 if (e.toMap()
                                                                                         .value(QStringLiteral("id"))
                                                                                         .toString() == commentId)
                                                                                     still = true;
                                                                             log(QStringLiteral(
                                                                                     "comments/6.verify-clean remaining=%1")
                                                                                     .arg(still
                                                                                          ? QStringLiteral("FOUND（清理失败）")
                                                                                          : QStringLiteral("clean")));
                                                                             log(QStringLiteral("E2E FINISH"));
                                                                         });
                                                            });
                                               });
                                  });
                     });
        });
    });
}

// ---------------------------------------------------------- 云歌单 CRUD 链（含读回校验）

void crudContinue(ShellWindow *shell, const QString &sid, const QString &marker,
                  const QString &plId)
{
    if (plId.isEmpty()) {
        log(QStringLiteral("crud STOP（无歌单 id）→ 继续评论链"));
        runComments(nullptr);
        return;
    }
    searchFirstTrack(sid, targetQuery(),
                     [shell, sid, marker, plId](const QString &trackId) {
        if (trackId.isEmpty()) {
            log(QStringLiteral("crud STOP（无曲目）→ 继续评论链"));
            runComments(nullptr);
            return;
        }
        srequest(sid, QStringLiteral("addToPlaylist"),
                 {{QStringLiteral("id"), plId},
                  {QStringLiteral("trackIds"), QStringList{ trackId }}},
                 QStringLiteral("crud/2.add"),
                 [shell, sid, marker, plId, trackId](bool ok, const QVariant &) {
                     if (!ok) {
                         log(QStringLiteral("E2E FINISH"));
                         return;
                     }
                     // 2b. 读回校验（加歌持久化）
                     srequest(sid, QStringLiteral("playlist"), {{QStringLiteral("id"), plId}},
                              QStringLiteral("crud/2b.verify"),
                              [shell, sid, marker, plId, trackId](bool, const QVariant &v) {
                                  QVariantList rows = v.toList();
                                  if (rows.isEmpty())
                                      rows = v.toMap().value(QStringLiteral("tracks")).toList();
                                  bool has = false;
                                  for (const QVariant &e : rows)
                                      if (e.toMap().value(QStringLiteral("id")).toString() == trackId)
                                          has = true;
                                  log(QStringLiteral("crud/2b.verify tracks=%1 hasTrack=%2")
                                          .arg(rows.size())
                                          .arg(has ? QStringLiteral("yes") : QStringLiteral("no")));

                                  // 3. 排序（movePlaylistTrack；夹具单曲 0→0 幂等）
                                  srequest(sid, QStringLiteral("movePlaylistTrack"),
                                           {{QStringLiteral("id"), plId}, {QStringLiteral("from"), 0},
                                            {QStringLiteral("to"), 0}},
                                           QStringLiteral("crud/3.move"),
                                           [shell, sid, marker, plId](bool ok3, const QVariant &) {
                                               // 4. 改名
                                               srequest(sid, QStringLiteral("renamePlaylist"),
                                                        {{QStringLiteral("id"), plId},
                                                         {QStringLiteral("name"),
                                                          marker + QStringLiteral("-renamed")}},
                                                        QStringLiteral("crud/4.rename"),
                                                        [shell, sid, marker, plId](bool ok4,
                                                                                   const QVariant &) {
                                                            if (!ok4) {
                                                                log(QStringLiteral("E2E FINISH"));
                                                                return;
                                                            }
                                                            // 5. 删（终态清理）
                                                            srequest(sid,
                                                                     QStringLiteral("deletePlaylist"),
                                                                     {{QStringLiteral("id"), plId}},
                                                                     QStringLiteral("crud/5.delete"),
                                                                     [shell, sid, marker, plId](
                                                                         bool, const QVariant &) {
                                                                         // 6. 删后校验
                                                                         srequest(sid,
                                                                                  QStringLiteral("playlists"),
                                                                                  {},
                                                                                  QStringLiteral("crud/6.verify-clean"),
                                                                                  [marker, plId](bool,
                                                                                                 const QVariant &v6) {
                                                                                      QVariantList rows = v6.toList();
                                                                                      if (rows.isEmpty())
                                                                                          rows = v6.toMap()
                                                                                                     .value(QStringLiteral("playlists"))
                                                                                                     .toList();
                                                                                      bool still = false;
                                                                                      for (const QVariant &e : rows) {
                                                                                          const QVariantMap pl = e.toMap();
                                                                                          if (pl.value(QStringLiteral("id")).toString() == plId
                                                                                              || pl.value(QStringLiteral("name")).toString().contains(marker))
                                                                                              still = true;
                                                                                      }
                                                                                      log(QStringLiteral("crud/6.verify-clean remaining=%1")
                                                                                              .arg(still
                                                                                                   ? QStringLiteral("FOUND（清理失败）")
                                                                                                   : QStringLiteral("clean")));
                                                                                      log(QStringLiteral("crud DONE"));
                                                                                      QTimer::singleShot(
                                                                                          500, nullptr,
                                                                                          [] { runComments(nullptr); });
                                                                                  });
                                                                     });
                                                        });
                                           });
                              });
                 });
    });
}

void crudLocate(ShellWindow *shell, const QString &sid, const QString &marker,
                const QString &fallbackId)
{
    if (!fallbackId.isEmpty()) {
        crudContinue(shell, sid, marker, fallbackId);
        return;
    }
    // 插件回包没带 id → 从 playlists 里按名定位
    srequest(sid, QStringLiteral("playlists"), {}, QStringLiteral("crud/1b.locate"),
             [shell, sid, marker](bool ok, const QVariant &v) {
                 QString found;
                 QVariantList rows = v.toList();
                 if (rows.isEmpty())
                     rows = v.toMap().value(QStringLiteral("playlists")).toList();
                 for (const QVariant &e : rows) {
                     const QVariantMap pl = e.toMap();
                     if (pl.value(QStringLiteral("name")).toString() == marker) {
                         found = pl.value(QStringLiteral("id")).toString();
                         break;
                     }
                 }
                 crudContinue(shell, sid, marker, found);
             });
}

void runCrud(ShellWindow *shell)
{
    const QString sid = targetSource();
    const QString marker = QStringLiteral("E2E 云歌单");
    srequest(sid, QStringLiteral("createPlaylist"), {{QStringLiteral("name"), marker}},
             QStringLiteral("crud/1.create"),
             [shell, sid, marker](bool ok, const QVariant &v) {
                 QString plId = v.toMap().value(QStringLiteral("id")).toString();
                 if (plId.isEmpty())
                     plId = v.toString();
                 crudLocate(shell, sid, marker, plId);
             });
}

// 登录流程检查

void captureLogin(ShellWindow *shell)
{
    // 截图后取消发起登录的同一音源，避免处理中切换音源造成误取消。
    const QString source = targetSource();
    if (source.isEmpty()) {
        log(QStringLiteral("login FAIL（无可用测试音源）"));
        return;
    }
    const auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = QObject::connect(
        SourceCatalog::instance(), &SourceCatalog::signInPrompt, shell,
        [shell, conn, source](const QString &id, const QString &qr, const QString &) {
            if (id != source || qr.isEmpty())
                return;
            QObject::disconnect(*conn);
            log(QStringLiteral("login/1.signInPrompt qr-len=%1（QR 弹窗已由壳层打开）")
                    .arg(qr.length()));
            QTimer::singleShot(2500, shell, [shell, source] {
                // QWDialog 是窗内浮层：优先抓弹窗本体
                QWidget *modal = QWDialogHost::instance()->top();
                const QPixmap pm = (modal ? modal->grab() : shell->grab());
                const QString path = rigDir() + QStringLiteral("/shot-login-qr.png");
                log(QStringLiteral("login/2.shot → %1 (%2) %3")
                        .arg(path, modal ? QStringLiteral("modal") : QStringLiteral("window"),
                             pm.save(path) ? QStringLiteral("saved")
                                           : QStringLiteral("SAVE-FAIL")));
                SourceCatalog::instance()->abortSignIn(source);
                shell->closeLoginDialog();
                log(QStringLiteral("login/3.abortSignIn（无人扫码，取消）"));
                QTimer::singleShot(800, shell, [shell] { runCrud(shell); });
            });
        });
    log(QStringLiteral("login/0.signIn %1").arg(source));
    SourceCatalog::instance()->signIn(source);
}

void attach(ShellWindow *shell)
{
    log(QStringLiteral("attach; catalog rows=%1 target=%2")
            .arg(QString::number(SourceCatalog::instance()->sources().size()),
                 targetSource()));

    QTimer::singleShot(3500, shell, [shell] {
        SourceCatalog *catalog = SourceCatalog::instance();
        const QString sid = targetSource();
        log(QStringLiteral("source=%1 signedIn=%2")
                .arg(sid, catalog->isSignedIn(sid) ? QStringLiteral("yes")
                                                   : QStringLiteral("no")));

        if (qEnvironmentVariableIsSet("WANMUSIC_SHELL_E2E_SHOTS")) {
            shot(shell, 0, QStringLiteral("home"));
            QTimer::singleShot(4200, shell, [shell] { shot(shell, 3, QStringLiteral("discover")); });
            // 悬停在首个曲目行上，检查背景和操作按钮。
            QTimer::singleShot(7200, shell, [shell] {
                QCursor::setPos(shell->mapToGlobal(QPoint(700, 430)));
                QTimer::singleShot(600, shell, [shell] {
                    const QPixmap pm = shell->grab();
                    const QString path = rigDir() + QStringLiteral("/shot-discover-hover.png");
                    log(QStringLiteral("shot discover-hover → %1 %2")
                            .arg(path, pm.save(path) ? QStringLiteral("saved")
                                                     : QStringLiteral("SAVE-FAIL")));
                });
            });
            QTimer::singleShot(8400, shell, [shell] { shot(shell, 4, QStringLiteral("liked")); });
            QTimer::singleShot(12600, shell, [shell] { shot(shell, 5, QStringLiteral("account")); });
            QTimer::singleShot(16800, shell, [shell] { captureLogin(shell); });
        } else {
            // 夹具源会话：CRUD + 评论全链
            QTimer::singleShot(1000, shell, [shell] { runCrud(shell); });
        }
    });
}

} // namespace

namespace {

void b6log(const QString &what) { qInfo().noquote() << "[b6b]" << what; }

void b6shot(QWidget *w, const QString &dir, const QString &name)
{
    const QString path = dir + QStringLiteral("/%1.png").arg(name);
    if (w->grab().save(path))
        b6log(QStringLiteral("shot %1").arg(name));
    else
        b6log(QStringLiteral("shot FAILED %1").arg(path));
}

// 鼠标/滚轮事件合成（不走 QtTest，直接 QApplication::sendEvent）
void sendMouseMove(QWidget *w, const QPointF &pos)
{
    QMouseEvent me(QEvent::MouseMove, pos, w->mapToGlobal(pos.toPoint()),
                   Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(w, &me);
}

void sendMouseClick(QWidget *w, const QPointF &pos)
{
    QMouseEvent press(QEvent::MouseButtonPress, pos, w->mapToGlobal(pos.toPoint()),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(w, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, pos, w->mapToGlobal(pos.toPoint()),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(w, &release);
}

bool waitForUi(const std::function<bool()> &ready, int timeout = 7500)
{
    QEventLoop loop;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] { if (ready()) loop.quit(); });
    timer.start(30);
    QTimer::singleShot(timeout, &loop, &QEventLoop::quit);
    loop.exec();
    return ready();
}

#include "../../tests/ui/Sr50.inc"
#include "../../tests/ui/Pop58.inc"
#include "../../tests/ui/Tip68.inc"

// 仅 tests/ui/ld31.js。经真实页面、IPC 和插件回包检查标题栏，禁用真实账号。
void runLd31Checks(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[ld31] driver start" << dir;
    auto check = [](const char *name, bool ok) {
        qInfo().noquote() << "[ld31] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    auto *home = shell->findChild<SourceHomePage *>();
    auto *bar = shell->findChild<TitleBarWidget *>();
    auto *spinner = bar->findChild<QWLoadingOverlay *>();
    auto busy = [spinner] { return spinner->isVisible() && spinner->isLoading(); };
    auto idle = [spinner] { return !spinner->isLoading(); };
    auto cycle = [&] { return waitForUi(busy, 1300) && waitForUi(idle, 3000); };
    auto tip = [shell] {
        auto *child = shell->findChild<QWTip *>();
        return child && !child->isWindow() && child->isVisible()
            ? child->property("qwText").toString() : QString();
    };
    if (!check("fixture", spinner && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1
        && waitForUi([&] { return home->findChild<QLabel *>("pageTitle")->text() == "LD31"; })))
        return;

    const QString previous = tip();   // fixture 登录成功提示允许自然结束，不可被加载提示替换
    qInfo() << "[ld31] previous tip" << previous;
    shell->openPage(3);
    check("delay", idle() && tip() == previous);
    check("discover", waitForUi(busy, 1100) && (tip().isEmpty() || tip() == previous));
    auto *title = bar->breadcrumbLabel();
    const QRect rect = title->geometry();
    const auto frame = spinner->grab().toImage();
    check("rotation", waitForUi([&] { return frame != spinner->grab().toImage(); }, 350));
    check("position", spinner->mapTo(bar, QPoint()).x() == rect.right() + 9
          && shell->grab().save(dir + "/loading.png"));
    shell->openSettingsView();
    check("settings", idle() && !spinner->isVisible() && bar->settingsButton()->isVisible());
    shell->closeSettingsView();
    check("resume", busy());
    shell->openLyricPage();
    check("lyrics", idle() && !spinner->isVisible() && bar->fullScreenButton()->isVisible());
    shell->closeLyricPage();
    check("complete", busy() && waitForUi(idle, 3500) && rect == title->geometry()
          && shell->grab().save(dir + "/complete.png"));

    home->pageRequested("daily");
    check("browse", waitForUi(busy, 1200));
    BrowsePage *browse = nullptr;
    for (auto *page : shell->findChildren<BrowsePage *>())
        if (page->isVisible()) browse = page;
    if (!check("no-empty-flash", browse && !browse->findChild<QWEmptyState *>()))
        return;
    browse->pageRequested("error"); // 前一回包不能关掉本轮旋转
    bool stoppedEarly = false;
    check("error", waitForUi([&] {
        if (browse->loading() && idle()) stoppedEarly = true;
        auto *hint = browse->findChild<QLabel *>("pageHint");
        return !browse->loading() && idle() && hint && hint->text() == "LD31 failed"
            && !browse->findChild<QWEmptyState *>();
    }, 3000) && !stoppedEarly && shell->grab().save(dir + "/error.png"));
    QWTip::showFor("LD31 business", 1, 450);
    browse->pageRequested("quick");
    check("quick-and-tip", waitForUi([&] { return !browse->loading(); }, 1000)
          && idle() && tip() == "LD31 business");

    browse->pageRequested("discover");
    check("shared-discover", !browse->loading() && idle());
    browse->loadPage("discover");
    check("slow", waitForUi(busy, 1200));
    check("tip-expires-while-loading", waitForUi([&] { return tip().isEmpty(); }, 750) && busy());
    shell->openPage(14); // 本地收藏
    check("leave", idle() && browse->loading());
    shell->openPage(0);
    check("cached-home", idle() && !home->loading());
    home->refresh();
    check("home", cycle() && browse->loading());
    check("hidden-reply", waitForUi([&] { return !browse->loading(); }, 2500) && idle());

    auto *search = shell->findChild<SearchPage *>();
    search->search("old");
    shell->openPage(1);
    search->search("new");
    check("latest-search", cycle() && MusicApiService::instance()->loadState());
    check("old-search", waitForUi([] { return !MusicApiService::instance()->loadState(); }) && idle());
    home->cardOpenRequested({{"kind", "playlists"}, {"hash", "list"}, {"title", "List"}});
    check("playlist", cycle());
    home->cardOpenRequested({{"kind", "albums"}, {"hash", "album"}, {"title", "Album"}});
    check("album", cycle());
    shell->openPage(4);
    check("liked", cycle());
    shell->openPage(5);
    check("cached-account", idle() && !shell->findChild<AccountPage *>()->loading());
    shell->findChild<AccountPage *>()->refreshRequested();
    check("account", cycle());
    auto *tabs = shell->findChild<AccountPage *>()->findChild<QWTabBar *>();
    tabs->setCurrentIndex(1);
    check("playlists", cycle());
    tabs->setCurrentIndex(2);
    check("following", cycle());

    // 非当前标签页的操作不占用标题栏。
    search->search("background");
    check("background", waitForUi([&] { return !search->loading() || busy(); }) && idle());
}

#include "../../tests/ui/Hc75.inc"

// 仅隔离测试源 tests/ui/hf30.js 可进入操作段。真实目录登录、导航、队列和
// playIndex 都要经过 IPC；插件不提供音频，验证到 daemon 回传的播放游标。
void runHf30Checks(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[hf30] driver start" << dir;
    auto check = [](const char *name, bool ok) {
        qInfo().noquote() << "[hf30] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    auto click = [](QWidget *target) { sendMouseClick(target, target->rect().center()); };
    auto *home = shell->findChild<SourceHomePage *>();
    auto *card = home->findChild<DailyFeatureCard *>();
    auto *play = card->findChild<QWButton *>("dailyPlay");
    auto *login = card->findChild<QWButton *>("dailyLogin");
    auto *catalog = SourceCatalog::instance();
    auto *pb = Playback::create(nullptr, nullptr);
    auto *queue = pb->queue();
    shell->resize(1210, 800);
    if (!check("fixture", qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && waitForUi([&] {
        return play && login && card->isVisible() && card->width() > 620
            && home->findChild<QLabel *>("pageTitle")->text() == QStringLiteral("HF30 · 首页");
    })))
        return;
    const QString source = catalog->currentSourceId();
    auto hasStack = [card] {
        const QImage img = card->grab().toImage();
        auto at = [&](int offset) {
            return img.pixelColor(qRound((card->width() - offset) * img.devicePixelRatio()),
                                  qRound(90 * img.devicePixelRatio()));
        };
        const QColor r = at(160), g = at(282), b = at(314);
        return r.red() > r.green() + 130 && g.green() > g.blue() + 60
            && b.blue() > b.red() + 100;
    };
    check("three-cold-slots", waitForUi(hasStack));
    // 旧分区未回包时重新绑回真实首页；混合冷热命中，旧白色图不得覆盖当前槽。
    QStringList urls;
    for (const auto &row : home->findChild<BrowseSections *>()->leadTrackRows())
        urls.append(row.toMap().value("cover").toString());
    const QString old = QStringLiteral("data:image/x-portable-pixmap,P3%0A1%201%0A255%0A255%20255%20255%0A");
    card->setCovers({urls.value(0), old, urls.value(2)});
    card->setCovers(urls);
    check("stale-cover", waitForUi([&] { return !CoverLoader::instance()->cached(old, {CoverSize::Compact, 138}, card).isNull(); })
          && hasStack());
    check("home", shell->grab().save(dir + "/home.png"));
    check("actions", play->text() == QStringLiteral("播放") && login->isVisible()
        && login->x() > play->geometry().right() && card->findChildren<QWButton *>().size() == 2);
    const QImage icon = play->QAbstractButton::icon().pixmap(16).toImage();
    check("solid", !icon.isNull() && icon.pixelColor(icon.rect().center()).alpha() > 240);
    const int wide = card->width();
    shell->resize(820, 760);
    // The compact playback bar lets the shell shrink below the cover-stack breakpoint.
    // Check the actual minimum first, then give the card enough room for both probes.
    check("minimum-layout", waitForUi([&] {
        return card->width() == home->width() - 48 && card->width() < wide
            && card->rect().contains(login->geometry()) && card->childAt(play->geometry().center()) == play;
    }) && shell->grab().save(dir + "/minimum.png"));
    const int maxWidth = card->maximumWidth();
    qInfo() << "[hf30] minimum shell/card width" << shell->width() << card->width();
    shell->resize(shell->width() + qMax(0, 620 - card->width()), shell->height());
    card->setMaximumWidth(620);
    check("stack-at-620", waitForUi([&] { return card->width() == 620 && hasStack(); }));
    card->setMaximumWidth(608);
    check("narrow", waitForUi([&] {
        return card->width() == 608 && card->width() < wide && card->rect().contains(login->geometry())
            && card->childAt(play->geometry().center()) == play && !hasStack();
    }) && shell->grab().save(dir + "/narrow.png"));
    card->setMaximumWidth(maxWidth);
    shell->resize(1210, 800);
    // 所有主动入口共用一次确认。记录进入忙碌状态的次数，避免遗漏短暂状态。
    int starts = 0;
    QObject observer;
    QObject::connect(catalog, &SourceCatalog::signingInChanged, &observer, [&] {
        if (catalog->signingIn())
            ++starts;
    });
    auto *host = QWDialogHost::instance();
    auto button = [](QWidget *root, const QString &text) -> QWButton * {
        for (auto *b : root->findChildren<QWButton *>())
            if (b->isVisible() && b->text() == text)
                return b;
        return nullptr;
    };
    auto confirmedUi = [&] {
        auto *d = host->top();
        if (!d || d->isWindow() || d->windowHandle() || !d->isVisible() || catalog->signingIn())
            return false;
        QStringList labels;
        for (auto *l : d->findChildren<QLabel *>())
            if (l->isVisible()) labels << l->text();
        return labels.contains(QStringLiteral("登录 %1").arg(catalog->sourceName(source)))
            && labels.contains(QStringLiteral("你将在插件打开的页面中完成登录"))
            && button(d, "取消") && button(d, "登录");
    };
    auto dismiss = [&](QWidget *entry, bool escape = false) {
        if (!entry || !entry->isVisible() || !entry->isEnabled())
            return false;
        const int before = starts;
        auto *parent = host->top();
        click(entry);
        if (!confirmedUi() || host->top() == parent)
            return false;
        if (escape) {
            QKeyEvent key(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(host->top(), &key);
        } else {
            click(button(host->top(), "取消"));
        }
        return host->top() == parent && !catalog->signingIn() && starts == before;
    };
    const int loginWidth = login->width();
    check("login-cancel", dismiss(login) && login->isEnabled());
    check("login-escape", dismiss(login, true) && login->isEnabled());
    click(login);
    if (!check("login-confirm", confirmedUi() && starts == 0 && host->escDepth() == 1
               && host->top()->grab().save(dir + "/confirm.png")))
        return;
    click(button(host->top(), "登录"));
    check("login-dispatch", starts == 1 && catalog->signingInId() == source && !login->isEnabled());
    check("busy-fit", waitForUi([&] { return login->isVisible() && login->width() > loginWidth; }));
    check("login-prompt", waitForUi([] { return QWDialogHost::instance()->top() != nullptr; })
          && QWDialogHost::instance()->top()->grab().save(dir + "/login.png"));
    check("signed-in", waitForUi([&] {
        return catalog->isSignedIn(source) && !home->loading() && card->isVisible() && login->isHidden();
    }));
    check("three-hot-slots", hasStack());
    check("signed", shell->grab().save(dir + "/signed.png"));
    catalog->signOut(source);
    check("signed-out", waitForUi([&] { return !catalog->isSignedIn(source) && login->isVisible()
                                      && login->isEnabled(); }));
    checkDailyFeature(shell, home, card, dir, check);
    click(play);
    check("home-play", waitForUi([&] {
        return card->isVisible() && queue->count() == 3 && pb->musicHash() == "home0";
    }));
    sendMouseClick(card, QPoint(80, 70));
    BrowsePage *daily = nullptr;
    if (!check("card-route", waitForUi([&] {
        for (auto *page : shell->findChildren<BrowsePage *>())
            if (page->isVisible() && page->currentPage() == "daily" && page->findChild<SongListView *>())
                daily = page;
        return daily != nullptr;
    })))
        return;
    // 动态分区在数据到达后由 Qt 排队显示，列表已构建时标题按钮可能还未收到 show。
    QLabel *title = nullptr;
    QWButton *add = nullptr;
    if (!check("daily-actions", waitForUi([&] {
        play = add = nullptr;
        title = daily->findChild<QLabel *>("pageTitle");
        for (auto *button : daily->findChildren<QWButton *>()) {
            if (!button->isVisible())
                continue;
            if (button->text() == QStringLiteral("播放"))
                play = button;
            if (button->toolTip() == QStringLiteral("全部加入播放列表"))
                add = button;
        }
        return play && add && title && title->isVisible();
    })))
        return;
    check("title-right", title->text() == QStringLiteral("每日推荐")
        && title->parent() == play->parent() && play->x() > title->geometry().right()
        && qAbs(title->geometry().center().y() - play->geometry().center().y()) <= 1
        && add->x() > play->geometry().right());
    check("daily", shell->grab().save(dir + "/daily.png"));
    check("full-daily", daily->findChild<SongListView *>()->model()->rowCount() == 13);
    click(add);
    check("append-full-no-play", waitForUi([&] {
        return queue->count() == 16 && queue->tracks().last().path == "daily12"
            && pb->musicHash() == "home0" && queue->playListIndex() == 0;
    }));
    click(add);
    check("deduplicate", queue->count() == 16);
    queue->remove(3, 13);  // 恢复仅含首页曲目的测试队列，验证从新增的第一首开始
    click(play);
    check("daily-play", waitForUi([&] {
        return queue->count() == 16 && pb->musicHash() == "daily0" && queue->playListIndex() == 3;
    }));

    check("sidebar-login", dismiss(shell->findChild<QLabel *>("accountName")));
    shell->openPage(4);
    check("liked-login", dismiss(button(shell, "登录后查看")));
    shell->openPage(5);
    check("account-login", dismiss(button(shell, "登录")));
    shell->openSettingsView(0);
    check("general-no-login", !button(shell, "登录") && !host->top() && !catalog->signingIn());
    shell->openSettingsView(5);
    // 插件卡片在首次展示时创建，等待布局后再查询登录入口。
    auto *plugins = shell->findChild<PluginCenterPage *>();
    QWButton *pluginLogin = nullptr;
    check("plugin-login", plugins && waitForUi([&] {
        pluginLogin = button(plugins, "登录");
        return pluginLogin && pluginLogin->isEnabled()
            && pluginLogin->visibleRegion().contains(pluginLogin->rect().center());
    }) && dismiss(pluginLogin));
    shell->closeSettingsView();

    MusicInfoDialog::open(shell);
    auto *info = qobject_cast<MusicInfoDialog *>(host->top());
    if (!check("comment-entry", info && info->findChild<QWTabBar *>()
               && info->findChild<QLineEdit *>()))
        return;
    info->findChild<QWTabBar *>()->setCurrentIndex(1);
    // 该测试源只提供登录，不提供发评。此处不能触发写操作或多余的登录。
    auto *draft = info->findChild<QLineEdit *>();
    check("comment-read-only", !draft->isVisible() && !button(info, "发送")
          && host->top() == info && !catalog->signingIn());
    info->reject();
    check("one-login-only", starts == 1 && !host->top() && !catalog->signingIn());
}

// 使用本地插件回包，依次检查归一化、分区渲染和鼠标命中。拦截播放信号。
void runCt29Checks(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[ct29] driver start" << dir;
    QDir().mkpath(dir);
    auto exercise = [&](const QString &page, int count, int expected) {
        const QString name = QStringLiteral("%1/%2").arg(page).arg(count);
        auto check = [&](const QString &what, bool ok) {
            qInfo().noquote() << "[ct29] CHECK" << name << what << "=" << (ok ? "ok" : "FAIL");
        };
        const bool home = page == QLatin1String("home");
        QVariantList tracks;
        for (int i = 1; i <= count; ++i)
            tracks << QVariantMap{{"id", QString::number(i)}, {"name", QStringLiteral("曲目 %1").arg(i)}};
        QVariantList sections;
        if (home)
            sections << QVariantMap{{"tracks", tracks.last(10)}, {"morePage", "daily"}};
        QVariantMap section{{"tracks", tracks}};
        if (home || page == QLatin1String("discover"))
            section.insert("morePage", home ? "new" : "ai");
        sections << section;
        const auto data = Browse::normalize(QVariantMap{{"sections", sections}});
        BrowseSections panel(shell);
        panel.render(data, QStringLiteral("fixture"), page);
        panel.resize(760, panel.sizeHint().height());
        panel.show();
        auto views = panel.findChildren<SongListView *>();
        check("lead", panel.leadTrackRows().size() == (home ? 10 : count));
        check("sections", views.size() == (expected ? 1 : 0));
        if (!expected || views.size() != 1)
            return;
        auto *view = views.first();
        qInfo().noquote() << "[ct29]" << name << "rows" << view->model()->rowCount()
                          << "height" << view->height();
        check("rows", view->model()->rowCount() == expected);
        check("height", view->height() == expected * 54);
        QString played;
        QObject::connect(&panel, &BrowseSections::trackPlayRequested, &panel,
                         [&](const QVariantMap &row) { played = row.value("hash").toString(); });
        sendMouseClick(view->viewport(), QPoint(20, expected * 54 - 27));
        check("last row", played == QString::number(expected));
        if (page == QLatin1String("new"))
            check("grab", panel.grab().save(QDir(dir).filePath(QStringLiteral("new.png"))));
    };
    exercise("daily", 17, 17);
    exercise("new", 30, 30);
    exercise("discover", 17, 10);
    exercise("home", 13, 10);
    exercise("daily", 7, 7);
    exercise("daily", 3, 3);
    exercise("daily", 0, 0);
    exercise("recent", 12, 12);
    QApplication::quit();
}

#include "../../tests/ui/Br59.inc"
#include "../../tests/ui/Dc32.inc"
#include "../../tests/ui/Fm33.inc"
#include "../../tests/ui/Dl102.inc"
#include "../../tests/ui/Tc44.inc"
#include "../../tests/ui/Tags101.inc"
#include "../../tests/ui/Wd57.inc"

// 从透明绘制层测量封面和字形边界。
QRect inkBounds(const QImage &image, int top, int bottom, int minAlpha)
{
    QRect bounds;
    for (int y = top; y < bottom; ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qAlpha(image.pixel(x, y)) >= minAlpha)
                bounds |= QRect(x, y, 1, 1);
    return bounds;
}

void cd28Check(const QString &name, bool ok)
{
    qInfo().noquote() << "[cd28] CHECK" << name << "=" << (ok ? "PASS" : "FAIL");
}

void checkCard(CoverCard *card, const QString &name, bool loaded)
{
    // 固定 1x 量测，原生 DPR 另走整行 grab。跳过不透明窗底，直接读阴影 alpha。
    QImage image(card->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    card->render(&image, {}, {}, QWidget::DrawChildren);
    const int side = card->contentWidth();
    const int bottom = PageKit::kCardPadTop + side;
    const int titleY = bottom + 8;
    const QRect art = inkBounds(image, 0, bottom, loaded ? 250 : 1);
    const QRect title = inkBounds(image, titleY, titleY + 17, 40);
    const QRect sub = inkBounds(image, titleY + 18, titleY + 34, 40);
    QList<int> shade;
    for (int y = art.bottom() + 1; y < titleY; ++y)
        shade << qAlpha(image.pixel(side / 2, y));
    qInfo().noquote() << "[cd28]" << name << "art" << art << "title" << title
                      << "sub" << sub << "shadow alpha" << shade;
    cd28Check(name + " size/lift", art.size() == QSize(side, side)
              && art.top() == PageKit::kCardPadTop - int(3 * card->lift()));
    // 字形边距允许 1px，图块左缘须精确为零。
    cd28Check(name + " left", art.left() == 0 && !title.isEmpty() && !sub.isEmpty()
              && title.left() <= 1 && sub.left() <= 1);
    if (loaded) {
        int steps = 0;
        bool fading = !shade.isEmpty() && shade.last() <= 3;
        for (int i = 1; i < shade.size(); ++i) {
            fading &= shade[i] <= shade[i - 1];
            steps += shade[i] < shade[i - 1];
        }
        cd28Check(name + " soft shadow", fading && steps >= 3);
    } else {
        cd28Check(name + " no shadow", shade == QList<int>(8, 0));
    }
}

void runCd28Gallery(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[cd28] driver start" << dir;
    QDir().mkpath(dir);
    // 本地 PNG 走生产 CoverLoader 异步下载/解码/合流，不受外部图源波动影响。
    QImage fixture(220, 220, QImage::Format_RGB32);
    QLinearGradient gradient(0, 0, 220, 220);
    gradient.setColorAt(0, QWTheme::instance()->color(QWTheme::Role::Accent));
    gradient.setColorAt(1, QWTheme::instance()->color(QWTheme::Role::Raised));
    QPainter(&fixture).fillRect(fixture.rect(), gradient);
    const QString path = QDir(dir).filePath(QStringLiteral("cover.png"));
    if (!fixture.save(path)) {
        cd28Check("fixture", false);
        QApplication::quit();
        return;
    }
    const QString url = QUrl::fromLocalFile(path).toString();
    auto *row = new QWidget(shell);
    row->setAutoFillBackground(true);
    auto *layout = new QHBoxLayout(row);
    auto add = [&](const QString &cover, const QString &title) {
        auto *c = new CoverCard(row);
        c->setData(cover, title, QStringLiteral("歌单精选"));
        layout->addWidget(c, 0, Qt::AlignTop);
        return c;
    };
    auto *rest = add(url, QStringLiteral("歌单 · 静置"));
    auto *hover = add(url, QStringLiteral("歌单 · 悬停"));
    auto *empty = add({}, QStringLiteral("歌单 · 占位"));
    hover->setCardSize(183, 0);
    hover->setLift(1);
    row->adjustSize();
    row->setAttribute(Qt::WA_TransparentForMouseEvents);
    row->show();
    const QPointer<QWidget> guard(row);
    const auto remaining = std::make_shared<int>(2);
    const auto decoded = [=](const QPixmap &pm) {
        if (!guard)
            return;
        cd28Check("decode", !pm.isNull());
        if (--*remaining > 0)
            return;
        auto *theme = QWTheme::instance();
        for (bool dark : {false, true}) {
            const QString key = dark ? QStringLiteral("dark") : QStringLiteral("light");
            theme->setDark(dark);
            const QColor shadow = theme->color(QWTheme::Role::CardShadow);
            cd28Check(key + " cardShade", shadow.rgb() == qRgb(0, 0, 0)
                      && qAbs(shadow.alphaF() - (dark ? 0.45 : 0.16)) < 1.0 / 255);
            checkCard(rest, key + " rest", true);
            checkCard(hover, key + " hover", true);
            checkCard(empty, key + " placeholder", false);
            cd28Check(key + " shot", row->grab().save(QDir(dir).filePath(key + ".png")));
        }
        int plays = 0, opens = 0;
        QObject::connect(hover, &CoverCard::playClicked, row, [&] { ++plays; });
        QObject::connect(hover, &QAbstractButton::clicked, row, [&] { ++opens; });
        const int side = hover->contentWidth();
        sendMouseClick(hover, QPoint(side - 30, PageKit::kCardPadTop + side - 33));
        sendMouseClick(hover, QPoint(side / 2, side / 2));
        cd28Check("play / open", plays == 1 && opens == 1);
        delete row;
        qInfo() << "[cd28] sequence done";
        QApplication::quit();
    };
    for (auto *card : {rest, hover})
        CoverLoader::instance()->fetch(url, {CoverSize::Card, card->contentWidth(), true}, card, decoded);
}

void sendWheel(QWidget *w, const QPointF &pos, int dy)
{
    QWheelEvent we(pos, w->mapToGlobal(pos.toPoint()), QPoint(0, 0), QPoint(0, dy),
                   Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(w, &we);
}

void runB6bGallery(ShellWindow *shell, const QString &dir)
{
    QTimer::singleShot(1200, shell, [shell, dir] {
        auto *gallery = new QWidget(nullptr, Qt::Window);
        QWTheme::instance()->bindWindow(gallery);
        gallery->setWindowTitle(QStringLiteral("B6b gallery"));
        gallery->setAutoFillBackground(true);
        QPalette gp = gallery->palette();
        gp.setColor(QPalette::Window, QWTheme::instance()->color(QWTheme::Role::WindowBg));
        gallery->setPalette(gp);
        gallery->resize(720, 560);
        auto *col = new QVBoxLayout(gallery);
        col->setContentsMargins(20, 16, 20, 16);
        col->setSpacing(14);

        auto *cardsHost = new QWidget(gallery);
        auto *flow = new FlowLayout(cardsHost, 14, 8);
        flow->setContentsMargins(0, 6, 0, 0);
        auto *cHover = new CoverCard(cardsHost);
        cHover->setData(QString(), QStringLiteral("旅人歌单精选"),
                        QStringLiteral("520 首 · 云音乐精选"));
        // 嵌套定时器按值捕获堆上计数器的指针，避免函数返回后引用失效。
        auto *playClicks = new int(0);
        auto *cardClicks = new int(0);
        QObject::connect(cHover, &CoverCard::playClicked, cardsHost,
                         [playClicks] { ++*playClicks; });
        QObject::connect(cHover, &QAbstractButton::clicked, cardsHost,
                         [cardClicks] { ++*cardClicks; });
        auto *cPlaceholder = new CoverCard(cardsHost);
        cPlaceholder->setData(QString(), QStringLiteral("未加载歌单"), QString());
        auto *cAlbum = new CoverCard(cardsHost);
        cAlbum->setData(QString(), QStringLiteral("夜航专辑"),
                        QStringLiteral("歌手A, 歌手B · 1998"));
        flow->addWidget(cHover);
        flow->addWidget(cPlaceholder);
        flow->addWidget(cAlbum);
        col->addWidget(cardsHost);

        auto *rowA = new QWidget(gallery);
        auto *ha = new QHBoxLayout(rowA);
        ha->setContentsMargins(0, 0, 0, 0);
        ha->setSpacing(8);
        auto *slHover = new QWProgressSlider(rowA);
        slHover->setFixedHeight(26);
        slHover->setDurationMs(213000);
        slHover->setPositionMs(65400);
        ha->addWidget(slHover, 1);
        col->addWidget(rowA);

        auto *rowB = new QWidget(gallery);
        auto *hb = new QHBoxLayout(rowB);
        hb->setContentsMargins(0, 0, 0, 0);
        hb->setSpacing(8);
        auto *slDrag = new QWProgressSlider(rowB);
        slDrag->setFixedHeight(26);
        slDrag->setDurationMs(213000);
        slDrag->setPositionMs(65400);
        hb->addWidget(slDrag, 1);
        col->addWidget(rowB);

        auto *spinRow = new QWidget(gallery);
        auto *hs = new QHBoxLayout(spinRow);
        hs->setContentsMargins(0, 0, 0, 0);
        hs->setSpacing(20);
        auto *spin1 = new QWSpinBox(spinRow);
        spin1->setFixedWidth(260);   // 设置页右槽同宽（makeSpin 语义）
        spin1->setRange(200, 1000);
        spin1->setStep(10);
        spin1->setSuffix(QStringLiteral(" MB"));
        spin1->setValue(500);
        auto *spin2 = new QWSpinBox(spinRow);
        spin2->setFixedWidth(260);
        spin2->setRange(1, 120);
        spin2->setStep(1);
        spin2->setSuffix(QStringLiteral(" 分"));
        spin2->setValue(30);
        hs->addWidget(spin1);
        hs->addWidget(spin2);
        hs->addStretch(1);
        col->addWidget(spinRow);

        auto *progRow = new QWidget(gallery);
        auto *hp = new QHBoxLayout(progRow);
        hp->setContentsMargins(0, 0, 0, 0);
        hp->setSpacing(8);
        auto *elapsed = new QLabel(QStringLiteral("00:00"), progRow);
        auto *slJitter = new QWProgressSlider(progRow);
        slJitter->setFixedHeight(26);
        slJitter->setDurationMs(213000);
        auto *total = new QLabel(QStringLiteral("03:33"), progRow);
        // 与播放条使用相同的文字字体测量时间宽度。
        QFont timeFont = elapsed->font();
        timeFont.setFamily(AppFont::textFamily());
        timeFont.setPixelSize(11);
        const int timeW = QFontMetrics(timeFont)
                              .horizontalAdvance(QStringLiteral("88:88:88"))
                          + 6;
        elapsed->setFixedWidth(timeW);
        elapsed->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        total->setFixedWidth(timeW);
        total->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        hp->addWidget(elapsed);
        hp->addWidget(slJitter, 1);
        hp->addWidget(total);
        col->addWidget(progRow);

        auto *volBtn = new QLabel(QStringLiteral("vol"), gallery);
        volBtn->setFixedSize(36, 24);
        volBtn->setAlignment(Qt::AlignCenter);
        col->addWidget(volBtn);

        gallery->show();

        // —— 断言 1：normalize 计数字段绑定（duration/count/trackCount 三源）——
        QVariantList playlists;
        playlists.append(QVariantMap { { "id", "p1" }, { "name", "duration行歌单" },
                                        { "imageUrl", "" }, { "duration", 52 },
                                        { "owner", QStringLiteral("你") } });
        playlists.append(QVariantMap { { "id", "p2" }, { "name", "count行歌单" },
                                        { "imageUrl", "" }, { "count", 33 },
                                        { "owner", QStringLiteral("我") } });
        playlists.append(QVariantMap { { "id", "p3" }, { "name", "trackCount行歌单" },
                                        { "imageUrl", "" }, { "trackCount", 7 },
                                        { "owner", QStringLiteral("他") } });
        playlists.append(QVariantMap { { "id", "p4" }, { "name", "无数据歌单" },
                                        { "imageUrl", "" } });
        QVariantMap section;
        section.insert(QStringLiteral("title"), QStringLiteral("推荐歌单"));
        section.insert(QStringLiteral("playlists"), playlists);
        QVariantMap payload;
        payload.insert(QStringLiteral("sections"), QVariantList{ section });
        const Browse::BrowseData data = Browse::normalize(payload);
        const QVariantList cards = data.sections.isEmpty()
            ? QVariantList() : data.sections.first().playlists;
        auto sub = [&cards](int i) -> QString {
            return cards.value(i).toMap().value(QStringLiteral("subtitle")).toString();
        };
        b6log(QStringLiteral("ASSERT count-binding %1 | sub0='%2' sub1='%3' sub2='%4' sub3='%5'")
                  .arg(sub(0).contains(QStringLiteral("52 首")) && sub(1).contains(QStringLiteral("33 首"))
                           && sub(2).contains(QStringLiteral("7 首")) && !sub(3).contains(QStringLiteral("首"))
                       ? "PASS" : "FAIL",
                       sub(0), sub(1), sub(2), sub(3)));

        // —— 断言 2：SpinBox clamp（50→200、5000→1000）——
        spin1->setValue(50);
        spin1->setValue(5000);
        b6log(QStringLiteral("ASSERT spin-clamp %1 (v=%2)")
                  .arg(spin1->value() == 1000 ? "PASS" : "FAIL").arg(spin1->value()));
        // 在上限处向下滚动也不能改变数值
        sendWheel(spin1, QPointF(spin1->width() / 2.0, 15), -120);
        b6log(QStringLiteral("ASSERT spin-wheel %1 (v=%2)")
                  .arg(spin1->value() == 1000 ? "PASS" : "FAIL").arg(spin1->value()));

        gallery->adjustSize();

        // —— 截图链（延时等动画/布局落定）——
        QTimer::singleShot(200, gallery, [gallery, dir, cHover, slHover, slDrag, spin1,
                                          volBtn, progRow, elapsed, slJitter,
                                          playClicks, cardClicks] {
            // 卡片悬停态（lift=1 完整可见 + 播放钮浮现）
            cHover->setLift(1.0);
            QTimer::singleShot(160, gallery, [gallery, dir, cHover] {
                b6shot(gallery, dir, "b6b-card-hover");
                cHover->setLift(0.0);
            });

            // 悬停气泡（mousemove 到 42% 处）
            sendMouseMove(slHover, QPointF(slHover->width() * 0.42, 13));
            QTimer::singleShot(160, gallery, [dir, slHover] {
                b6shot(slHover, dir, "b6b-slider-hover-bubble");
            });

            // 拖动手柄（press → 等缩放动画收尾 → 抓）
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(slDrag->width() * 0.55, 13),
                              slDrag->mapToGlobal(QPoint(int(slDrag->width() * 0.55), 13)),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(slDrag, &press);
            QTimer::singleShot(220, gallery, [dir, slDrag] {
                b6shot(slDrag, dir, "b6b-slider-drag-handle");
            });

            // 点击圆形播放按钮只应发出 playClicked。
            const QPointF playCenter(PageKit::kCardPadRight + PageKit::kCardW - 10 - 19,
                                     PageKit::kCardPadTop + PageKit::kCardW - 10 - 19);
            sendMouseClick(cHover, playCenter);
            b6log(QStringLiteral("ASSERT card-play-routing %1 (playClicked=%2 clicked=%3)")
                      .arg(*playClicks == 1 && *cardClicks == 0 ? "PASS" : "FAIL")
                      .arg(*playClicks).arg(*cardClicks));

            // 键入提交：childAt 命中编辑区（真点击路由）→ 聚焦 → 输入 777
            if (QWidget *edit = spin1->childAt(QPoint(20, 15))) {
                const QPointF inEdit = QPointF(30, 15) - QPointF(edit->pos());
                // 键盘→文本翻译是平台层行为（合成事件在本驱动窗口拿不到 TSM
                // 焦点）；这里用 QLineEdit::insert 验证提交链（validator + 实时
                // textChanged→setValue→clamp），与真实键入共用同一代码路径。
                auto *editBox = static_cast<QLineEdit *>(edit);
                editBox->clear();   // 先清空（模拟全选重输），再键入 777
                editBox->insert(QStringLiteral("777"));
            }
            QTimer::singleShot(60, gallery, [spin1] {
                b6log(QStringLiteral("ASSERT spin-typing %1 (v=%2)")
                          .arg(spin1->value() == 777 ? "PASS" : "FAIL").arg(spin1->value()));
            });

            // 定宽抖动：两帧位置不同，滑条几何必须一致
            const QRect g0 = slJitter->geometry();
            slJitter->setPositionMs(154000);
            elapsed->setText(QStringLiteral("02:34"));
            QTimer::singleShot(240, gallery, [dir, progRow, slJitter, g0] {
                const QRect g1 = slJitter->geometry();
                b6log(QStringLiteral("ASSERT time-label-stable %1 (g0=%2,%3 g1=%2,%3)")
                          .arg(g0 == g1 ? "PASS" : "FAIL")
                          .arg(g0.x()).arg(g0.width()));
                b6shot(progRow, dir, "b6b-playbar-t1");
            });

            // 在透明底上量前景，同时从宿主 grab 验证窗内合成。
            auto *popup = new QWVolumePopup(volBtn, gallery);
            auto *volSlider = new QWVolumeSlider();
            popup->setSlider(volSlider);
            popup->anchorClicked();   // open 私有；公开入口（首次=开+常开）
            QTimer::singleShot(160, gallery, [dir, popup, gallery] {
                const QString path = dir + QStringLiteral("/b6b-volume-popup.png");
                PopupProbe::foreground(popup).save(path);
                const bool child = popup->isVisible() && !popup->isWindow() && !popup->windowHandle()
                    && popup->parentWidget() == gallery && gallery->rect().contains(popup->geometry())
                    && gallery->grab().save(dir + "/b6b-volume-host.png");
                b6log(QStringLiteral("ASSERT volume-in-window %1").arg(child ? "PASS" : "FAIL"));
                const QImage img(path);
                const int a0 = img.isNull() ? -1 : img.pixelColor(0, 0).alpha();
                const int aMid = img.isNull() ? -1
                    : img.pixelColor(img.width() / 2, img.height() / 2).alpha();
                b6log(QStringLiteral("ASSERT popup-translucent %1 (cornerAlpha=%2 centerAlpha=%3)")
                          .arg(a0 == 0 && aMid == 255 ? "PASS" : "FAIL").arg(a0).arg(aMid));
            });
        });

        // 收尾：整窗大图 + 退出
        QTimer::singleShot(2600, gallery, [dir, gallery, shell] {
            b6shot(gallery, dir, "b6b-gallery-final");
            b6shot(shell, dir, "b6b-shell-full");
            QTimer::singleShot(200, shell, [] { QApplication::quit(); });
        });
    });
}

} // namespace

namespace {

void b6dlog(const QString &what) { qInfo().noquote() << "[b6d]" << what; }

void sendMousePress(QWidget *w, const QPointF &pos)
{
    QMouseEvent me(QEvent::MouseButtonPress, pos, w->mapToGlobal(pos.toPoint()),
                   Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(w, &me);
}

void sendMouseRelease(QWidget *w, const QPointF &pos)
{
    QMouseEvent me(QEvent::MouseButtonRelease, pos, w->mapToGlobal(pos.toPoint()),
                   Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(w, &me);
}

void sendKeyPress(QWidget *w, int key)
{
    QKeyEvent pe(QEvent::KeyPress, key, Qt::NoModifier);
    QApplication::sendEvent(w, &pe);
}

// 单调性断言：序列非递减（>120ms 下降 = 回跳，tick/锚点抖动按 120ms 容忍）
void b6dAssertMonotonic(const QList<qint64> &samples, const QString &label)
{
    int drops = 0;
    QStringList printed;
    for (int i = 0; i < samples.size(); ++i) {
        printed << QString::number(samples.at(i));
        if (i > 0 && samples.at(i) < samples.at(i - 1) - 120)
            ++drops;
    }
    b6dlog(QStringLiteral("ASSERT %1-monotonic %2 (drops=%3 seq=[%4])")
               .arg(label, drops == 0 ? QStringLiteral("PASS") : QStringLiteral("FAIL"))
               .arg(drops)
               .arg(printed.join(QStringLiteral(", "))));
}

// 拖动后停顿并采样，检查进度单调性及松手后的落点。
// 窗口要避开真实光标，以免额外的鼠标移动事件改写目标位置。
void b6dRunDrag(const QPointer<QWidget> &mini, AudioEngine *engine, const QRect &sr,
                qreal pressFrac, qreal moveFrac, qreal releaseFrac, int pauseMs,
                const QString &label, const std::function<void()> &onDone)
{
    const QPointF pPress(sr.x() + sr.width() * pressFrac, sr.y() + sr.height() / 2.0);
    const QPointF pMove(sr.x() + sr.width() * moveFrac, sr.y() + sr.height() / 2.0);
    const QPointF pEnd(sr.x() + sr.width() * releaseFrac, sr.y() + sr.height() / 2.0);
    const qint64 expected = qint64(releaseFrac * qreal(engine ? engine->duration() : 0));
    auto *samples = new QList<qint64>();

    if (mini)
        sendMousePress(mini.data(), pPress);
    QTimer::singleShot(120, mini, [mini, pMove] {
        if (mini)
            sendMouseMove(mini.data(), pMove);
    });
    QTimer::singleShot(240, mini, [mini, pMove, pEnd] {
        if (mini)
            sendMouseMove(mini.data(), pEnd);
    });
    QTimer::singleShot(240 + pauseMs, mini, [mini, engine, pEnd, samples, label, onDone,
                                             expected] {
        samples->append(engine ? engine->position() : -1);   // 松手前瞬间（回跳对照点）
        if (mini)
            sendMouseRelease(mini.data(), pEnd);
        for (int i = 1; i <= 10; ++i) {
            QTimer::singleShot(150 * i, mini, [mini, engine, samples, label, onDone, i,
                                               expected] {
                samples->append(engine ? engine->position() : -1);
                if (i == 10) {
                    b6dAssertMonotonic(*samples, label);
                    // 落点 = 目标 + 播放推进（首样在 +150ms 附近，容忍 1.7s 窗）
                    const qint64 landed = samples->at(1);
                    const bool onTarget = landed >= expected - 200
                        && landed <= expected + 1700;
                    b6dlog(QStringLiteral("ASSERT %1-target %2 (expected=%3 landed=%4)")
                               .arg(label, onTarget ? QStringLiteral("PASS")
                                                    : QStringLiteral("FAIL"))
                               .arg(expected).arg(landed));
                    delete samples;
                    onDone();
                }
            });
        }
    });
}

void runB6dSeekCheck(ShellWindow *shell, const QString &dir)
{
    Q_UNUSED(dir);
    QString track = qEnvironmentVariable("WANMUSIC_B6D_TRACK");
    if (track.isEmpty())
        track = QStringLiteral("/Users/Shared/wanmusic-b6d-fixture/b6d-tone-60s.wav");

    QTimer::singleShot(800, shell, [shell, track] {
        Playback *pb = Playback::create(nullptr, nullptr);
        if (!QFileInfo::exists(track)) {
            b6dlog(QStringLiteral("fixture MISSING %1 → FAIL").arg(track));
            QTimer::singleShot(300, shell, [] { QApplication::quit(); });
            return;
        }
        pb->playLocalSong(track, QStringLiteral("b6d fixture"));
        b6dlog(QStringLiteral("playLocalSong %1").arg(track));

        // 等起播落定（inplay + duration 就绪），再弹 mini 窗跑场景
        auto *poll = new QTimer(shell);
        int waited = 0;
        QObject::connect(poll, &QTimer::timeout, shell, [shell, pb, poll, waited]() mutable {
            waited += 400;
            AudioEngine *engine = pb->player();
            const bool ready = pb->inplay() && engine->duration() > 0;
            if (!ready && waited < 15000)
                return;
            poll->stop();
            poll->deleteLater();
            if (!ready) {
                b6dlog(QStringLiteral("playback NOT ready after %1ms → FAIL").arg(waited));
                QTimer::singleShot(300, shell, [] { QApplication::quit(); });
                return;
            }
            b6dlog(QStringLiteral("playing title=%1 pos=%2 dur=%3")
                       .arg(pb->musicTitle(),
                            QString::number(engine->position()),
                            QString::number(engine->duration())));

            auto *mini = new DesktopMiniPlayerWindow();
            mini->resize(340, 148);   // 钉标准尺寸：sliderRect 几何确定（驱动断言用）
            mini->move(2400, 300);    // 挪离真实光标：无键真实 mouse move 不得混入拖动
            mini->show();
            const QRect sr = mini->sliderRect();
            b6dlog(QStringLiteral("mini shown sliderRect=%1x%2+%3+%4")
                       .arg(sr.width()).arg(sr.height()).arg(sr.x()).arg(sr.y()));

            // 场景A：真实拖动形态（25% 落手 → 55% → 60% → 停 600ms → 松手）
            b6dRunDrag(mini, engine, sr, 0.25, 0.55, 0.60, 600,
                       QStringLiteral("A-drag"), [shell, mini, engine, sr]() {
                // 场景B：点击不拖（85% 高位，避开 A 已推进的位置造成假回退）
                QTimer::singleShot(2500, shell, [shell, mini, engine, sr] {
                    b6dRunDrag(mini, engine, sr, 0.85, 0.85, 0.85, 500,
                               QStringLiteral("B-click"), [shell, mini, engine]() {
                        // 控件级回归：QWProgressSlider 拖一次恰一 seek，滚轮不 seek，键盘左右各一次
                        QTimer::singleShot(2500, shell, [shell, mini] {
                            auto *sl = new QWProgressSlider(shell);
                            sl->resize(300, 26);
                            sl->setDurationMs(180000);
                            sl->setPositionMs(30000);
                            auto *count = new int(0);
                            auto *lastMs = new qint64(-1);
                            QObject::connect(sl, &QWProgressSlider::seekRequested, sl,
                                             [count, lastMs](qint64 ms) {
                                                 ++*count;
                                                 *lastMs = ms;
                                             });
                            const QRect r = sl->rect();
                            const QPointF d1(r.x() + r.width() * 0.2, r.center().y());
                            const QPointF d2(r.x() + r.width() * 0.5, r.center().y());
                            const QPointF d3(r.x() + r.width() * 0.6, r.center().y());
                            sendMousePress(sl, d1);
                            sendMouseMove(sl, d2);
                            sendMouseMove(sl, d3);
                            sendMouseRelease(sl, d3);
                            b6dlog(QStringLiteral("ASSERT C-slider-drag-once %1 (count=%2 ms=%3)")
                                       .arg(*count == 1 ? "PASS" : "FAIL")
                                       .arg(*count).arg(*lastMs));
                            const auto beforeWheel = sl->positionMs();
                            sendWheel(sl, QPointF(r.center()), 120);
                            b6dlog(QStringLiteral("ASSERT C-slider-wheel %1 (count=%2)")
                                       .arg(*count == 1 && sl->positionMs() == beforeWheel ? "PASS" : "FAIL")
                                       .arg(*count));
                            sendKeyPress(sl, Qt::Key_Left);
                            const int afterLeft = *count;
                            sendKeyPress(sl, Qt::Key_Right);
                            b6dlog(QStringLiteral("ASSERT C-slider-keys %1 (count=%2)")
                                       .arg(afterLeft == 2 && *count == 3 ? "PASS" : "FAIL").arg(*count));
                            delete count;
                            delete lastMs;
                            mini->deleteLater();
                            b6dlog(QStringLiteral("B6D FINISH"));
                            QTimer::singleShot(600, shell, [] { QApplication::quit(); });
                        });
                    });
                });
            });
        });
        poll->start(400);
    });
}

} // namespace

void maybeAttach(ShellWindow *shell)
{
    const auto tip68 = qEnvironmentVariable("WANMUSIC_TIP68_DRIVER");
    if (tip68.startsWith("assert:") && tip68.size() > 7) {
        QTimer::singleShot(1000, shell, [shell, tip68] {
            runTip68Checks(shell, tip68.mid(7));
            QApplication::quit();
        });
        return;
    }
    const auto pop58 = qEnvironmentVariable("WANMUSIC_POP58_DRIVER");
    if (pop58.startsWith("assert:") && pop58.size() > 7) {
        QTimer::singleShot(1500, shell, [shell, pop58] {
            runPop58Checks(shell, pop58.mid(7));
            QApplication::quit();
        });
        return;
    }
    const auto tags101 = qEnvironmentVariable("WANMUSIC_TAGS101_DRIVER");
    if (tags101.startsWith("assert:") && tags101.size() > 7) {
        QTimer::singleShot(500, shell, [] {
            runTags101Checks();
            QApplication::quit();
        });
        return;
    }
    const auto wd57 = qEnvironmentVariable("WANMUSIC_WD57_DRIVER");
    if (wd57.startsWith("assert:") && wd57.size() > 7) {
        QTimer::singleShot(500, shell, [shell, wd57] {
            runWd57Checks(shell, wd57.mid(7));
            QApplication::quit();
        });
        return;
    }
    const auto dl102 = qEnvironmentVariable("WANMUSIC_DL102_DRIVER");
    if (dl102.startsWith("assert:") && dl102.size() > 7) {
        QTimer::singleShot(500, shell, [shell, dl102] {
            runDownloadChecks(shell, dl102.mid(7));
            QApplication::quit();
        });
        return;
    }
    const QString sr50 = qEnvironmentVariable("WANMUSIC_SR50_DRIVER");
    if (sr50.startsWith("assert:") && sr50.size() > 7) {
        QTimer::singleShot(500, shell, [shell, sr50] {
            runSr50Checks(shell, sr50.mid(7));
            QApplication::quit();
        });
        return;
    }
    const auto tc44 = qEnvironmentVariable("WANMUSIC_TC44_DRIVER");
    if (tc44.startsWith("assert:") && tc44.size() > 7) {
        QTimer::singleShot(500, shell, [shell, tc44] {
            runTc44Checks(shell, tc44.mid(7));
            QApplication::quit();
        });
        return;
    }
    const QString ld31 = qEnvironmentVariable("WANMUSIC_LD31_DRIVER");
    if (ld31.startsWith(QStringLiteral("assert:")) && ld31.size() > 7) {
        QTimer::singleShot(500, shell, [shell, ld31] {
            runLd31Checks(shell, ld31.mid(7));
            QApplication::quit();
        });
        return;
    }
    if (attachLyricPluginsDriver(shell))
        return;
    if (attachPluginCenterDriver(shell))
        return;
    if (attachSourceLoginDriver(shell))
        return;
    if (attachElidedLabelDriver(shell))
        return;
    if (attachSourceSettingsDriver(shell))
        return;
    const QString br59 = qEnvironmentVariable("WANMUSIC_BR59_DRIVER");
    if (br59.startsWith(QStringLiteral("assert:")) && br59.size() > 7) {
        QTimer::singleShot(500, shell, [shell, br59] {
            runBr59Checks(shell, br59.mid(7));
            QApplication::quit();
        });
        return;
    }
    const QString hf30 = qEnvironmentVariable("WANMUSIC_HF30_DRIVER");
    if (hf30.startsWith(QStringLiteral("assert:")) && hf30.size() > 7) {
        QTimer::singleShot(500, shell, [shell, hf30] {
            runHf30Checks(shell, hf30.mid(7));
            QApplication::quit();
        });
        return;
    }
    const QString ct29 = qEnvironmentVariable("WANMUSIC_CT29_DRIVER");
    if (ct29.startsWith(QStringLiteral("assert:")) && ct29.size() > 7) {
        QTimer::singleShot(500, shell, [shell, ct29] { runCt29Checks(shell, ct29.mid(7)); });
        return;
    }
    const QString dc32 = qEnvironmentVariable("WANMUSIC_DC32_DRIVER");
    if (dc32.startsWith(QStringLiteral("assert:")) && dc32.size() > 7) {
        QTimer::singleShot(500, shell, [shell, dc32] {
            runDc32Checks(shell, dc32.mid(7));
            QApplication::quit();
        });
        return;
    }
    const QString fm33 = qEnvironmentVariable("WANMUSIC_FM33_DRIVER");
    if (fm33.startsWith(QStringLiteral("assert:")) && fm33.size() > 7) {
        QTimer::singleShot(500, shell, [shell, fm33] {
            runFm33Checks(shell, fm33.mid(7));
            QApplication::quit();
        });
        return;
    }
    const QString cd28 = qEnvironmentVariable("WANMUSIC_CD28_DRIVER");
    if (cd28.startsWith(QStringLiteral("assert:")) && cd28.size() > 7) {
        QTimer::singleShot(500, shell, [shell, cd28] { runCd28Gallery(shell, cd28.mid(7)); });
        return;
    }
    const QString b6dDir = qEnvironmentVariable("WANMUSIC_B6D_DRIVER");
    if (!b6dDir.isEmpty()) {
        runB6dSeekCheck(shell, b6dDir);
        return;
    }
    const QString b6bDir = qEnvironmentVariable("WANMUSIC_B6B_DRIVER");
    if (!b6bDir.isEmpty()) {
        runB6bGallery(shell, b6bDir);
        return;
    }
    if (qEnvironmentVariableIsSet("WANMUSIC_SHELL_E2E"))
        attach(shell);
}

} // namespace ShellDriver
