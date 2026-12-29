// SPDX-License-Identifier: Apache-2.0
// 首页夹具。以实际控件命中和像素验证 1040 分界、叠图、唱片与歌手搜索。
void checkDailyFeature(ShellWindow *shell, SourceHomePage *home, DailyFeatureCard *card,
                       const QString &dir, const std::function<bool(const char *, bool)> &check)
{
    auto *second = card->findChild<QAbstractButton *>("dailyPick1");
    auto *artists = second ? second->findChild<QWidget *>("pickArtists") : nullptr;
    auto *clock = card->findChild<QTimer *>("dailyMotion");
    auto *play = card->findChild<QWButton *>("dailyPlay");
    auto *pb = Playback::create(nullptr, nullptr);
    const int limit = card->maximumWidth();
    shell->resize(1460, 850);
    card->setMaximumWidth(1039);
    if (!check("below-picks", second && artists && clock && waitForUi([&] {
        return card->width() == 1039 && !second->isVisible();
    })))
        return;
    card->setMaximumWidth(1040);
    if (!check("three-picks", waitForUi([&] {
        if (card->width() != 1040 || card->height() != 212)
            return false;
        for (int i = 0; i < 3; ++i) {
            auto *row = card->findChild<QAbstractButton *>("dailyPick" + QString::number(i));
            if (!row || !row->isVisible() || row->text() != QStringLiteral("推荐曲目 %1").arg(i + 1))
                return false;
        }
        return true;
    })))
        return;
    card->setMaximumWidth(limit);
    check("padded-wide", waitForUi([&] {
        return card->width() == home->width() - 48 && card->width() > 1040;
    }));
    auto at = [](const QImage &image, int x, int y) {
        const qreal dpr = image.devicePixelRatio();
        return image.pixelColor(qRound(x * dpr), qRound(y * dpr));
    };
    auto *theme = QWTheme::instance();
    const bool oldTheme = theme->dark();
    for (bool dark : {false, true}) {
        theme->setDark(dark);
        const auto shot = home->grab();
        const auto image = shot.toImage();
        auto sample = [&](int x, int y) {
            const auto pos = card->mapTo(home, QPoint(x, y));
            return at(image, pos.x(), pos.y());
        };
        const auto pos = play->geometry().topLeft();
        check(dark ? "dark-pill" : "light-pill", play->height() == 38 && play->width() >= 112
              && sample(pos.x() + 2, pos.y() + 2).lightness() < 195
              && sample(pos.x() + 10, pos.y() + 19).lightness() > 230);
        const int w = card->width();
        check(dark ? "dark-shadow" : "light-shadow",
              sample(-22, 160).lightness() > sample(-2, 160).lightness()
              && sample(w + 21, 160).lightness() > sample(w + 1, 160).lightness()
              && sample(w / 2, 243).lightness() > sample(w / 2, 215).lightness());
        check(dark ? "dark-stack" : "light-stack",
              shot.save(dir + (dark ? "/wide-dark.png" : "/wide-light.png")));
    }
    theme->setDark(oldTheme);
    check("idle-stopped", !clock->isActive());
    // 相同几何下先采静帧，再固定封套半开帧，验证回到原位后无上一帧残影。
    const auto still = card->grab().toImage();
    check("idle-identical", still == card->grab().toImage() && still.save(dir + "/idle.png"));
    QList<qint64> frames;
    QElapsedTimer watch;
    for (int i = 0; i < 15; ++i) {
        watch.start();
        card->grab();
        frames.append(watch.nsecsElapsed());
    }
    std::sort(frames.begin(), frames.end());
    qInfo() << "[hf30] idle grab median ms" << frames.at(7) / 1e6
            << card->size() << "DPR" << still.devicePixelRatio();

    const QString title = card->accessibleName();
    card->setSectionTitle(QStringLiteral("新标题"));
    check("idle-retitle", still != card->grab().toImage());
    card->setSectionTitle(title);
    card->setOpen(.5);
    const auto halfway = card->grab().toImage();
    check("half-open", halfway != still && halfway.save(dir + "/half.png"));
    card->setOpen(0);
    check("idle-restored", still == card->grab().toImage() && !clock->isActive());
    QEnterEvent enter({80, 80}, {80, 80}, card->mapToGlobal(QPoint(80, 80)));
    QApplication::sendEvent(card, &enter);
    check("fan-start", clock->isActive() && waitForUi([&] {
        return card->open() > .04 && card->open() < 1;
    }, 450));
    check("fan-settled", waitForUi([&] { return card->open() == 1; }, 950));
    const auto frame = card->grab().toImage();
    const int w = card->width();
    check("vinyl-out", at(frame, w - 70, 105).lightness() < 70
          && at(frame, w - 330, 105).blue() > at(frame, w - 330, 105).red());
    check("vinyl-cover-label", at(frame, w - 109, 110).red() > 170);
    check("fanned", frame.save(dir + "/fanned.png"));
    check("rotating-label", waitForUi([&] {
        const auto next = card->grab().toImage();
        return qAbs(at(next, w - 109, 110).green() - at(frame, w - 109, 110).green()) > 28;
    }, 1650));
    QElapsedTimer timer;
    for (const auto &area : {card->rect(), QRect(w - 160, 78, 56, 56)}) {
        QList<qint64> samples;
        for (int i = 0; i < 15; ++i) {
            timer.start();
            card->grab(area);
            samples.append(timer.nsecsElapsed());
        }
        std::sort(samples.begin(), samples.end());
        qInfo() << "[hf30] feature grab median ms" << samples.at(7) / 1e6
                << area.size() << "DPR" << frame.devicePixelRatio();
    }
    auto *search = shell->findChild<SearchPage *>();
    sendMouseMove(artists, {160, 8});
    sendMouseClick(artists, {160, 8});
    check("artist-space", artists->cursor().shape() == Qt::ArrowCursor && home->isVisible()
          && !pb->queue()->count());
    sendMouseMove(artists, {6, 8});
    check("artist-cursor", artists->cursor().shape() == Qt::PointingHandCursor);
    sendMouseMove(artists, {26, 8});
    check("artist-separator", artists->cursor().shape() == Qt::ArrowCursor);
    sendMouseClick(artists, {36, 8});
    check("artist-search", waitForUi([&] {
        return search->isVisible() && search->keyword() == QStringLiteral("南岸") && !pb->queue()->count();
    }));
    check("hidden-stopped", !card->isVisible() && !clock->isActive() && card->open() == 0);
    shell->openPage(0);
    if (!check("return-picks", waitForUi([&] { return second->isVisible(); })))
        return;
    sendMouseClick(second, {55, 14});
    check("play-second", waitForUi([&] {
        return card->isVisible() && pb->queue()->count() == 3 && pb->musicHash() == "home1"
            && pb->queue()->playListIndex() == 1;
    }));
    auto *summary = card->findChild<QWidget *>("dailyArtists");
    sendMouseClick(summary, {6, 10});
    check("summary-artist-search", waitForUi([&] {
        return search->isVisible() && search->keyword() == QStringLiteral("北岸");
    }));
    shell->openPage(0);
    pb->queue()->clear();
    check("empty-before-play-all", waitForUi([&] { return card->isVisible() && !pb->queue()->count(); }));
    shell->resize(1210, 800);
}
