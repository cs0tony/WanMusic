// SPDX-License-Identifier: Apache-2.0
// Included inside LyricPluginsDriver.cpp. Exercise the live plugin scene and its own styleOptions.
void runStylePanel(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[style115] driver start" << dir;
    auto *catalog = ExtensionCatalog::instance();
    auto *host = shell->findChild<LyricPageHost *>();
    auto *overlay = shell->findChild<LyricOverlayWidget *>();
    auto *anchor = overlay ? qobject_cast<QPushButton *>(overlay->styleButton()) : nullptr;
    const QStringList ids{"builtin.default", "builtin.3d(Beta)"};
    if (!check("style115-isolated", QStandardPaths::isTestModeEnabled()
               && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && host && anchor
               && waitFor([&] {
                   for (const auto &id : ids)
                       if (catalog->lyricInfo(id).value("source").toString().isEmpty())
                           return false;
                   return true;
               })))
        return;
    check("style115-merged", catalog->lyricInfo("builtin.free").isEmpty());
    auto *style = Style::instance();
    style->set_lyricHideGui(false);
    shell->resize(1160, 720);
    shell->activateWindow();
    shell->openLyricPage();
    auto item = [&](const QString &name) { return StyleChecks::item(host, name); };
    QPointer<QQuickWidget> view = host->findChild<QQuickWidget *>();
    QPointer<QQuickItem> root = qobject_cast<QQuickItem *>(host->stageRootItem());
    if (!check("style115-lazy", view && root && waitFor([&] { return overlay->isOpen(); })
               && !host->styleActive() && !item("lyricStylePanel")))
        return;

    QPointer<QQuickItem> layer, panel, options, scroll;
    auto released = [&] {
        return !host->styleActive() && !layer && !panel && !options && !scroll;
    };
    auto open = [&] {
        anchor->click();
        return waitFor([&] {
            layer = item("lyricStyleLayer");
            panel = item("lyricStylePanel");
            scroll = item("lyricStyleScroll");
            auto *loader = item("lyricStyleOptions");
            if (!layer || !panel || !scroll || !loader || layer->opacity() < .99)
                return false;
            options = qobject_cast<QQuickItem *>(loader->property("item").value<QObject *>());
            return host->styleActive() && options && options->height() > 0
                && view && root && root.data() == host->stageRootItem()
                && panel->window() == view->quickWindow() && options->window() == root->window()
                && host->findChildren<QQuickWidget *>().size() == 1;
        });
    };
    anchor->click();
    host->setStyleOpen(false);
    if (!check("style115-immediate-close", waitFor([&] { return released() && !item("lyricStylePanel"); })))
        return;
    auto row = [&](const QString &name) { return withProperty(options, "label", name); };
    auto wheel = [&](QPointF point) {
        QWheelEvent event(point, view->mapToGlobal(point), {}, QPoint(0, -120),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view, &event);
    };
    const QPointF outside(14, view->height() / 2.);
    auto interact = [&](QQuickItem *control, qreal fraction = .5) {
        if (!control)
            return false;
        const auto center = control->mapToItem(scroll, control->boundingRect().center());
        const auto limit = qMax(0., scroll->property("contentHeight").toDouble() - scroll->height());
        scroll->setProperty("contentY", qBound(0., scroll->property("contentY").toDouble()
                                              + center.y() - scroll->height() / 2, limit));
        return StyleChecks::click(host, control->mapToScene({control->width() * fraction, control->height() / 2}));
    };

    for (const auto &id : ids) {
        const bool basic = id == ids.first();
        auto expect = [&](const char *key, bool ok) { return check(qPrintable(id + "-" + key), ok); };
        // The previous plugin's second panel is still open at the time of selection.
        catalog->selectLyrics(id);
        QPointer<QQuickItem> theme;
        if (!expect("select", waitFor([&] {
                if (!root || !released() || catalog->lyricsId() != id
                    || root->property("lyricThemeSource") != catalog->lyricInfo(id).value("source"))
                    return false;
                theme = withProperty(root, "lyricSize", style->lyricSize());
                return !theme.isNull();
            })) || !expect("same-scene", open()))
            return;
        auto *size = item("lyricStyleSize");
        if (!expect("controls", size && item("lyricStyleOffset") && item("lyricStyleHide")
                    && bool(row("封面模式")) == basic
                    && bool(row("背景样式")) == basic && bool(row("歌词间隔")) == basic
                    && bool(row("相机距离")) == !basic))
            return;
        const auto atAnchor = anchor->mapTo(shell, anchor->rect().center());
        const auto atBar = view->mapTo(shell, QPoint(view->width() / 2, view->height() - 40));
        expect("modal", shell->focusWidget() == view.data() && layer->hasActiveFocus()
               && shell->childAt(atAnchor) == view.data() && shell->childAt(atBar) == view.data()
               && StyleChecks::click(host, panel->mapToScene({36, 25})) && root->property("styleOpen").toBool());
        expect("grab", waitFor([&] {
            // A loaded, focused panel can precede QQuickWidget's next painted frame.
            if (!panel || !view)
                return false;
            const QPixmap shot = shell->grab();
            const auto pos = view->mapTo(shell, panel->mapToScene({14, 36}).toPoint());
            const auto actual = shot.toImage().pixelColor(pos * shot.devicePixelRatio());
            const auto expected = panel->property("color").value<QColor>();
            return qAbs(actual.red() - expected.red()) < 5 && qAbs(actual.green() - expected.green()) < 5
                && qAbs(actual.blue() - expected.blue()) < 5 && shot.save(dir + "/" + id + ".png");
        }));

        auto specific = [&] {
            return withProperty(row(basic ? "歌词间隔" : "相机距离"), "from", basic ? 6 : 50);
        };
        auto *slider = specific();
        if (!expect("plugin-slider", slider && scroll->property("contentHeight").toDouble() > scroll->height()))
            return;
        if (basic) {
            expect("custom-controls", row("高级逐行弹簧动画") && row("显示音波效果")
                   && row("当前行逐字颜色") && row("歌词默认颜色"));
            expect("defaults", withProperty(row("背景样式"), "choice", 0)
                   && withProperty(row("显示歌曲名"), "switchTrue", true)
                   && withProperty(row("显示歌手名"), "switchTrue", true)
                   && withProperty(row("封面模式"), "choice", 0)
                   && withProperty(row("设置主题模式"), "choice", 0));
            auto *defaultLines = withProperty(theme, "isUserScrolling", false);
            expect("default-colors", defaultLines && defaultLines->property("lineColor").value<QColor>() == Qt::white
                   && defaultLines->property("sungColor").value<QColor>() == Qt::white);
            expect("lyric-defaults", slider->property("value").toInt() == 10
                   && withProperty(row("歌词卡片翻转"), "value", 0)
                   && withProperty(row("当前行放大"), "value", 102)
                   && withProperty(row("非当前行透明度"), "value", 26));
            auto *config = view->engine()->singletonInstance<QObject *>("WanMusic", "DefaultLyricConfig");
            if (!expect("config", config && defaultLines))
                return;
            config->setProperty("lyricLineColor", QColor("#abcdef"));
            config->setProperty("lyricSungColor", QColor("#fedcba"));
            expect("live-colors", defaultLines->property("lineColor").value<QColor>() == QColor("#abcdef")
                   && defaultLines->property("sungColor").value<QColor>() == QColor("#fedcba"));
            config->setProperty("lyricLineColor", QColor(Qt::white));
            config->setProperty("lyricSungColor", QColor(Qt::white));

            auto selectBackground = [&](const char *text, int choice) {
                auto *group = row("背景样式");
                return interact(withProperty(group, "text", text))
                    && waitFor([&] { return withProperty(group, "choice", choice); });
            };
            expect("image", selectBackground("图片", 1) && waitFor([&] {
                auto *picture = item("lyricBackgroundImage");
                return picture && picture->property("status").toInt() == 1;
            }));
            expect("no-empty-video", selectBackground("视频", 2) && row("背景视频")
                   && !item("lyricBackgroundImage") && !item("lyricBackgroundVideo"));
            QPointer<QQuickItem> video;
            const auto clip = qEnvironmentVariable("WANMUSIC_LYRIC_BACKGROUND_FIXTURE");
            if (!clip.isEmpty()) {
                config->setProperty("bgVideo", QUrl::fromLocalFile(clip).toString());
                expect("video-muted", waitFor([&] {
                    video = item("lyricBackgroundVideo");
                    return video && video->property("muted").toBool() && video->property("position").toInt() > 0;
                }));
            }
            expect("stars", selectBackground("星空", 3) && item("lyricBackgroundStars") && !video);
            config->setProperty("bgVideo", QString());
            expect("fluid", selectBackground("流体", 0) && !item("lyricBackgroundStars"));
            auto toggle = [&](const char *label, bool current) {
                return interact(withProperty(row(label), "switchTrue", current));
            };
            auto *title = item("lyricCoverTitle"), *artist = item("lyricCoverArtist");
            expect("toggle-title", title && artist && toggle("显示歌曲名", true)
                   && !title->isVisible() && artist->isVisible() && toggle("显示歌曲名", false)
                   && title->isVisible());
            expect("toggle-artist", title && artist && toggle("显示歌手名", true)
                   && !artist->isVisible() && title->isVisible() && toggle("显示歌手名", false)
                   && artist->isVisible());
            const int oldSize = style->lyricSize();
            expect("live-size", interact(size, .8) && waitFor([&] {
                return theme && style->lyricSize() != oldSize && theme->property("lyricSize") == style->lyricSize();
            }));
            auto *cover = withProperty(row("设置主题模式"), "text", "封面");
            expect("live-layout", interact(cover) && waitFor([&] {
                return theme && theme->property("lyricType") == 1 && style->lyricLayoutMode() == 1;
            }));
        }
        const auto radius = theme->property("camRadius");
        scroll->setProperty("contentY", 0.);
        wheel(scroll->mapToScene({40, 70}));
        expect("scroll", waitFor([&] {
            return scroll && scroll->property("contentY").toDouble() > 0 && !scroll->property("moving").toBool();
        }));
        if (!basic) {
            wheel(outside);
            expect("masked-wheel", theme->property("camRadius") == radius && host->styleActive());
        }
        const int old = slider->property("value").toInt();
        int value = 0;
        expect("live-option", interact(slider, .8) && waitFor([&] {
            value = slider->property("value").toInt();
            if (!theme || value == old)
                return false;
            if (!basic)
                return qAbs(theme->property("camRadius").toDouble() - value / 10.) < .001;
            auto *lines = withProperty(theme, "isUserScrolling", false);
            const double spacing = theme->property("standHeight").toDouble() * value / 16.;
            return lines && qAbs(lines->property("lineSpacing").toDouble() - spacing) < .01;
        }));

        QPointer<QQuickItem> reflection;
        auto reflectionSwitch = [&](bool enabled) {
            return withProperty(row("封面倒影"), "switchTrue", enabled);
        };
        if (basic) {
            if (!expect("reflection-off", reflectionSwitch(false) && !item("lyricCoverReflection")))
                return;
            if (!expect("reflection-on", interact(reflectionSwitch(false)) && waitFor([&] {
                    reflection = item("lyricCoverReflection");
                    return reflectionSwitch(true) && reflection && reflection->isVisible()
                        && reflection->width() > 0 && reflection->height() > 0;
                })))
                return;
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(view, &escape);
        } else {
            StyleChecks::click(host, outside);
        }
        if (!expect("release", waitFor([&] {
                return released() && overlay->isOpen() && shell->focusWidget() == anchor;
            })))
            return;
        if (basic) {
            // Capture the reflected cover itself after the modal layer has been destroyed.
            StyleChecks::settle();
            expect("reflection-grab", reflection && reflection->isVisible() && waitFor([&] {
                const auto shot = shell->grab();
                const auto pixels = shot.toImage();
                const auto at = [&](double y) {
                    const auto scene = reflection->mapToScene({reflection->width() * .5, reflection->height() * y});
                    return pixels.pixelColor(view->mapTo(shell, scene.toPoint()) * shot.devicePixelRatio());
                };
                // The bundled test art has a light blue bottom edge. Verify that
                // pixels actually appear and fade out, not only the item's bounds.
                const auto top = at(.06), bottom = at(.94);
                return top.blue() > bottom.blue() + 15 && top.green() > bottom.green() + 10
                    && shot.save(dir + "/reflection.png");
            }));
        }
        if (!expect("reopen", open()))
            return;
        expect("retained", item("lyricStyleSize") && item("lyricStyleSize")->property("value") == style->lyricSize()
               && specific() && specific()->property("value").toInt() == value
               && (!basic || withProperty(row("设置主题模式"), "choice", 1)));
        if (basic) {
            expect("reflection-retained", reflectionSwitch(true) && reflection
                   && item("lyricCoverReflection") == reflection);
            expect("reflection-release", interact(reflectionSwitch(true)) && waitFor([&] {
                return reflectionSwitch(false) && !reflection && !item("lyricCoverReflection");
            }));
            if (!expect("button-close", StyleChecks::click(host, "lyricStyleClose") && waitFor(released))
                || !expect("button-reopen", open() && reflectionSwitch(false) && !item("lyricCoverReflection")))
                return;
        }
    }
    shell->closeLyricPage();
    check("style115-unloaded", waitFor([&] { return released() && !overlay->active() && !root; }));
}
