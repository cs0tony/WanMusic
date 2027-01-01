// SPDX-License-Identifier: Apache-2.0
// Included in runPq7Driver. The fixture simulates a remote player with no network.
    if (mode == "play96") {
        QTimer::singleShot(1200, this, [=, this] {
            const auto finish = qScopeGuard([] { QApplication::quit(); });
            if (!QStandardPaths::isTestModeEnabled())
                return;
            const auto wheel = [](QWidget *target, int dy) {
                if (!target)
                    return;
                const auto center = target->rect().center();
                QWidget *win = target->window();
                QWheelEvent event(target->mapTo(win, center), target->mapToGlobal(center),
                                  {}, QPoint(0, dy), Qt::NoButton, Qt::NoModifier,
                                  Qt::NoScrollPhase, false);
                QApplication::sendEvent(win->windowHandle(), &event);
                QApplication::processEvents();
            };
            {
                QScrollArea area(this);
                area.setGeometry(290, 160, 300, 250);
                auto *content = new QWidget;
                content->setMinimumSize(240, 1100);
                area.setWidgetResizable(true);
                area.setWidget(content);
                QWOverlayScrollBar::attach(&area);
                auto *slider = new QWSlider(Qt::Horizontal, content);
                auto *spin = new QWSpinBox(content);
                auto *combo = new QWComboBox(content);
                slider->setGeometry(10, 10, 200, 30);
                spin->setGeometry(10, 60, 200, 30);
                combo->setGeometry(10, 110, 200, 30);
                slider->setValue(43);
                spin->setRange(0, 100);
                spin->setValue(19);
                combo->addItems({"1", "2", "3"});
                combo->setCurrentIndex(1);
                auto *volumeSlider = new QWVolumeSlider(content);
                volumeSlider->setGeometry(10, 150, 200, 28);
                volumeSlider->setValue(66);
                auto *progress = new QWProgressSlider(content);
                progress->setGeometry(10, 190, 200, 28);
                progress->setDurationMs(240000);
                progress->setPositionMs(4000);
                area.show();
                area.raise();
                waitMs(100);
                auto scrolls = [&](QWidget *target) {
                    if (!target)
                        return false;
                    area.verticalScrollBar()->setValue(0);
                    target->setFocus();
                    const auto pos = target->mapTo(this, target->rect().center());
                    QWidget *hit = childAt(pos);
                    wheel(target, -120);
                    const bool moved = waitUntil([&] { return area.verticalScrollBar()->value() > 0; }, 400);
                    qInfo() << "[pq7] wheel" << target << hit << area.verticalScrollBar()->maximum()
                            << moved << slider->value() << spin->value() << combo->currentIndex();
                    return moved && (hit == target || target->isAncestorOf(hit));
                };
                check("wheel-slider", scrolls(slider) && slider->value() == 43);
                check("wheel-edit", scrolls(spin->findChild<QLineEdit *>()) && spin->value() == 19);
                check("wheel-combo", scrolls(combo) && combo->currentIndex() == 1);
                check("wheel-volume-slider", scrolls(volumeSlider) && volumeSlider->value() == 66);
                check("wheel-progress", scrolls(progress) && progress->positionMs() == 4000);
            }
            const int handle = MediaIdentity::handle(SourceFixture::id);
            const QString first = "data:image/x-portable-pixmap,P3%0A1%201%0A255%0A75%2047%2033%0A";
            const QString second = "data:image/x-portable-pixmap,P3%0A1%201%0A255%0A20%20160%20110%0A";
            queue->clear();
            pb->enqueue("沿海公路", "small2-0", "白昼", handle);
            const QueueTrack duplicate{"沿海公路", "small2-0", "白昼", handle, second};
            check("duplicate-unchanged", queue->appendTracks({duplicate}, true) == 0
                  && queue->count() == 1 && queue->trackAt(0).cover.isEmpty());
            pb->enqueue("沿海公路", "small2-0", "白昼", handle, first);
            check("enqueue-cover", queue->count() == 1 && queue->trackAt(0).cover == first);
            pb->enqueue("海岸线", "small2-1", "微光", handle, second);
            pb->playIndex(0);
            auto *cover = m_playBar->coverProbe();
            auto shown = [=](const QColor &color) {
                return waitUntil([=] {
                    const QImage img = cover->coverPixmap().toImage();
                    return !img.isNull() && img.pixelColor(img.rect().center()) == color;
                }, 3500);
            };
            check("bar-first-cover", shown(QColor(75, 47, 33)));
            pb->playIndex(1);
            check("bar-second-cover", shown(QColor(20, 160, 110)));
            check("queue-artwork", queue->trackAt(0).cover == first && queue->trackAt(1).cover == second);
            waitMs(350);
            sendEnter(cover);
            waitMs(280);
            check("hover-overlay", cover->hoverOpacity() > .9);
            check("hover-frame", m_playBar->grab().save(dir + "/bar.png"));
            auto *heart = buttonByTip(m_playBar, "平台喜欢");
            auto *more = buttonByTip(m_playBar, "更多");
            auto *comments = buttonByTip(m_playBar, "评论");
            auto *detail = buttonByTip(m_playBar, "歌曲详情");
            auto *volume = buttonByTip(m_playBar, "音量");
            check("heart-more", heart && more && more->isEnabled() && heart->geometry().right() < more->x()
                  && !buttonByTip(m_playBar, "下载到本地") && !buttonByTip(m_playBar, "收藏到收藏夹"));
            check("comments-detail", comments && detail && comments->geometry().right() < detail->x());
            auto *options = m_playBar->optionsButton(), *desktop = m_playBar->desktopButton();
            check("control-order", volume && desktop && options && volume->parent() == options->parent()
                  && options->geometry().right() < volume->x() && desktop->x() < options->x());
            check("detail-queue", detail && detail->geometry().right() < m_playBar->queueButton()->x());
            pb->setVolume(.5);
            waitMs(150);
            wheel(volume, 120);
            check("wheel-volume-button", volume && waitUntil([&] {
                return qAbs(pb->volume() - .5 - pb->volumeStep()) < .001;
            }, 1500));
            auto *panel = openViaButton();
            waitMs(520);
            if (!panel) {
                check("queue-open", false);
                return;
            }
            const auto rows = panel->queueRows();
            check("queue-visible", panel->isVisible() && rows.size() == 2);
            if (rows.size() != 2)
                return;
            const auto hasCover = [](QWidget *row, const QColor &target) {
                const auto img = row->grab().toImage();
                int n = 0;
                for (int y = 0; y < img.height(); ++y)
                    for (int x = 0; x < img.width(); ++x)
                        n += img.pixelColor(x, y) == target;
                return n >= 300;
            };
            check("queue-first-cover", hasCover(rows[0], QColor(75, 47, 33)));
            check("queue-second-cover", hasCover(rows[1], QColor(20, 160, 110)));
            check("queue-frame", grab().save(dir + "/queue.png"));
            const QPoint pt = rows.first()->rect().center();
            QContextMenuEvent request(QContextMenuEvent::Mouse, pt, rows.first()->mapToGlobal(pt));
            QApplication::sendEvent(rows.first(), &request);
            auto *popup = TrackMenuProbe::active();
            QStringList labels;
            if (popup) {
                auto *menu = popup->menu();
                for (int i = 0; i < menu->count(); ++i)
                    labels.append(menu->item(i)->title());
            }
            check("menu-open", panel->isVisible() && popup
                  && labels == QStringList{"播放", "下一首播放", "收藏到收藏夹", "从播放列表移除"});
            if (popup) {
                check("menu-frame", popup->grab().save(dir + "/menu.png"));
                popup->close();
            }
            check("menu-dismiss", !TrackMenuProbe::active() && panel->isVisible() && queue->rowCount() == 2);
            queue->savePlaylist("封面回归");
            auto *saved = queue->savedPlaylists();
            if (!waitUntil([&] { return saved->rowCount() > 0; }, 3000)) {
                check("queue-save", false);
                return;
            }
            queue->previewPlaylist(saved->index(0, 0).data(SavedPlaylistsModel::PlaylistIdRole).toInt());
            auto *preview = queue->playlistPreview();
            check("saved-cover-roundtrip", waitUntil([&] {
                return preview->rowCount() == 2
                    && preview->index(0, 0).data(PlaylistPreviewModel::CoverRole).toString() == first
                    && preview->index(1, 0).data(PlaylistPreviewModel::CoverRole).toString() == second;
            }, 3000));
        });
        return;
    }
