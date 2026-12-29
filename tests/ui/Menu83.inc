// SPDX-License-Identifier: Apache-2.0
// 在真实的列式和堆叠式列表上右击，量菜单实绘背景及第一项图标的逻辑宽高。
static void checkSongMenu(ShellWindow *shell, const QString &dir)
{
    for (bool dark : {false, true}) {
        QWTheme::instance()->setDark(dark);
        const auto bg = QWTheme::instance()->color(QWTheme::Role::BubbleBg);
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
        bool opened = false;
        QTimer probe;
        probe.setSingleShot(true);
        QObject::connect(&probe, &QTimer::timeout, &list, [&] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!menu)
                return;
            opened = true;
            auto *play = menu->actions().first();
            const auto action = menu->actionGeometry(play);
            menu->setActiveAction(nullptr);
            const auto image = menu->grab().toImage();
            const auto dpr = image.devicePixelRatio();
            check("shot", image.save(dir + (dark ? "/dark.png" : "/light.png")));
            check("actions", menu->actions().size() >= 7 && play->text() == "播放" && !play->icon().isNull());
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
            QAction *favorite = nullptr;
            for (auto *a : menu->actions())
                if (a->text() == "收藏到收藏夹")
                    favorite = a;
            menu->close();
            const auto before = LocalFavoritesStore::instance()->items();
            if (favorite)
                favorite->trigger();
            auto *picker = qobject_cast<FavoritePickerDialog *>(QWDialogHost::instance()->top());
            check("favorite", picker && picker->isVisible() && picker->window() == shell
                  && LocalFavoritesStore::instance()->items() == before);
            if (picker)
                picker->reject();
        });
        probe.start(150);
        QWidget *vp = list.viewport();
        const QPoint pos(92, 21);
        QMouseEvent e(QEvent::MouseButtonPress, pos, vp->mapToGlobal(pos),
                      Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        QApplication::sendEvent(vp, &e);
        check("open-close", opened && !QApplication::activePopupWidget());
    }
}
