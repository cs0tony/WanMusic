// SPDX-License-Identifier: Apache-2.0
// Run with an isolated copy of the unmodified JIZURA 1.0.0 lyrics plugin.
void runJizuraPanel(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[jizura119] driver start" << dir;
    auto *catalog = ExtensionCatalog::instance();
    auto *host = shell->findChild<LyricPageHost *>();
    auto *overlay = shell->findChild<LyricOverlayWidget *>();
    const QString id = QStringLiteral("jizura");
    if (!check("jizura-isolated", QStandardPaths::isTestModeEnabled()
               && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && host && overlay
               && waitFor([&] { return !catalog->lyricInfo(id).value("source").toString().isEmpty(); })))
        return;
    Style::instance()->set_lyricHideGui(false);
    shell->resize(1160, 720);
    catalog->selectLyrics(id);
    if (!check("jizura-select", waitFor([&] { return catalog->lyricsId() == id; })))
        return;
    shell->openLyricPage();
    QPointer<QQuickItem> scene;
    if (!check("jizura-live", waitFor([&] {
            scene = withProperty(qobject_cast<QQuickItem *>(host->stageRootItem()), "styleKey", "noir");
            return overlay->isOpen() && scene;
        })))
        return;
    auto item = [&](const QString &name) { return StyleChecks::item(host, name); };
    QPointer<QQuickItem> options;
    auto open = [&] {
        host->setStyleOpen(true);
        return waitFor([&] {
            auto *loader = item("lyricStyleOptions");
            if (!loader)
                return false;
            options = qobject_cast<QQuickItem *>(loader->property("item").value<QObject *>());
            return options && options->height() > 0 && scene && options->window() == scene->window();
        });
    };
    const bool loaded = open();
    check("jizura-common", item("lyricStyleSize") && item("lyricStyleOffset") && item("lyricStyleHide"));
    if (!check("jizura-options", loaded))
        return;
    auto row = [&](const QString &label) { return withProperty(options, "label", label); };
    auto *scroll = item("lyricStyleScroll");
    if (!check("jizura-groups", row("风格") && row("画质") && row("切镜密度") && scroll
               && scroll->property("contentHeight").toDouble() > scroll->height()))
        return;
    StyleChecks::settle();
    check("jizura-grab", shell->grab().save(dir + "/jizura.png"));
    auto *choice = withProperty(options, "text", "绯红信号");
    if (!check("jizura-style", choice && StyleChecks::click(host, choice->mapToScene(choice->boundingRect().center()))
               && waitFor([&] { return scene && scene->property("styleKey") == "crimson"; })))
        return;
    const bool original = scene->property("useCoverColors").toBool();
    auto *toggle = withProperty(row("跟随封面配色"), "switchTrue", original);
    if (!check("jizura-toggle", toggle && toggle->width() > 0))
        return;
    const auto center = toggle->mapToItem(scroll, toggle->boundingRect().center());
    scroll->setProperty("contentY", qMax(0., center.y() - scroll->height() / 2));
    StyleChecks::settle();
    check("jizura-update", StyleChecks::click(host, toggle->mapToScene(toggle->boundingRect().center()))
           && waitFor([&] { return scene && scene->property("useCoverColors").toBool() != original; }));
    host->setStyleOpen(false);
    check("jizura-release", waitFor([&] { return !options && !host->styleActive(); }));
    check("jizura-retained", open() && withProperty(row("跟随封面配色"), "switchTrue", !original)
          && withProperty(row("风格"), "text", "深红底，黑白双栏，数据损坏感")
          && scene->property("styleKey") == "crimson");
    shell->closeLyricPage();
    check("jizura-unload", waitFor([&] { return !scene && !options && !overlay->active(); }));
}
