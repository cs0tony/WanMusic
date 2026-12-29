// SPDX-License-Identifier: Apache-2.0
#include "tests/SourceFixture.h"
#include "ShellDriver.h"

#include "LyricDialogs.h"
#include "LyricOverlayWidget.h"
#include "LyricPageHost.h"
#include "ShellWindow.h"
#include "TitleBarWidget.h"
#include "../controls/QWWidgets.h"
#include "../pages/settings/LyricPluginsPane.h"
#include "../pages/settings/PluginCenterPage.h"
#include "api/ExtensionCatalog.h"
#include "api/MusicApiService.h"
#include "api/SourceCatalog.h"
#include "widgets/Style.h"
#include "tests/ui/shell/StyleChecks.h"
#include "cpp/module/GetWave.h"
#include "cpp/audio/AudioEngine.h"
#include "cpp/ipc/IpcClient.h"

#include <QApplication>
#include <QCborArray>
#include <QDir>
#include <QKeyEvent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QScrollArea>
#include <QSlider>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QTimer>

namespace {
bool check(const char *name, bool ok)
{
    qInfo().noquote() << "[ly46] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
    return ok;
}

bool waitFor(const std::function<bool()> &ready)
{
    QElapsedTimer clock;
    clock.start();
    do {
        QEventLoop loop;
        QTimer::singleShot(30, &loop, &QEventLoop::quit);
        loop.exec();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (ready())
            return true;
    } while (clock.elapsed() < 4000);
    return false;
}

bool click(QWidget *root, const QString &name)
{
    if (root)
        for (auto *button : root->findChildren<QWButton *>())
            if (button->isVisible() && button->isEnabled()
                && (button->accessibleName() == name || button->text() == name)) {
                button->click();
                return true;
            }
    return false;
}

QQuickItem *withProperty(QQuickItem *item, const char *key, const QVariant &value)
{
    if (!item)
        return nullptr;
    if (item->property(key) == value)
        return item;
    for (auto *child : item->childItems())
        if (auto *match = withProperty(child, key, value))
            return match;
    return nullptr;
}

#include "tests/ui/Lyric97.inc"
#include "tests/ui/Style115.inc"
#include "tests/ui/Jizura119.inc"

void run(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[ly46] driver start" << dir;
    const QString path = qEnvironmentVariable("WANMUSIC_LY46_FIXTURE");
    const QString moon = "moon";
    auto *catalog = ExtensionCatalog::instance();
    shell->openSettingsView(5);
    auto *page = shell->findChild<PluginCenterPage *>();
    auto *pane = shell->findChild<LyricPluginsPane *>();
    if (!check("isolated", QStandardPaths::isTestModeEnabled() && !path.isEmpty()
               && QFileInfo::exists(path + "/index.json") && page && pane))
        return;
    shell->resize(1160, 760);
    QWTabBar *types = nullptr;
    for (auto *bar : page->findChildren<QWTabBar *>())
        if (bar->accessibleName() == "插件类型")
            types = bar;
    if (!check("audio-default", types && types->tabText(0) == "音源" && types->tabText(1) == "歌词界面"
               && waitFor([&] { return page->isVisible() && !pane->isVisible()
                   && catalog->lyricsId() == "builtin.default"
                   && !SourceCatalog::instance()->sourceInfo(SourceFixture::id).isEmpty(); })))
        return;
    types->setCurrentIndex(1);
    auto *tabs = pane->findChild<QWTabBar *>();
    if (!check("lyrics-tab", tabs && pane->isVisible() && tabs->currentIndex() == 0))
        return;
    auto pill = [pane](const QString &text) {
        for (auto *b : pane->findChildren<QWButton *>())
            if (b->isVisible() && b->text() == text && b->isPill())
                return true;
        return false;
    };
    check("rescan-pill", pill("重新扫描"));
    check("active-pill", waitFor([&] { return pill("使用中"); }));
    check("lyrics-installed-grab", pane->grab().save(dir + "/active.png"));
    bool finished = false, success = false;
    QString error;
    QObject scope;
    QObject::connect(catalog, &ExtensionCatalog::installFinished, &scope,
                     [&](bool ok, const QString &, const QString &why) {
        finished = true;
        success = ok;
        error = why;
    });
    auto install = [&](bool expected) {
        finished = false;
        return click(QWDialogHost::instance()->top(), "安装")
            && waitFor([&] { return finished; }) && success == expected
            && (success || !error.isEmpty()) && catalog->installState() == "idle";
    };
    pane->installLocal(path + "/moon");
    auto *consent = QWDialogHost::instance()->top();
    check("trust-prompt", consent && consent->grab().save(dir + "/trust.png")
          && click(consent, "取消") && !finished && catalog->lyricInfo(moon).isEmpty());
    pane->installLocal(path + "/function.zip");
    check("reject-function", install(false) && catalog->lyrics().size() == 2
          && catalog->lyricInfo("function").isEmpty());
    pane->installLocal(path + "/moon");
    if (!check("local-qml", install(true) && waitFor([&] {
        return catalog->lyricInfo(moon).value("runtime") == "qml";
    }) && catalog->lyricsId() == "builtin.default"))
        return;
    check("enable", click(pane, "使用 月光歌词") && waitFor([&] { return catalog->lyricsId() == moon; }));
    pane->installLocal(path + "/invalid");
    check("reject-json-preserves-qml", install(false) && catalog->lyricsId() == moon
          && catalog->selectedLyrics().value("version") == "1.0.0"
          && !catalog->selectedLyrics().contains("style") && catalog->lyricInfo("retired").isEmpty());
    check("disable", click(pane, "停用 月光歌词")
          && waitFor([&] { return catalog->lyricsId() == "builtin.default"; }));
    const QString url = QUrl::fromLocalFile(path + "/index.json").toString();
    catalog->setServer(url);
    if (!check("file-market", waitFor([&] { return catalog->server() == url; })))
        return;
    tabs->setCurrentIndex(1);
    if (!check("market-only-lyrics", waitFor([&] {
        return !catalog->marketBusy() && catalog->marketItems().size() == 3;
    }) && !click(pane, "安装 非歌词插件") && !click(pane, "安装 旧样式")
          && shell->grab().save(dir + "/market.png")))
        return;
    check("market-update-offered", click(pane, "更新 月光歌词")
          && click(QWDialogHost::instance()->top(), "取消"));
    check("mismatched-market", click(pane, "安装 类型不符样本") && install(false)
          && catalog->lyrics().size() == 3 && catalog->lyricInfo("mismatch").isEmpty());
    if (!check("market-qml-zip", click(pane, "安装 海岸") && install(true)
               && waitFor([&] { return catalog->lyricInfo("coast").value("runtime") == "qml"; })
               && tabs->currentIndex() == 0 && catalog->lyricsId() == "builtin.default"))
        return;
    pane->installLocal(path + "/moon.zip");
    check("local-qml-update", install(true) && waitFor([&] {
        return catalog->lyricInfo(moon).value("version") == "1.1.0" && catalog->lyrics().size() == 4;
    }));
    check("select-moon", click(pane, "使用 月光歌词") && waitFor([&] { return catalog->lyricsId() == moon; }));
    check("installed-grab", shell->grab().save(dir + "/installed.png"));
    types->setCurrentIndex(0);
    check("audio-return", !pane->isVisible() && !SourceCatalog::instance()->sourceInfo(SourceFixture::id).isEmpty());
    types->setCurrentIndex(1);

    auto *host = shell->findChild<LyricPageHost *>();
    auto *overlay = shell->findChild<LyricOverlayWidget *>();
    auto *music = MusicApiService::instance();
    const QString first = "风向记录  ·  东南";
    music->setLyricsData({QVariantMap{{"time", 0}, {"text", first}},
                          QVariantMap{{"time", 4000}, {"text", "海面温度  ·  十八度"}},
                          QVariantMap{{"time", 8000}, {"text", "观测地点  ·  岛屿南岸"}}});
    Style::instance()->set_flowStyle(2);
    shell->openLyricPage();
    auto root = [&] { return qobject_cast<QQuickItem *>(host->stageRootItem()); };
    auto line = [&] { return withProperty(root(), "text", first); };
    if (!check("stage-ready", overlay && host && waitFor([&] { return overlay->isOpen() && line(); })))
        return;
    const QFont font = line()->property("font").value<QFont>();
    check("moon-text", font.pixelSize() == 36 && font.bold()
          && line()->property("horizontalAlignment").toInt() == Qt::AlignHCenter
          && line()->property("color").value<QColor>() == QColor("#9dcffa"));
    check("moon-host-layout", withProperty(root(), "objectName", moon) == line()->parentItem()
          && line()->parentItem()->property("lyricType").toInt() == Style::instance()->lyricLayoutMode());
    auto *wave = root()->findChild<GetWave *>();
    check("external-qml-no-wave", wave && !wave->enabled() && Style::instance()->waveDisplay());
    auto *view = host->findChild<QQuickWidget *>();
    const auto renderer = view->quickWindow()->rendererInterface()->graphicsApi();
    check("moon-pixels", waitFor([&] {
        const QImage image = view->grabFramebuffer();
        int ink = 0;
        for (int y = image.height() / 4; y < 3 * image.height() / 4; y++)
            for (int x = image.width() / 4; x < 3 * image.width() / 4; x++)
                if (image.pixelColor(x, y) == QColor(157, 207, 250) && ++ink > 40)
                    return true;
        return false;
    }));
    check("moon-grab", shell->grab().save(dir + "/moon.png"));
    auto *theme = qobject_cast<QPushButton *>(overlay->themeButton());
    auto *dialog = shell->findChild<LyricThemeDialog *>();
    if (!check("theme-switcher", theme && dialog))
        return;
    theme->click();
    auto choose = [&](const QString &name) {
        for (auto *row : dialog->findChildren<QWidget *>())
            if (row->isVisible() && row->accessibleName() == name) {
                QKeyEvent key(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(row, &key);
                return true;
            }
        return false;
    };
    check("selector-grab", waitFor([&] { return dialog->isVisible(); })
          && dialog->grab().save(dir + "/selector.png"));
    check("selector-two-builtins-and-plugins", [&] {
        auto *entry = dialog->contentLayout()->itemAt(0);
        const auto *area = entry ? qobject_cast<QScrollArea *>(entry->widget()) : nullptr;
        auto *rows = area && area->widget() ? area->widget()->layout() : nullptr;
        if (!rows || rows->count() != 4)
            return false;
        QStringList names;
        for (int i = 0; i < rows->count(); ++i) {
            auto *row = rows->itemAt(i)->widget();
            if (row && row->isVisible())
                names << row->accessibleName();
        }
        return names.size() == 4 && names[0] == "默认" && names[1] == "3D(Beta)"
            && names.contains("海岸") && names.contains("月光歌词");
    }());
    auto coast = [&] { return withProperty(root(), "objectName", "coast"); };
    if (!check("live-switch-qml", choose("海岸") && waitFor([&] {
        return catalog->lyricsId() == "coast" && coast() && line();
    })))
        return;
    check("qml-host-data", coast()->property("position").toInt() >= 0
          && coast()->property("openTranslate").toBool() && line()->parentItem() == coast());
    dialog->reject();
    check("qml-grab", shell->grab().save(dir + "/coast.png"));
    music->setLyricsData({QVariantMap{{"time", 0}, {"text", "新观测记录"}}});
    check("model-updates", waitFor([&] { return withProperty(root(), "text", "新观测记录"); }));
    host->setStyleOpen(true);
    StyleChecks::settle();
    const auto *options = StyleChecks::item(host, "lyricStyleOptions");
    QPointer<QQuickItem> common = StyleChecks::item(host, "lyricStylePanel");
    check("qml-common-only", common && options && !options->property("item").value<QObject *>()
          && StyleChecks::item(host, "lyricStyleSize") && StyleChecks::item(host, "lyricStyleOffset")
          && StyleChecks::item(host, "lyricStyleHide") && !withProperty(root(), "text", "封面模式")
          && host->grab().save(dir + "/common.png"));
    catalog->selectLyrics("builtin.default");
    check("live-return-to-builtin", waitFor([&] {
        return catalog->lyricsId() == "builtin.default" && !coast() && withProperty(root(), "lyricType", 0);
    }));
    check("qml-switch-releases-panel", waitFor([&] {
        return !host->styleActive() && common.isNull();
    }));
    check("shader-path", withProperty(root(), "shaderEffects", renderer != QSGRendererInterface::Software));
    check("default-restores-wave", wave && wave->enabled());
    shell->closeLyricPage();
    if (!check("close", waitFor([&] { return !overlay->active(); })))
        return;
    shell->openSettingsView(5);
    if (!check("installed-reopen", waitFor([&] { return pane->isVisible(); })))
        return;
    check("choose-again", click(pane, "使用 月光歌词") && waitFor([&] { return catalog->lyricsId() == moon; }));
    check("uninstall-pill", pill("卸载"));
    check("uninstall-cancel", click(pane, "卸载 月光歌词")
          && click(QWDialogHost::instance()->top(), "取消") && catalog->lyricsId() == moon);
    check("uninstall-fallback", click(pane, "卸载 月光歌词")
          && click(QWDialogHost::instance()->top(), "卸载")
          && waitFor([&] {
              return catalog->lyricInfo(moon).isEmpty() && catalog->lyricsId() == "builtin.default"
                  && catalog->lyrics().size() == 3 && !catalog->lyricInfo("coast").isEmpty();
          }));
}
}

bool ShellDriver::attachLyricPluginsDriver(ShellWindow *shell)
{
    const auto spec = qEnvironmentVariable("WANMUSIC_LY46_DRIVER");
    const bool follow = spec.startsWith("follow:");
    const bool styles = spec.startsWith("styles:");
    const bool plugin = spec.startsWith("plugin:");
    if ((!follow && !styles && !plugin && !spec.startsWith("assert:")) || spec.size() <= 7)
        return false;
    QTimer::singleShot(500, shell, [shell, spec, follow, styles, plugin] {
        if (plugin)
            runJizuraPanel(shell, spec.mid(7));
        else if (styles)
            runStylePanel(shell, spec.mid(7));
        else if (follow)
            runFollow(shell, spec.mid(7));
        else
            run(shell, spec.mid(7));
        QApplication::quit();
    });
    return true;
}
