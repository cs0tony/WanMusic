// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "PopupProbe.h"
#include "widgets/Config.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWListItem.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWMenu.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/pages/SearchPage.h"
#include "widgets/shell/LyricDialogs.h"
#include "widgets/shell/LyricPageHost.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/PlayQueuePanel.h"
#include "widgets/shell/PlayerOptionsPopup.h"
#include "widgets/shell/ShellChromeProbe.h"
#include "widgets/shell/ShellWindow.h"
#include "widgets/shell/TitleBarWidget.h"
#if defined(Q_OS_MAC)
#include "widgets/controls/QWPopupMacWindow.h"
#endif

// ─────────────────────────── 浮窗交互：浮窗交互类修复验收驱动 ───────────────────────────
// WANMUSIC_FW14_DRIVER=zorder|move|outside|menu|shots（[:目录]）：
//   zorder  — 窗口从属分组（z-order 根修）取证：选项弹层内 combo 下拉
//             ① 结构断言：下拉窗 transientParent == 宿主弹层窗 handle
//             （修复前为 null——两个独立顶层窗层序未定义 = 用户实测被盖根因）；
//             ② 真屏原生探针（ShellChromeProbe fw14ProbeWindowGroup）：
//             宿主弹层 childWindows 注册表含下拉窗（macOS addChildWindow
//             NSWindowAbove 分组在场）+ 二级链（选项弹层→主窗）；
//             ③ 行点击回读：点下拉行 → activated + playerRateIndex 落库 +
//             下拉收 + 宿主弹层仍开（子下拉交互不散宿主）；
//             ④ 深浅实拍（下拉窗 + 宿主弹层窗 + 真屏合成画面）。
//   move    — 拖拽互通 + MovePolicy：标题栏按下豁免（options/queue/menu/
//             volume 按下不散）+ 程序化 setGeometry 步进模拟拖拽：Follow 弹层
//             （options/queue/源下拉/桌面菜单）每步几何随动 ±1px + 逐帧 grab
//             （帧差取证+气泡在场防闪帧）；CloseOnMove（volume）首步即关。
//   outside — 音量浮窗点外关（常开态新语义 + 悬停态）+ 选项/桌面菜单外点关。
//   menu    — 桌面部件菜单 QWPopup 化：窗型断言（非 Qt::Popup + NonActivating
//             属性）/勾选态↔Config 同步/行点击 toggle 落库 + 勾选即收/Esc 收/
//             标题栏按下不散/随窗 Follow/深浅实拍。
//   shots   — 全弹层深浅主题实拍存档（options/queue/volume/combo-in-options/
//             桌面菜单；角透明+中心不透明完整性自检）。
namespace {
void fw14log(const QString &what) { qInfo().noquote() << "[fw14]" << what; }
} // namespace

