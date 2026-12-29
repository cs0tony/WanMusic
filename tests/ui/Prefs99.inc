// SPDX-License-Identifier: Apache-2.0
// prefs99 writes through real controls. prefs99read uses the same isolated DATA_DIR after restart.
static void checkPrefs99(SettingsPage *settings, const QString &dir, bool readback)
{
    const auto check = [](const QString &key, bool ok) {
        qInfo().noquote() << "CHECK prefs99" << key << (ok ? "= ok" : "= FAIL");
    };
    if (!QStandardPaths::isTestModeEnabled() || !settings) {
        check("isolated-settings", false);
        return;
    }
    auto *cfg = Config::instance();
    auto *stack = settings->findChild<QStackedWidget *>();
    check("existing-sections", stack && stack->count() == 8);
    if (!stack || stack->count() != 8)
        return;
    settings->showSection(0);
    auto *general = stack->widget(0);
    auto *pattern = general->findChild<QLineEdit *>("downloadNamePattern");
    auto *folder = general->findChild<QWElidedLabel *>("downloadFolder");
    auto *jobs = general->findChild<QWSpinBox *>("downloadConcurrency");
    auto *conflict = general->findChild<QComboBox *>("downloadConflict");
    settings->showSection(2);
    auto *player = stack->widget(2);
    auto *play = player->findChild<QComboBox *>("soundQuality");
    auto *quality = player->findChild<QComboBox *>("downloadQuality");
    auto *limit = player->findChild<QWSpinBox *>("streamCacheLimitMb");
    const bool ready = pattern && folder && jobs && conflict && play && quality && limit;
    check("controls", ready);
    if (!ready)
        return;
    auto *embed = general->findChild<QWSwitch *>("downloadEmbed");
    const QString data = qEnvironmentVariable("WANMUSIC_DATA_DIR");
    const QString custom = data + "/Downloads/我的音乐";
    const QString format = "{album} - {artist} - {title}";
    SettingsFile ini(data + "/com.wanmusicproject.wanmusic/WanMusic.ini");
    if (!readback) {
        const auto capture = [&](QWidget *target, const QString &name) {
            QApplication::processEvents();
            auto *scroll = stack->currentWidget()->findChild<QScrollArea *>();
            if (!scroll)
                return false;
            scroll->verticalScrollBar()->setValue(
                target->mapTo(scroll->widget(), QPoint()).y() - scroll->viewport()->height() / 2);
            QApplication::processEvents();
            return settings->window()->grab().save(dir + "/" + name + ".png");
        };
        check("player-shot", capture(quality, "quality"));
        check("cache-shot", capture(limit, "cache"));
        check("default-cache", limit->value() == 512 && cfg->streamCacheLimitMb() == 512);
        const QCborMap snapshot = cfg->buildSnapshot();
        cfg->applySnapshot({{QStringLiteral("options"), QCborMap{{QStringLiteral("streamCacheLimitMb"), 999}}}});
        check("flat-config-snapshot", cfg->streamCacheLimitMb() == 512
              && snapshot.value(QStringLiteral("streamCacheLimitMb")).toInteger() == 512
              && !snapshot.contains(QStringLiteral("pluginServer"))
              && !snapshot.contains(QStringLiteral("autoPluginUpdate")));
        const QPoint plus(limit->width() - 19, limit->height() / 2);
        for (auto type : { QEvent::MouseButtonPress, QEvent::MouseButtonRelease }) {
            QMouseEvent click(type, plus, limit->mapToGlobal(plus), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                              Qt::NoModifier);
            QApplication::sendEvent(limit, &click);
        }
        check("cache-step", limit->value() == 576 && cfg->streamCacheLimitMb() == 576);
        auto *area = player->findChild<QScrollArea *>();
        auto *bar = area ? area->verticalScrollBar() : nullptr;
        const int before = bar ? bar->value() : 0;
        QWheelEvent wheel(plus, limit->mapToGlobal(plus), {}, QPoint(0, 120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(limit, &wheel);
        check("cache-no-wheel", limit->value() == 576 && cfg->streamCacheLimitMb() == 576
                                && bar && bar->value() < before);
        auto *edit = limit->findChild<QLineEdit *>();
        check("cache-editor", edit != nullptr);
        if (!edit)
            return;
        const auto type = [edit](const QString &digits) {
            edit->setFocus();
            edit->selectAll();
            for (const auto digit : digits) {
                QKeyEvent key(QEvent::KeyPress, Qt::Key_0 + digit.digitValue(),
                              Qt::NoModifier, QString(digit));
                QApplication::sendEvent(edit, &key);
            }
        };
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        type("1024");
        check("cache-typing", edit->text() == "1024" && cfg->streamCacheLimitMb() == 1024);
        type("1");
        check("cache-typing-prefix", edit->text() == "1" && cfg->streamCacheLimitMb() == 1024);
        QApplication::sendEvent(edit, &enter);
        check("cache-enter", edit->text() == "128" && cfg->streamCacheLimitMb() == 128);
        type("16384");
        edit->clearFocus();
        check("cache-focusout", edit->text() == "10240" && cfg->streamCacheLimitMb() == 10240);
        edit->clear();
        QApplication::sendEvent(edit, &enter);
        check("cache-empty-enter", edit->text() == "10240" && cfg->streamCacheLimitMb() == 10240);
        limit->setValue(0);
        check("cache-floor", limit->value() == 128 && cfg->streamCacheLimitMb() == 128);
        limit->setValue(16384);
        check("cache-ceiling", limit->value() == 10240 && cfg->streamCacheLimitMb() == 10240);
        cfg->set_streamCacheLimitMb(1);
        cfg->set_streamCacheLimitMb(16384);
        check("cache-direct-setter-limit", cfg->streamCacheLimitMb() == 10240 && limit->value() == 10240);

        const auto pick = [](QComboBox *box, int i) {
            box->setCurrentIndex(i);
            emit box->activated(i);
        };
        check("default-lossless", cfg->downloadQuality() == 2 && quality->currentText() == "无损");
        pick(play, 0);
        check("independent-play", cfg->soundQuality() == 0 && cfg->downloadQuality() == 2);
        pick(quality, 2);
        check("independent-download", cfg->soundQuality() == 0 && cfg->downloadQuality() == 1);
        pick(quality, 0);
        pick(play, 1);
        check("follow", cfg->downloadQuality() == -1 && quality->currentText() == "跟随播放音质");

        settings->showSection(0);
        check("general-shot", capture(jobs, "download"));
        check("default-path", folder->text().endsWith("/WanMusic"));
        cfg->set_downloadFolder(custom);
        check("exact-custom-path", folder->text() == custom);
        check("default-pattern", pattern->text() == "{artist} - {title}");
        pattern->clear();
        emit pattern->editingFinished();
        check("empty-pattern", pattern->text() == "{artist} - {title}");
        pattern->setText(format);
        emit pattern->editingFinished();
        check("pattern-write", cfg->downloadNamePattern() == format);
        check("conflict-default", conflict->currentIndex() == 0 && conflict->count() == 2);
        pick(conflict, 1);
        check("skip", cfg->downloadConflict() == 1);
        check("concurrency-default", jobs->value() == 3);
        jobs->setValue(-1);
        check("concurrency-min", jobs->value() == 1 && cfg->downloadConcurrency() == 1);
        jobs->setValue(9);
        check("concurrency-max", jobs->value() == 6 && cfg->downloadConcurrency() == 6);
    } else {
        check("cache-persist", limit->value() == 10240 &&
              ini.value("StreamCache", "streamCacheLimitMb").toInt() == 10240);
        check("quality-persist", cfg->downloadQuality() == -1 && quality->currentIndex() == 0 &&
              ini.value("Options", "downloadQuality").toInt() == -1);
        check("files-persist", pattern->text() == format && folder->text() == custom &&
              ini.value("Options", "downloadNamePattern").toString() == format);
        check("tasks-persist", jobs->value() == 6 && conflict->currentIndex() == 1);
    }
    for (const char *key : { "downloadAskPath", "downloadAllowFallback", "downloadEmbed",
                             "downloadLyrics", "downloadCover", "downloadMetadata",
                             "downloadAutoImport", "streamCacheEnabled" }) {
        const QString name = QString::fromLatin1(key);
        auto *toggle = settings->findChild<QWSwitch *>(name);
        const bool initial = name != "downloadAskPath";
        if (readback) {
            const auto raw = ini.value(name == "streamCacheEnabled" ? "StreamCache" : "Options", name);
            check(name + "-persist", toggle && toggle->isChecked() != initial && raw.isValid()
                                     && raw.toBool() != initial && cfg->property(key).toBool() != initial);
        } else {
            const bool valid = toggle && toggle->isChecked() == initial && toggle->isEnabled();
            if (valid)
                toggle->click();
            check(name, valid && toggle->isChecked() != initial && cfg->property(key).toBool() != initial);
        }
    }
    check("embed-inactive", embed && !embed->isVisibleTo(general));
    if (readback) {
        cfg->applySnapshot({{QStringLiteral("downloadCover"), true},
                            {QStringLiteral("downloadConcurrency"), -1}});
        check("snapshot-rebind", embed && embed->isVisibleTo(general) && jobs->value() == 1);
    }
}
