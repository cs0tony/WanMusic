// SPDX-License-Identifier: Apache-2.0
// Exercise actual key events, player IPC and overlay state. No system bindings are installed.
if (mode == "keys" && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1
    && QApplication::platformName() == QStringLiteral("offscreen")) {
    waitMs(500, [this, check, dir] {
        auto *cfg = Config::instance();
        auto *pb = Playback::create(nullptr, nullptr);
        auto *player = pb->player();
        const auto until = [](const auto &condition) {
            for (int i = 0; i < 100 && !condition(); ++i)
                StyleChecks::settle(30);
            return condition();
        };
        const auto send = [this](QEvent::Type type, Qt::Key key, Qt::KeyboardModifiers mods,
                                 QWidget *target = nullptr) {
            QKeyEvent event(type, key, mods);
            QApplication::sendEvent(target ? target : centralWidget(), &event);
        };
        const auto press = [&](Qt::Key key, Qt::KeyboardModifiers mods = Qt::NoModifier,
                               QWidget *target = nullptr) {
            send(QEvent::ShortcutOverride, key, mods, target);
            send(QEvent::KeyPress, key, mods, target);
            send(QEvent::KeyRelease, key, mods, target);
        };
        const auto src = qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE");
        const auto second = dir + "/second.wav";
        const bool ready = cfg->openShortCut() && !cfg->openOsHotkey()
            && QFileInfo::exists(src) && QFile::copy(src, second)
            && pb->enqueue("a", src, {}, -1) && pb->enqueue("b", second, {}, -1);
        check("keys-fixture", ready);
        if (!ready)
            return QApplication::quit();

        centralWidget()->setFocus();
        pb->setVolume(.5);
        pb->setMuted(true);
        pb->playIndex(0);
        const auto playing = [&](int index) {
            return until([&] { return player->playing() && player->duration() >= 59000
                && pb->queue()->playListIndex() == index; });
        };
        check("keys-playing", playing(0));
        press(Qt::Key_Right, Qt::KeypadModifier);
        check("keys-next", playing(1));
        press(Qt::Key_Left);
        check("keys-previous", playing(0));
        auto *button = m_playBar->optionsButton();
        button->setFocus(Qt::MouseFocusReason);
        press(Qt::Key_Space, Qt::NoModifier, button);
        check("keys-pause", until([&] { return !player->playing(); }));
        centralWidget()->setFocus();
        const auto start = player->position();
        const auto forward = start + 1000 * cfg->seekStep();
        const auto pausedAt = [&](qint64 expected) {
            return until([&] { return !player->playing() && qAbs(player->position() - expected) < 500; });
        };
        press(Qt::Key_Right, Qt::ControlModifier);
        check("keys-seek-forward", pausedAt(forward));
        press(Qt::Key_Left, Qt::ControlModifier);
        check("keys-seek-back", pausedAt(start));
        const auto pointA = player->position();
        press(Qt::Key_B, Qt::ControlModifier);
        check("keys-ab-start", until([&] { return pb->abA() >= 0 && qAbs(pb->abA() - pointA) < 500; }));
        press(Qt::Key_Right, Qt::ControlModifier);
        const bool reached = pausedAt(forward);
        const auto pointB = player->position();
        press(Qt::Key_B, Qt::ControlModifier);
        // Once armed, a position event at B may have already returned the playhead to A.
        // Check both stored markers against the positions *before* their respective keypresses.
        const bool armed = until([&] {
            return pb->abArmed() && qAbs(pb->abA() - pointA) < 500 && qAbs(pb->abB() - pointB) < 500;
        });
        press(Qt::Key_Right, Qt::ControlModifier);
        const bool looped = pausedAt(pointA);
        check("keys-ab-loop", reached && armed && looped,
              QString("expected=%1,%2 actual=%3,%4 position=%5")
                  .arg(pointA).arg(pointB).arg(pb->abA()).arg(pb->abB()).arg(player->position()));
        pb->clearAb();

        const auto volume = pb->volume();
        press(Qt::Key_Up, Qt::ControlModifier | Qt::KeypadModifier);
        check("keys-volume-up", qFuzzyCompare(pb->volume(), volume + pb->volumeStep()));
        press(Qt::Key_Down, Qt::ControlModifier);
        check("keys-volume-down", qFuzzyCompare(pb->volume(), volume));
        press(Qt::Key_M, Qt::ControlModifier);
        check("keys-mute", !pb->muted());
        press(Qt::Key_M, Qt::ControlModifier);
        check("keys-mute-again", pb->muted());

        AppSettings::setValue("ShortCuts", "mute", "Ctrl+J");
        press(Qt::Key_M, Qt::ControlModifier);
        check("keys-retired-binding", pb->muted());
        press(Qt::Key_J, Qt::ControlModifier);
        check("keys-live-rebind", !pb->muted());
        AppSettings::setValue("ShortCuts", "globalShortcutMute", false);
        press(Qt::Key_J, Qt::ControlModifier);
        check("keys-row-off", !pb->muted());
        AppSettings::setValue("ShortCuts", "globalShortcutMute", true);
        cfg->set_openShortCut(false);
        press(Qt::Key_J, Qt::ControlModifier);
        check("keys-master-off", !pb->muted());
        cfg->set_openShortCut(true);
        const auto status = cfg->osHotkeyStatus();
        auto report = [cfg](const QString &state) {
            cfg->set_osHotkeyStatus({{"actions", QVariantMap{{"play", state}}},
                                     {"keys", QVariantMap{{"play", "Ctrl+J"}}}});
        };
        report("registered");
        press(Qt::Key_J, Qt::ControlModifier);
        check("keys-os-owns", !pb->muted());
        report("failed");
        press(Qt::Key_J, Qt::ControlModifier);
        check("keys-os-failed", pb->muted());
        cfg->set_osHotkeyStatus(status);
        AppSettings::remove("ShortCuts", "mute");
        press(Qt::Key_M, Qt::ControlModifier);
        check("keys-reset", !pb->muted());
        pb->setMuted(true);
        StyleChecks::settle(250);

        QLineEdit input(this);
        input.show();
        input.setFocus();
        press(Qt::Key_M, Qt::ControlModifier, &input);
        check("keys-editor", input.hasFocus() && pb->muted());
        input.hide();
        centralWidget()->setFocus();
        press(Qt::Key_D, Qt::ControlModifier);
        auto *dialog = qobject_cast<FavoritePickerDialog *>(QWDialogHost::instance()->top());
        check("keys-picker", dialog && dialog->isVisible());
        press(Qt::Key_M, Qt::ControlModifier);
        check("keys-modal", pb->muted());
        if (dialog)
            dialog->reject();
        StyleChecks::settle(260);

        centralWidget()->setFocus();
        send(QEvent::KeyPress, Qt::Key_Alt, Qt::AltModifier);
        press(Qt::Key_K, Qt::AltModifier);
        send(QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
        check("keys-alt-chord", !m_playBar->queuePanel());
        press(Qt::Key_Alt);
        auto *queue = m_playBar->queuePanel();
        check("keys-queue-open", queue && queue->isVisible());
        press(Qt::Key_Alt);
        check("keys-queue-close", queue && until([&] { return !queue->isVisible(); }));
        press(Qt::Key_T, Qt::ControlModifier);
        auto *options = m_playBar->optionsPopup();
        check("keys-options-open", options && options->isVisible());
        press(Qt::Key_T, Qt::ControlModifier);
        check("keys-options-close", options && until([&] { return !options->isVisible(); }));

        centralWidget()->setFocus();
        press(Qt::Key_Up);
        check("keys-lyrics-open", until([&] { return m_lyricOverlay->isOpen(); }));
        auto *view = m_lyricHost->findChild<QQuickWidget *>();
        press(Qt::Key_M, Qt::ControlModifier, view);
        check("keys-lyrics-action", view && !pb->muted());
        press(Qt::Key_Up, Qt::NoModifier, view);
        check("keys-lyrics-close", until([&] { return !m_lyricOverlay->active(); }));
        QApplication::quit();
    });
    return;
}
