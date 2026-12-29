// SPDX-License-Identifier: Apache-2.0
#include "../ShellDriver.h"
#include "../ShellWindow.h"

#include "api/SourceCatalog.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWQrCode.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/pages/SourceHomePage.h"

#include <QApplication>
#include <QKeyEvent>
#include <QTimer>
#include <memory>

namespace {
bool check(const char *name, bool ok)
{
    qInfo().noquote() << "[qr40] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
    return ok;
}

bool waitFor(const std::function<bool()> &ready)
{
    QEventLoop loop;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] { if (ready()) loop.quit(); });
    timer.start(15);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    return ready();
}

QWButton *action(const QString &text)
{
    if (auto *dialog = QWDialogHost::instance()->top())
        for (auto *button : dialog->findChildren<QWButton *>())
            if (button->isVisible() && button->text() == text)
                return button;
    return nullptr;
}

void run(ShellWindow *shell, const QString &dir)
{
    qInfo() << "[qr40] driver start" << dir;
    auto *catalog = SourceCatalog::instance();
    auto *host = QWDialogHost::instance();
    auto *home = shell->findChild<SourceHomePage *>();
    auto *login = home->findChild<QWButton *>("dailyLogin");
    if (!check("fixture", qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1 && waitFor([&] {
        return login && login->isVisible() && home->findChild<QLabel *>("pageTitle")->text() == "QR40";
    })))
        return;
    const QString source = catalog->currentSourceId();
    auto idle = [&] {
        return !host->top() && !catalog->signingIn() && catalog->loginPromptId().isEmpty()
            && catalog->loginPromptQr().isEmpty() && login->isVisible() && login->isEnabled();
    };
    auto start = [&] {
        if (!idle()) return false;
        login->click();
        auto *accept = action("登录");
        if (!accept || catalog->signingIn()) return false;
        accept->click();
        return catalog->signingInId() == source && !login->isEnabled();
    };
    auto qr = [&](int attempt) {
        return waitFor([&] {
            auto *d = host->top();
            auto *code = d ? d->findChild<QWQrCode *>() : nullptr;
            return host->escDepth() == 1 && code && code->isVisible() && action("取消")
                && !action("知道了") && catalog->loginPromptQr() == "QR40-OFFLINE-" + QString::number(attempt);
        });
    };
    if (!check("qr", start() && qr(1))) return;
    QPointer<QWDialog> first = host->top();
    check("shot", first->grab().save(dir + "/qr.png"));
    if (!check("scan-update", waitFor([&] {
        return first && first == host->top() && catalog->loginPromptText() == "已扫码，请在手机上确认";
    }) && action("取消") && first->grab().save(dir + "/scanned.png"))) return;
    auto parallel = std::make_shared<bool>(false);
    catalog->request(source, "browse", {{"page", "parallel"}}, 5000, [parallel](const auto &r) {
        *parallel = r.ok && r.value.toMap().value("attempts").toInt() > 1;
    });
    action("取消")->click();
    if (!check("cancel-idle", idle()) || !check("immediate-retry", start() && qr(2))) return;
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(host->top(), &escape);
    if (!check("escape-idle", idle()) || !check("retry-2", start() && qr(3))) return;
    host->top()->close();
    if (!check("close-idle", idle()) || !check("retry-3", start() && qr(4))) return;
    check("expiry", waitFor(idle));
    if (!check("message", start() && waitFor([] { return action("知道了") != nullptr; }))) return;
    action("知道了")->click();
    if (!check("message-ack", catalog->signingIn() && qr(5))) return;
    check("parallel-request", waitFor([&] { return *parallel; }));
    check("success", waitFor([&] {
        return !host->top() && !catalog->signingIn() && catalog->isSignedIn(source)
            && catalog->sourceInfo(source).value("nickname") == "QR40-5" && login->isHidden();
    }));
    auto clean = std::make_shared<bool>(false);
    catalog->request(source, "browse", {{"page", "status"}}, 5000, [clean](const auto &r) {
        const auto state = r.value.toMap();
        *clean = r.ok && state.value("attempts").toInt() == 5 && state.value("stale") == false;
    });
    check("no-late-write", waitFor([&] { return *clean; }));
}
} // namespace

bool ShellDriver::attachSourceLoginDriver(ShellWindow *shell)
{
    const auto spec = qEnvironmentVariable("WANMUSIC_QR40_DRIVER");
    if (!spec.startsWith("assert:") || spec.size() <= 7)
        return false;
    QTimer::singleShot(500, shell, [shell, spec] {
        run(shell, spec.mid(7));
        QApplication::quit();
    });
    return true;
}
