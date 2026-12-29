// SPDX-License-Identifier: Apache-2.0
// 在隔离主窗内实测快捷键、连发与收藏弹窗，不注册全局键。
void runTip68Checks(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[tip68] driver start" << dir;
    auto check = [](const char *name, bool ok) {
        qInfo().noquote() << "[tip68] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    auto escape = [](QWidget *target) {
        QKeyEvent key(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(target, &key);
    };
    auto button = [](QWidget *root, const QString &text) -> QWButton * {
        for (auto *b : root->findChildren<QWButton *>())
            if (b->text() == text && b->isVisible())
                return b;
        return nullptr;
    };
    if (!check("isolated", qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && QDir().mkpath(dir)))
        return;
    shell->openSettingsView(4);
    auto *banner = shell->findChild<QWidget *>("recordingBanner");
    auto *record = banner ? button(banner->parentWidget(), "设置") : nullptr;
    if (!check("record", record != nullptr))
        return;
    record->click();
    auto *tip = shell->findChild<QWTip *>();
    if (!check("child", tip && tip->isVisible() && !tip->isWindow() && !tip->windowHandle()
               && tip->parentWidget() == shell && tip->property("qwText").toString().contains("Esc")))
        return;
    auto separated = [&] {
        const QRect box(banner->mapTo(shell, QPoint()), banner->size());
        return banner->isVisible() && shell->rect().contains(box) && box.top() > tip->geometry().bottom();
    };
    auto centered = [&] {
        return shell->rect().contains(tip->geometry())
            && qAbs(tip->geometry().center().x() - shell->rect().center().x()) <= 1;
    };
    check("entry", separated() && centered());
    check("settled", waitForUi([&] { return banner->mapTo(shell, QPoint()).y()
                >= tip->geometry().bottom() + 12; }, 600) && separated()
          && shell->grab().save(dir + "/recording.png"));
    check("input", banner->hasFocus() && tip->focusPolicy() == Qt::NoFocus
          && tip->testAttribute(Qt::WA_TransparentForMouseEvents)
          && shell->childAt(tip->geometry().center()) != tip);
    const auto size = shell->size();
    const auto pos = shell->pos();
    const QPoint global = tip->mapToGlobal(QPoint());
    shell->move(pos + QPoint(24, 36));
    check("move", tip->mapToGlobal(QPoint()) - global == shell->pos() - pos && shell->pos() != pos);
    shell->resize(640, 480);
    check("resize", shell->width() < size.width() && centered() && separated());
    escape(banner);
    check("esc", waitForUi([&] { return banner->isHidden(); }, 700)
          && tip->property("qwText").toString() == "已取消");

    QWTip::showFor("短消息", 1, 140);
    check("short-no-tip", tip->toolTip().isEmpty());
    QWTip::showFor("无法打开文件 " + QStringLiteral("/音乐/演出现场/未整理").repeated(8)
                       + "/练习曲.wav", 2, 900);
    check("long", centered() && tip->width() <= shell->width() - 24
          && tip->width() < tip->fontMetrics().horizontalAdvance(tip->property("qwText").toString())
          && !waitForUi([&] { return tip->isHidden(); }, 300)
          && shell->findChildren<QWTip *>().size() == 1 && shell->grab().save(dir + "/narrow.png"));
    const auto bubble = []() -> QWidget * {
        for (auto *w : QApplication::topLevelWidgets())
            if (w->inherits("QWToolTip") && w->isVisible())
                return w;
        return nullptr;
    };
    const QPoint hit = tip->geometry().center();
    auto *under = shell->childAt(hit);
    auto *previousFocus = QApplication::focusWidget();
    if (under && under != tip) {
        QHelpEvent help(QEvent::ToolTip, under->mapFrom(shell, hit), shell->mapToGlobal(hit));
        QApplication::sendEvent(under, &help);
    }
    check("toast-full", waitForUi([&] {
        return bubble() && bubble()->accessibleName() == tip->property("qwText").toString();
    }, 250) && bubble()->grab().save(dir + "/toast-full.png"));
    check("toast-pass-through", under && under != tip && shell->childAt(hit) == under
          && QApplication::focusWidget() == previousFocus);
    check("expires", waitForUi([&] { return tip->isHidden(); }, 800));
    check("toast-tip-expires", !bubble());
    shell->resize(size);
    shell->move(pos);

    // 检查真实的应用键和全局键行，录制时始终保持全局注册关闭。
    auto *page = banner->parentWidget();
    auto label = [](QWidget *owner, const QString &text) -> QLabel * {
        for (auto *l : owner->findChildren<QLabel *>())
            if (l->text() == text)
                return l;
        return nullptr;
    };
#ifdef Q_OS_MACOS
    const QString appKey = "⌘D", osKey = "⌥⌘P", meta = "⌃", modifier = "⌥";
    check("option", label(page, "默认键位：⌥ Option") && label(page, "⌥ Option"));
#elif defined(Q_OS_WIN)
    const QString appKey = "Ctrl+D", osKey = "Ctrl+Alt+P", meta = "Win+", modifier = "Win";
    check("alt", label(page, "默认键位：Alt") && label(page, "Alt"));
#else
    const QString appKey = "Ctrl+D", osKey = "Ctrl+Alt+P", meta = "Super+", modifier = "Super";
    check("alt", label(page, "默认键位：Alt") && label(page, "Alt"));
#endif
    auto *osDefault = label(page, "默认键位：" + osKey);
    auto *globalRecord = osDefault ? button(osDefault->parentWidget(), "设置") : nullptr;
    auto *cfg = Config::instance();
    if (!check("native-keys", label(page, "默认键位：" + appKey) && label(page, appKey)
               && globalRecord && label(osDefault->parentWidget(), osKey) && !cfg->openOsHotkey()))
        return;
    auto press = [&](Qt::Key key, Qt::KeyboardModifiers mods) {
        QKeyEvent event(QEvent::KeyPress, key, mods);
        QApplication::sendEvent(banner, &event);
        return tip->property("qwText").toString();
    };
    const auto before = cfg->osHotkeys();
    if (auto *scroll = page->findChild<QScrollArea *>())
        scroll->ensureWidgetVisible(globalRecord);
    globalRecord->click();
    auto *hint = banner->findChild<QLabel *>();
    check("global-hint", hint && hint->text().contains(modifier)
          && waitForUi([&] { return separated(); }, 600)
          && shell->grab().save(dir + "/global-shortcut.png"));
    const auto conflict = press(Qt::Key_Left, Qt::ControlModifier | Qt::AltModifier);
    check("global-conflict", conflict.contains("上一首") && conflict.contains("冲突")
          && conflict.contains(modifier == "⌥" ? "⌥⌘" : "Ctrl+Alt") && cfg->osHotkeys() == before);
    globalRecord->click();
    check("global-invalid", press(Qt::Key_K, Qt::NoModifier).contains(modifier)
          && cfg->osHotkeys() == before);
    globalRecord->click();
    check("global-meta", press(Qt::Key_K, Qt::MetaModifier).contains(meta + "K")
          && waitForUi([&] { return cfg->osHotkeys().contains("Meta+K")
                      && label(osDefault->parentWidget(), meta + "K"); }, 800));
    check("global-saved-off", tip->property("qwText").toString().contains("未开启")
          && !label(page, "注册状态"));
    record->click();
    check("app-global-conflict", press(Qt::Key_Left, Qt::ControlModifier | Qt::AltModifier).contains("冲突"));
    record->click();
    check("app-duplicate", press(Qt::Key_Right, Qt::NoModifier).contains("冲突"));
    globalRecord->click();
    check("global-app-conflict", press(Qt::Key_D, Qt::ControlModifier).contains("冲突"));
    globalRecord->click();
    press(Qt::Key_Return, Qt::ControlModifier);
    check("global-return", cfg->osHotkeys().contains("Ctrl+Return"));
    cfg->set_osHotkeys(before);

    if (qEnvironmentVariableIntValue("WANMUSIC_TEST_HOTKEYS") == 1) {
        auto *master = page->findChild<QWSwitch *>("systemShortcutMaster");
        auto state = [cfg](const QString &id) {
            return cfg->osHotkeyStatus().value("actions").toMap().value(id).toString();
        };
        auto bound = [cfg](const QString &id) {
            return cfg->osHotkeyStatus().value("keys").toMap().value(id).toString();
        };
        // Gate on the daemon's backend, not only the UI environment.
        if (!check("isolated-backend", master && !master->isChecked() && waitForUi([&] {
                return cfg->osHotkeyStatus().value("backend").toString() == "test"
                    && state("play") == "off" && bound("play") == "Ctrl+Alt+P";
            }, 1500)))
            return;
        master->click();
        check("system-master", waitForUi([&] {
            return state("play") == "registered" && state("seekBack") == "unset";
        }, 1500));
        auto *playSwitch = osDefault->parentWidget()->findChild<QWSwitch *>();
        if (!check("system-item-switch", playSwitch && playSwitch->isChecked()))
            return;
        playSwitch->click();
        check("system-disabled", waitForUi([&] { return state("play") == "off"; }, 1000));
        playSwitch->click();
        check("system-reenabled", waitForUi([&] { return state("play") == "registered"; }, 1000));
        globalRecord->click();
        check("system-suspended", waitForUi([&] { return state("play") == "off"; }, 1000));
        escape(banner);
        check("system-cancel-restore", waitForUi([&] {
            return state("play") == "registered" && cfg->openShortCut();
        }, 1000));
        globalRecord->click();
        press(Qt::Key_F12, Qt::ControlModifier);
        auto *failure = label(osDefault->parentWidget(), "未能启用，请换一个组合键");
        check("system-rejected", waitForUi([&] {
            return state("play") == "failed" && failure && failure->isVisible()
                && tip->property("qwText").toString().contains("未能启用");
        }, 1300));
        globalRecord->click();
        press(Qt::Key_Return, Qt::ControlModifier);
        check("system-accepted", waitForUi([&] {
            return state("play") == "registered" && bound("play") == "Ctrl+Return"
                && failure && !failure->isVisible() && tip->property("qwText").toString().contains("已启用");
        }, 1300));
        const auto muteKey = QKeySequence("Ctrl+Alt+M").toString(QKeySequence::NativeText);
        auto *muteDefault = label(page, "默认键位：" + muteKey);
        auto *muteRecord = muteDefault ? button(muteDefault->parentWidget(), "设置") : nullptr;
        auto *player = Playback::create(nullptr, nullptr);
        const bool previous = player->muted();
        if (muteRecord) {
            muteRecord->click();
            press(Qt::Key_A, Qt::ControlModifier | Qt::AltModifier);
        }
        check("system-dispatched", muteRecord && waitForUi([&] {
            return state("mute") == "registered" && bound("mute") == "Ctrl+Alt+A"
                && player->muted() != previous;
        }, 1600));
        player->setMuted(previous);
        globalRecord->click();
        shell->closeSettingsView();
        check("system-hide-restore", waitForUi([&] {
            return cfg->openShortCut() && cfg->openOsHotkey() && state("play") == "registered";
        }, 1400));
        cfg->set_openOsHotkey(false);
        cfg->set_osHotkeys(before);
        check("system-reset", waitForUi([&] {
            return state("mute") == "off" && bound("mute") == "Ctrl+Alt+M";
        }, 1400));
    } else {
        shell->closeSettingsView();
    }

    // 音源队列星钮：不请求播放，用与守护进程相同的队列镜像入口。
    auto *bar = shell->findChild<PlayBarWidget *>();
    auto *catalog = SourceCatalog::instance();
    const auto source = catalog->currentSourceId();
    const int handle = MediaIdentity::handle(source);
    auto *store = LocalFavoritesStore::instance();
    if (!check("source", bar && handle > 0 && store->add(source, "tip68", {{"title", "测试曲目"}})))
        return;
    auto *playback = Playback::create(nullptr, nullptr);
    auto *queue = playback->queue();
    queue->applyRemoteReset({{"测试曲目", "tip68", "离线", handle}}, 0);
    bar->queueButton()->click();
    auto *panel = bar->queuePanel();
    if (!check("queue", panel != nullptr))
        return;
    int changes = 0;
    QObject guard;
    QObject::connect(store, &LocalFavoritesStore::changed, &guard, [&] { ++changes; });
    auto *dialogs = QWDialogHost::instance();
    auto star = [](QWidget *root) -> QWButton * {
        for (auto *b : root->findChildren<QWButton *>())
            if (b->isVisible() && b->toolTip() == "收藏到收藏夹")
                return b;
        return nullptr;
    };
    auto pickRow = [&](const QString &title) -> QWDialog * {
        if (!panel->isVisible())
            bar->queueButton()->click();
        if (!waitForUi([&] {
                const auto rows = panel->queueRows();
                return panel->isVisible() && rows.size() == 1 && rows.first()->title() == title;
            }, 1500))
            return nullptr;
        auto *row = panel->queueRows().first();
        QEnterEvent enter(QPoint(10, 10), row->mapTo(shell, QPoint(10, 10)), row->mapToGlobal(QPoint(10, 10)));
        QApplication::sendEvent(row, &enter);
        if (auto *b = star(row))
            b->click();
        return dialogs->top();
    };
    for (bool esc : {false, true}) {
        auto *picker = pickRow("测试曲目");
        auto *cancel = picker ? button(picker, "取消") : nullptr;
        if (!check("separate-actions", cancel && button(picker, "取消收藏")))
            return;
        if (esc) {
            escape(picker);
        } else {
            check("active-dialog", waitForUi([&] { return dialogs->top() == picker && !picker->isWindow() && picker->window() == shell && !picker->windowHandle(); }, 500));
            auto *focus = QApplication::focusWidget();
            QWTip::show("收藏提示");
            check("modal", tip->isVisible() && tip->window() == shell && centered()
                  && QApplication::focusWidget() == focus && picker->grab().save(dir + "/picker.png"));
            cancel->click();
        }
        check(esc ? "esc-keeps" : "cancel-keeps", !dialogs->top() && changes == 0
              && store->isFavoriteIn(store->defaultFolderId(), source, "tip68"));
    }

    // 本地队列选夹必须保留路径，收藏页才可复用。
    const auto fixture = qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE");
    queue->applyRemoteReset({{"本地曲目", fixture, "离线", -1}}, 0);
    auto *local = pickRow("本地曲目");
    if (!check("local-picker", local && button(local, "取消") && !button(local, "取消收藏")))
        return;
    for (auto *label : local->findChildren<QLabel *>()) {
        if (label->text() == "默认收藏夹") {
            auto *row = label->parentWidget();
            sendMouseClick(row, row->rect().center());
            break;
        }
    }
    check("local-path", !dialogs->top() && store->isLocalFavorite(fixture)
          && store->itemAt(0).value("path").toString() == fixture);
    if (panel->isVisible())
        bar->queueButton()->click();

    // 播放 WebDAV 文件时浏览其他音源，播放条仍使用文件本身的收藏身份。
    store->add("webdav", "tip68-webdav", {});
    playback->applyRemoteState({{QStringLiteral("musicSource"), MediaIdentity::WebDav},
                                {QStringLiteral("musicHash"), QStringLiteral("tip68-webdav")}});
    const auto menu = TrackMenuProbe::open(bar, "收藏到收藏夹");
    if (!check("play-source", source != "webdav" && menu.favorite
               && menu.labels.contains("下载到本地") && menu.labels.contains("另存为…"))) return;
    auto *picker = dialogs->top();
    if (!check("play-picker", picker && button(picker, "取消收藏") && button(picker, "取消")))
        return;
    button(picker, "取消")->click();
    check("play-cancel", TrackMenuProbe::open(bar).favorite && store->isFavorite("webdav", "tip68-webdav"));

    // 宿主在延时结束前销毁，后续迟到的通知也不可另开顶层窗口。
    QPointer<QWTip> child;
    {
        QWidget host(shell);
        host.resize(220, 86);
        host.show();
        QWTip::bindWindow(&host);
        QWTip::show("短窗口中的超长消息不得溢出窗口边界");
        child = host.findChild<QWTip *>();
        check("small", child && child->isVisible() && child->width() <= host.width() - 24
              && host.rect().contains(child->geometry()));
    }
    QWTip::show("迟到消息");
    QWTip::bindWindow(shell);
    QWTip::show("主窗恢复");
    check("owner-lifetime", !child && shell->findChildren<QWTip *>().size() == 1
          && tip->isVisible() && tip->property("qwText").toString() == "主窗恢复");
}