void ShellWindow::runFw14Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_FW14_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-fw14-shots"));
    QDir().mkpath(dir);
    fw14log(QStringLiteral("driver start %1 -> %2").arg(mode, dir));

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        fw14log(QStringLiteral("CHECK %1 = %2%3")
                    .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                         detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail)));
    };
    const auto waitMs2 = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitUntil = [](const std::function<bool()> &cond, int maxMs) {
        QElapsedTimer t;
        t.start();
        while (!cond() && t.elapsed() < maxMs) {
            QEventLoop loop;
            QTimer::singleShot(30, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return cond();
    };
    const auto clickWidget = [](QWidget *w) {
        if (!w)
            return;
        const QPoint c = w->rect().center();
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(c), w->mapToGlobal(c),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(w, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(c), w->mapToGlobal(c),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w, &release);
        QApplication::processEvents();
    };
    // 点弹层里的第 wantRow 行（QWListItem 子孙链；登录窗口 close ③ 同法）
    const auto clickPopupRow = [clickWidget](QWidget *popupWin, int wantRow) -> bool {
        if (!popupWin)
            return false;
        QWidget *row = nullptr;
        int seen = -1;
        const QList<QWidget *> rows = popupWin->findChildren<QWidget *>();
        for (QWidget *w : rows) {
            if (w->isVisible() && w->height() >= 20 && w->height() <= 44
                && w->metaObject()->className() == QLatin1String("QWListItem")) {
                ++seen;
                if (seen == wantRow) {
                    row = w;
                    break;
                }
            }
        }
        if (!row)
            return false;
        clickWidget(row);
        return true;
    };
    // 弹层窗完整性 grab：保存 + 角透明 + 中心不透明（防空白帧/闪帧取证基线）
    const auto grabPopup = [check, dir](QWidget *popup, const QString &tag) {
        const QImage img = PopupProbe::capture(popup, dir + QStringLiteral("/fw14-"), tag, check);
        if (img.isNull() || img.width() < 8) {
            check(tag + "-image", false);
            return;
        }
        check(tag + "-corner-alpha", img.pixelColor(0, 0).alpha() == 0,
              QStringLiteral("corner=%1").arg(img.pixelColor(0, 0).alpha()));
        check(tag + "-center-opaque",
              img.pixelColor(img.width() / 2, img.height() / 2).alpha() >= 250,
              QStringLiteral("center=%1").arg(
                  img.pixelColor(img.width() / 2, img.height() / 2).alpha()));
    };
    // 标题栏按下（拖拽起点语义）：press+release 投真 TitleBarWidget
    const auto pressTitleBar = [this, clickWidget]() {
        if (m_titleBar)
            clickWidget(m_titleBar);
        QApplication::processEvents();
    };

    const QRect geom0 = geometry();

    // ───────────────────────── zorder ─────────────────────────
    if (mode == QLatin1String("zorder")) {
        QTimer::singleShot(3500, this, [this, check, grabPopup, clickPopupRow,
                                        waitMs2, waitUntil, dir] {
            const QStringList themes = {QStringLiteral("dark"), QStringLiteral("light")};
            for (const QString &theme : themes) {
                const bool dark = theme == QLatin1String("dark");
                QWTheme::instance()->setDark(dark);
                waitMs2(450);
                const QString th = dark ? QStringLiteral("dark") : QStringLiteral("light");

                // ① 开选项弹层（真按钮路径）
                if (!m_playBar || !m_playBar->optionsButton()) {
                    check("options-present", false);
                    QApplication::quit();
                    return;
                }
                m_playBar->optionsButton()->click();
                QApplication::processEvents();
                PlayerOptionsPopup *po = m_playBar->optionsPopup();
                if (!waitUntil([po] { return po && po->isVisible(); }, 2000) || !po) {
                    check(QStringLiteral("options-open-%1").arg(th), false);
                    QApplication::quit();
                    return;
                }
                waitMs2(320);   // 自管入场动画收敛
                check(QStringLiteral("options-open-%1").arg(th), po->isVisible());

                // 二级链结构断言：选项弹层 transientParent = 主窗
                QWindow *poWh = po->windowHandle();
                check(QStringLiteral("options-transientparent-%1").arg(th),
                      poWh && poWh->transientParent() == window()->windowHandle(),
                      QStringLiteral("poTransient=%1 main=%2")
                          .arg(QString::number(quintptr(poWh ? poWh->transientParent()
                                                             : nullptr)))
                          .arg(QString::number(quintptr(window()->windowHandle()))));

                // ② 开页 1 播放倍速下拉（弹层内的选择器）
                const QList<QWComboBox *> combos = po->pageBody(0)->findChildren<QWComboBox *>();
                check(QStringLiteral("combo-present-%1").arg(th), !combos.isEmpty());
                QWComboBox *rateBox = combos.value(0);
                if (!rateBox)
                    continue;
                const int rateBefore = Config::instance()->playerRateIndex();
                rateBox->showPopup();
                QApplication::processEvents();
                if (!waitUntil([rateBox] { return rateBox->isPopupOpen(); }, 2000)) {
                    check(QStringLiteral("combo-open-%1").arg(th), false);
                    continue;
                }
                waitMs2(320);   // combo enter 240ms 收敛
                QWidget *dropWin = rateBox->popupWindow();

                // z-order 根修结构断言：下拉窗 transientParent = 宿主弹层窗
                // （修复前为 null → 与宿主弹层层序未定义 → 被盖）
                check(QStringLiteral("combo-transientparent-%1").arg(th),
                      dropWin && dropWin->windowHandle()
                          && dropWin->windowHandle()->transientParent() == po->windowHandle(),
                      QStringLiteral("dropTransient=%1 poWh=%2")
                          .arg(QString::number(quintptr(
                              dropWin && dropWin->windowHandle()
                                  ? dropWin->windowHandle()->transientParent()
                                  : nullptr)))
                          .arg(QString::number(quintptr(po->windowHandle()))));

                // 重叠上下文：下拉气泡与宿主弹层窗几何相交（两窗有叠盖区，
                // 层序才成为问题）
                if (dropWin) {
                    const int m = static_cast<QWPopup *>(dropWin)->contentMargin();
                    const QRect dropBubble = dropWin->geometry().adjusted(m, m, -m, -m);
                    check(QStringLiteral("combo-overlaps-host-%1").arg(th),
                          dropBubble.intersects(po->geometry()),
                          QStringLiteral("drop=%1,%2 %3x%4 host=%5,%6 %7x%8")
                              .arg(dropBubble.x()).arg(dropBubble.y())
                              .arg(dropBubble.width()).arg(dropBubble.height())
                              .arg(po->x()).arg(po->y()).arg(po->width()).arg(po->height()));
                    grabPopup(dropWin, QStringLiteral("zorder-drop-%1").arg(th));
                }
                grabPopup(po, QStringLiteral("zorder-host-%1").arg(th));

                // 真屏合成画面（QScreen 抓屏含两窗叠盖；无录屏权限时图样
                // 为空——记录失败并保留窗口截图及探针结果）。
                // 先把 rig 主窗前台化激活（真屏后台 Space 下抓屏拍到的是其它
                // Space 的桌面——浮窗交互首轮踩坑后加前台化）
                if (nativeWindowPlatform() && dropWin) {
                    raise();
                    activateWindow();
                    QApplication::processEvents();
                    waitMs2(150);
                    // 抓「rig 窗口所在屏」（多屏/主屏被全屏 Space 占用时主屏
                    // 抓不到应用窗口——浮窗交互首轮真屏实拍踩坑后改锚定窗口屏）
                    if (QScreen *scr = QGuiApplication::screenAt(
                            po->geometry().center())) {
                        const QPixmap shot = scr->grabWindow(0);
                        const bool saved = shot.save(
                            dir + QStringLiteral("/fw14-zorder-screen-%1.png").arg(th));
                        int nonBlack = 0;
                        const QImage simg = shot.toImage();
                        for (int y = 0; y < simg.height() && nonBlack < 100; y += 7)
                            for (int x = 0; x < simg.width() && nonBlack < 100; x += 7)
                                if (simg.pixelColor(x, y).alpha() > 0)
                                    ++nonBlack;
                        check(QStringLiteral("zorder-screen-%1").arg(th),
                              saved && nonBlack >= 100,
                              QStringLiteral("saved=%1 nonBlack=%2（<100=无录屏权限，"
                                             "改用窗口 grab+childWindows 探针证据）")
                                  .arg(saved).arg(nonBlack));
                    }
#ifdef Q_OS_MAC
                    // macOS 分组注册表（z-order 根修的窗口系统侧证据）：
                    // 下拉窗 ∈ 宿主弹层 childWindows；宿主弹层 ∈ 主窗 childWindows
                    const auto probeDrop = fw14ProbeWindowGroup(
                        dropWin->effectiveWinId(), po->effectiveWinId());
                    check(QStringLiteral("combo-childwindow-%1").arg(th),
                          probeDrop.hasNativeWindow && probeDrop.isChildWindow,
                          QStringLiteral("native=%1 isChild=%2 level(c/p)=%3/%4")
                              .arg(probeDrop.hasNativeWindow ? 1 : 0)
                              .arg(probeDrop.isChildWindow ? 1 : 0)
                              .arg(probeDrop.childLevel, 0, 'f', 0)
                              .arg(probeDrop.parentLevel, 0, 'f', 0));
                    const auto probeHost = fw14ProbeWindowGroup(
                        po->effectiveWinId(), effectiveWinId());
                    check(QStringLiteral("options-childwindow-%1").arg(th),
                          probeHost.hasNativeWindow && probeHost.isChildWindow,
                          QStringLiteral("native=%1 isChild=%2")
                              .arg(probeHost.hasNativeWindow ? 1 : 0)
                              .arg(probeHost.isChildWindow ? 1 : 0));
                    // 在屏合成取证（Space 无关）：以下拉窗为参考窗捕获「其屏
                    // 区域内该窗+其下所有窗」——下拉不被盖时合成含下拉自身
                    // 内容；若被宿主弹层盖（修复前的 bug 态）合成中该区域
                    // 就是宿主弹层像素。双主题各存一张（zorder-onscreen-*）。
                    // 注意：宿主进程无「屏幕录制」TCC 授权时合成输出全黑——
                    // 按全黑检测转 SKIP 口径（非 PASS），z-order 判定以探针+
                    // 结构断言为准
                    const QString compPath =
                        dir + QStringLiteral("/fw14-zorder-onscreen-%1.png").arg(th);
                    const bool capOk = qwMacCaptureWindowOnScreen(
                        dropWin->effectiveWinId(), compPath);
                    int compInk = 0;
                    if (capOk) {
                        const QImage cimg(compPath);
                        for (int y = 0; y < cimg.height() && compInk < 32; y += 9)
                            for (int x = 0; x < cimg.width() && compInk < 32; x += 9)
                                if (cimg.pixelColor(x, y).alpha() > 0)
                                    ++compInk;
                    }
                    if (capOk && compInk >= 32)
                        check(QStringLiteral("combo-onscreen-composite-%1").arg(th),
                              true, QStringLiteral("合成含内容（下拉+其下所有窗）"));
                    else
                        fw14log(QStringLiteral("SKIP combo-onscreen-composite-%1 ")
                                    .arg(th)
                                + QStringLiteral("(capOk=%1 compInk=%2 <32=宿主进程无"
                                                 "屏幕录制 TCC 授权，合成全黑——改用 "
                                                 "childWindows 探针+结构断言)")
                                      .arg(capOk ? 1 : 0).arg(compInk));
#endif
                }

                // ③ 行点击回读：点第 2 行 → activated + playerRateIndex 落库
                // + 下拉收 + 宿主弹层仍开（子下拉交互不散宿主）
                int activatedSeen = -1;
                QMetaObject::Connection conn =
                    connect(rateBox, &QComboBox::activated, this,
                            [&activatedSeen](int index) { activatedSeen = index; });
                const int targetRow = qMin(2, rateBox->count() - 1);
                const bool rowHit = dropWin ? clickPopupRow(dropWin, targetRow) : false;
                waitUntil([rateBox] { return !rateBox->isPopupOpen(); }, 1500);
                waitMs2(120);
                check(QStringLiteral("combo-row-activated-%1").arg(th),
                      activatedSeen == targetRow && rowHit,
                      QStringLiteral("activated=%1 target=%2 hit=%3")
                          .arg(activatedSeen).arg(targetRow).arg(rowHit));
                check(QStringLiteral("combo-row-persisted-%1").arg(th),
                      Config::instance()->playerRateIndex() == targetRow,
                      QStringLiteral("playerRateIndex=%1→%2")
                          .arg(rateBefore).arg(Config::instance()->playerRateIndex()));
                check(QStringLiteral("combo-closed-after-row-%1").arg(th),
                      !rateBox->isPopupOpen());
                check(QStringLiteral("host-popup-survives-%1").arg(th), po->isVisible());
                disconnect(conn);

                // 收拾：关选项弹层回默认档
                po->close();
                waitUntil([po] { return !po->isVisible(); }, 1500);
                Config::instance()->set_playerRateIndex(rateBefore);
                waitMs2(150);
            }
            fw14log(QStringLiteral("zorder done"));
            QApplication::quit();
        });
        return;
    }

    // ───────────────────────── move ─────────────────────────
    if (mode == QLatin1String("move")) {
        QTimer::singleShot(3500, this, [this, check, grabPopup, clickWidget, pressTitleBar,
                                        waitMs2, waitUntil, geom0, dir] {
            // offscreen 屏 800x600：主窗（~1140x750）默认居中=标题栏在屏外，
            // widgetAt（QGuiApplication::topLevelAt 先按 screenAt 过滤）拿不到
            // 拖拽 chrome → 先把窗口移到屏内左上再跑（下拉菜单 edge 驱动同款
            // 手法；真屏大窗不受影响）。壳有最小尺寸约束，缩窗不生效，改用
            // 平移；后续每个 case 结束把窗口锚回屏内，防步进漂移出屏后外点
            // 豁免取证失效。
            move(QPoint(4, 4));
            QApplication::processEvents();

            // Follow 弹层随动断言：n 步程序化 setGeometry 步进（模拟拖拽），
            // 每步：① 窗口步进位移 = 指令步长（目标位置本地累计——窗口
            // pos()/geometry() 对 move() 目标存在平台恒定偏置，读回链式步进
            // 会累积偏置）；② 弹层步进位移 = 窗口步进位移（±1px，只断言
            // 有余量的轴——屏界钳制=基座既有设计，被钳轴 desired 越界恒钳
            // 屏内）；③ 逐帧 grab（中心不透明=气泡在场，无空白/闪帧）。
            const auto followCase = [&](const QString &tag, QWPopup *popup,
                                        const QPoint &stepDelta, bool assertX,
                                        bool assertY, int steps = 4) {
                if (!popup || !popup->isVisible()) {
                    check(tag + "-open", false);
                    return;
                }
                QPoint target = pos();
                QPoint prevWin = geometry().topLeft();
                QPoint prevPop = popup->mapToGlobal(QPoint());
                bool geomOk = true, followOk = true, framesOk = true;
                QString detail;
                for (int i = 1; i <= steps; ++i) {
                    target += stepDelta;
                    move(target);
                    QApplication::processEvents();
                    waitMs2(40);   // Move 事件/重排沉降
                    const QPoint win = geometry().topLeft();
                    const QPoint pop = popup->mapToGlobal(QPoint());
                    const QPoint winStep = win - prevWin;
                    const QPoint popStep = pop - prevPop;
                    if (winStep != stepDelta)
                        geomOk = false;
                    if ((assertX && qAbs(popStep.x() - winStep.x()) > 1)
                        || (assertY && qAbs(popStep.y() - winStep.y()) > 1))
                        followOk = false;
                    // 逐帧 grab（内存比对+落盘）：中心不透明=气泡在场（无空白帧）
                    const QImage frame = PopupProbe::foreground(popup).toImage();
                    if (frame.pixelColor(frame.width() / 2, frame.height() / 2).alpha() < 250)
                        framesOk = false;
                    frame.save(dir + QStringLiteral("/fw14-move-%1-step%2.png").arg(tag).arg(i));
                    detail += QStringLiteral("s%1(win +%2,%3 pop +%4,%5 g=%6,%7) ")
                                  .arg(i).arg(winStep.x()).arg(winStep.y())
                                  .arg(popStep.x()).arg(popStep.y())
                                  .arg(pop.x())
                                  .arg(pop.y());
                    prevWin = win;
                    prevPop = pop;
                }
                check(tag + "-window-moved", geomOk, detail.trimmed());
                check(tag + "-follow", followOk, detail.trimmed());
                check(tag + "-frames-solid", framesOk, QStringLiteral("无空白/闪帧"));
            };

            // ① 标题栏按下豁免（拖拽起点不散弹层）+ options Follow
            PlayerOptionsPopup *po = nullptr;
            if (m_playBar && m_playBar->optionsButton()) {
                m_playBar->optionsButton()->click();
                QApplication::processEvents();
                po = m_playBar->optionsPopup();
                waitUntil([po] { return po && po->isVisible(); }, 2000);
                waitMs2(320);
            }
                if (po && po->isVisible()) {
                    pressTitleBar();
                    check("options-titlepress-survives", po->isVisible());
                    // 垂直向上步进、只断言 Y 轴（offscreen 800 宽屏：640 宽
                    // 选项弹层恒右缘钳制，X 无随动余量——屏界钳制=基座既有
                    // 设计；真屏大窗两轴全自由）。起点 (4,68)：y<4 会被平台
                    // 钳制（首步欠步），4 步上行落点仍屏内
                    move(QPoint(4, 68));
                    QApplication::processEvents();
                    followCase(QStringLiteral("options-follow"), po, QPoint(0, -16),
                               false, true);
                    m_playBar->optionsButton()->click();   // 收（或 po->close()）
                    waitUntil([po] { return !po->isVisible(); }, 1500);
                } else {
                    check("options-open", false);
                }
            move(QPoint(4, 4));
            QApplication::processEvents();

            // ② 队列随宿主双轴平移，入场动画结束后逐帧核对全局坐标。
            if (m_playBar && m_playBar->queueButton()) {
                m_playBar->queueButton()->click();
                QApplication::processEvents();
                PlayQueuePanel *pq = m_playBar->queuePanel();
                waitUntil([pq] { return pq && pq->isVisible(); }, 2000);
                waitMs2(650);   // 宽度滑入收敛（600ms 加裕量）
                if (pq && pq->isVisible()) {
                    check("queue-nonactivating",
                          !pq->isWindow() && pq->window() == window() && !pq->windowHandle(),
                          QStringLiteral("flags=%1 type=%2")
                              .arg(int(pq->windowFlags()))
                              .arg(int(pq->windowFlags() & Qt::WindowType_Mask)));
                    pressTitleBar();
                    check("queue-titlepress-survives", pq->isVisible());
                    followCase(QStringLiteral("queue-follow"), pq, QPoint(16, 8),
                               true, true);
                    m_playBar->queueButton()->click();
                    waitUntil([pq] { return !pq->isVisible(); }, 1500);
                } else {
                    check("queue-open", false);
                }
            } else {
                check("queue-present", false);
            }
            move(QPoint(4, 4));
            QApplication::processEvents();

            // ③ 源下拉 Follow（Grabbing 保留的瞬时菜单也随程序化移动随动）
            if (m_sourceBox->count() > 0) {
                m_sourceBox->showPopup();
                QApplication::processEvents();
                if (waitUntil([this] { return m_sourceBox->isPopupOpen(); }, 2000)
                    && m_sourceBox->popupWindow()) {
                    waitMs2(320);
                    check("combo-transientparent-main",
                          m_sourceBox->popupWindow()->windowHandle()
                              && m_sourceBox->popupWindow()->windowHandle()
                                     ->transientParent() == window()->windowHandle(),
                          QStringLiteral("dropTransient=%1")
                              .arg(QString::number(quintptr(
                                  m_sourceBox->popupWindow()
                                      ->windowHandle()
                                      ? m_sourceBox->popupWindow()
                                            ->windowHandle()
                                            ->transientParent()
                                      : nullptr))));
                    followCase(QStringLiteral("combo-follow"),
                               static_cast<QWPopup *>(m_sourceBox->popupWindow()),
                               QPoint(24, 16), true, true);
                    m_sourceBox->hidePopup();
                    waitUntil([this] { return !m_sourceBox->isPopupOpen(); }, 1500);
                } else {
                    check("combo-open", false);
                }
            } else {
                check("combo-items", false);
            }
            move(QPoint(4, 4));
            QApplication::processEvents();

            // ④ 桌面部件菜单 Follow + 标题栏按下不散。垂直步进、只断言 Y 轴
            // （菜单锚在播放条右簇：offscreen 800 宽屏上沿 X 被 alongX 右缘
            // 钳制=基座既有设计；两轴全自由断言已由 combo-follow 覆盖）
            if (m_playBar && m_playBar->desktopButton()) {
                m_playBar->desktopButton()->click();
                QApplication::processEvents();
                QWPopup *menu = m_playBar->desktopPopupProbe();
                if (waitUntil([menu] { return menu && menu->isVisible(); }, 2000)
                    && menu) {
                    waitMs2(120);
                    pressTitleBar();
                    check("menu-titlepress-survives", menu->isVisible());
                    followCase(QStringLiteral("menu-follow"), menu, QPoint(0, 16),
                               false, true);
                    menu->close();
                    waitUntil([menu] { return !menu->isVisible(); }, 1500);
                } else {
                    check("menu-open", false);
                }
            } else {
                check("menu-present", false);
            }
            move(QPoint(4, 4));
            QApplication::processEvents();

            // ⑤ volume CloseOnMove（拖动窗口开始立即关闭）+
            // 标题栏按下不散（按下不是移动；移动才关）
            if (m_playBar && m_playBar->volumePopup()) {
                QWVolumePopup *vp = m_playBar->volumePopup();
                vp->anchorClicked();   // 开 + 常开
                QApplication::processEvents();
                waitUntil([vp] { return vp->isVisible(); }, 1500);
                check("volume-open", vp->isVisible());
                if (vp->isVisible()) {
                    check("volume-policy-closeonmove",
                          vp->movePolicy() == QWPopup::MovePolicy::CloseOnMove);
                    const QPoint tbCenter = m_titleBar
                        ? m_titleBar->mapToGlobal(m_titleBar->rect().center())
                        : QPoint();
                    const QWidget *atTb = QApplication::widgetAt(tbCenter);
                    pressTitleBar();
                    check("volume-titlepress-survives", vp->isVisible(),
                          QStringLiteral("atTitleBar=%1 exempt=%2 popVis=%3 "
                                         "pt=(%4,%5) screens=%6 win=%7")
                              .arg(atTb ? atTb->metaObject()->className()
                                        : QStringLiteral("null"))
                              .arg(vp->landsOnHostDragChrome(tbCenter) ? 1 : 0)
                              .arg(vp->isVisible() ? 1 : 0)
                              .arg(tbCenter.x()).arg(tbCenter.y())
                              .arg(QGuiApplication::screenAt(tbCenter)
                                       ? QGuiApplication::screenAt(tbCenter)->name()
                                       : QStringLiteral("null"))
                              .arg(QRect(pos(), size()).normalized()
                                       .contains(tbCenter) ? 1 : 0));
                    move(pos() + QPoint(24, 16));
                    QApplication::processEvents();
                    waitMs2(40);
                    check("volume-closeonmove", !vp->isVisible(),
                          QStringLiteral("首个 Move 即关（无淡出拖尾）"));
                    move(geom0.topLeft());
                    QApplication::processEvents();
                }
            } else {
                check("volume-present", false);
            }

            move(geom0.topLeft());
            QApplication::processEvents();
            fw14log(QStringLiteral("move done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }

    // ───────────────────────── outside ─────────────────────────
    if (mode == QLatin1String("outside")) {
        QTimer::singleShot(3500, this, [this, check, clickWidget, waitMs2, waitUntil] {
            if (m_playBar && m_playBar->volumePopup() && m_searchInput) {
                QWVolumePopup *vp = m_playBar->volumePopup();
                const auto outsidePress = [this, clickWidget] {
                    clickWidget(m_searchInput);   // 弹窗外真实控件落点
                    QApplication::processEvents();
                };
                // ① 常开态（pinned）外点即关
                vp->anchorClicked();
                QApplication::processEvents();
                waitUntil([vp] { return vp->isVisible(); }, 1500);
                check("outside-volume-pinned-open", vp->isVisible());
                outsidePress();
                check("outside-volume-pinned-close", !vp->isVisible(),
                      QStringLiteral("点浮窗以外任意处也要关闭"));

                // ② 悬停态外点关（既有语义不回归）
                vp->anchorHovered();
                waitMs2(400);   // >320ms hover 节奏
                check("outside-volume-hover-open", vp->isVisible());
                outsidePress();
                check("outside-volume-hover-close", !vp->isVisible());

                // ③ 选项弹层外点关（既有播放器选项语义不回归）
                if (m_playBar->optionsButton()) {
                    m_playBar->optionsButton()->click();
                    QApplication::processEvents();
                    PlayerOptionsPopup *po = m_playBar->optionsPopup();
                    waitUntil([po] { return po && po->isVisible(); }, 2000);
                    waitMs2(200);
                    check("outside-options-open", po && po->isVisible());
                    outsidePress();
                    // 弹层重复关闭不再跳过 120ms 淡出。需要确认动画已收完。
                    check("outside-options-close", po && waitUntil(
                        [po] { return !po->isVisible() && po->windowOpacity() == 0; }, 800));
                }

                // ④ 桌面部件菜单外点关（新 NonActivating 过滤器路径）
                if (m_playBar->desktopButton()) {
                    m_playBar->desktopButton()->click();
                    QApplication::processEvents();
                    QWPopup *menu = m_playBar->desktopPopupProbe();
                    waitUntil([menu] { return menu && menu->isVisible(); }, 2000);
                    check("outside-menu-open", menu && menu->isVisible());
                    outsidePress();
                    check("outside-menu-close", !(menu && menu->isVisible()));
                }
            } else {
                check("outside-pre", false);
            }
            fw14log(QStringLiteral("outside done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }

    // ───────────────────────── menu ─────────────────────────
    if (mode == QLatin1String("menu")) {
        QTimer::singleShot(3500, this, [this, check, grabPopup, clickWidget, clickPopupRow,
                                        pressTitleBar, waitMs2, waitUntil, geom0] {
            const QStringList themes = {QStringLiteral("dark"), QStringLiteral("light")};
            for (const QString &theme : themes) {
                const bool dark = theme == QLatin1String("dark");
                QWTheme::instance()->setDark(dark);
                waitMs2(450);
                const QString th = dark ? QStringLiteral("dark") : QStringLiteral("light");
                if (!m_playBar || !m_playBar->desktopButton()) {
                    check(QStringLiteral("menu-present-%1").arg(th), false);
                    break;
                }
                m_playBar->desktopButton()->click();
                QApplication::processEvents();
                QWPopup *menu = m_playBar->desktopPopupProbe();
                if (!waitUntil([menu] { return menu && menu->isVisible(); }, 2000) || !menu) {
                    check(QStringLiteral("menu-open-%1").arg(th), false);
                    continue;
                }
                waitMs2(120);
                // 窗型断言：NonActivating（窗型=ToolTip——Qt6 ToolTip=
                // Popup|Sheet 含 Popup 位，须比对全类型 + ShowWithoutActivating）
                check(QStringLiteral("menu-nonactivating-%1").arg(th),
                      (menu->windowFlags() & Qt::WindowType_Mask) == Qt::ToolTip
                          && menu->testAttribute(Qt::WA_ShowWithoutActivating),
                      QStringLiteral("flags=%1 type=%2")
                          .arg(int(menu->windowFlags()))
                          .arg(int(menu->windowFlags() & Qt::WindowType_Mask)));
                check(QStringLiteral("menu-transientparent-%1").arg(th),
                      menu->windowHandle()
                          && menu->windowHandle()->transientParent()
                              == window()->windowHandle());
                grabPopup(menu, QStringLiteral("menu-%1").arg(th));

                // 勾选态 ↔ Config 同步（行 0=桌面歌词；行 1=迷你播放器）
                QWMenu *menuBody = m_playBar->desktopMenuProbe();
                QWListItem *lyricsRow = menuBody ? menuBody->item(0) : nullptr;
                QWListItem *miniRow = menuBody ? menuBody->item(1) : nullptr;
                check(QStringLiteral("menu-checksync-%1").arg(th),
                      lyricsRow && lyricsRow->isCheckable()
                          && lyricsRow->isChecked() == Config::instance()->desktopLyricsOn()
                          && miniRow && miniRow->isCheckable()
                          && miniRow->isChecked() == Config::instance()->desktopMiniPlayerOn(),
                      QStringLiteral("lyrics=%1 mini=%2")
                          .arg(lyricsRow && lyricsRow->isChecked() ? 1 : 0)
                          .arg(miniRow && miniRow->isChecked() ? 1 : 0));

                // 行点击 toggle 落库 + 勾选即收（原生菜单同语义）
                const bool lyricsBefore = Config::instance()->desktopLyricsOn();
                clickPopupRow(menu, 0);
                waitMs2(200);
                check(QStringLiteral("menu-row-toggle-%1").arg(th),
                      Config::instance()->desktopLyricsOn() == !lyricsBefore
                          && !menu->isVisible(),
                      QStringLiteral("desktopLyricsOn %1→%2 closed=%3")
                          .arg(lyricsBefore ? 1 : 0)
                          .arg(Config::instance()->desktopLyricsOn() ? 1 : 0)
                          .arg(menu->isVisible() ? 0 : 1));
                // 还原（桌面歌词窗由 DesktopWidgetsController 随 Config 显隐）
                Config::instance()->set_desktopLyricsOn(lyricsBefore);
                waitMs2(200);
            }

            // Esc 收 + 标题栏按下不散 + 随窗 Follow（垂直步进：菜单沿 X 恒
            // 被 alongX 右缘钳制=基座设计，Y 轴有随动余量）
            if (m_playBar && m_playBar->desktopButton()) {
                move(QPoint(4, 4));
                QApplication::processEvents();
                m_playBar->desktopButton()->click();
                QApplication::processEvents();
                QWPopup *menu = m_playBar->desktopPopupProbe();
                if (waitUntil([menu] { return menu && menu->isVisible(); }, 2000) && menu) {
                    waitMs2(120);
                    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                    QApplication::sendEvent(this, &esc);
                    QApplication::processEvents();
                    check("menu-esc-close", !menu->isVisible());

                    m_playBar->desktopButton()->click();
                    QApplication::processEvents();
                    waitUntil([menu] { return menu->isVisible(); }, 1500);
                    pressTitleBar();
                    check("menu-titlepress-survives", menu->isVisible());
                    QPoint target = pos();
                    QPoint prevWin = geometry().topLeft();
                    QPoint prevPop = menu->geometry().topLeft();
                    bool followOk = true;
                    QString detail;
                    for (int i = 1; i <= 4; ++i) {
                        target += QPoint(0, 16);
                        move(target);
                        QApplication::processEvents();
                        waitMs2(40);
                        const QPoint winStep = geometry().topLeft() - prevWin;
                        const QPoint popStep = menu->geometry().topLeft() - prevPop;
                        if (winStep != QPoint(0, 16) || popStep != winStep)
                            followOk = false;
                        detail += QStringLiteral("s%1(win +%2,%3 pop +%4,%5) ")
                                      .arg(i).arg(winStep.x()).arg(winStep.y())
                                      .arg(popStep.x()).arg(popStep.y());
                        prevWin = geometry().topLeft();
                        prevPop = menu->geometry().topLeft();
                    }
                    check("menu-follow", followOk, detail.trimmed());
                    menu->close();
                    waitUntil([menu] { return !menu->isVisible(); }, 1500);
                }
            }
            move(geom0.topLeft());
            QApplication::processEvents();
            fw14log(QStringLiteral("menu done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }

    // ───────────────────────── shots ─────────────────────────
    if (mode == QLatin1String("shots")) {
        QTimer::singleShot(3500, this, [this, check, grabPopup, waitMs2, waitUntil, geom0] {
            const QStringList themes = {QStringLiteral("dark"), QStringLiteral("light")};
            for (const QString &theme : themes) {
                const bool dark = theme == QLatin1String("dark");
                QWTheme::instance()->setDark(dark);
                waitMs2(450);
                const QString th = dark ? QStringLiteral("dark") : QStringLiteral("light");
                resize(qMin(width(), 780), height());   // offscreen 800 宽屏兼容

                // ① 源下拉（主窗锚点）
                if (m_sourceBox->count() > 0) {
                    m_sourceBox->showPopup();
                    QApplication::processEvents();
                    if (waitUntil([this] { return m_sourceBox->isPopupOpen(); }, 2000)) {
                        waitMs2(320);
                        grabPopup(m_sourceBox->popupWindow(),
                                  QStringLiteral("shots-combo-%1").arg(th));
                        m_sourceBox->hidePopup();
                        waitUntil([this] { return !m_sourceBox->isPopupOpen(); }, 1000);
                    }
                }
                waitMs2(120);

                // ② 音量浮窗
                if (m_playBar && m_playBar->volumePopup()) {
                    m_playBar->volumePopup()->anchorClicked();
                    waitUntil([this] { return m_playBar->volumePopup()->isVisible(); }, 1500);
                    waitMs2(200);
                    grabPopup(m_playBar->volumePopup(),
                              QStringLiteral("shots-volume-%1").arg(th));
                    m_playBar->volumePopup()->anchorClicked();
                    waitUntil([this] { return !m_playBar->volumePopup()->isVisible(); }, 1000);
                }
                waitMs2(120);

                // ③ 选项弹层
                if (m_playBar && m_playBar->optionsButton()) {
                    m_playBar->optionsButton()->click();
                    QApplication::processEvents();
                    PlayerOptionsPopup *po = m_playBar->optionsPopup();
                    waitUntil([po] { return po && po->isVisible(); }, 2000);
                    waitMs2(320);
                    grabPopup(po, QStringLiteral("shots-options-%1").arg(th));
                    // ④ 弹层内 combo 下拉（z-order 场景同款实拍）
                    const QList<QWComboBox *> combos =
                        po->pageBody(0)->findChildren<QWComboBox *>();
                    if (!combos.isEmpty()) {
                        combos.first()->showPopup();
                        QApplication::processEvents();
                        if (waitUntil([combos] {
                                return combos.first()->isPopupOpen();
                            }, 2000)) {
                            waitMs2(320);
                            grabPopup(combos.first()->popupWindow(),
                                      QStringLiteral("shots-inpop-combo-%1").arg(th));
                            combos.first()->hidePopup();
                            waitMs2(200);
                        }
                    }
                    po->close();
                    waitUntil([po] { return !po->isVisible(); }, 1500);
                }
                waitMs2(120);

                // ⑤ 队列面板
                if (m_playBar && m_playBar->queueButton()) {
                    m_playBar->queueButton()->click();
                    QApplication::processEvents();
                    PlayQueuePanel *pq = m_playBar->queuePanel();
                    waitUntil([pq] { return pq && pq->isVisible(); }, 2000);
                    waitMs2(450);
                    grabPopup(pq, QStringLiteral("shots-queue-%1").arg(th));
                    m_playBar->queueButton()->click();
                    waitUntil([pq] { return !pq->isVisible(); }, 1500);
                }
                waitMs2(120);

                // ⑥ 桌面部件菜单（首行临时置勾选态：勾选列字形取证，拍后还原）
                if (m_playBar && m_playBar->desktopButton()) {
                    const bool lyricsOn = Config::instance()->desktopLyricsOn();
                    Config::instance()->set_desktopLyricsOn(true);
                    m_playBar->desktopButton()->click();
                    QApplication::processEvents();
                    QWPopup *menu = m_playBar->desktopPopupProbe();
                    waitUntil([menu] { return menu && menu->isVisible(); }, 2000);
                    waitMs2(120);
                    grabPopup(menu, QStringLiteral("shots-menu-%1").arg(th));
                    if (menu)
                        menu->close();
                    waitUntil([menu] { return !menu->isVisible(); }, 1000);
                    Config::instance()->set_desktopLyricsOn(lyricsOn);
                }
                waitMs2(150);
            }
            resize(geom0.size());
            move(geom0.topLeft());
            QApplication::processEvents();
            fw14log(QStringLiteral("shots done"));
            QTimer::singleShot(250, this, [] { QApplication::quit(); });
        });
        return;
    }

    fw14log(QStringLiteral("unknown mode %1").arg(mode));
}
