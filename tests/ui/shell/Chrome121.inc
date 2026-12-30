// SPDX-License-Identifier: Apache-2.0
#include "cpp/playback/Playback.h"
#include "cpp/module/ColorExtractor.h"
#include "shaders/MeshGradientItem.h"
#include <QTemporaryDir>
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
    // 用独立的临时封面验证重建、异步旧任务与缓存命中，不依赖外部服务。
    {
        QTemporaryDir dir;
        const QString first = dir.filePath("first.png");
        const QString second = dir.filePath("second.png");
        QImage image(512, 512, QImage::Format_RGB32);
        image.fill(Qt::red);
        const bool red = dir.isValid() && image.save(first);
        image.fill(Qt::blue);
        if (!check("background-fixture", red && image.save(second)))
            return;
        const QUrl album = QUrl::fromLocalFile(first);
        const QUrl other = QUrl::fromLocalFile(second);
        ColorExtractor extractor;
        extractor.setImageSource(album);
        qint64 pixelsId = 0;
        {
            MeshGradientItem background;
            background.setCoverUrl(album);
            background.setAlgorithm(1);
            for (int i = 0; i < 100 && (background.backgroundPixels().isNull()
                                            || extractor.busy()); ++i)
                wait(20);
            const auto &result = background.backgroundPixels();
            check("background-bounded", result.size() == QSize(32, 32)
                  && result.sizeInBytes() == 4096);
            pixelsId = result.cacheKey();
        }
        const auto colors = extractor.dominantColors();
        extractor.setImageSource(other);
        extractor.setImageSource(album);
        MeshGradientItem reopened;
        reopened.setAlgorithm(1);
        reopened.setCoverUrl(other);
        reopened.setCoverUrl(album);
        check("background-sync-reuse", pixelsId && reopened.backgroundPixels().cacheKey() == pixelsId);
        wait(200);
        check("background-stale-result", reopened.backgroundPixels().cacheKey() == pixelsId
              && !colors.isEmpty() && !extractor.busy() && extractor.dominantColors() == colors);
        extractor.setImageSource({});
        check("neutral-no-cover", extractor.dominantColors().value(0) == QColor(0x18, 0x18, 0x1b));
    }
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
    check("stage-lazy", !host->stageRootItem() && host->lyricSource().isEmpty());
    check("stage-open", open());
    QPointer<QQuickWidget> page = host->findChild<QQuickWidget *>();
    if (!check("stage-in-window", page && page->window() == shell))
        return;
    page->installEventFilter(&probe);
    QPointer<QObject> stage = host->stageRootItem();
    shell->closeLyricPage();
    check("stage-held-during-slide", stage && stage == host->stageRootItem()
          && !host->secondsUntilDestroy() && page->isVisible());
    wait(100);
    shell->openLyricPage();
    wait(650);
    check("reversed-slide-reuses-stage", overlay->isOpen() && stage
          && stage == host->stageRootItem() && !host->secondsUntilDestroy() && bar->isVisible());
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
