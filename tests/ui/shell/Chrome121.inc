// SPDX-License-Identifier: Apache-2.0
#include "cpp/playback/Playback.h"
#include "widgets/AppSettings.h"
#include "widgets/Config.h"
#include "widgets/local/FavoritePickerDialog.h"
#include "widgets/shell/LyricOverlayWidget.h"
#include "widgets/shell/PlayBarWidget.h"
#include <QQuickWidget>

namespace {
struct VisibilityProbe final : QObject {
    int toggles = 0;
    int detached = 0;
    bool eventFilter(QObject *object, QEvent *e) override
    {
        if (qobject_cast<ShellWindow *>(object) &&
            (e->type() == QEvent::Show || e->type() == QEvent::Hide))
            ++toggles;
        if (e->type() == QEvent::ParentChange && static_cast<QWidget *>(object)->isWindow())
            ++detached;
        return false;
    }
};

void runChrome121(ShellWindow *shell)
{
    const auto check = [](const char *name, bool ok) {
        qInfo().noquote() << "[ux121] CHECK" << name << (ok ? "= PASS" : "= FAIL");
        return ok;
    };
    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    auto *host = shell->findChild<LyricPageHost *>();
    auto *bar = shell->findChild<PlayBarWidget *>();
    auto *overlay = shell->findChild<LyricOverlayWidget *>();
    if (!check("shell", host && bar && overlay && shell->isVisible()))
        return;
    VisibilityProbe probe;
    shell->installEventFilter(&probe);
    bar->installEventFilter(&probe);
    auto open = [&] {
        shell->openLyricPage();
        wait(650);
        return overlay->isOpen() && host->stageRootItem() && bar->window() == shell;
    };
    auto close = [&] {
        shell->closeLyricPage();
        wait(650);
        return !overlay->active() && !host->stageRootItem() && host->lyricSource().isEmpty()
            && host->secondsUntilDestroy() > 0 && bar->isVisible() && bar->window() == shell;
    };
    check("stage-open", open());
    QPointer<QQuickWidget> page = host->findChild<QQuickWidget *>();
    if (!check("stage-in-window", page && page->window() == shell))
        return;
    page->installEventFilter(&probe);
    check("unload-owned", close() && page && page->window() == shell && !page->isVisible());
    check("reuse", open() && page && page == host->findChild<QQuickWidget *>()
          && !host->secondsUntilDestroy());
    check("no-transient-window", close() && !probe.detached);
    host->destroyLyricNow();
    wait(450);
    check("released-no-flash", !page && !host->viewAlive() && !host->secondsUntilDestroy()
          && !probe.toggles && shell->isVisible());
    check("rebuilt", open() && close());

    auto *pb = Playback::create(nullptr, nullptr);
    pb->applyRemoteState({{"musicHash", qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE")},
                          {"musicSource", -1}, {"musicTitle", "UX121"}});
    Config::instance()->set_openShortCut(true);
    auto *dialogs = QWDialogHost::instance();
    auto key = [&](Qt::Key k) {
        QKeyEvent event(QEvent::KeyPress, k, Qt::ControlModifier);
        QApplication::sendEvent(shell, &event);
        return qobject_cast<FavoritePickerDialog *>(dialogs->top());
    };
    shell->setFocus();
    auto *picker = key(Qt::Key_D);
    check("app-picker", picker && picker->window() == shell && key(Qt::Key_D) == picker
          && dialogs->totalDepth() == 1);
    if (picker)
        picker->reject();
    wait(220);
    AppSettings::setValue("ShortCuts", "favorite", "Ctrl+J");
    shell->setFocus();
    check("remap", !key(Qt::Key_D) && key(Qt::Key_J));
    if (auto *dialog = dialogs->top())
        dialog->reject();
    wait(220);
    QLineEdit editor(shell);
    editor.show();
    editor.setFocus();
    check("editing", editor.hasFocus() && !key(Qt::Key_J));
    shell->setFocus();
    AppSettings::setValue("ShortCuts", "globalShortcutFavorite", false);
    check("disabled", !key(Qt::Key_J));

    shell->hide();
    probe.toggles = 0;
    host->destroyLyricNow();
    wait(450);
    check("hidden-stays-hidden", !host->viewAlive() && !shell->isVisible() && !probe.toggles);
}
} // namespace
