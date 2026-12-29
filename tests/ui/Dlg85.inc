// SPDX-License-Identifier: Apache-2.0
#include "widgets/local/LocalDialogs.h"
#include "widgets/local/FavoritePickerDialog.h"

static void checkDialogLayers(ShellWindow *shell, const QString &dir)
{
    auto *host = QWDialogHost::instance();
    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "CHECK dlg85" << name << (ok ? "= ok" : "= FAIL");
    };
    const auto flush = [] {
        QApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QApplication::processEvents();
    };
    const auto live = [] {
        int count = 0;
        for (auto *w : QApplication::topLevelWidgets())
            count += w->isVisible() && !qobject_cast<QWToolTip *>(w);
        return count;
    };
    flush();
    const int initial = live();
    const int initialDialogs = shell->findChildren<QWDialog *>().size();
    QPointer<QWidget> start = QApplication::focusWidget();
    auto verify = [&](const QString &name) {
        flush();
        auto *d = host->top();
        check(name + "-child", d && d->isVisible() && !d->isWindow() && !d->windowHandle()
              && d->window() == shell && !QApplication::activeModalWidget() && live() == initial);
        if (d) {
            check(name + "-bounds", shell->rect().contains(QRect(d->mapTo(shell, QPoint()), d->size())));
            check(name + "-saved", shell->grab().save(dir + "/" + name + ".png"));
        }
        return QPointer<QWDialog>(d);
    };
    auto dismiss = [&](const QString &name, QPointer<QWDialog> dialog) {
        if (!dialog)
            return;
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(dialog, &esc);
        flush();
        check(name + "-released", !dialog && !host->top()
              && shell->findChildren<QWidget *>("qwDialogLayer").isEmpty());
    };
    const QString sample = qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE");
    LocalDialogs::showAudioInfo(sample);
    dismiss("audio", verify("audio"));
    bool saved = false;
    LocalDialogs::editMetadata(sample, 1, [&](const QString &, int) { saved = true; });
    auto edit = verify("edit");
    if (edit) {
        auto *input = edit->findChild<QLineEdit *>();
        check("edit-focus", input && edit->isAncestorOf(QApplication::focusWidget()));
        if (input)
            input->setText("取消不写盘");
        shell->resize(900, 620);
        flush();
        QWDialog::confirm("嵌套确认", "保留原表单输入", [] {});
        auto confirm = verify("nested");
        check("nested-depth", host->escDepth() == 2);
        if (confirm)
            confirm->reject();
        flush();
        check("parent-restored", !confirm && host->top() == edit && input
              && input->text() == "取消不写盘" && edit->isAncestorOf(QApplication::focusWidget()));
        dismiss("edit", edit);
    }
    check("no-save", !saved);
    FavoritePickerDialog::pick({{"title", "原野"}, {"trackId", "dlg85"}, {"sourceId", "@local"}});
    dismiss("favorite", verify("favorite"));
    for (int i = 0; i < 24; ++i) {
        LocalDialogs::inputText("名称", "请输入名称", "雨天", {});
        if (host->top())
            host->top()->reject();
        flush();
    }
    qInfo() << "[dlg85] dialogs" << initialDialogs << shell->findChildren<QWDialog *>().size()
            << "visible top levels" << initial << live();
    check("steady", host->escDepth() == 0 && live() == initial
          && shell->findChildren<QWDialog *>().size() == initialDialogs
          && shell->findChildren<QWidget *>("qwDialogLayer").isEmpty());
    check("restore", !start || QApplication::focusWidget() == start);
}

static void checkPluginLayers(ShellWindow *shell, const QString &dir)
{
    shell->openSettingsView(5);
    QApplication::processEvents();
    auto *host = QWDialogHost::instance();
    QTabBar *types = nullptr;
    for (auto *bar : shell->findChildren<QTabBar *>())
        if (bar->isVisible() && bar->accessibleName() == "插件类型")
            types = bar;
    for (int section : {0, 1}) {
        const QString name = section ? "market" : "community";
        const auto check = [name](const QString &test, bool ok) {
            qInfo().noquote() << "CHECK dlg85" << name << test << (ok ? "= ok" : "= FAIL");
        };
        if (types)
            types->setCurrentIndex(section);
        QApplication::processEvents();
        QWButton *plus = nullptr;
        for (auto *b : shell->findChildren<QWButton *>())
            if (b->isVisible() && b->toolTip() == (section ? "安装歌词插件" : "安装音乐源"))
                plus = b;
        check("entry", types && plus);
        if (!plus)
            continue;
        QTimer select;
        select.setSingleShot(true);
        QObject::connect(&select, &QTimer::timeout, shell, [section, check] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            check("menu", menu && menu->isWindow());
            if (!menu)
                return;
            menu->close();
            for (auto *a : menu->actions()) {
                if (a->text() == (section ? "市场配置…" : "社区配置…")) {
                    a->trigger();
                    return;
                }
            }
        });
        select.start(60);
        plus->click();
        QApplication::processEvents();
        QPointer<QWDialog> d = host->top();
        check("layer", d && d->isVisible() && !d->isWindow() && !d->windowHandle()
              && d->window() == shell && !QApplication::activeModalWidget());
        if (!d)
            continue;
        const auto fields = d->findChildren<QLineEdit *>();
        check("inputs", fields.size() == (section ? 1 : 3)
              && (section ? fields.first()->accessibleName() == "市场服务器"
                          : fields.last()->echoMode() == QLineEdit::Password));
        if (!fields.isEmpty()) {
            fields.first()->setFocus();
            check("focus-target", shell->focusWidget() == fields.first());
            // 离屏插件在关闭原生菜单后没有新的活动窗，模拟焦点回到主窗。
            if (QGuiApplication::platformName() == "offscreen" && !QApplication::activeWindow())
                shell->windowHandle()->requestActivate();
            QApplication::processEvents();
            fields.first()->selectAll();
            QKeyEvent type(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, "offline.invalid");
            if (auto *focus = QApplication::focusWidget())
                QApplication::sendEvent(focus, &type);
            check("editing", fields.first()->hasFocus() && fields.first()->text() == "offline.invalid");
        }
        check("shot", shell->grab().save(dir + "/" + name + ".png"));
        bool accepted = false;
        QObject watcher;
        QObject::connect(d, &QWDialog::accepted, &watcher, [&] { accepted = true; });
        for (auto *b : d->findChildren<QWButton *>()) {
            if (b->isVisible() && b->text() == "取消") {
                b->click();
                break;
            }
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        check("dismiss", !accepted && !d && !host->top()
              && shell->findChildren<QWidget *>("qwDialogLayer").isEmpty());
    }
}
