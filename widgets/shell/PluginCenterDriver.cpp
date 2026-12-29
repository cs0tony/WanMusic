// SPDX-License-Identifier: Apache-2.0
#include "tests/SourceFixture.h"
#include "ShellDriver.h"
#include "ShellWindow.h"
#include "../controls/QWCoverBox.h"
#include "../controls/QWIcon.h"
#include "../controls/QWWidgets.h"
#include "../pages/settings/PluginCenterPage.h"
#include "../pages/settings/SettingsUi.h"
#include "api/SourceCatalog.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

namespace {
bool check(const char *name, bool ok)
{
    qInfo().noquote() << "[pc43] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
    return ok;
}

bool waitFor(const std::function<bool()> &ready)
{
    QElapsedTimer clock;
    clock.start();
    do {
        QEventLoop loop;
        QTimer::singleShot(20, &loop, &QEventLoop::quit);
        loop.exec();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (ready())
            return true;
    } while (clock.elapsed() < 4500);
    return false;
}

void key(QWidget *w, Qt::Key code)
{
    for (auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent event(type, code, Qt::NoModifier);
        QApplication::sendEvent(w, &event);
    }
}

const QColor localColor(56, 94, 211), remoteColor(23, 137, 112);

QByteArray png(QColor color)
{
    QImage image(64, 64, QImage::Format_RGB32);
    image.fill(color);
    QPainter painter(&image);
    QWIcon::glyphIcon(color == localColor ? "headphones" : "podcast", Qt::white, 36)
        .paint(&painter, QRect(14, 14, 36, 36));
    painter.end();
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return buffer.data();
}

void respond(QTcpSocket *socket, const QByteArray &body)
{
    const QByteArray type = body.startsWith('{') ? "application/json" : "image/png";
    socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: " + type
                  + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->disconnectFromHost();
}

// Real daemon GitHub search and client avatar downloads, both against this loopback fixture.
struct Community
{
    QTcpServer server;
    QString base;
    bool usedSubmittedQuery = false;
    QPointer<QTcpSocket> delayed;
    QPointer<QTcpSocket> oldImage;
    bool start()
    {
        if (!server.listen(QHostAddress::LocalHost))
            return false;
        base = "http://127.0.0.1:" + QString::number(server.serverPort());
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, &server, [this, socket] {
                if (!socket->canReadLine())
                    return;
                const auto request = socket->readLine();
                socket->readAll();
                if (request.contains("GET /avatar"))
                    return respond(socket, png(remoteColor));
                if (request.contains("GET /broken"))
                    return respond(socket, "not an image");
                if (request.contains("GET /late")) {
                    oldImage = socket;
                    return;
                }
                if (request.contains("q=slow")) {
                    delayed = socket;
                    return;
                }
                QJsonArray items;
                auto add = [&](QString name, QString owner, QString path, QString description = {}) {
                    items.append(QJsonObject{{"name", name}, {"full_name", owner + "/" + name},
                        {"owner", QJsonObject{{"login", owner}, {"avatar_url", base + path}}},
                        {"description", description}, {"stargazers_count", 42},
                        {"pushed_at", "2026-02-12T00:00:00Z"}, {"html_url", "file:///bad"}});
                };
                if (request.contains("q=fresh")) {
                    add("fresh", "late", "/avatar");
                } else if (request.contains("&page=2")) {
                    usedSubmittedQuery = !request.contains("not-submitted");
                    add(SourceFixture::repositoryName, "orbit-labs", "/avatar");
                    add("live", "late", "/late");
                } else {
                    add(SourceFixture::repositoryName, "Orbit-Labs", "/avatar", "收听电台和音乐节目");
                    add("Soundscape", "forest", "/broken", QString("这是一段包含长句与空格的音源简介 Audio ").repeated(14));
                    add("NightReads", "night", "/avatar", "为阅读收集的声音");
                    // Keep one case-insensitive duplicate, but fill a real scrollable page.
                    add("Soundscape", "FOREST", "/broken");
                    while (items.size() < 30)
                        add("Station-" + QString::number(items.size()), "radio", "/avatar");
                }
                respond(socket, QJsonDocument(QJsonObject{{"items", items}, {"total_count", 32}}).toJson());
            });
        });
        return true;
    }
};

