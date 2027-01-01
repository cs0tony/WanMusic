// SPDX-License-Identifier: Apache-2.0
#include "shell/TrackMenuProbe.h"
#include <QScreen>
#include <QScrollArea>

// 在真实的列式和堆叠式列表上右击，量菜单实绘背景及第一项图标的逻辑宽高。
static void checkSongMenu(ShellWindow *shell, const QString &dir)
{
    for (bool dark : {false, true}) {
        QWTheme::instance()->setDark(dark);
        const auto bg = QWTheme::instance()->color(QWTheme::Role::MenuBg);
        OnlineListModel data;
        data.append(QVariantMap{{"hash", "menu83"}, {"title", "右键菜单"}, {"artist", "晴空"}});
        SongListView list(shell);
        list.setGeometry(60, 100, 720, 160);
        list.setStackedLayout(dark);
        list.setLikedMode(true);
        list.setCloudAddEnabled(true);
        list.setModel(&data);
        list.show();
        list.raise();
        QApplication::processEvents();
        const auto check = [dark](const QString &name, bool ok) {
            qInfo().noquote() << "CHECK menu83" << (dark ? "dark" : "light") << name
                              << (ok ? "= ok" : "= FAIL");
        };
        QWidget *vp = list.viewport();
        const QPoint pos(92, 21);
        QMouseEvent e(QEvent::MouseButtonPress, pos, vp->mapToGlobal(pos),
                      Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        QApplication::sendEvent(vp, &e);
        auto *popup = TrackMenuProbe::active();
        check("open", popup);
        if (!popup)
            continue;
        auto *menu = popup->menu();
        auto *play = menu->item(0);
        const auto action = play->geometry();
        const auto image = popup->grab(popup->bubbleRect()).toImage();
        const auto dpr = image.devicePixelRatio();
        check("shot", image.save(dir + (dark ? "/dark.png" : "/light.png")));
        check("actions", menu->count() >= 6 && play->title() == "播放" && action.height() == 30);
        const QRect last = menu->item(menu->count() - 1)->geometry();
        check("frame-inset", action.topLeft() == QPoint(4, 4)
              && last.bottomRight() == menu->rect().bottomRight() - QPoint(4, 4));
        check("rounded-corner", popup->grab().toImage().pixelColor(0, 0).alpha() == 0);
        // 与下拉列表使用同一层圆角菜单描边。
        const auto edge = image.pixelColor(0, image.height() / 2);
        const qreal edgeOnBg = edge.green() * edge.alphaF() + bg.green() * (1 - edge.alphaF());
        const qreal expected = dark ? bg.green() * 0.90 + 255 * 0.10 : bg.green() * 0.92;
        check("menu-border", qAbs(edgeOnBg - expected) <= 3);
        const QColor sample = image.pixelColor(qRound((action.right() - 6) * dpr),
                                               qRound(action.center().y() * dpr));
        check("background", sample.rgba() == bg.rgba() && sample.alpha() == 255);
        QRect ink;
        for (int y = qRound(action.top() * dpr); y < qRound(action.bottom() * dpr); ++y) {
            for (int x = qRound(action.left() * dpr); x < qRound((action.left() + 30) * dpr); ++x) {
                const auto c = image.pixelColor(x, y);
                if (qAbs(c.green() - sample.green()) > 35 && c.alpha() > 100)
                    ink |= QRect(x, y, 1, 1);
            }
        }
        qInfo() << "[menu83]" << action << sample << bg << ink << dpr;
        check("glyph", ink.height() >= 14 * dpr && ink.height() <= 17 * dpr
              && ink.width() >= 12 * dpr);
        check("inset", ink.left() / dpr - action.left() >= 7
              && ink.top() / dpr - action.top() >= 5 && action.height() <= 36);
        menu->setCurrentRow(0);
        const auto selected = popup->grab(popup->bubbleRect()).toImage();
        selected.save(dir + (dark ? "/dark-selected.png" : "/light-selected.png"));
        const int x = qRound(action.left() * dpr);
        const int y = qRound(action.top() * dpr);
        check("rounded-item", selected.pixelColor(x, y) == bg
              && selected.pixelColor(x + qRound(7 * dpr), y + qRound(dpr)) != bg);
        const auto before = LocalFavoritesStore::instance()->items();
        check("activate", TrackMenuProbe::select(popup, "收藏到收藏夹"));
        check("close", !QApplication::activePopupWidget());
        auto *picker = qobject_cast<FavoritePickerDialog *>(QWDialogHost::instance()->top());
        check("favorite", picker && picker->isVisible() && picker->window() == shell
              && LocalFavoritesStore::instance()->items() == before);
        if (picker)
            picker->reject();
    }

    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "CHECK menu83" << name << (ok ? "= ok" : "= FAIL");
    };
    const auto key = [](QWContextMenu *popup, Qt::Key k) {
        QKeyEvent event(QEvent::KeyPress, k, Qt::NoModifier);
        QApplication::sendEvent(popup->focusWidget() ? popup->focusWidget() : popup->menu(), &event);
    };
    const auto screen = shell->screen()->availableGeometry();
    auto *popup = new QWContextMenu(shell);
    int picked = -1;
    popup->addItem("play", "禁用", [&] { picked = 0; })->setEnabled(false);
    auto *child = popup->addSubMenu("list-music", "添加到我的歌单");
    const int count = screen.height() / 30 + 5;
    for (int i = 0; i < count; ++i)
        child->addItem({}, QStringLiteral("歌单 & %1").arg(i), [&, i] { picked = i; });
    popup->popupAt(screen.bottomRight());
    check("edge", screen.contains(popup->geometry()));
    key(popup, Qt::Key_Down);
    check("skip-disabled", popup->menu()->currentRow() == 1);
    key(popup, Qt::Key_Right);
    check("submenu", TrackMenuProbe::active() == child && screen.contains(child->geometry()));
    key(child, Qt::Key_Left);
    check("submenu-back", TrackMenuProbe::active() == popup && picked == -1);
    key(popup, Qt::Key_Return);
    key(child, Qt::Key_Down);
    key(child, Qt::Key_End);
    QApplication::processEvents();
    auto *scroll = child->findChild<QScrollArea *>();
    auto *last = child->menu()->item(count - 1);
    check("scroll-last", child->menu()->currentRow() == count - 1 && scroll
          && scroll->viewport()->rect().contains(last->mapTo(scroll->viewport(), last->rect().center())));
    key(child, Qt::Key_Return);
    check("submenu-close", !TrackMenuProbe::active() && picked == count - 1);

    QWLineEdit edit(shell);
    edit.setText("WanMusic");
    edit.show();
    const auto pos = edit.rect().center();
    QContextMenuEvent open(QContextMenuEvent::Mouse, pos, edit.mapToGlobal(pos));
    QApplication::sendEvent(&edit, &open);
    auto *editing = TrackMenuProbe::active();
    check("edit", editing && editing->menu()->count() >= 3);
    if (editing) {
        editing->grab().save(dir + "/edit.png");
        key(editing, Qt::Key_Escape);
        check("escape", !TrackMenuProbe::active() && edit.text() == "WanMusic");
    }
}
