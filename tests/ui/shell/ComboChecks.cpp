// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "StyleChecks.h"
#include "widgets/shell/LyricOverlayWidget.h"
#include "PopupProbe.h"
#include "widgets/shell/PlayerOptionsPopup.h"
#include "widgets/shell/PlayQueuePanel.h"
#include "widgets/shell/LyricDialogs.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWListItem.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWMenu.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWQrCode.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/ShellWindow.h"

// ─────────────────────────── 下拉菜单：下拉弹层重修验收驱动 ───────────────────────────
// WANMUSIC_DD13_DRIVER=shots|anim|edge|consumers|lifetime（[:目录]）：
//   shots — 弹层应用内实拍 × 深/浅主题 × 单源（真 m_sourceBox，rig 种子）/
//           多源（驱动侧同链 QWComboBox）两数据态；逐像素量测：
//           检查气泡锚距、菜单和文字内距、悬停/选中颜色及四边阴影。
//   lifetime — 反复销毁未展开、选择后及仍展开的选择器，检查所有权和弹窗数量。
//   anim  — 开启 30/150/360ms 后抓取弹层（首采样即满幅气泡 bbox +
//           windowOpacity==1.0，跨时刻逐值恒等=无中间帧）；关 0ms 逻辑/视觉
//           即时全关（原 exit 120ms 全程后仍关无残留）。
//   edge  — 主窗整体移到屏底（贴边）→ 真 m_sourceBox 弹层翻上方几何断言
//           + 沉降后实拍（翻转不破样式）→ 恢复原位。
//   consumers — 全浮窗阴影核验矩阵（13R）：全部 QWPopup 消费方（源下拉/
//           音量浮窗/播放器选项/播放队列）深浅两主题四边量测 + QWDialog 系
//           （歌词主题/样式/登录二维码）无阴影路径证据（角不透明+全覆盖）。
namespace {
void dd13log(const QString &what) { qInfo().noquote() << "[dd13]" << what; }
// 弹层 smoke 单开合取证子程序：开 → 沉降 → 实拍 → 关 → 回调。独立自由函数
// 而非自引用 lambda——定时器链跨栈帧触发，引用声明处局部 std::function 会
// 悬垂（use-after-scope）；无动画语义下开即终态，settleMs 仅为异步稳健等待
void dd13SmokeCycle(QObject *ctx, QWComboBox *combo, const QString &dir,
                    const QString &tag, int settleMs,
                    const std::function<void(const QString &, bool, const QString &)> &check,
                    const std::function<void()> &cont)
{
    combo->showPopup();
    QApplication::processEvents();
    check(QStringLiteral("smoke-open-%1").arg(tag), combo->isPopupOpen(), QString());
    QTimer::singleShot(settleMs, ctx, [ctx, combo, dir, tag, check, cont] {
        if (combo->isPopupOpen()) {
            combo->grab().save(dir + QStringLiteral("/dd13-smoke-%1-anchor.png").arg(tag));
            combo->popupWindow()->grab().save(
                dir + QStringLiteral("/dd13-smoke-%1-popup.png").arg(tag));
            combo->hidePopup();
        }
        check(QStringLiteral("smoke-close-%1").arg(tag), !combo->isPopupOpen(), QString());
        QTimer::singleShot(200, ctx, cont);
    });
}
} // namespace