using Card = SettingsUi::Card;
Card *card(QWidget *page, const QString &name)
{
    for (auto *row : page->findChildren<Card *>())
        if (row->isVisible() && row->accessibleName() == name)
            return row;
    return nullptr;
}

QWButton *programButton(Card *row)
{
    return row ? row->findChild<QWButton *>(QStringLiteral("programPermissionButton")) : nullptr;
}

bool hasColor(Card *row, QColor expected)
{
    auto *box = row ? row->findChild<QWCoverBox *>() : nullptr;
    return box && !box->coverPixmap().isNull() && box->coverPixmap().toImage().pixelColor(0, 0) == expected;
}

bool openWithKeyboard(Card *row, const QString &repo)
{
    for (auto *link : row->findChildren<QLabel *>()) {
        if (!link->openExternalLinks() || !(link->focusPolicy() & Qt::TabFocus))
            continue;
        link->setOpenExternalLinks(false); // observe href without opening a browser
        QString target;
        const auto conn = QObject::connect(link, &QLabel::linkActivated, link,
                                            [&](const QString &url) { target = url; });
        link->setFocus(Qt::TabFocusReason);
        key(link, Qt::Key_Return);
        QObject::disconnect(conn);
        link->setOpenExternalLinks(true);
        return target == "https://github.com/" + repo;
    }
    return false;
}

