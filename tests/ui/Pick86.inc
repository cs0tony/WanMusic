// SPDX-License-Identifier: Apache-2.0

void checkGitHubPrompt(ShellWindow *shell, PluginCenterPage *page, const QString &dir)
{
    QWButton *plus = nullptr;
    if (page)
        for (auto *b : page->findChildren<QWButton *>())
            if (b->isVisible() && b->accessibleName() == "安装音乐源")
                plus = b;
    if (!check("github-entry", plus && plus->isEnabled()))
        return;
    check("install-heading-size", plus->size() == QSize(26, 26) && plus->iconSize() == QSize(16, 16));
    auto *host = QWDialogHost::instance();
    int submissions = 0;
    QObject observer;
    for (const QString &action : {QString("cancel"), QString("esc"), QString("enter"), QString("click")}) {
        QTimer::singleShot(30, page, [page] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!menu)
                return;
            for (auto *item : menu->actions()) {
                if (item->text() == "从 GitHub 安装…") {
                    menu->setActiveAction(item);
                    key(menu, Qt::Key_Return);
                    if (menu->isVisible())
                        menu->close();
                    return;
                }
            }
            menu->close();
        });
        plus->click();
        QEventLoop settled;
        QTimer::singleShot(60, &settled, &QEventLoop::quit);
        settled.exec();
        QPointer<QWDialog> form = host->top();
        if (!check("github-embedded", form && form->isVisible() && form->window() == shell
                   && !form->isWindow() && !form->windowHandle() && host->escDepth() == 1))
            return;
        // 截止到 UI 提交边界；不向守护进程提交安装任务。
        if (!check("github-isolate-install", QObject::disconnect(form, &QWDialog::accepted, page, nullptr)))
            return;
        QObject::connect(form, &QWDialog::accepted, &observer, [&submissions] { ++submissions; });
        auto *edit = form->findChild<QWLineEdit *>();
        auto *ok = button(form, "继续");
        auto *cancel = button(form, "取消");
        check("github-actions", ok && cancel && !ok->isEnabled());
        check("github-focus-target", edit && shell->focusWidget() == edit);
        // offscreen 菜单关闭后没有窗口管理器把主窗激活。先检查待恢复的焦点，再模拟窗口激活。
        if (QGuiApplication::platformName() == "offscreen" && !QApplication::activeWindow()) {
            shell->windowHandle()->requestActivate();
            QApplication::processEvents();
        }
        if (!check("github-focus", edit && edit->hasFocus()) || !ok || !cancel)
            return;
        if (action == "cancel")
            check("github-grab", shell->grab().save(dir + "/github.png"));
        edit->setText("   ");
        key(edit, Qt::Key_Return);
        check("github-blank", !ok->isEnabled() && host->top() == form && form->isVisible());
        edit->setText("  fixture/repo  ");
        check("github-ready", ok->isEnabled());
        const int before = submissions;
        if (action == "cancel")
            cancel->click();
        else if (action == "esc")
            key(edit, Qt::Key_Escape);
        else if (action == "enter")
            key(edit, Qt::Key_Return);
        else
            ok->click();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        check(qPrintable("github-" + action), !form && !host->top() && submissions == before
              + int(action == "enter" || action == "click"));
    }
}
