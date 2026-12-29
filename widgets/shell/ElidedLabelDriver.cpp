// SPDX-License-Identifier: Apache-2.0

#include "ShellDriver.h"
#include "ShellWindow.h"

#include "../Config.h"
#include "../controls/QWElidedLabel.h"
#include "../controls/QWTheme.h"
#include "../controls/QWToolTip.h"

#include <QApplication>
#include <QEnterEvent>
#include <QScreen>
#include <QScrollArea>

namespace {
bool check(const char *name, bool pass)
{
    qInfo().noquote() << "[el48] CHECK" << name << "=" << (pass ? "ok" : "FAIL");
    return pass;
}

void settle(int ms = 40)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

QWToolTip *tip()
{
    for (auto *w : QApplication::topLevelWidgets())
        if (auto *bubble = qobject_cast<QWToolTip *>(w); bubble && bubble->isVisible())
            return bubble;
    return nullptr;
}

void hover(QWidget *w, bool enter)
{
    const QPoint center = w->rect().center();
    QEnterEvent in(center, w->mapTo(w->window(), center), w->mapToGlobal(center));
    QEvent out(QEvent::Leave);
    QApplication::sendEvent(w, enter ? static_cast<QEvent *>(&in) : &out);
}

void run(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[el48] driver start" << shell->devicePixelRatioF();
    QWElidedLabel probe;
    QLabel *base = &probe;
    probe.setContentsMargins(4, 0, 4, 0);
    probe.setMargin(3);
    probe.setIndent(2);
    base->setText("iiiiiiiiiiii");
    const int exact = qCeil(QFontMetricsF(probe.font(), &probe).horizontalAdvance(base->text())) + 16;
    probe.resize(exact, 32);
    check("exact-fit", !probe.isElided() && probe.minimumSizeHint().width() == 0);
    probe.resize(exact - 1, 32);
    check("one-pixel-short", probe.isElided());
    probe.resize(exact, 32);
    base->setText("WWWWWWWWWWWW");
    check("same-length-wider-glyphs", probe.isElided() && probe.displayText().endsWith(QChar(0x2026)));
    base->setText(QStringLiteral("<b>目录&文件</b>"));
    probe.resize(probe.sizeHint().width() + 2, 32);
    check("literal-markup", !probe.isElided() && probe.textFormat() == Qt::PlainText);
    auto f = probe.font();
    f.setPixelSize(36);
    probe.setFont(f);
    check("larger-font", probe.isElided());
    probe.resize(probe.sizeHint().width() + 2, 48);
    check("resize-restores", probe.displayText() == base->text());
    const int lineHeight = probe.sizeHint().height();
    base->setText(QStringLiteral("第一行\n第二行"));
    check("single-line-height", probe.sizeHint().height() == lineHeight);
    probe.resize(1, 48);
    check("too-narrow-for-ellipsis", probe.isElided() && probe.displayText().isEmpty());

    auto *breadcrumb = shell->findChild<QWElidedLabel *>("breadcrumb");
    if (check("breadcrumb", breadcrumb)) {
        const QString old = breadcrumb->text();
        const int width = shell->width();
        breadcrumb->setText(QStringLiteral("搜索词").repeated(80));
        settle();
        check("long-search-stays-in-window", breadcrumb->isElided() && shell->width() == width);
        breadcrumb->setText(old);
    }

    shell->openSettingsView(2);
    auto *path = shell->findChild<QWElidedLabel *>("streamCachePath");
    if (!check("player-path", path && path->isVisible()))
        return;
    auto *cfg = Config::instance();
    const QString longPath = dir + QStringLiteral("/音乐资料库/离线存储/在线音乐缓存/"
                                                  "WanMusic/Library/ApplicationSupport/stream_cache");
    cfg->set_streamCacheDir(longPath);
    shell->resize(960, 760);
    settle();
    for (auto *w = path->parentWidget(); w; w = w->parentWidget())
        if (auto *scroll = qobject_cast<QScrollArea *>(w))
            scroll->ensureWidgetVisible(path);
    settle();
    const int narrow = path->width();
    shell->resize(1240, 760);
    settle();
    check("path-grows-with-window", path->width() > narrow && narrow > 0);
    check("path-keeps-ends", path->text() == longPath && path->displayText().startsWith('/')
                             && path->displayText().contains(QChar(0x2026))
                             && path->displayText().endsWith("cache") && path->toolTip().isEmpty());
    hover(path, true);
    hover(path, false);
    settle(650);
    check("leave-cancels-delay", !tip());

    for (bool dark : {true, false}) {
        QWTheme::instance()->setDark(dark);
        settle();
        const QString prefix = dir + (dark ? "/dark" : "/light");
        check("theme-ink", path->palette().color(path->foregroundRole())
                           == QWTheme::instance()->color(QWTheme::Role::Ink));
        hover(path, true);
        check("delayed", !tip());
        settle(650);
        auto *bubble = tip();
        check("full-wrapped-tip", bubble && bubble->accessibleName() == longPath
                                  && bubble->height() > 26 && bubble->width() <= 320
                                  && bubble->screen()->availableGeometry().contains(bubble->geometry()));
        check("captures", shell->grab().save(prefix + ".png")
                          && bubble && bubble->grab().save(prefix + "-tip.png"));
        hover(path, false);
        check("leave-hides", !tip());
    }

    cfg->set_streamCacheDir("cache");
    settle();
    hover(path, true);
    settle(650);
    check("short-no-tip", path->displayText() == "cache" && !path->isElided() && !tip());
    cfg->set_streamCacheDir(longPath);
    settle();
    check("live-full-text", tip() && tip()->accessibleName() == longPath);
    cfg->set_streamCacheDir("cache");
    settle();
    check("live-short-clears", !tip() && !path->isElided());
    hover(path, false);
}
} // namespace

bool ShellDriver::attachElidedLabelDriver(ShellWindow *shell)
{
    const QString spec = qEnvironmentVariable("WANMUSIC_EL48_DRIVER");
    if (!spec.startsWith("assert:") || spec.size() <= 7
        || qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") != 1)
        return false;
    QTimer::singleShot(500, shell, [shell, spec] {
        run(shell, spec.mid(7));
        QApplication::quit();
    });
    return true;
}
