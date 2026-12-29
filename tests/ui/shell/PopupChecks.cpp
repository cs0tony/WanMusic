// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "PopupProbe.h"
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
#include "widgets/shell/ShellWindow.h"

// ─────────────────────────── 登录窗口：浮层基座验收驱动 ───────────────────────────
// WANMUSIC_QP5_DRIVER=shots|close|flip（[:目录]）：
//   shots  — combo/音量弹层应用内实拍（grab 弹层独立窗）+ 角部 alpha/气泡
//            不透明/单层轮廓（中线扫描 alpha≥250 连续段恰 1）/阴影环断言，
//            深/浅两主题各一轮；
//   close  — 关闭语义逐项：程序化 / Esc（Grabbing 直达 & NonActivating 过滤
//            器）/ 外点（NonActivating 过滤器；常开态豁免）/ 宿主 hide / 行
//            点击 activated 契约；
//   flip   — 锚点贴屏边翻转：窗口压屏底 → combo 弹层翻上方；窗口压屏顶 →
//            音量浮层翻下方；几何断言 + 实拍。

namespace {
void qp5log(const QString &what) { qInfo().noquote() << "[qp5]" << what; }
} // namespace

void ShellWindow::runQp5Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_QP5_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-qp5-shots"));
    qp5log(QStringLiteral("driver start %1 -> %2").arg(mode, dir));

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        qp5log(QStringLiteral("CHECK %1 = %2%3")
                   .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                        detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail)));
    };
    const auto shotPopup = PopupProbe::outlineCheck(dir + QStringLiteral("/qp5-"), check);
    if (mode == QLatin1String("shots")) {
        QTimer::singleShot(3500, this, [this, check, shotPopup, dir] {
            QWTheme::instance()->setDark(true);
            check("combo-items", m_sourceBox->count() > 0);
            // 深色模式下打开下拉菜单，等待异步显示。
            m_sourceBox->showPopup();
            QApplication::processEvents();
            check("combo-open", m_sourceBox->isPopupOpen());
            QTimer::singleShot(320, this, [this, check, shotPopup, dir] {
                if (m_sourceBox->isPopupOpen()) {
                    shotPopup(m_sourceBox->popupWindow(), QStringLiteral("combo-dark"));
                    m_sourceBox->hidePopup();
                }
            // —— 深色：音量浮层（真实实例 = 播放条同款）——
            if (m_playBar && m_playBar->volumePopup()) {
                m_playBar->volumePopup()->anchorClicked();   // 开 + 常开
                QTimer::singleShot(180, this, [this, check, shotPopup] {
                    if (m_playBar->volumePopup()->isVisible())
                        shotPopup(m_playBar->volumePopup(), QStringLiteral("volume-dark"));
                    m_playBar->volumePopup()->anchorClicked();   // 常开再点收起
                    check("volume-close-toggle", !m_playBar->volumePopup()->isVisible());
                    // —— 浅色重拍两弹层（combo 同款沉降等待）——
                    QWTheme::instance()->setDark(false);
                    QTimer::singleShot(450, this, [this, check, shotPopup] {
                        m_sourceBox->showPopup();
                        QApplication::processEvents();
                        QTimer::singleShot(320, this, [this, check, shotPopup] {
                            if (m_sourceBox->isPopupOpen()) {
                                shotPopup(m_sourceBox->popupWindow(),
                                          QStringLiteral("combo-light"));
                                m_sourceBox->hidePopup();
                            }
                        if (m_playBar->volumePopup()) {
                            m_playBar->volumePopup()->anchorClicked();
                            QTimer::singleShot(180, this, [this, shotPopup] {
                                if (m_playBar->volumePopup()->isVisible())
                                    shotPopup(m_playBar->volumePopup(),
                                              QStringLiteral("volume-light"));
                                m_playBar->volumePopup()->anchorClicked();
                                QWTheme::instance()->setDark(true);
                                QTimer::singleShot(300, this, [] {
                                    qp5log(QStringLiteral("shots done"));
                                    QApplication::quit();
                                });
                            });
                        } else {
                            QTimer::singleShot(300, this, [] { QApplication::quit(); });
                        }
                        });
                    });
                });
            } else {
                check("volume-popup-present", false);
                QTimer::singleShot(300, this, [] { QApplication::quit(); });
            }
            });
        });
        return;
    }

    if (mode == QLatin1String("close")) {
        QTimer::singleShot(3500, this, [this, check] {
            // ① 程序化开合（combo / Grabbing）
            m_sourceBox->showPopup();
            QApplication::processEvents();
            check("combo-open-programmatic", m_sourceBox->isPopupOpen());
            m_sourceBox->hidePopup();
            QApplication::processEvents();
            check("combo-close-programmatic", !m_sourceBox->isPopupOpen());

            // ② Esc（Grabbing：弹层持焦点，Esc 直达基座 keyPressEvent）
            if (m_sourceBox->isPopupOpen()) {
                check("combo-open-esc-pre", false);
            } else {
                m_sourceBox->showPopup();
                QApplication::processEvents();
                QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                QApplication::sendEvent(m_sourceBox->popupWindow(), &esc);
                QApplication::processEvents();
                check("combo-close-esc", !m_sourceBox->isPopupOpen());
            }

            // ③ 行点击契约：activated 先发 + currentIndex 切换 + 弹层收
            int activatedSeen = -1;
            QMetaObject::Connection conn = connect(m_sourceBox, &QComboBox::activated,
                this, [&activatedSeen](int index) { activatedSeen = index; });
            m_sourceBox->showPopup();
            QApplication::processEvents();
            // 等弹层显示后再点击。过早点击可能导致 activated 仍为 -1。
            {
                QEventLoop settle;
                QTimer::singleShot(320, &settle, &QEventLoop::quit);
                settle.exec();
            }
            const int expectRow = qMin(1, m_sourceBox->count() - 1);
            if (QWidget *win = m_sourceBox->popupWindow()) {
                // 找到弹层中第 expectRow 行（QWListItem 子孙链），真点击其中心
                const QList<QWidget *> rows = win->findChildren<QWidget *>();
                QWidget *row = nullptr;
                int seen = -1;
                for (QWidget *w : rows) {
                    if (w->height() >= 20 && w->height() <= 40 && w->isVisible()
                        && w->metaObject()->className() == QLatin1String("QWListItem")) {
                        ++seen;
                        if (seen == expectRow) {
                            row = w;
                            break;
                        }
                    }
                }
                if (row) {
                    const QPoint c = row->rect().center();
                    QMouseEvent press(QEvent::MouseButtonPress, QPointF(c),
                                      row->mapToGlobal(c), Qt::LeftButton, Qt::LeftButton,
                                      Qt::NoModifier);
                    QApplication::sendEvent(row, &press);
                    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(c),
                                        row->mapToGlobal(c), Qt::LeftButton, Qt::NoButton,
                                        Qt::NoModifier);
                    QApplication::sendEvent(row, &release);
                    QApplication::processEvents();
                }
            }
            check("combo-row-activated", activatedSeen == expectRow,
                  QStringLiteral("activated=%1 expect=%2").arg(activatedSeen)
                      .arg(expectRow));
            check("combo-row-select", m_sourceBox->currentIndex() == expectRow);
            check("combo-row-close", !m_sourceBox->isPopupOpen());
            disconnect(conn);

            // ④ 外点（NonActivating 过滤器）：音量浮层未常开 → 点击外部即关
            if (m_playBar && m_playBar->volumePopup()) {
                auto *vp = m_playBar->volumePopup();
                vp->anchorHovered();   // 悬停节奏 320ms 自动开
                QTimer::singleShot(380, this, [this, check, vp] {
                    check("volume-open-hover", vp->isVisible());
                    // 悬停弹出（未常开）→ 外点穿透即关
                    const QPoint target = m_searchInput->mapToGlobal(
                        m_searchInput->rect().center());
                    QMouseEvent press(QEvent::MouseButtonPress,
                                      m_searchInput->mapFromGlobal(target),
                                      target, Qt::LeftButton, Qt::LeftButton,
                                      Qt::NoModifier);
                    QApplication::sendEvent(m_searchInput, &press);
                    QApplication::processEvents();
                    check("volume-close-outside", !vp->isVisible());

                    // ⑤ 常开态外点即关（浮窗交互用户点名「点浮窗以外任意处也
                    // 要关闭」——按钮「常开豁免外点」退役；音量钮再点收起
                    // 语义保留：锚点矩形豁免不受影响）
                    vp->anchorClicked();
                    QApplication::processEvents();
                    check("volume-open-click", vp->isVisible());
                    QMouseEvent press2(QEvent::MouseButtonPress,
                                       m_searchInput->mapFromGlobal(target),
                                       target, Qt::LeftButton, Qt::LeftButton,
                                       Qt::NoModifier);
                    QApplication::sendEvent(m_searchInput, &press2);
                    QApplication::processEvents();
                    check("volume-pinned-close-outside", !vp->isVisible());
                    if (!vp->isVisible()) {
                        vp->anchorClicked();
                        check("volume-reopen-after-outside", vp->isVisible());
                    }
                    vp->anchorClicked();
                    check("volume-close-toggle", !vp->isVisible());

                    // ⑥ Esc（NonActivating：应用级过滤器拦截）
                    vp->anchorHovered();
                    QTimer::singleShot(380, this, [this, check, vp] {
                        check("volume-open-hover-2", vp->isVisible());
                        QKeyEvent esc2(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                        QApplication::sendEvent(this, &esc2);
                        QApplication::processEvents();
                        check("volume-close-esc", !vp->isVisible());

                        // ⑦ 宿主 hide → 弹层随关
                        vp->anchorClicked();   // 常开开
                        QApplication::processEvents();
                        check("volume-open-host", vp->isVisible());
                        hide();
                        QApplication::processEvents();
                        check("volume-close-host-hide", !vp->isVisible());
                        show();
                        QApplication::processEvents();
                        qp5log(QStringLiteral("close done"));
                        QTimer::singleShot(300, this, [] { QApplication::quit(); });
                    });
                });
            } else {
                check("volume-popup-present", false);
                QTimer::singleShot(300, this, [] { QApplication::quit(); });
            }
        });
        return;
    }

    if (mode == QLatin1String("flip")) {
        QTimer::singleShot(3500, this, [this, check, shotPopup] {
            QScreen *screen = QGuiApplication::primaryScreen();
            const QRect av = screen ? screen->availableGeometry() : QRect();
            if (av.isNull()) {
                check("screen-available", false);
                QApplication::quit();
                return;
            }
            const QRect geom0 = geometry();
            const auto bubbleGlobal = PopupProbe::bubbleGlobal;
            // 基线：正常位置下偏好侧成立（combo 在下方打开，不翻转）
            m_sourceBox->showPopup();
            QApplication::processEvents();
            if (m_sourceBox->isPopupOpen() && m_sourceBox->popupWindow()) {
                const QRect bg = bubbleGlobal(m_sourceBox->popupWindow());
                const QRect ag(m_sourceBox->mapToGlobal(QPoint(0, 0)),
                               m_sourceBox->size());
                check("combo-normal-below", bg.top() >= ag.bottom() + 6,
                      QStringLiteral("popupTop=%1 anchorBottom=%2")
                          .arg(bg.top()).arg(ag.bottom()));
                m_sourceBox->hidePopup();
            }
            QApplication::processEvents();

            // 翻转实证用驱动侧同款控件落位（真类同路径：QWComboBox::showPopup
            // → QWPopup 翻转判定；壳内真 combo 固定在侧栏上部、贴屏边翻不到，
            // 故将同款实例放到屏幕边缘锚点）
            auto *edgeCombo = new QWComboBox(this);
            edgeCombo->addItem_(QStringLiteral("甲源"), QStringLiteral("a"));
            edgeCombo->addItem_(QStringLiteral("乙源"), QStringLiteral("b"));
            edgeCombo->addItem_(QStringLiteral("丙源"), QStringLiteral("c"));
            edgeCombo->move(320, mapFromGlobal(QPoint(0, av.bottom() - 44)).y());
            edgeCombo->show();
            auto *edgeVolBtn = QWButton::ghost(QStringLiteral("锚"), this);
            edgeVolBtn->setFixedSize(60, 30);
            edgeVolBtn->move(width() - 68, 24);
            edgeVolBtn->show();
            QApplication::processEvents();

            // ① 贴屏底 → combo（Below 放不下）翻锚点上方
            edgeCombo->showPopup();
            QApplication::processEvents();
            if (edgeCombo->isPopupOpen() && edgeCombo->popupWindow()) {
                const QRect bg = bubbleGlobal(edgeCombo->popupWindow());
                const QRect ag(edgeCombo->mapToGlobal(QPoint(0, 0)),
                               edgeCombo->size());
                check("combo-flip-above", bg.bottom() <= ag.top() - 6,
                      QStringLiteral("popupBottom=%1 anchorTop=%2")
                          .arg(bg.bottom()).arg(ag.top()));
                check("combo-flip-on-screen",
                      bg.top() >= av.top() && bg.left() >= av.left()
                          && bg.right() <= av.right(),
                      QStringLiteral("bubble=%1x%2@%3,%4").arg(bg.width())
                          .arg(bg.height()).arg(bg.x()).arg(bg.y()));
            }
            // 等待当前弹层稳定后截图，再进入下一步，避免两个弹层叠在一起。
            QTimer::singleShot(320, this, [this, check, shotPopup, bubbleGlobal,
                                              edgeCombo, edgeVolBtn, geom0] {
                if (edgeCombo->isPopupOpen() && edgeCombo->popupWindow())
                    shotPopup(edgeCombo->popupWindow(), QStringLiteral("combo-flip"));
                edgeCombo->hidePopup();

                // ② 贴主窗右上边 → 音量气泡翻到下方，含阴影仍在窗内
                auto *edgePopup = new QWVolumePopup(edgeVolBtn, this);
                edgePopup->setSlider(new QWVolumeSlider());
                edgePopup->anchorClicked();   // 开 + 常开
                QApplication::processEvents();
                QTimer::singleShot(160, this, [this, check, shotPopup, bubbleGlobal,
                                               edgeCombo, edgeVolBtn, edgePopup, geom0] {
                    if (edgePopup->isVisible()) {
                        const QRect bg = bubbleGlobal(edgePopup);
                        const QRect ag(edgeVolBtn->mapToGlobal(QPoint(0, 0)),
                                       edgeVolBtn->size());
                        check("volume-flip-below", bg.top() >= ag.bottom() + 6,
                              QStringLiteral("popupTop=%1 anchorBottom=%2")
                                  .arg(bg.top()).arg(ag.bottom()));
                        check("volume-flip-in-window", !edgePopup->isWindow()
                              && !edgePopup->windowHandle() && edgePopup->parentWidget() == this
                              && rect().contains(edgePopup->geometry())
                              && bg.right() <= mapToGlobal(rect().topRight()).x());
                        shotPopup(edgePopup, QStringLiteral("volume-flip"));
                        edgePopup->anchorClicked();
                    }
                    delete edgePopup;
                    edgeCombo->deleteLater();
                    edgeVolBtn->deleteLater();
                    move(geom0.topLeft());
                    resize(geom0.size());
                    QTimer::singleShot(300, this, [] {
                        qp5log(QStringLiteral("flip done"));
                        QApplication::quit();
                    });
                });
            });
        });
        return;
    }
    qp5log(QStringLiteral("unknown mode %1").arg(mode));
}
