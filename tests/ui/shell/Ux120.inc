// SPDX-License-Identifier: Apache-2.0
#include "cpp/ipc/IpcClient.h"
#include "cpp/playback/Playback.h"

namespace {
// Use the real bar in both parents. Supply track and clock events locally, without starting playback.
void runUx120(ShellWindow *shell, PlayBarWidget *bar, LyricOverlayWidget *overlay,
              const QString &dir, const auto &check)
{
    const bool isolated = QStandardPaths::isTestModeEnabled()
                          && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1;
    check("ux120-isolated", isolated && bar && overlay);
    if (!isolated || !bar || !overlay)
        return;

    QDir().mkpath(dir);
    auto *cover = bar->coverProbe();
    auto *title = bar->findChild<QLabel *>("nowPlaying");
    auto *artist = title ? title->parentWidget()->findChild<QLabel *>("nowPlayingSub") : nullptr;
    auto *play = bar->findChild<QWButton *>("playToggle");
    auto *slider = bar->findChild<QWProgressSlider *>();
    auto *pb = Playback::create(nullptr, nullptr);
    const bool present = cover && title && artist && play && slider;
    check("ux120-controls", present);
    if (!present)
        return;

    const auto waitUntil = [](auto ready) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < 1800) {
            QEventLoop loop;
            QTimer::singleShot(20, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return ready();
    };
    const auto rect = [bar](QWidget *w) { return QRect(w->mapTo(bar, QPoint()), w->size()); };
    const auto centered = [bar, rect](QWidget *w) {
        const QRect r = rect(w);
        return qAbs(2 * r.x() + r.width() - bar->width()) <= 1;
    };
    const auto measure = [&](QString tag, int width, bool stage, bool longTrack) {
        shell->resize(width, 740);
        const QString name = longTrack ? QString("夜航").repeated(14) : QString("夜航");
        const QString singer = longTrack ? QString("海岸乐团").repeated(8) : QString("海岸");
        const int position = longTrack ? 7384000 : 63000, duration = longTrack ? 12000000 : 185000;
        pb->applyRemoteState({{"musicTitle", name}, {"musicArtist", singer}});
        IpcClient::instance()->eventReceived(QString(IpcEvent::AudioPositionTick),
                                             {{"duration", duration}, {"position", position}});
        check(tag + "-clock", waitUntil([&] {
            return slider->durationMs() == duration && slider->positionMs() == position;
        }));
        QApplication::processEvents();
        qInfo() << "[lyric3] ux120" << tag << "window" << shell->width() << "bar" << bar->width()
                << "minimum" << bar->minimumSizeHint().width() << "slider" << rect(slider)
                << "play" << rect(play) << "title" << rect(title);
        check(tag + "-host", bar->isVisible() && (bar->parentWidget() == overlay) == stage
              && bar->width() == shell->width() - (stage ? 0 : 210)
              && bar->minimumSizeHint().width() <= 617);
        check(tag + "-center", centered(slider) && centered(play));
        check(tag + "-song", title->width() == 135 && artist->width() == 135
              && rect(title).right() - rect(cover).left() + 1 == 180
              && rect(artist).x() == rect(title).x()
              && (longTrack ? (title->toolTip() == name && artist->toolTip() == singer
                               && title->text().endsWith("…") && artist->text().endsWith("…"))
                            : (title->text() == name && artist->text() == singer)));

        QList<QWidget *> items{cover, title, artist, slider};
        const auto clocks = slider->parentWidget()->findChildren<QLabel *>("nowPlayingSub");
        QStringList times;
        for (auto *clock : clocks) {
            times << clock->text();
            items << clock;
        }
        check(tag + "-times", clocks.size() == 2 && clocks[0]->width() == clocks[1]->width()
              && times.contains(pb->fmt(position)) && times.contains(pb->fmt(duration)));

        QMap<int, QString> actions;
        for (auto *button : bar->findChildren<QWButton *>()) {
            if (!button->isVisible() || button->window() != bar->window())
                continue;
            items << button;
            if (rect(button).left() > rect(slider->parentWidget()).right())
                actions.insert(rect(button).x(), button->toolTip());
        }
        check(tag + "-order", actions.values() == QStringList{"平台喜欢", "更多", "评论", "歌曲详情", "播放列表"}
              && actions.lastKey() + 32 - actions.firstKey() == 180);

        QList<QRect> occupied;
        bool clear = items.size() == 18;
        for (auto *item : items) {
            const QRect r = rect(item);
            clear &= item->isVisible() && !r.isEmpty() && bar->rect().contains(r);
            for (const QRect &other : occupied)
                clear &= !r.intersects(other);
            occupied << r;
        }
        check(tag + "-no-overlap", clear);
        if (longTrack)
            check(tag + "-grab", bar->grab().save(dir + "/" + tag + ".png"));
    };
    measure("main-min", 1, false, true);
    measure("main-normal", 1140, false, false);
    measure("main-wide", 1581, false, true);
    shell->openLyricPage();
    check("ux120-open", waitUntil([&] { return overlay->isOpen(); }));
    measure("lyrics-min", 1, true, true);
    measure("lyrics-wide", 1581, true, false);
    shell->closeLyricPage();
    check("ux120-close", waitUntil([&] { return !overlay->active(); }));
    measure("main-restored", 1140, false, true);
}
} // namespace
