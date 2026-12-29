// SPDX-License-Identifier: Apache-2.0
#include "widgets/controls/QWWidgets.h"
#include "widgets/shell/LyricPageHost.h"
#include "widgets/shell/LyricOverlayWidget.h"
#include <QShortcut>

static void checkClose122(App *app, const auto &shells, const auto &waitFor, const auto &check)
{
    app->applyHelloPayload({{QStringLiteral("trayAvailable"), true}});
    auto *cfg = Config::instance();
    cfg->set_closeToManage(true);
    cfg->set_escalationEnabled(false);
    cfg->set_lightweightLevel(LightweightLevel::None);
    auto *ipc = IpcClient::instance();
    const auto raise = [&] {
        if (!ipc->call(IpcMethod::AppShowMainWindow).ok || !waitFor([&] {
            return shells().size() == 1 && shells().first()->isVisible();
        }))
            return false;
        // offscreen 在关闭平台窗口后不派发原生激活，补齐聚焦事件再断言。
        ShellWindow *shown = shells().first();
        if (!shown->isActiveWindow())
            QApplication::setActiveWindow(shown);
        QApplication::processEvents();
        return shown->isActiveWindow();
    };
    if (shells().isEmpty())
        raise();
    QPointer<ShellWindow> window = shells().value(0);
    if (!window)
        return check("main", false);
    auto *search = window->findChild<QWSearchInput *>("sidebarSearch");
    auto *overlay = window->findChild<LyricOverlayWidget *>();
    auto *host = window->findChild<LyricPageHost *>();
    if (!search || !overlay || !host)
        return check("controls", false);
    auto neutral = [&] {
        auto *panel = window->findChild<QWidget *>("searchSuggestions");
        return !search->hasFocus() && (!panel || !panel->isVisible());
    };
    auto active = [&] { return window && window->isActiveWindow() && window->isVisible(); };
    QEventLoop startup;
    QTimer::singleShot(300, &startup, &QEventLoop::quit);
    startup.exec();
    qInfo() << "[close122] initial focus" << window->focusWidget();
    check("initial-focus", waitFor(active) && neutral());
    auto closeNative = [&] {
        if (!window || !window->windowHandle() || !window->isVisible())
            return false;
        window->windowHandle()->close();
        return waitFor([&] { return window && !window->isVisible(); });
    };
    auto restore = [&] { return raise() && window && shells().first() == window && neutral(); };
    check("native-before-lyrics", closeNative());
    check("restore-neutral", restore());
    search->setFocus(Qt::MouseFocusReason);
    check("explicit-focus", search->hasFocus() && raise() && search->hasFocus());
    check("close-while-editing", closeNative());
    check("reopen-neutral", restore());

    window->openLyricPage();
    check("lyric-open", waitFor([&] { return overlay->isOpen() && host->stageRootItem(); }));
    check("native-in-lyrics", closeNative());
    check("same-window", restore());
    window->closeLyricPage();
    check("lyric-closed", waitFor([&] { return !overlay->active() && !host->stageRootItem(); }));
    check("native-after-lyrics", closeNative());
    check("restore-after-lyrics", restore());
    host->destroyLyricNow();
    check("native-after-release", !host->viewAlive() && closeNative());
    check("restore-after-release", restore());

    // Force a QWidget to lose its QWindow wrapper, not just the platform surface.
    QPointer<QWindow> old = window->windowHandle();
    const auto flags = window->windowFlags();
    QWidget temporaryParent;
    window->hide();
    window->setAttribute(Qt::WA_NativeWindow, false);
    window->setParent(&temporaryParent, Qt::Widget);
    window->setParent(nullptr, flags);
    window->show();
    window->activateWindow();
    QApplication::setActiveWindow(window);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    qInfo() << "[close122] old" << old << "current" << window->windowHandle() << "active" << active();
    check("replacement", active() && !old && window->windowHandle());
    check("native-after-replacement", closeNative());
    check("restore-replacement", restore());
    auto *closeKey = static_cast<QShortcut *>(nullptr);
    for (auto *s : window->findChildren<QShortcut *>())
        if (s->key() == QKeySequence(QKeySequence::Close))
            closeKey = s;
    if (closeKey)
        closeKey->activated();
    check("close-key", closeKey && waitFor([&] { return window && !window->isVisible(); }));
    check("restore-key", restore());
    cfg->set_lightweightLevel(LightweightLevel::Low);
    window->windowHandle()->close();
    check("release", waitFor([&] { return !window && shells().isEmpty(); }));
    ShellWindow *rebuilt = raise() ? shells().first() : nullptr;
    auto *input = rebuilt ? rebuilt->findChild<QWSearchInput *>("sidebarSearch") : nullptr;
    check("rebuild", input && !input->hasFocus());
}
