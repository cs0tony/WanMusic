// SPDX-License-Identifier: Apache-2.0
// Included in LyricPluginsDriver.cpp. Feed the isolated UI the same audio events
// it normally receives from its daemon. No audio device or song is required.
void runFollow(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[lyric97] driver start" << dir;
    auto *host = shell->findChild<LyricPageHost *>();
    auto *overlay = shell->findChild<LyricOverlayWidget *>();
    auto *music = MusicApiService::instance();
    if (!check("follow-isolated", QStandardPaths::isTestModeEnabled() && host && overlay
               && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && !music->lyricFollowActive()))
        return;

    auto audio = [](int ms, AudioEngine::PlaybackState state = AudioEngine::PausedState) {
        const bool loaded = state != AudioEngine::StoppedState;
        IpcClient::instance()->eventReceived(IpcEvent::AudioStateChanged, {
            {"playbackState", int(state)}, {"loaded", loaded},
            {"mediaStatus", int(loaded ? AudioEngine::LoadedMedia : AudioEngine::NoMedia)},
            {"duration", 60000}, {"position", ms}
        });
    };
    auto label = [](int i) { return QStringLiteral("计时标记  ·  %1 秒").arg(2 * i); };
    QVariantList data;
    for (int i = 0; i < 30; ++i)
        data.append(QVariantMap{{"time", i * 2000}, {"text", label(i)}});
    auto lyrics = [](const QVariantList &lines, const QVariantList &translation = {}) {
        IpcClient::instance()->eventReceived(IpcEvent::ApiLyricsChanged, {
            {"lyrics", QCborArray::fromVariantList(lines)},
            {"translate", QCborArray::fromVariantList(translation)}
        });
    };
    lyrics(data);
    auto row = [&](int i) -> QQuickItem * {
        auto *root = qobject_cast<QQuickItem *>(host->stageRootItem());
        auto *text = withProperty(root, "text", label(i));
        return text ? text->parentItem() : nullptr;
    };
    auto aligned = [&](int i) {
        return waitFor([&] {
            auto *item = row(i);
            auto *pane = item ? item->parentItem() : nullptr;
            return pane && pane->height() > 0 && music->lyricIndex() == i
                && item->property("isCurrent").toBool() && item->property("opacityAnime").toDouble() > 0.9
                && !pane->property("isUserScrolling").toBool()
                && pane->property("scrollOffset").toInt() == 0
                && qAbs(item->y() - qFloor(pane->height() * 0.32)) <= 1;
        });
    };
    shell->resize(1160, 760);
    shell->openLyricPage();
    if (!check("follow-ready", waitFor([&] { return overlay->isOpen() && row(0); })
               && aligned(0) && !music->lyricFollowActive()))
        return;
    auto *title = shell->findChild<TitleBarWidget *>();
    auto *translate = qobject_cast<QPushButton *>(overlay->translateButton());
    auto *style = qobject_cast<QPushButton *>(overlay->styleButton());
    if (!check("translation-absent", title && style && translate && translate->isVisible() && !translate->isEnabled()
               && translate->toolTip().contains("暂无译文")))
        return;
    auto controlsShown = [&] {
        return title->settingsButton()->isVisible() && title->fullScreenButton()->isVisible()
            && !title->settingsButton()->graphicsEffect() && !title->fullScreenButton()->graphicsEffect();
    };
    QVariantList translation(data.size(), QString());
    translation[0] = QStringLiteral("第一行译文");
    lyrics(data, translation);
    check("translation-after-style", controlsShown() && translate->isVisible() && translate->isEnabled()
          && translate->isCheckable() && translate->isChecked()
          && translate->size() == style->size() && translate->size() == QSize(40, 40)
          && translate->x() - style->x() == style->x() - overlay->themeButton()->x()
          && translate->geometry().center().y() == style->geometry().center().y());
    // Render only the control. The animated stage behind it must not affect pixel comparisons.
    auto face = [](QWidget *button) {
        QImage image(button->size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        button->render(&image, QPoint(), QRegion(), QWidget::RenderFlags());
        return image;
    };
    auto hover = [](QWidget *button) {
        QEnterEvent enter({20, 20}, {20, 20}, button->mapToGlobal(QPoint(20, 20)));
        QApplication::sendEvent(button, &enter);
    };
    auto leave = [](QWidget *button) {
        QEvent event(QEvent::Leave);
        QApplication::sendEvent(button, &event);
    };
    leave(translate);
    leave(style);
    const auto idle = face(style);
    const QPoint edge(5, 20);
    check("translation-flat", face(translate).pixelColor(edge).alpha() == 0
          && idle.pixelColor(edge).alpha() == 0);
    hover(translate);
    hover(style);
    check("translation-hover", face(translate).pixelColor(edge) == face(style).pixelColor(edge)
          && face(style).pixelColor(edge).alpha() > 0);
    leave(translate);
    leave(style);
    style->setFocus(Qt::TabFocusReason);
    check("style-key-focus", shell->focusWidget() == style && face(style) != idle
          && !style->testAttribute(Qt::WA_MacShowFocusRect));
    auto visibleText = [&] {
        auto *root = qobject_cast<QQuickItem *>(host->stageRootItem());
        return withProperty(root, "text", QStringLiteral("第一行译文")) != nullptr;
    };
    check("translation-text", waitFor(visibleText));
    translate->setFocus(Qt::TabFocusReason);
    for (auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent space(type, Qt::Key_Space, Qt::NoModifier);
        QApplication::sendEvent(translate, &space);
    }
    check("translation-toggle-off", !translate->isChecked() && waitFor([&] { return !visibleText(); }));
    translate->click();
    check("translation-toggle-on", translate->isChecked() && waitFor(visibleText));
    audio(1200, AudioEngine::PlayingState);
    check("follow-playing", aligned(1) && music->lyricFollowActive() && music->lyricPositionMs() > 1200);
    audio(24400);
    if (!check("follow-paused-seek", aligned(12) && music->lyricPositionMs() == 24400))
        return;
    check("follow-grab", shell->grab().save(dir + "/aligned.png"));
    overlay->forceHideChrome();
    check("stage-buttons-hide", !title->settingsButton()->isVisible() && !title->fullScreenButton()->isVisible()
          && translate->geometry().bottom() < 0 && shell->grab().save(dir + "/hidden.png"));
    QTimer movement;
    QObject::connect(&movement, &QTimer::timeout, overlay, &LyricOverlayWidget::nudgeMouseActivity);
    movement.start(10);
    check("stage-buttons-return", waitFor([&] { return overlay->hideOffset() == 0 && controlsShown(); })
          && translate->isVisible() && translate->y() >= 0);
    movement.stop();
    // No synthetic leave on click. The overlay must remove hover when it covers the anchor.
    style->setFocus(Qt::MouseFocusReason);
    hover(style);
    style->click();
    check("style-hover-cleared", host->styleActive() && face(style) == idle);
    auto *offset = StyleChecks::item(host, "lyricStyleOffset");
    if (!check("follow-calibration-slider", offset))
        return;
    offset->setProperty("value", 2000);
    QMetaObject::invokeMethod(offset, "moved");
    check("follow-calibration", aligned(13) && music->lyricOffsetMs() == 2000);
    offset->setProperty("value", 0);
    QMetaObject::invokeMethod(offset, "moved");
    host->setStyleOpen(false);
    check("style-focus-restored", waitFor([&] {
        return !host->styleActive() && shell->focusWidget() == style;
    }) && face(style) == idle);
    audio(4400);
    if (!check("follow-backwards", aligned(2) && music->lyricOffsetMs() == 0))
        return;

    auto *pane = row(2)->parentItem();
    auto *view = host->findChild<QQuickWidget *>();
    const QPointF pos = pane->mapToScene(pane->boundingRect().center());
    auto *cue = StyleChecks::item(host, "lyricSeekCue");
    if (!check("cue-hidden-on-follow", cue && !cue->isVisible()))
        return;
    auto wheel = [&](int angle, int pixels = 0) {
        QWheelEvent event(pos, view->mapToGlobal(pos), QPoint(0, pixels), QPoint(0, angle),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view, &event);
    };
    wheel(-120);
    audio(10400);
    check("follow-wheel-browse", waitFor([&] {
        return pane->property("isUserScrolling").toBool() && pane->property("scrollOffset").toInt() < 0
            && row(5) && row(5)->property("isCurrent").toBool();
    }));
    check("follow-wheel-returns", aligned(5) && !cue->isVisible());

    // A wrapped translation changes the distance to the target. Use actual row coordinates
    // and a trackpad delta, then click the time, without resuming paused playback.
    translation[6] = QStringLiteral("两行译文\n第二行");
    lyrics(data, translation);
    Style::instance()->set_lyricCalibrationMs(1000);
    if (!check("cue-variable-height", waitFor([&] {
            return row(6) && row(9) && row(6)->height() > row(9)->height() * 1.5
                && music->lyricOffsetMs() == 1000;
        }) && aligned(5)))
        return;
    wheel(-120, qRound(row(5)->y() - row(9)->y()));
    if (!check("cue-calibrated-time", waitFor([&] {
            return cue->isVisible() && cue->property("text").toString() == "00:17"
                && qAbs(row(9)->y() - pane->height() * .32) <= 1;
        })))
        return;
    StyleChecks::settle(350);
    const auto center = cue->mapToItem(pane, cue->boundingRect().center());
    check("cue-left-of-line", center.x() + cue->width() / 2 < 0 && center.y() >= row(9)->y()
          && center.y() < row(9)->y() + row(9)->height() / 2 && shell->grab().save(dir + "/seek.png"));
    check("cue-click-time", StyleChecks::click(host, cue->mapToScene({cue->width() - 18, cue->height() / 2}))
          && aligned(9) && !cue->isVisible() && music->lyricPositionMs() == 17000);

    wheel(12000);
    check("cue-click-icon", waitFor([&] {
        return cue->isVisible() && cue->property("text").toString() == "00:00";
    }) && StyleChecks::click(host, cue->mapToScene({16, cue->height() / 2}))
          && aligned(0) && !cue->isVisible() && music->lyricPositionMs() == 0);

    wheel(-120);
    check("cue-shows-again", waitFor([&] { return cue->isVisible(); }));
    lyrics({data.first()});
    if (!check("cue-reset-on-replace", waitFor([&] {
            return !cue->isVisible() && !pane->property("isUserScrolling").toBool() && !row(1);
        })))
        return;
    wheel(-120);
    StyleChecks::settle(80);
    check("cue-no-placeholder", !cue->isVisible() && !pane->property("isUserScrolling").toBool());
    Style::instance()->set_lyricCalibrationMs(0);
    lyrics(data, translation);
    audio(10400);
    const auto previousHeight = pane->height();
    shell->resize(1160, 860);
    check("follow-resize", waitFor([&] { return pane->height() != previousHeight; }) && aligned(5));
    overlay->forceHideChrome();
    shell->closeLyricPage();
    check("stage-buttons-on-exit", controlsShown());
    if (!check("follow-unloaded", waitFor([&] { return !overlay->active() && !music->lyricFollowActive(); })))
        return;
    audio(32400);
    shell->openLyricPage();
    check("follow-reopen", waitFor([&] { return overlay->isOpen(); }) && music->lyricFollowActive() && aligned(16));
    check("translation-reopen", translate->isVisible() && controlsShown());
    const QVariantMap word{{"text", label(0)}, {"offset", 0}, {"duration", 2400}};
    audio(3400);
    lyrics({QVariantMap{{"time", 0}, {"text", label(0)}, {"info", QVariantList{word}}}, data.at(3)});
    check("follow-instrumental", waitFor([&] {
        auto *item = row(0);
        return item && music->lyricIndex() == 0 && !row(1) && item->property("isCurrent").toBool()
            && item->property("opacityAnime").toDouble() < 0.1 && item->y() > 0
            && item->y() < item->parentItem()->height() * 0.32 - 20;
    }));
    Style::instance()->set_lyricCalibrationMs(-2000);
    check("follow-instrumental-return", aligned(0) && music->lyricOffsetMs() == -2000);
    audio(0, AudioEngine::StoppedState);
    check("follow-stop", !music->lyricFollowActive());
    shell->closeLyricPage();
    check("follow-close", waitFor([&] { return !overlay->active(); }));
}
