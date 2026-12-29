// SPDX-License-Identifier: Apache-2.0

#include "tests/SourceFixture.h"
#include "ShellDriver.h"
#include "ShellWindow.h"

#include "../controls/QWDialogs.h"
#include "../controls/QWMenu.h"
#include "../controls/QWWidgets.h"
#include "../pages/settings/PluginCenterPage.h"
#include "api/SourceCatalog.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QWindow>

namespace {

bool check(const char *name, bool ok)
{
    qInfo().noquote() << "[source-settings] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
    return ok;
}

QWButton *button(QWidget *page, const QString &text)
{
    for (auto *b : page->findChildren<QWButton *>())
        if (b->isVisible() && b->text() == text)
            return b;
    return nullptr;
}

void key(QWidget *w, Qt::Key code)
{
    QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
    QApplication::sendEvent(w, &event);
}

QVariantList settings()
{
    return SourceCatalog::instance()->sourceInfo(SourceFixture::id).value("settings").toList();
}

QVariantMap setting(const QString &name)
{
    for (const auto &entry : settings()) {
        const auto row = entry.toMap();
        if (row.value("key") == name)
            return row;
    }
    return {};
}

QString value(const QString &name)
{
    return setting(name).value("value").toString();
}

bool waitForCatalog(const std::function<bool()> &ready)
{
    if (!ready()) {
        QEventLoop loop;
        QObject::connect(SourceCatalog::instance(), &SourceCatalog::changed, &loop, [&] {
            if (ready())
                loop.quit();
        });
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return ready();
}

QWDialog *openForm(PluginCenterPage *page)
{
    // 目录更新后，旧卡片在 deleteLater 队列里，需从刷新后的入口再打开。
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::processEvents();   // 新卡片的布局与 Show 事件
    auto *entry = page ? button(page, QStringLiteral("源设置")) : nullptr;
    if (!check("plugin-center-entry", entry && entry->isEnabled() && !QWDialogHost::instance()->top()))
        return nullptr;
    entry->click();
    QApplication::processEvents();
    return QWDialogHost::instance()->top();
}

bool saveForm(QWDialog *d)
{
    auto *save = button(d, QStringLiteral("保存"));
    if (!check("save-present", save && save->isEnabled()))
        return false;
    save->click();
    return true;
}

bool choose(QWComboBox *combo, Qt::Key position)
{
    combo->showPopup();
    auto *menu = combo->popupWindow()->findChild<QWMenu *>();
    if (!menu || !menu->isVisible())
        return false;
    key(menu, position);
    key(menu, Qt::Key_Return);
    return !combo->isPopupOpen();
}

void checkTypes(PluginCenterPage *page, const QString &dir)
{
    if (!check("fixture", SourceCatalog::instance()->sourceInfo(SourceFixture::id).value("name") == "SC42"))
        return;
    SourceCatalog::instance()->setSetting(SourceFixture::id, "legacy", "retired");
    SourceCatalog::instance()->setSetting(SourceFixture::id, "oldBool", "1");
    if (!check("seed-legacy", waitForCatalog([] {
            return value("legacy") == "retired" && value("oldBool") == "1";
        })))
        return;
    auto *d = openForm(page);
    if (!d)
        return;
    auto fields = d->findChildren<QWLineEdit *>();
    auto switches = d->findChildren<QWSwitch *>();
    auto selects = d->findChildren<QWComboBox *>();
    if (!check("fallback-types", fields.size() == 8 && selects.size() == 2 && switches.size() == 1))
        return;
    check("editable-legacy", fields[2]->text() == "1" && fields[3]->accessibleName() == setting("unknown").value("label")
          && fields[3]->echoMode() == QLineEdit::Normal);
    check("password", fields[1]->echoMode() == QLineEdit::Password);
    check("legacy-select", selects[0]->currentData_() == "retired"
          && selects[0]->currentText().contains("retired") && selects[0]->count() == 2);
    check("blank-unlisted", selects[1]->currentData_().isEmpty() && selects[1]->count() == 2);
    check("empty-switch", !switches[0]->isChecked());
    fields[0]->setText(" edited ");
    fields[1]->setText(" test ");
    fields[3]->setText("future");
    switches[0]->click();
    check("types-grab", d->grab().save(dir + "/sc42-types.png"));
    if (!saveForm(d))
        return;
    check("typed-readback", waitForCatalog([] {
        return value("plain") == " edited " && value("secret") == " test "
            && value("unknown") == "future" && value("enabled") == "true"
            && value("legacy") == "retired" && value("oldBool") == "1" && value("blank").isEmpty();
    }));
    d = openForm(page);
    auto *toggle = d ? d->findChild<QWSwitch *>() : nullptr;
    auto *choice = d ? d->findChild<QWComboBox *>() : nullptr;
    if (!check("typed-reopen", toggle && toggle->isChecked() && choice && choose(choice, Qt::Key_End)))
        return;
    toggle->click();
    if (!saveForm(d))
        return;
    check("explicit-replacement", waitForCatalog([] {
        return value("enabled") == "false" && value("legacy") == "a";
    }));
}

#include "../../tests/ui/Pick86.inc"

void run(ShellWindow *shell, const QString &dir, bool schema, bool types, bool github)
{
    qInfo() << "[source-settings] driver start" << dir;
    if (!check("isolated", qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1))
        return;
    shell->openSettingsView(5);
    const QRect screen = shell->screen()->availableGeometry();
    shell->resize(1080, 720);
    shell->move(screen.center() - shell->rect().center());
    auto *page = shell->findChild<PluginCenterPage *>();
    auto *host = QWDialogHost::instance();
    if (github)
        return checkGitHubPrompt(shell, page, dir);
    waitForCatalog([] { return !settings().isEmpty(); });
    if (types)
        return checkTypes(page, dir);
    auto *d = openForm(page);
    if (!check("dialog-open", d && d->isVisible() && host->escDepth() == 1))
        return;
    auto rect = [d] { return QRect(d->mapToGlobal(QPoint()), d->size()); };
    auto centered = [&] {
        return (rect().center() - shell->mapToGlobal(shell->rect().center())).manhattanLength() <= 2;
    };
    qInfo() << "[sp41] shell" << shell->geometry() << "screen" << screen
            << "dialog" << rect() << "flags" << d->windowFlags();
    check("child-no-topmost", !d->isWindow() && d->window() == shell
          && d->windowType() == Qt::Widget && !(d->windowFlags() & Qt::WindowStaysOnTopHint)
          && d->windowModality() == Qt::NonModal && !QApplication::activeModalWidget());
    check("centered", centered() && screen.contains(rect()));
    check("actual-grab", shell->grab().save(dir + (schema ? "/sc42-source-settings.png"
                                                          : "/sp41-source-settings.png")));
    auto *bar = shell->findChild<QWidget *>(QStringLiteral("titleBar"));
    auto *hit = shell->childAt(shell->rect().center());
    check("above-content", hit == d || d->isAncestorOf(hit));
    hit = shell->childAt(QPoint(shell->width() / 2, 25));
    check("title-drag", bar && (hit == bar || bar->isAncestorOf(hit)));
    const QPoint origin = shell->mapToGlobal(QPoint());
    const QRect before = rect();
    shell->move(shell->pos() + QPoint(46, 29));
    const QPoint delta = shell->mapToGlobal(QPoint()) - origin;
    qInfo() << "[sp41] moved" << delta << "dialog" << before << "->" << rect();
    check("follows-window", !delta.isNull() && rect() == before.translated(delta));
    shell->resize(shell->width() - 84, shell->height() - 52);
    check("resize-recenter", centered());
    shell->move(screen.right() - 520, screen.top() - 155);
    check("right-top-clamp", screen.contains(rect()) && shell->geometry().contains(rect()));
    shell->move(screen.left() + 525 - shell->width(), screen.bottom() - 320);
    check("left-bottom-clamp", screen.contains(rect()) && shell->geometry().contains(rect()));
    shell->move(screen.center() - shell->rect().center());
    check("center-restored", centered());
    QWidget unrelated;
    key(&unrelated, Qt::Key_Escape);
    check("other-window-escape-ignored", host->top() == d && d->isVisible());
    bool contained = true;
    for (int i = 0; i < 12; ++i) {
        auto *focus = QApplication::focusWidget();
        if (!focus || !d->isAncestorOf(focus)) {
            contained = false;
            break;
        }
        key(focus, Qt::Key_Tab);
    }
    check("tab-contained", contained);

    const auto controls = d->findChildren<QWComboBox *>();
    if (controls.size() != 2) {
        check("two-source-selects", false);
        return;
    }
    // Exercise the supplied manifest rather than assuming particular plugin keys.
    const auto rows = settings();
    QStringList keys, selectedValues;
    bool match = rows.size() == 2 && !d->findChild<QWLineEdit *>();
    for (int i = 0; i < 2 && match; ++i) {
        const auto row = rows[i].toMap();
        const auto options = row.value("options").toList();
        const QString keyName = row.value("key").toString();
        match = row.value("type") == "select" && controls[i]->accessibleName() == row.value("label")
            && !keyName.isEmpty() && !keys.contains(keyName)
            && options.size() == 2 && controls[i]->count() == 2
            && controls[i]->currentData_().isEmpty() && controls[i]->currentIndex() == 0;
        for (int j = 0; j < 2 && match; ++j)
            match = controls[i]->itemText(j) == options[j].toMap().value("label")
                && controls[i]->itemData(j) == options[j].toMap().value("value");
        if (match) {
            keys.append(keyName);
            selectedValues.append(options.last().toMap().value("value").toString());
            match = !selectedValues.last().isEmpty();
        }
    }
    if (schema || !match)
        check("two-selects-labels-values-defaults", match);
    if (!match)
        return;
    auto hasValues = [&](bool changed) {
        for (int i = 0; i < keys.size(); ++i) {
            const auto row = setting(keys[i]);
            if (!row.contains("value") || row.value("value").toString() != (changed ? selectedValues[i] : QString()))
                return false;
        }
        return true;
    };
    auto *combo = controls.first();
    combo->showPopup();
    auto *popup = combo->popupWindow();
    check("dropdown-above-host", combo->isPopupOpen() && popup->windowHandle()
          && popup->windowHandle()->transientParent() == shell->windowHandle());
    if (schema)
        check("dropdown-grab", popup->grab().save(dir + "/sc42-dropdown.png"));
    key(popup, Qt::Key_Escape);
    check("escape-dropdown-first", !combo->isPopupOpen() && host->top() == d && d->isVisible());
    key(d, Qt::Key_Escape);
    check("escape-dialog-next", !host->top() && shell->settingsViewVisible());
    for (const auto &action : {QStringLiteral("取消"), QStringLiteral("保存")}) {
        auto *form = openForm(page);
        auto *b = form ? button(form, action) : nullptr;
        if (!check("form-action", b != nullptr))
            return;
        const auto editors = form->findChildren<QWComboBox *>();
        bool selected = editors.size() == 2;
        for (auto *editor : editors)
            selected = selected && editor->currentData_().isEmpty() && choose(editor, Qt::Key_End);
        b->click();
        if (action == QStringLiteral("取消")) {
            check("cancel", selected && !host->top() && hasValues(false));
        } else {
            check("save-readback", selected && !host->top() && waitForCatalog([&] { return hasValues(true); }));
        }
    }
    if (schema) {
        auto *form = openForm(page);
        if (!form)
            return;
        const auto editors = form->findChildren<QWComboBox *>();
        if (!check("saved-options-reopen", editors.size() == 2 && editors[0]->currentData_() == selectedValues[0]
                   && editors[1]->currentData_() == selectedValues[1]))
            return;
        check("saved-grab", form->grab().save(dir + "/sc42-saved.png"));
        check("pick-empty-values", choose(editors[0], Qt::Key_Home) && choose(editors[1], Qt::Key_Home));
        if (!saveForm(form))
            return;
        check("reset-readback", waitForCatalog([&] { return hasValues(false); }));
    }

    auto *longForm = new QWDialog(page);
    for (int i = 0; i < 30; ++i)
        longForm->contentLayout()->addWidget(new QWLineEdit(longForm));
    longForm->openInWindow();
    QApplication::processEvents();
    auto *scroll = longForm->findChild<QScrollArea *>();
    auto *confirm = button(longForm, QStringLiteral("确定"));
    check("long-form-scroll", scroll && scroll->verticalScrollBar()->maximum() > 0
          && screen.contains(QRect(longForm->mapToGlobal(QPoint()), longForm->size()))
          && confirm && !confirm->visibleRegion().isEmpty());
    shell->closeSettingsView();
    check("owner-close", !host->top());
}
} // namespace

bool ShellDriver::attachSourceSettingsDriver(ShellWindow *shell)
{
    const bool schema = qEnvironmentVariableIsSet("WANMUSIC_SC42_DRIVER");
    const auto spec = qEnvironmentVariable(schema ? "WANMUSIC_SC42_DRIVER" : "WANMUSIC_SP41_DRIVER");
    const bool types = schema && spec.startsWith(QStringLiteral("types:"));
    const bool github = schema && spec.startsWith(QStringLiteral("github:"));
    if (!types && !github && !spec.startsWith(QStringLiteral("assert:")))
        return false;
    const auto dir = spec.mid(spec.indexOf(':') + 1);
    if (dir.isEmpty())
        return false;
    QTimer::singleShot(500, shell, [shell, dir, schema, types, github] {
        run(shell, dir, schema, types, github);
        QApplication::quit();
    });
    return true;
}
