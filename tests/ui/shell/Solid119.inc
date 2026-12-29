// SPDX-License-Identifier: Apache-2.0
#include "cpp/playback/Playback.h"
#include "widgets/controls/QWStageColors.h"

namespace {
// Sample the actual playback bar. No audio, remote requests or platform cursor movement.
void runSolid119(ShellWindow *shell, PlayBarWidget *bar, const QString &dir)
{
    auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "[cb23] CHECK" << name << "=" << (ok ? "PASS" : "FAIL");
        return ok;
    };
    auto *toggle = bar->findChild<QWButton *>("playToggle");
    auto byTip = [bar](const QString &tip) -> QWButton * {
        for (auto *button : bar->findChildren<QWButton *>())
            if (button->isVisible() && button->toolTip() == tip)
                return button;
        return nullptr;
    };
    auto *prev = byTip("上一首");
    auto *next = byTip("下一首");
    if (!check("solid-isolated", QStandardPaths::isTestModeEnabled()
               && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && prev && next && toggle))
        return;
    check("solid-icon-size", toggle->iconSize() == QSize(20, 20) && prev->iconSize() == QSize(18, 18)
          && next->iconSize() == prev->iconSize());
    auto contours = [](const QString &name) {
        return QWIcon::solidPlaybackGlyph(name).toSubpathPolygons().size();
    };
    check("solid-contours", contours("play") == 1 && contours("pause") == 2
          && contours("skip-back") == 2 && contours("skip-forward") == 2 && contours("heart") == 0);

    auto *playback = Playback::create(nullptr, nullptr);
    auto *theme = QWTheme::instance();
    const bool initialPlaying = playback->inplay(), initialDark = theme->dark();
    const auto state = [playback](bool playing) {
        playback->applyRemoteState(QCborMap{{QStringLiteral("inplay"), playing}});
    };
    auto pixel = [bar](const QImage &image, QWidget *b, qreal x, qreal y) {
        const QPointF mid = b->mapTo(bar, QPointF(b->width() / 2., b->height() / 2.));
        const qreal dpr = image.devicePixelRatio();
        return image.pixelColor(qFloor((mid.x() + x) * dpr), qFloor((mid.y() + y) * dpr));
    };
    auto delta = [](const QColor &a, const QColor &b) {
        return std::max({qAbs(a.red() - b.red()), qAbs(a.green() - b.green()), qAbs(a.blue() - b.blue())});
    };
    auto measure = [&](const QString &tag, bool stage) {
        state(false);
        const bool playPointer = toggle->cursor().shape() == Qt::PointingHandCursor;
        const auto play = bar->grab().toImage();
        const QColor arrow = stage ? QWStageColors::ink : theme->color(QWTheme::Role::Ink);
        const QColor main = stage ? QWStageColors::ink : QColor(Qt::white);
        qInfo() << "[cb23] solid" << tag << "dpr" << play.devicePixelRatio();
        check(tag + "-play", !playback->inplay() && delta(pixel(play, toggle, 0, 0), main) < 8
              && delta(pixel(play, toggle, -2, 2), main) < 8);
        // The vertical stop line is 6.5 logical pixels from centre. One pixel inward is the gap.
        for (auto *b : {prev, next}) {
            const int side = b == prev ? -1 : 1;
            check(tag + (b == prev ? "-prev" : "-next"),
                  delta(pixel(play, b, 0, 0), arrow) < 8
                  && delta(pixel(play, b, -side * 2, 2), arrow) < 8
                  && delta(pixel(play, b, side * 6.5, 2), arrow) < 24
                  && delta(pixel(play, b, side * 5.5, 0), arrow) > 60);
        }
        prev->setAttribute(Qt::WA_UnderMouse, true);
        const auto hover = bar->grab().toImage();
        prev->setAttribute(Qt::WA_UnderMouse, false);
        check(tag + "-hover", delta(pixel(hover, prev, 0, 0),
              stage ? QWStageColors::ink : theme->color(QWTheme::Role::Accent)) < 8);
        state(true);
        check(tag + "-pointer", playPointer && toggle->cursor().shape() == Qt::PointingHandCursor);
        const auto pause = bar->grab().toImage();
        check(tag + "-pause", playback->inplay() && delta(pixel(pause, toggle, -3.75, 0), main) < 8
              && delta(pixel(pause, toggle, 3.75, 0), main) < 8
              && delta(pixel(pause, toggle, 0, 0), main) > 60);
        check(tag + "-grabs", play.save(dir + "/" + tag + "-play.png")
              && pause.save(dir + "/" + tag + "-pause.png"));
    };
    for (bool dark : {false, true}) {
        theme->setDark(dark);
        QApplication::processEvents();
        measure(dark ? "dark" : "light", false);
    }
    shell->openLyricPage();
    auto *overlay = shell->findChild<LyricOverlayWidget *>();
    QElapsedTimer timer;
    timer.start();
    while (overlay && !overlay->isOpen() && timer.elapsed() < 1800) {
        QEventLoop loop;
        QTimer::singleShot(25, &loop, &QEventLoop::quit);
        loop.exec();
    }
    if (check("solid-stage", overlay && overlay->isOpen() && QWStageColors::active(toggle)))
        measure("stage", true);
    shell->closeLyricPage();
    state(initialPlaying);
    theme->setDark(initialDark);
}
} // namespace
