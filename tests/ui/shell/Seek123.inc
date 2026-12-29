// SPDX-License-Identifier: Apache-2.0
// Real play bar and local daemon, using the isolated 60 s tone fixture.
if (mode == "seek" && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1
    && QApplication::platformName() == QStringLiteral("offscreen")) {
    waitMs(500, [this, check] {
        auto *pb = Playback::create(nullptr, nullptr);
        auto *engine = pb->player();
        auto *slider = m_playBar->findChild<QWProgressSlider *>();
        const QString path = qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE");
        check("seek-fixture", slider && QFileInfo::exists(path));
        if (!slider || !QFileInfo::exists(path))
            return QApplication::quit();
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        pb->setMuted(true);
        pb->playLocalSong(path, QStringLiteral("seek-fixture"));
        for (int i = 0; i < 80 && (!engine->playing() || slider->durationMs() < 59000); ++i)
            wait(50);
        check("seek-playing", engine->playing() && slider->durationMs() >= 59000);
        int count = 0;
        qint64 target = -1;
        QObject scope;
        connect(slider, &QWProgressSlider::seekRequested, &scope, [&](qint64 ms) {
            ++count;
            target = ms;
        });
        const auto send = [slider](QEvent::Type type, int x) {
            const QPoint p(x, slider->height() / 2);
            QMouseEvent event(type, p, slider->mapToGlobal(p),
                              type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                              Qt::NoModifier);
            QApplication::sendEvent(slider, &event);
        };
        const auto at = [slider](int x) { return qAbs(slider->handleRect().center().x() - x) < 1; };
        const auto seek = [&](QString tag, int start, int end) {
            const int before = count;
            send(QEvent::MouseButtonPress, start);
            if (start != end) {
                send(QEvent::MouseMove, end);
                wait(300); // let the playing clock advance while dragging
            }
            check(tag + "-preview", at(end) && count == before);
            send(QEvent::MouseButtonRelease, end);
            // No event loop turn here. A stale slider until the next tick is a visible snap back.
            check(tag + "-release", at(end) && count == before + 1
                  && qAbs(slider->positionMs() - target) < 10
                  && qAbs(engine->position() - target) < 10);
            bool stable = true;
            const auto watch = connect(slider, &QWProgressSlider::positionChanged, &scope,
                                        [&](qint64 ms) { stable &= qAbs(ms - target) < 1000; });
            wait(410);
            disconnect(watch);
            check(tag + "-settled", stable && qAbs(slider->positionMs() - target) < 1000);
        };
        const int a = slider->width() / 5, b = 4 * a;
        seek("seek-forward", b, b);
        seek("seek-drag", b, a);
        pb->togglePlay();
        for (int i = 0; i < 30 && engine->playing(); ++i)
            wait(50);
        check("seek-paused", !engine->playing());
        seek("seek-paused-click", b, b);
        seek("seek-back", a, a);
        const qint64 initial = slider->positionMs();
        for (int i = 0; i < 2; ++i) {
            QKeyEvent key(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
            QApplication::sendEvent(slider, &key);
        }
        check("seek-rapid-key", count == 6 && slider->positionMs() == initial + 10000);
        // Old tick and state were already queued locally when the user pressed Right.
        auto *ipc = IpcClient::instance();
        ipc->eventReceived(IpcEvent::AudioPositionTick, {{"position", initial}});
        check("seek-queued-tick", slider->positionMs() == target);
        ipc->eventReceived(IpcEvent::AudioStateChanged, {{"position", initial}});
        check("seek-queued-state", slider->positionMs() == target);
        bool steady = true;
        connect(slider, &QWProgressSlider::positionChanged, &scope,
                [&](qint64 ms) { steady &= qAbs(ms - target) < 500; });
        wait(400);
        check("seek-latest-only", steady);
        check("seek-keeps-pause", !engine->playing() && qAbs(slider->positionMs() - target) < 500);
        ipc->eventReceived(IpcEvent::AudioPositionTick, {{"position", initial}});
        check("seek-later-tick", slider->positionMs() == initial);
        QApplication::quit();
    });
    return;
}