void ShellWindow::runDd13Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_DD13_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-dd13-shots"));
    QDir().mkpath(dir);
    dd13log(QStringLiteral("driver start %1 -> %2").arg(mode, dir));

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        dd13log(QStringLiteral("CHECK %1 = %2%3")
                    .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                         detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail)));
    };
    const auto waitMs = [this](int ms, const std::function<void()> &cont) {
        QTimer::singleShot(ms, this, cont);
    };

    // 弹层窗实拍 + 阴影四边量测（气泡 bbox vs 阴影 bbox；内存图像保 DPR）。
    const auto shotPopup = [check, dir](QWidget *popup, const QString &tag) {
        const QImage img = PopupProbe::capture(popup, dir + QStringLiteral("/dd13-"), tag, check);
        if (img.isNull()) {
            check(tag + "-image", false, QStringLiteral("load fail"));
            return;
        }
        // 检查菜单描边。下拉列表的四边应等深，桌面部件沿用气泡描边。
        const auto *frame = qobject_cast<QWPopup *>(popup);
        if (frame && qobject_cast<QWMenu *>(frame->content())) {
            const bool combo = qobject_cast<QWComboBox *>(frame->parentWidget()) != nullptr;
            const bool dark = QWTheme::isDark();
            const int alpha = int(255 * (combo ? (dark ? 0.10 : 0.08) : 0.14));
            const int margin = qRound(frame->contentMargin() * img.devicePixelRatio());
            const auto pixel = img.pixelColor(margin, img.height() / 2);
            check(tag + "-border", pixel.alpha() == alpha
                      && pixel.rgb() == (dark ? qRgb(255, 255, 255) : qRgb(0, 0, 0)),
                  pixel.name(QColor::HexArgb));
            if (combo) {
                check(tag + "-uniform-border",
                      pixel == img.pixelColor(img.width() - margin - 1, img.height() / 2)
                      && pixel == img.pixelColor(img.width() / 2, margin)
                      && pixel == img.pixelColor(img.width() / 2, img.height() - margin - 1));
            }
        }
        // 气泡 bbox：alpha≥250 连续域（角部透明）。手动 min/max——
        // QRect 初值 (W,H,-1,-1) 的幻影 right/bottom 会被 united 的 max
        // 永久带进累积（下拉菜单实测：bbox 被撑到 180x170，下/右 extent 恒 0）
        int bMinX = img.width(), bMinY = img.height(), bMaxX = -1, bMaxY = -1;
        for (int y = 0; y < img.height(); ++y) {
            for (int x = 0; x < img.width(); ++x) {
                if (img.pixelColor(x, y).alpha() >= 250) {
                    bMinX = qMin(bMinX, x);
                    bMinY = qMin(bMinY, y);
                    bMaxX = qMax(bMaxX, x);
                    bMaxY = qMax(bMaxY, y);
                }
            }
        }
        if (bMaxX < 0) {
            check(tag + "-bubble-found", false);
            return;
        }
        const QRect bubble(bMinX, bMinY, bMaxX - bMinX + 1, bMaxY - bMinY + 1);
        // 阴影四边比较 alpha >= 4 的可见范围。远场峰值剔除 1 逻辑像素描边。
        const qreal dpr = img.devicePixelRatio();
        const auto toLogical = [dpr](int v) { return qRound(v / dpr); };
        int eT = 0, eB = 0, eL = 0, eR = 0, peak = 0;
        for (int y = 0; y < img.height(); ++y) {
            for (int x = 0; x < img.width(); ++x) {
                const int a = img.pixelColor(x, y).alpha();
                if (a < 4 || a > 120)
                    continue;
                const int dxL = bubble.left() - x;
                const int dxR = x - bubble.right();
                const int dyT = bubble.top() - y;
                const int dyB = y - bubble.bottom();
                if (dyT > 0 && dyT >= dyB && dxL <= 0 && dxR <= 0)
                    eT = qMax(eT, dyT);
                if (dyB > 0 && dyB > dyT && dxL <= 0 && dxR <= 0)
                    eB = qMax(eB, dyB);
                if (dxL > 0 && dxL >= dxR && dyT <= 0 && dyB <= 0)
                    eL = qMax(eL, dxL);
                if (dxR > 0 && dxR > dxL && dyT <= 0 && dyB <= 0)
                    eR = qMax(eR, dxR);
                // 远场峰值 = 气泡 bbox 外、距 bbox≥2px 的像素（剔 1px 描边叠印环）
                const bool outside = dxL > 0 || dxR > 0 || dyT > 0 || dyB > 0;
                const int outDist = qMax(qMax(dxL, dxR), qMax(dyT, dyB));
                if (outside && outDist > qRound(dpr))
                    peak = qMax(peak, a);
            }
        }
        const int top = toLogical(eT), bottom = toLogical(eB);
        const int left = toLogical(eL), right = toLogical(eR);
        check(tag + "-shadow-offset-sym",
              left == right && bottom > top && bottom - top <= 3 && bottom <= 11,
              QStringLiteral("top=%1 bottom=%2 left=%3 right=%4")
                  .arg(top).arg(bottom).arg(left).arg(right));
        check(tag + "-shadow-present", top > 0 && bottom > 0 && left > 0 && right > 0);
        check(tag + "-shadow-soft", peak > 0 && peak <= 16, QString::number(peak));

        // 从描边外沿到窗边逐圈采样：左右等深，四边均贴边起渐变且收至透明。
        const int margin = qRound(static_cast<QWPopup *>(popup)->contentMargin() * dpr);
        const auto fades = [margin](const auto &alpha) {
            int previous = alpha(margin - 1);
            if (previous <= 0 || previous > 16)
                return false;
            int drops = 0;
            for (int i = margin - 2; i >= 0; --i) {
                const int a = alpha(i);
                if (a > previous)
                    return false;
                drops += a < previous;
                previous = a;
            }
            return previous == 0 && drops >= 4;
        };
        const int w = img.width(), h = img.height();
        bool symmetric = true;
        for (int x = 0; x < margin; ++x)
            symmetric &= img.pixelColor(x, h / 2).alpha() == img.pixelColor(w - 1 - x, h / 2).alpha();
        check(tag + "-shadow-falloff", symmetric
              && fades([&](int i) { return img.pixelColor(i, h / 2).alpha(); })
              && fades([&](int i) { return img.pixelColor(w / 2, i).alpha(); })
              && fades([&](int i) { return img.pixelColor(w / 2, h - 1 - i).alpha(); }));
        check(tag + "-transparent-corners", img.pixelColor(0, 0).alpha() == 0
              && img.pixelColor(w - 1, 0).alpha() == 0 && img.pixelColor(0, h - 1).alpha() == 0
              && img.pixelColor(w - 1, h - 1).alpha() == 0);
    };

    // QDrop 几何断言：气泡 vs 锚点 + 行几何（QWMenu 内 QWListItem）
    const auto assertGeometry = [check](QWComboBox *combo, int expectRows) {
        QWidget *popup = combo->popupWindow();
        if (!popup || !combo->isPopupOpen()) {
            check("geom-popup-open", false);
            return;
        }
        const int m = static_cast<QWPopup *>(popup)->contentMargin();
        const QRect bubble = PopupProbe::bubbleGlobal(popup);
        const QRect ag(combo->mapToGlobal(QPoint(0, 0)), combo->size());
        check("geom-bubble-width=anchor", bubble.width() == ag.width(),
              QStringLiteral("bubble=%1 anchor=%2").arg(bubble.width()).arg(ag.width()));
        check("geom-bubble-h=rows*30+8", bubble.height() == expectRows * 30 + 8,
              QStringLiteral("h=%1 expect=%2").arg(bubble.height()).arg(expectRows * 30 + 8));
        check("geom-gap6-below", qAbs(bubble.top() - (ag.bottom() + 1 + 6)) <= 1,
              QStringLiteral("bubbleTop=%1 anchorBottom+7=%2")
                  .arg(bubble.top()).arg(ag.bottom() + 7));
        // 行几何（弹层窗坐标）：外距 4、行高 30、行内水平边距 9
        const QList<QWListItem *> rows = popup->findChildren<QWListItem *>();
        int okRows = 0, idx = 0;
        for (QWListItem *row : rows) {
            if (!row->isVisible())
                continue;
            const QPoint rp = row->mapTo(popup, QPoint(0, 0));
            const bool ok = rp.x() == m + 4 && rp.y() == m + 4 + idx * 30
                            && row->height() == 30
                            && row->width() == bubble.width() - 8
                            && row->lastTitleRect() == row->rect().adjusted(9, 0, -9, 0)
                            && row->pillShape() == 6;
            if (ok)
                ++okRows;
            else
                check("geom-row", false,
                      QStringLiteral("row%1@%2,%3 %4x%5 (m=%6)")
                          .arg(idx).arg(rp.x()).arg(rp.y()).arg(row->width())
                          .arg(row->height()).arg(m));
            ++idx;
        }
        check("geom-rows-30pad4", okRows == expectRows && idx == expectRows,
              QStringLiteral("ok=%1 expect=%2").arg(okRows).arg(expectRows));
    };

    // 选中胶囊取色（当前行 pill 左段采样 = AccentSoft）+ hover 垫（Hover）
    const auto sampleRowColor = [check](QWidget *popup, int rowIndex,
                                        const QString &tag, QWTheme::Role expect) {
        const QList<QWListItem *> rows = popup->findChildren<QWListItem *>();
        QWListItem *row = nullptr;
        int seen = -1;
        for (QWListItem *r : rows) {
            if (r->isVisible()) {
                ++seen;
                if (seen == rowIndex) {
                    row = r;
                    break;
                }
            }
        }
        if (!row) {
            check(tag + "-row-found", false);
            return;
        }
        const QImage img = popup->grab().toImage();
        const qreal dpr = img.devicePixelRatio();
        const QPoint s = row->mapTo(popup, QPoint(4, row->height() / 2));
        const QColor got = img.pixelColor(int(s.x() * dpr), int(s.y() * dpr));
        // token 多为半透明垫（AccentSoft 16%α / Hover 6%α）——先按气泡底
        // 合成到不透明域再比对（got = 实拍即合成色）
        QColor want = QWTheme::instance()->color(expect);
        if (want.alpha() < 255) {
            const QColor bg = QWTheme::instance()->color(QWTheme::Role::BubbleBg);
            const qreal wa = want.alphaF();
            want = QColor(int(want.red() * wa + bg.red() * (1 - wa)),
                          int(want.green() * wa + bg.green() * (1 - wa)),
                          int(want.blue() * wa + bg.blue() * (1 - wa)));
        }
        check(tag,
              qAbs(got.red() - want.red()) <= 6 && qAbs(got.green() - want.green()) <= 6
                  && qAbs(got.blue() - want.blue()) <= 6,
              QStringLiteral("@%1,%2 got=%3 want=%4")
                  .arg(s.x()).arg(s.y()).arg(got.name()).arg(want.name()));
    };

    if (mode == QLatin1String("lifetime")) {
        QTimer::singleShot(1000, this, [this, check] {
            const auto popupCount = [] {
                int count = 0;
                for (auto *w : QApplication::allWidgets())
                    if (qobject_cast<QWPopup *>(w))
                        ++count;
                return count;
            };
            const int baseline = popupCount();
            for (const QString &state : {QStringLiteral("unused"), QStringLiteral("selected"),
                                         QStringLiteral("open")}) {
                int released = 0, exercised = 0;
                for (int i = 0; i < 20; ++i) {
                    QPointer<QWidget> popup;
                    QPointer<QWMenu> menu;
                    QPointer<QProxyStyle> proxy;
                    {
                        QWidget form(this);
                        auto *combo = new QWComboBox(&form);
                        combo->addItem_("A", 1);
                        combo->addItem_("B", 2);
                        popup = combo->popupWindow();
                        menu = popup->findChild<QWMenu *>();
                        proxy = combo->findChild<QProxyStyle *>();
                        bool ok = popup->isWindow() && popup->windowType() == Qt::Popup
                                  && menu && proxy && popupCount() == baseline + 1;
                        if (state != "unused") {
                            form.show();
                            combo->showPopup();
                            QApplication::processEvents();
                            ok &= combo->isPopupOpen() && QApplication::activePopupWidget() == popup;
                            if (state == "selected" && menu) {
                                QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
                                QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                                QApplication::sendEvent(menu, &down);
                                QApplication::sendEvent(menu, &enter);
                                ok &= combo->currentIndex() == 1 && !combo->isPopupOpen();
                            }
                        }
                        exercised += ok;
                    }
                    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                    released += !popup && !menu && !proxy && !QApplication::activePopupWidget()
                        && popupCount() == baseline;
                }
                check(state + "-exercised", exercised == 20, QString::number(exercised));
                check(state + "-released", released == 20,
                      QStringLiteral("released=%1 popup=%2->%3")
                          .arg(released).arg(baseline).arg(popupCount()));
            }
            QApplication::quit();
        });
        return;
    }

    if (mode == QLatin1String("shots")) {
        QTimer::singleShot(3500, this, [this, check, shotPopup, assertGeometry, sampleRowColor, dir] {
            QWComboBox multi(this);
            for (const auto &item : {QStringLiteral("甲源音乐"), QStringLiteral("乙源音乐"),
                                     QStringLiteral("丙源音乐"), QStringLiteral("丁源音乐")})
                multi.addItem_(item, item);
            multi.move(340, 210);
            multi.setFixedWidth(160);
            multi.show();
            check("single-items", m_sourceBox->count() >= 1, QString::number(m_sourceBox->count()));
            for (bool dark : {true, false}) {
                QWTheme::instance()->setDark(dark);
                QApplication::processEvents();
                const QString theme = dark ? QStringLiteral("dark") : QStringLiteral("light");
                for (QWComboBox *combo : {&multi, m_sourceBox}) {
                    const QString tag = (combo == &multi ? "multi-" : "single-") + theme;
                    combo->showPopup();
                    QApplication::processEvents();
                    check(tag + "-open", combo->isPopupOpen());
                    if (!combo->isPopupOpen())
                        continue;
                    QWidget *popup = combo->popupWindow();
                    shotPopup(popup, "combo-" + tag);
                    assertGeometry(combo, combo == &multi ? 4 : combo->count());
                    if (combo == &multi) {
                        check(tag + "-anchor-open", combo->grab().save(
                                  dir + "/dd13-anchor-open-" + theme + ".png"));
                        auto *menu = popup->findChild<QWMenu *>();
                        QWListItem *row = menu ? menu->item(1) : nullptr;
                        check(tag + "-hover-row", row && row->isVisible());
                        if (row) {
                            QEnterEvent enter(QPointF(4, 15), QPointF(4, 15),
                                              row->mapToGlobal(QPoint(4, 15)));
                            QApplication::sendEvent(row, &enter);
                            sampleRowColor(popup, 1, "hover-pad-" + theme, QWTheme::Role::Hover);
                            QEvent leave(QEvent::Leave);
                            QApplication::sendEvent(row, &leave);
                        }
                        sampleRowColor(popup, 0, "selected-pill-" + theme, QWTheme::Role::AccentSoft);
                    }
                    combo->hidePopup();
                    QApplication::processEvents();
                    check(tag + "-closed", !combo->isPopupOpen());
                    if (combo == &multi)
                        check(tag + "-anchor-closed", combo->grab().save(
                                  dir + "/dd13-anchor-closed-" + theme + ".png"));
                }
            }
            dd13log(QStringLiteral("shots done"));
            QApplication::quit();
        });
        return;
    }

    if (mode == QLatin1String("anim")) {
        QTimer::singleShot(3500, this, [this, check, waitMs, dir] {
            auto *combo = new QWComboBox(this);
            combo->addItem_(QStringLiteral("动画源一"), QStringLiteral("1"));
            combo->addItem_(QStringLiteral("动画源二"), QStringLiteral("2"));
            combo->addItem_(QStringLiteral("动画源三"), QStringLiteral("3"));
            combo->move(340, 210);
            combo->show();
            QApplication::processEvents();
            combo->showPopup();
            QApplication::processEvents();
            QWidget *popup = combo->popupWindow();
            check("anim-open", combo->isPopupOpen() && popup);
            // 帧取证：grab 实拍 → 量 alpha≥250 bbox 宽（逻辑 px）。
            // 检查弹层从第一帧起保持最终尺寸和透明度，关闭后立即不可见。
            const auto frame = [this, check, popup, dir](int t) -> int {
                if (!popup || !popup->isVisible())
                    return -1;
                const QString path = dir + QStringLiteral("/dd13-anim-%1.png").arg(t);
                const QPixmap pm = popup->grab();
                pm.save(path);
                const QImage img = pm.toImage();
                int minx = img.width(), maxx = -1;
                for (int y = 0; y < img.height(); ++y)
                    for (int x = 0; x < img.width(); ++x)
                        if (img.pixelColor(x, y).alpha() >= 250) {
                            minx = qMin(minx, x);
                            maxx = qMax(maxx, x);
                        }
                const int w = (maxx >= minx)
                                  ? qRound((maxx - minx + 1) / img.devicePixelRatio())
                                  : -1;
                check(QStringLiteral("anim-frame-%1").arg(t), w > 0,
                      QStringLiteral("paintedBubbleW=%1 opacity=%2")
                          .arg(w).arg(popup->windowOpacity(), 0, 'f', 3));
                return w;
            };
            waitMs(30, [this, check, frame, waitMs, popup, combo, dir] {
                // 首采样即终态：气泡 bbox 已满幅、窗口透明度已 1.0
                //（原动画版此处断言 opacity<1.0 的中间帧——撤动画后反例）
                const int w30 = frame(30);
                check("anim-open-first-final",
                      w30 > 0 && popup->windowOpacity() == 1.0,
                      QStringLiteral("w=%1 op=%2")
                          .arg(w30).arg(popup->windowOpacity(), 0, 'f', 3));
                waitMs(120, [this, check, frame, waitMs, popup, combo, dir, w30] {
                    // 150ms 复采样：几何/透明度与首采样逐值一致（无过渡帧）
                    const int w150 = frame(150);
                    check("anim-open-steady-mid",
                          w150 == w30 && popup->windowOpacity() == 1.0,
                          QStringLiteral("w30=%1 w150=%2 op=%3")
                              .arg(w30).arg(w150).arg(popup->windowOpacity(), 0, 'f', 3));
                    waitMs(210, [this, check, frame, waitMs, popup, combo, dir, w30] {
                        // 360ms ≥ 原 enter 240ms 动画全程：仍与首帧同一终态
                        // ——原动画应完成的时刻亦无任何变化 = 全程无动画帧
                        const int w360 = frame(360);
                        check("anim-open-steady-settled",
                              combo->isPopupOpen() && w360 == w30
                                  && popup->windowOpacity() == 1.0,
                              QStringLiteral("w30=%1 w360=%2 op=%3")
                                  .arg(w30).arg(w360).arg(popup->windowOpacity(), 0, 'f', 3));
                        // —— 关闭：即撤（0ms 已不可见、无出场淡出帧）——
                        combo->hidePopup();
                        QApplication::processEvents();
                        check("anim-close-instant-logic", !combo->isPopupOpen());
                        check("anim-close-instant-visual", !popup->isVisible());
                        check("anim-close-instant-opacity",
                              popup->windowOpacity() == 1.0,
                              QStringLiteral("op=%1")
                                  .arg(popup->windowOpacity(), 0, 'f', 3));
                        waitMs(120, [this, check, waitMs, popup, combo] {
                            // 延迟复查关闭状态：无残留可见窗口
                            check("anim-close-done", !popup->isVisible());
                            check("anim-close-logic-still-closed", !combo->isPopupOpen());
                            dd13log(QStringLiteral("anim done"));
                            QApplication::quit();
                        });
                    });
                });
            });
        });
        return;
    }

    if (mode == QLatin1String("smoke")) {
        // 深浅主题分别打开并截图，等待控件可见后立即关闭。
        QTimer::singleShot(3500, this, [this, check, dir] {
            auto *combo = new QWComboBox(this);
            combo->addItem_(QStringLiteral("甲源音乐"), QStringLiteral("a"));
            combo->addItem_(QStringLiteral("乙源音乐"), QStringLiteral("b"));
            combo->addItem_(QStringLiteral("丙源音乐"), QStringLiteral("c"));
            combo->move(340, 210);
            combo->setFixedWidth(160);
            combo->show();
            QApplication::processEvents();
            // 深色单开合（开→拍→关 <2s）
            dd13SmokeCycle(this, combo, dir, QStringLiteral("dark"), 320, check,
                           [this, check, dir, combo] {
                               // 切浅色（shots 同款 450ms 主题沉降）→ 浅色单开合
                               QWTheme::instance()->setDark(false);
                               QTimer::singleShot(450, this, [this, check, dir, combo] {
                                   dd13SmokeCycle(this, combo, dir,
                                                  QStringLiteral("light"), 320, check,
                                                  [] {
                                                      dd13log(QStringLiteral("smoke done"));
                                                      QApplication::quit();
                                                  });
                               });
                           });
        });
        return;
    }

    if (mode == QLatin1String("edge")) {
        QTimer::singleShot(3500, this, [this, check, shotPopup, dir] {
            QScreen *screen = QGuiApplication::primaryScreen();
            const QRect av = screen ? screen->availableGeometry() : QRect();
            if (av.isNull() || m_sourceBox->count() < 1) {
                check("edge-pre", false);
                QApplication::quit();
                return;
            }
            const QRect geom0 = geometry();
            // offscreen/小屏兼容：窗口先缩进可用区（真屏大窗不受影响）
            resize(qMin(width(), av.width() - 8), qMin(height(), av.height() - 8));
            QApplication::processEvents();
            // 主窗整体贴屏底（= 用户拖窗到屏边场景）；驱动侧 combo 落窗内
            // 屏底锚点（真 sourceBox 固定侧栏上部、贴不到屏边——登录窗口 flip 同法）
            move(geom0.x(), av.bottom() + 1 - height());
            QApplication::processEvents();
            auto *edgeCombo = new QWComboBox(this);
            edgeCombo->addItem_(QStringLiteral("甲源"), QStringLiteral("a"));
            edgeCombo->addItem_(QStringLiteral("乙源"), QStringLiteral("b"));
            edgeCombo->addItem_(QStringLiteral("丙源"), QStringLiteral("c"));
            edgeCombo->move(320, mapFromGlobal(QPoint(0, av.bottom() - 44)).y());
            edgeCombo->show();
            QApplication::processEvents();
            edgeCombo->showPopup();
            QApplication::processEvents();
            if (edgeCombo->isPopupOpen() && edgeCombo->popupWindow()) {
                const int m = static_cast<QWPopup *>(edgeCombo->popupWindow())->contentMargin();
                const QRect bg = edgeCombo->popupWindow()->geometry()
                                     .adjusted(m, m, -m, -m);
                const QRect ag(edgeCombo->mapToGlobal(QPoint(0, 0)), edgeCombo->size());
                check("edge-flip-above", bg.bottom() <= ag.top() - 6,
                      QStringLiteral("bubbleBottom=%1 anchorTop=%2")
                          .arg(bg.bottom()).arg(ag.top()));
                check("edge-on-screen", bg.top() >= av.top() && bg.left() >= av.left()
                                            && bg.right() <= av.right(),
                      QStringLiteral("bubble=%1x%2@%3,%4").arg(bg.width())
                          .arg(bg.height()).arg(bg.x()).arg(bg.y()));
                QTimer::singleShot(320, this, [this, check, shotPopup, dir, geom0, edgeCombo] {
                    if (edgeCombo->isPopupOpen() && edgeCombo->popupWindow())
                        shotPopup(edgeCombo->popupWindow(), QStringLiteral("edge-flip"));
                    edgeCombo->hidePopup();
                    QTimer::singleShot(200, this, [this, geom0, edgeCombo] {
                        edgeCombo->deleteLater();
                        move(geom0.topLeft());
                        resize(geom0.size());
                        QTimer::singleShot(250, this, [] {
                            dd13log(QStringLiteral("edge done"));
                            QApplication::quit();
                        });
                    });
                });
            } else {
                edgeCombo->deleteLater();
                move(geom0.topLeft());
                QApplication::quit();
            }
        });
        return;
    }

    if (mode == QLatin1String("consumers")) {
        // 两种主题下覆盖所有 QWPopup 浮层，另验 QWDialog 无阴影。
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
                QTimer::singleShot(60, &loop, &QEventLoop::quit);
                loop.exec();
            }
            return cond();
        };
        // QWDialog 系取证：grab + 外框整齐断言。QWDialog = 半透明圆角窗
        // （四角透明防白方底，QWDialogs.cpp 显式设计）+ 无阴影路径 → 灰带
        // 不可能出现；断言改为证明「框 bbox 四边内缩对称 ≤2px + 框外 ≥2px
        // 零浮墨」= 无阴影漂浮/单边带（与 QWPopup 灰带同症状逐反证）。
        const auto shotDialog = [check, dir](QWidget *dlg, const QString &tag) {
            const QString path = dir + QStringLiteral("/dd13-dialog-%1.png").arg(tag);
            const QPixmap pm = dlg->grab();
            check(tag + "-grab", pm.save(path), path);
            const QImage img = pm.toImage();
            if (img.isNull()) {
                check(tag + "-image", false);
                return;
            }
            int minX = img.width(), minY = img.height(), maxX = -1, maxY = -1;
            int floatInk = 0;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x) {
                    const int a = img.pixelColor(x, y).alpha();
                    if (a >= 250) {
                        minX = qMin(minX, x); minY = qMin(minY, y);
                        maxX = qMax(maxX, x); maxY = qMax(maxY, y);
                    }
                }
            if (maxX < 0) {
                check(tag + "-frame-found", false);
                return;
            }
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x) {
                    const bool outside = x < minX - 2 || x > maxX + 2
                                         || y < minY - 2 || y > maxY + 2;
                    if (outside && img.pixelColor(x, y).alpha() > 0)
                        ++floatInk;
                }
            const int insetL = minX, insetT = minY;
            const int insetR = img.width() - 1 - maxX, insetB = img.height() - 1 - maxY;
            check(tag + "-frame-symmetric",
                  qAbs(insetL - insetR) <= 2 && qAbs(insetT - insetB) <= 2
                      && insetL <= 2 && insetR <= 2 && insetT <= 2 && insetB <= 2,
                  QStringLiteral("inset L/R/T/B=%1/%2/%3/%4 img=%5x%6")
                      .arg(insetL).arg(insetR).arg(insetT).arg(insetB)
                      .arg(img.width()).arg(img.height()));
            check(tag + "-no-floating-ink", floatInk == 0,
                  QStringLiteral("outsideInk=%1 (0=无阴影漂浮/灰带同症状)")
                      .arg(floatInk));
        };
        QTimer::singleShot(3500, this, [this, check, shotPopup, shotDialog, waitMs2,
                                        waitUntil, dir] {
            const QStringList themes = {QStringLiteral("dark"), QStringLiteral("light")};
            for (const QString &theme : themes) {
                QWTheme::instance()->setDark(theme == QLatin1String("dark"));
                waitMs2(450);   // 主题 token/repaint 沉降
                const bool dark = theme == QLatin1String("dark");
                const QString th = dark ? QStringLiteral("dark") : QStringLiteral("light");

                // ① 音乐源下拉（真 m_sourceBox）
                m_sourceBox->showPopup();
                if (waitUntil([this] { return m_sourceBox->isPopupOpen(); }, 2000)) {
                    waitMs2(320);
                    shotPopup(m_sourceBox->popupWindow(),
                              QStringLiteral("consumer-combo-%1").arg(th));
                    m_sourceBox->hidePopup();
                    waitUntil([this] { return !m_sourceBox->popupWindow()->isVisible(); }, 1000);
                } else {
                    check(QStringLiteral("consumer-combo-%1-open").arg(th), false);
                }
                waitMs2(150);

                // ② 音量浮窗（真播放条实例）
                if (m_playBar && m_playBar->volumePopup()) {
                    m_playBar->volumePopup()->anchorClicked();   // 开 + 常开
                    waitUntil([this] { return m_playBar->volumePopup()->isVisible(); }, 1500);
                    waitMs2(250);
                    shotPopup(m_playBar->volumePopup(),
                              QStringLiteral("consumer-volume-%1").arg(th));
                    m_playBar->volumePopup()->anchorClicked();   // 收起
                    waitUntil([this] { return !m_playBar->volumePopup()->isVisible(); }, 1000);
                } else {
                    check(QStringLiteral("consumer-volume-%1-present").arg(th), false);
                }
                waitMs2(150);

                // ③ 播放器选项弹层（真按钮路径建弹层）
                if (m_playBar && m_playBar->optionsButton()) {
                    m_playBar->optionsButton()->click();
                    auto *po = m_playBar->optionsPopup();
                    if (waitUntil([po] { return po && po->isVisible(); }, 2000) && po) {
                        waitMs2(320);   // 自管入场动画收敛
                        shotPopup(po, QStringLiteral("consumer-options-%1").arg(th));
                        po->close();
                        waitUntil([po] { return !po->isVisible(); }, 1000);
                    } else {
                        check(QStringLiteral("consumer-options-%1-open").arg(th), false);
                    }
                } else {
                    check(QStringLiteral("consumer-options-%1-present").arg(th), false);
                }
                waitMs2(150);

                // ④ 播放队列面板（真按钮路径建弹层）
                if (m_playBar && m_playBar->queueButton()) {
                    m_playBar->queueButton()->click();
                    auto *pq = m_playBar->queuePanel();
                    if (waitUntil([pq] { return pq && pq->isVisible(); }, 2000) && pq) {
                        waitMs2(550);
                        shotPopup(pq, QStringLiteral("consumer-queue-%1").arg(th));
                        pq->close();
                        waitUntil([pq] { return !pq->isVisible(); }, 1000);
                    } else {
                        check(QStringLiteral("consumer-queue-%1-open").arg(th), false);
                    }
                } else {
                    check(QStringLiteral("consumer-queue-%1-present").arg(th), false);
                }
                waitMs2(150);

                // ⑤ 桌面部件菜单
                if (m_playBar && m_playBar->desktopButton()) {
                    m_playBar->desktopButton()->click();
                    QApplication::processEvents();
                    auto *menu = m_playBar->desktopPopupProbe();
                    shotPopup(menu, QStringLiteral("consumer-menu-%1").arg(th));
                    const auto *content = m_playBar->desktopMenuProbe();
                    check(QStringLiteral("desktop-menu-geometry-%1").arg(th),
                          content && content->layout()->contentsMargins() == QMargins(6, 6, 6, 6)
                          && content->item(0) && content->item(0)->pillShape() == 8);
                    if (menu)
                        menu->close();
                } else {
                    check(QStringLiteral("consumer-menu-%1-present").arg(th), false);
                }
            }

            // —— QWDialog 系（不透明窗、无阴影路径证据）——
            QWTheme::instance()->setDark(true);
            waitMs2(300);
            m_lyricThemeDialog->refreshRows();
            m_lyricThemeDialog->openInWindow();
            waitUntil([this] { return m_lyricThemeDialog->isVisible(); }, 2000);
            waitMs2(250);
            shotDialog(m_lyricThemeDialog, QStringLiteral("lyric-theme"));
            m_lyricThemeDialog->reject();
            waitMs2(200);

            openLyricPage();
            waitUntil([this] { return m_lyricOverlay->isOpen(); }, 2000);
            m_lyricHost->setStyleOpen(true);
            waitMs2(250);
            auto *stylePanel = StyleChecks::item(m_lyricHost, "lyricStylePanel");
            check("lyric-style-grab", stylePanel && m_lyricHost->grab().save(dir + "/dd13-dialog-lyric-style.png"));
            check("lyric-style-frame-symmetric", stylePanel
                  && qAbs(2 * stylePanel->x() + stylePanel->width() - m_lyricHost->width()) <= 2
                  && qAbs(2 * stylePanel->y() + stylePanel->height() - m_lyricHost->height()) <= 2);
            check("lyric-style-in-scene", stylePanel && !m_lyricHost->isWindow()
                  && m_lyricHost->findChildren<QQuickWidget *>().size() == 1);
            closeLyricPage();
            waitUntil([this] { return !m_lyricOverlay->active(); }, 2000);

            // 登录二维码弹窗：驱动侧使用相同路径（ShellWindow signInPrompt 分支
            // 同构：QWDialog + QWQrCode + hint QLabel）
            {
                auto *d = new QWDialog(this);
                d->setTitle(QStringLiteral("登录 · 驱动验证源"));
                auto *code = new QWQrCode(d);
                code->setQrText(QStringLiteral("https://wanmusic.test/qr-dd13-consumers"));
                auto *wrap = new QVBoxLayout;
                wrap->addWidget(code, 0, Qt::AlignCenter);
                d->contentLayout()->addLayout(wrap);
                auto *hint = new QLabel(QStringLiteral("用 App 扫码登录"), d);
                hint->setAlignment(Qt::AlignCenter);
                hint->setStyleSheet(QStringLiteral("color: %1;")
                                        .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
                d->contentLayout()->addWidget(hint);
                d->openInWindow();
                waitUntil([d] { return d->isVisible(); }, 2000);
                waitMs2(250);
                shotDialog(d, QStringLiteral("login-qr"));
                d->reject();
                d->deleteLater();
            }

            waitMs2(200);
            dd13log(QStringLiteral("consumers done"));
            QApplication::quit();
        });
        return;
    }
    dd13log(QStringLiteral("unknown mode %1").arg(mode));
}
