// SPDX-License-Identifier: Apache-2.0
#include "widgets/pages/PageKit.h"

// Same row, different long fields. Verify both the normal hover delay and Qt Help events.
static void checkElidedFields(QWidget *shell, const QString &dir)
{
    const auto check = [](const char *label, bool ok) {
        qInfo().noquote() << "CHECK ell82-" + QByteArray(label) << "=" << (ok ? "ok" : "FAIL");
    };
    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto tip = []() -> QWToolTip * {
        for (auto *w : QApplication::topLevelWidgets())
            if (auto *t = qobject_cast<QWToolTip *>(w); t && t->isVisible())
                return t;
        return nullptr;
    };
    const auto move = [](QWidget *w, QPoint p) {
        QMouseEvent ev(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w, &ev);
    };
    const auto reveal = [&](QWidget *w, QPoint p, const QString &text) {
        if (!w)
            return false;
        QHelpEvent ev(QEvent::ToolTip, p, w->mapToGlobal(p));
        QApplication::sendEvent(w, &ev);
        wait(30);
        return text.isEmpty() ? !tip() : tip() && tip()->accessibleName() == text;
    };
    const QString title = QStringLiteral("音乐标题").repeated(17);
    const QString artist = QStringLiteral("演出者").repeated(17);
    const QString album = QStringLiteral("专辑名称").repeated(17);
    const QVariantMap row{{"title", title}, {"artist", artist}, {"album", album}};
    {
        OnlineListModel data;
        data.append(row);
        data.append(QVariantMap{{"title", "短歌"}, {"artist", "短名"}, {"album", "短辑"}});
        data.append(row);
        SongListView list(shell);
        list.setStackedLayout(true);
        list.setLikedMode(true);
        list.setModel(&data);
        list.setGeometry(24, 84, 750, 108);
        list.show();
        list.raise();
        wait(60);
        auto *vp = list.viewport();
        move(vp, {100, 18});
        wait(680);
        check("song-hover", tip() && tip()->accessibleName() == title);
        check("tip-wrap", tip() && tip()->width() <= 320 && tip()->height() > 36
              && tip()->grab().save(dir + "/tip.png"));
        check("artist", reveal(vp, {100, 37}, artist));
        check("album", reveal(vp, {403, 27}, album));
        move(vp, {403, 4});
        check("album-blank", !tip());
        check("short", reveal(vp, {100, 72}, {}));
        check("toolbar", reveal(vp, {560, 27}, {}));
        check("song-help", reveal(vp, {100, 18}, title));
        list.verticalScrollBar()->setValue(54);
        check("scroll", !tip());
        list.verticalScrollBar()->setValue(0);
        list.setStackedLayout(false);
        wait(50);
        check("column-title", reveal(vp, {120, 30}, title));
        check("column-artist", reveal(vp, {365, 30}, artist));
    }
    check("owner-destroyed", !tip());
    {
        CoverCard card(shell);
        card.setCardSize(144, 0);
        card.setData({}, title, artist);
        card.move(40, 90);
        card.show();
        card.raise();
        wait(50);
        check("card-first", reveal(&card, {15, 166}, title));
        check("card-second", reveal(&card, {15, 182}, title));
        check("card-sub", reveal(&card, {15, 200}, artist));
        move(&card, {15, 30});
        check("cover-blank", !tip());
        card.setData({}, "不省略", "短名");
        wait(50);
        check("card-short", reveal(&card, {15, 166}, {}));
    }
    {
        QWListItem item(shell);
        item.setTitle(title);
        item.setSubtitle(artist);
        item.setGeometry(50, 80, 280, 48);
        item.show();
        item.raise();
        wait(50);
        check("queue-title", reveal(&item, {30, 15}, title));
        check("queue-sub", reveal(&item, {30, 33}, artist));
        move(&item, {3, 3});
        check("queue-blank", !tip());
        move(&item, {30, 15});
        item.hide();
        wait(640);
        check("hide-cancels-delay", !tip());
    }
    {
        DailyFeatureCard card(shell);
        card.setGeometry(8, 70, 1050, 212);
        card.setSectionTitle(title);
        card.setSongs({row});
        card.setArtistsLine(artist);
        card.show();
        card.raise();
        wait(80);
        auto *pick = card.findChild<QAbstractButton *>("dailyPick0");
        auto *names = pick ? pick->findChild<QWidget *>("pickArtists") : nullptr;
        check("feature-title", reveal(&card, {61, 73}, title));
        check("feature-artists", reveal(card.findChild<QWidget *>("dailyArtists"), {8, 9}, artist));
        check("pick-title", reveal(pick, {60, 14}, title));
        check("pick-artists", reveal(names, {8, 9}, artist));
        check("feature-shot", card.grab().save(dir + "/feature.png"));
    }
    check("feature-gone", !tip());
}