void run(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[pc43] driver start" << dir;
    auto *catalog = SourceCatalog::instance();
    auto source = [catalog] { return catalog->sourceInfo(SourceFixture::id); };
    shell->openSettingsView(5);
    auto *page = shell->findChild<PluginCenterPage *>();
    Community mock;
    if (!check("isolated", QStandardPaths::isTestModeEnabled() && page && mock.start())
        || !check("fixture", waitFor([&] { return source().value("name") == "山谷电台"; })))
        return;
    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/sources";
    auto create = [&](QString path, QByteArray bytes) {
        QFile file(root + path);
        return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size();
    };
    const auto iconPath = "/" + SourceFixture::id + "/pc43.png";
    const auto localManifest = QStringLiteral(R"({"id":"pc43-local","name":"本机音源","main":"index.js",
        "version":"1.0","icon":"..%1","permissions":{"network":["*"]}})").arg(iconPath);
    if (!check("test-files", create(iconPath, png(localColor))
               && QDir(root).mkdir("pc43-local")
               && create("/pc43-local/index.js", "export function home() { return {}; }")
               && create("/pc43-local/plugin.json", localManifest.toUtf8())))
        return;
    catalog->setCommunity(mock.base, mock.base, {});
    catalog->refresh();
    const auto &repo = SourceFixture::repository;
    if (!check("catalog", waitFor([&] {
            return source().value("repo") == repo && QUrl(source().value("iconUrl").toString()).isLocalFile()
                   && !catalog->sourceInfo("pc43-local").isEmpty();
        })))
        return;
    shell->resize(1160, 760);
    auto current = [&](const QString &name) { return card(page, name); };
    if (!check("local-png", waitFor([&] { return hasColor(current("山谷电台"), localColor); })))
        return;
    auto *radio = current("山谷电台");
    auto *local = current("本机音源");
    const auto info = radio->accessibleDescription();
    check("origin-permissions", info.contains(repo) && info.contains("radio.example")
          && info.contains("library.example") && info.contains("申请启动 local-player"));
    check("local-wildcard-fallback", local && local->accessibleDescription().contains("来自本机")
          && local->accessibleDescription().contains("可访问所有网站")
          && !catalog->sourceInfo("pc43-local").contains("iconUrl")
          && !local->findChild<QWCoverBox *>()->coverPixmap().isNull() && !hasColor(local, localColor));
    auto *grant = programButton(radio);
    check("process-consent-default", !source().value("granted").toBool()
          && grant && grant->text() == QStringLiteral("允许启动程序")
          && !programButton(local));
    if (!grant)
        return;
    grant->click();
    if (!check("process-consent-allow", waitFor([&] {
            auto *button = programButton(current("山谷电台"));
            return source().value("granted").toBool() && button
                && button->text() == QStringLiteral("撤销程序授权");
        })))
        return;
    programButton(current("山谷电台"))->click();
    if (!check("process-consent-revoke", waitFor([&] {
            auto *button = programButton(current("山谷电台"));
            return !source().value("granted").toBool() && button
                && button->text() == QStringLiteral("允许启动程序");
        })))
        return;
    radio = current("山谷电台");
    check("installed-link", openWithKeyboard(radio, repo));
    check("installed-grab", shell->grab().save(dir + "/installed.png"));
    auto *toggle = radio->findChild<QWSwitch *>();
    if (!check("named-switch", toggle && toggle->accessibleName().contains("山谷电台")))
        return;
    auto change = [&](bool on) {
        auto *row = current("山谷电台");
        if (!row)
            return false;
        key(row->findChild<QWSwitch *>(), Qt::Key_Space);
        return waitFor([&] {
            auto *now = current("山谷电台");
            return now && source().value("enabled").toBool() == on
                   && now->accessibleDescription().contains("radio.example") == on;
        });
    };
    programButton(current("山谷电台"))->click();
    if (!check("pre-disable-grant", waitFor([&] {
            auto *button = programButton(current("山谷电台"));
            return source().value("granted").toBool() && button
                && button->text() == QStringLiteral("撤销程序授权");
        })))
        return;
    if (!check("disable-source", change(false)))
        return;
    auto *disabledRevoke = programButton(current("山谷电台"));
    if (!check("disabled-consent-visible", disabledRevoke
               && disabledRevoke->text() == QStringLiteral("撤销程序授权")))
        return;
    disabledRevoke->click();
    if (!check("revoke-while-disabled", waitFor([&] {
            auto *button = programButton(current("山谷电台"));
            return !source().value("granted").toBool() && button
                && button->text() == QStringLiteral("允许启动程序");
        })))
        return;
    check("enable-source", change(true));
    page->setFixedWidth(418);
    check("narrow-controls", waitFor([&] {
        auto *row = current("山谷电台");
        if (!row)
            return false;
        const auto buttons = row->findChildren<QWButton *>();
        for (auto *button : buttons)
            if (!row->rect().contains(QRect(button->mapTo(row, QPoint()), button->size())))
                return false;
        return buttons.size() >= 4;
    }));
    bool elided = false;
    if (auto *narrow = current("山谷电台"))
        for (auto *label : narrow->findChildren<QLabel *>())
            if (label->accessibleName() == repo)
                elided = label->text().contains("…") && label->toolTip().contains(repo);
    check("repository-elision", elided);
    check("narrow-installed-grab", page->grab().save(dir + "/narrow-installed.png"));
    page->setMinimumWidth(0);
    page->setMaximumWidth(QWIDGETSIZE_MAX);
    auto *tabs = page->findChild<QWTabBar *>();
    if (!check("tab-focus", tabs && (tabs->focusPolicy() & Qt::TabFocus)))
        return;
    key(tabs, Qt::Key_Right);
    if (!check("remote-png", waitFor([&] { return hasColor(current(SourceFixture::id), remoteColor); })))
        return;
    auto *row = current(SourceFixture::id);
    auto *other = current("Soundscape");
    check("installed-match", row->accessibleDescription().contains("Orbit-Labs")
          && !row->accessibleDescription().contains("radio.example") && !row->findChild<QWButton *>());
    check("community-link", openWithKeyboard(row, "Orbit-Labs/" + SourceFixture::repositoryName));
    if (!check("avatar-fallback", other && !other->findChild<QWCoverBox *>()->coverPixmap().isNull()
               && !hasColor(other, remoteColor)))
        return;
    auto *install = other->findChild<QWButton *>();
    check("accessible-install", install && install->accessibleName().contains("Soundscape")
          && (install->focusPolicy() & Qt::TabFocus));
    auto *badge = row->findChild<QLabel *>("statusChip");
    check("badge-and-action", badge && install && badge->text() == "已安装"
          && badge->height() == install->height() && badge->font().pixelSize() == install->font().pixelSize()
          && badge->font().weight() == install->font().weight());
    bool clean = true;
    for (auto *card : {row, other}) {
        clean &= !card->accessibleDescription().contains("可访问");
        for (auto *label : card->findChildren<QLabel *>())
            clean &= !label->text().contains("可访问");
    }
    check("no-community-permissions", clean);
    auto *desc = other->findChild<QLabel *>("communityDescription");
    check("two-lines", desc && desc->text().count('\n') == 1
          && desc->text().endsWith(QChar(0x2026)) && desc->toolTip().size() > desc->text().size()
          && desc->height() >= desc->fontMetrics().boundingRect(desc->rect(),
                 Qt::AlignLeft | Qt::AlignTop | Qt::TextDontClip, desc->text()).height()
          && desc->fontMetrics().horizontalAdvance(desc->text().section('\n', 1)) <= desc->width());
    check("grid", row->x() < other->x() && row->y() == other->y());
    auto visibleRows = [page] {
        int count = 0;
        for (auto *item : page->findChildren<Card *>())
            count += item->isVisible();
        return count;
    };
    check("case-insensitive-deduplication", visibleRows() == 29);
    check("community-grab", shell->grab().save(dir + "/community.png"));
    QWButton *more = nullptr;
    for (auto *button : page->findChildren<QWButton *>())
        if (button->isVisible() && button->text() == "更多")
            more = button;
    QScrollArea *area = nullptr;
    for (auto *scroll : page->findChildren<QScrollArea *>())
        if (more && scroll->isAncestorOf(more))
            area = scroll;
    auto atBottom = [&](const QString &filename) {
        if (!area)
            return false;
        auto *bar = area->verticalScrollBar();
        const bool full = waitFor([&] {
            bar->setValue(bar->maximum());
            auto *viewport = area->viewport();
            const QRect bounds(more->mapTo(viewport, QPoint()), more->size());
            return bar->value() > 0 && bar->value() == bar->maximum()
                && more->height() >= more->minimumSizeHint().height()
                && viewport->rect().adjusted(0, 0, 0, -8).contains(bounds)
                && QRegion(more->rect()).subtracted(more->visibleRegion()).isEmpty();
        });
        return full && shell->grab().save(dir + filename);
    };
    check("more-wide", atBottom("/more-wide.png"));
    if (area)
        area->verticalScrollBar()->setValue(0);
    page->setFixedWidth(418);
    check("narrow-grid", waitFor([&] {
        auto *first = current(SourceFixture::id);
        auto *second = current("Soundscape");
        return first && second && second->y() > first->y() && second->x() == first->x()
               && second->mapTo(page, second->rect().topRight()).x() < page->width();
    }));
    check("narrow-grab", page->grab().save(dir + "/narrow.png"));
    check("more-narrow", atBottom("/more-narrow.png"));
    auto *input = page->findChild<QWLineEdit *>();
    input->setText("not-submitted");
    if (more)
        more->click();
    if (!check("more", waitFor([&] { return current("live") && mock.oldImage; })))
        return;
    check("page-uses-submitted-query", mock.usedSubmittedQuery && visibleRows() == 30);
    QPointer<Card> old = current("live");
    input->setText("slow");
    key(input, Qt::Key_Return);
    if (!check("older-request-pending", waitFor([&] { return mock.delayed && !old; })))
        return;
    input->setText("fresh");
    key(input, Qt::Key_Return);
    if (!check("fresh-results", waitFor([&] { return hasColor(current("fresh"), remoteColor); })))
        return;
    respond(mock.oldImage, png(localColor));
    respond(mock.delayed, R"({"items":[],"total_count":0})");
    waitFor([&] { return mock.delayed->state() == QAbstractSocket::UnconnectedState; });
    QEventLoop drain;
    QTimer::singleShot(220, &drain, &QEventLoop::quit);
    drain.exec();
    check("stale-search-and-image", hasColor(current("fresh"), remoteColor) && !current("live"));
}
} // namespace

bool ShellDriver::attachPluginCenterDriver(ShellWindow *shell)
{
    const QString spec = qEnvironmentVariable("WANMUSIC_PC43_DRIVER");
    if (!spec.startsWith("assert:") || spec.size() <= 7)
        return false;
    QTimer::singleShot(500, shell, [shell, spec] {
        run(shell, spec.mid(7));
        QApplication::quit();
    });
    return true;
}
