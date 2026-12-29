// SPDX-License-Identifier: Apache-2.0

#include "ShellWindow.h"

#include "../AppSettings.h"
#include "../AppShortcuts.h"
#include "../Config.h"
#include "../controls/QWDialogs.h"
#include "../controls/QWSliders.h"
#include "../controls/QWWidgets.h"
#include "LyricOverlayWidget.h"
#include "LyricPageHost.h"
#include "PlayBarWidget.h"
#include "PlayQueuePanel.h"
#include "PlayerOptionsPopup.h"
#include "cpp/playback/Playback.h"

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWidget>
#include <QQuickWindow>
#include <utility>

namespace {
using AppShortcuts::Action;

const AppShortcuts::ActionDef *binding(const QKeySequence &key, bool altOnly)
{
    // 取当前设置，录制、重置、单项开关均不依赖设置页的生命周期。
    for (const auto &item : AppShortcuts::kAppActions) {
        const auto id = QString::fromLatin1(item.id);
        auto text = AppSettings::value(QStringLiteral("ShortCuts"), id).toString();
        if (text.isEmpty())
            text = QString::fromLatin1(item.def);
        const bool match = text == QLatin1String("Alt") ? altOnly
            : !altOnly && key == QKeySequence::fromString(text, QKeySequence::PortableText);
        if (match && AppSettings::value(QStringLiteral("ShortCuts"),
                                        AppShortcuts::enableFlag(id), true).toBool())
            return &item;
    }
    return nullptr;
}

bool registeredBySystem(const QKeySequence &key)
{
    // 以守护进程确认的键位为准。仅保存、关闭或注册失败的组合仍可在窗口中生效。
    const auto status = Config::instance()->osHotkeyStatus();
    const auto states = status.value(QStringLiteral("actions")).toMap();
    const auto keys = status.value(QStringLiteral("keys")).toMap();
    for (auto it = keys.cbegin(); it != keys.cend(); ++it) {
        if (states.value(it.key()).toString() == QLatin1String("registered")
            && key == QKeySequence::fromString(it.value().toString(), QKeySequence::PortableText))
            return true;
    }
    return false;
}

bool reservedForControl(QWidget *widget, const QKeySequence &sequence, QWidget *mouseFocus)
{
    if (!widget)
        return false;
    if (auto *quick = qobject_cast<QQuickWidget *>(widget)) {
        auto *window = quick->quickWindow();
        auto *focus = window ? window->activeFocusItem() : nullptr;
        return focus && focus->flags().testFlag(QQuickItem::ItemAcceptsInputMethod);
    }
    if (widget->testAttribute(Qt::WA_InputMethodEnabled) || qobject_cast<QLineEdit *>(widget)
        || qobject_cast<QAbstractSpinBox *>(widget))
        return true;
    if (sequence[0].keyboardModifiers() != Qt::NoModifier)
        return false;
    const auto key = sequence[0].key();
    if (key == Qt::Key_Space && qobject_cast<QAbstractButton *>(widget))
        return widget != mouseFocus; // Tab 聚焦的按钮可用空格激活，鼠标点击后空格仍控制播放。
    // 方向键仍可用于操作表格、标签栏、选择器和滑条。
    if (key >= Qt::Key_Left && key <= Qt::Key_Down)
        return qobject_cast<QAbstractItemView *>(widget) || qobject_cast<QTabBar *>(widget)
            || qobject_cast<QComboBox *>(widget) || qobject_cast<QAbstractSlider *>(widget)
            || qobject_cast<QWProgressSlider *>(widget);
    return false;
}
} // namespace

class ShellWindow::Shortcuts final : public QObject
{
public:
    explicit Shortcuts(ShellWindow *shell) : QObject(shell), m_shell(shell)
    {
        qApp->installEventFilter(this);
    }

private:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        const auto type = event->type();
        if (type == QEvent::FocusIn) {
            if (auto *w = qobject_cast<QWidget *>(object); w && w->window() == m_shell)
                m_mouseFocus = static_cast<QFocusEvent *>(event)->reason() == Qt::MouseFocusReason ? w : nullptr;
            return false;
        }
        if (type == QEvent::WindowDeactivate || type == QEvent::MouseButtonPress
            || type == QEvent::Wheel || type == QEvent::Shortcut)
            m_altPending = false;
        if (type != QEvent::KeyPress && type != QEvent::KeyRelease && type != QEvent::ShortcutOverride)
            return false;

        auto *key = static_cast<QKeyEvent *>(event);
        const bool alt = key->key() == Qt::Key_Alt;
        if (!alt)
            m_altPending = false;
        auto *target = qobject_cast<QWidget *>(object);
        if (!target || target->window() != m_shell)
            return false;
        const bool release = type == QEvent::KeyRelease;
        if (release && (!alt || !std::exchange(m_altPending, false)))
            return false;
        if (!m_shell->isVisible() || m_shell->isMinimized() || !Config::instance()->openShortCut()
            || QApplication::activePopupWidget() || QApplication::activeModalWidget()
            || QWDialogHost::instance()->totalDepth() || m_shell->m_lyricHost->styleActive())
            return false;

        // macOS 方向键可附带 KeypadModifier，录制和分发都只取四种修饰键。
        auto mods = key->modifiers() & (Qt::ControlModifier | Qt::AltModifier
                                        | Qt::ShiftModifier | Qt::MetaModifier);
        if (alt && (mods & ~Qt::AltModifier))
            return false;
        const QKeySequence sequence(QKeyCombination(mods, Qt::Key(key->key())));
        auto *focus = m_shell->focusWidget();
        if (reservedForControl(target, sequence, m_mouseFocus)
            || (focus != target && reservedForControl(focus, sequence, m_mouseFocus)))
            return false;
        const auto *item = binding(sequence, alt);
        if (!item)
            return false;
        auto *bar = m_shell->m_playBar;
        if (QWPopup::hasOpenPopup()
            && !(item->action == Action::Playlist && bar->queuePanel() && bar->queuePanel()->isVisible())
            && !(item->action == Action::PlayerOptions && bar->optionsPopup() && bar->optionsPopup()->isVisible()))
            return false;

        event->accept();
        if (type == QEvent::ShortcutOverride)
            return true;
        // 单按 Alt 在松开时才触发，避免输入组合键或切换应用时误开播放列表。
        if (alt && !release) {
            if (!key->isAutoRepeat())
                m_altPending = true;
            return true;
        }
        if (!registeredBySystem(sequence) && (!key->isAutoRepeat() || item->action == Action::VolumeUp
            || item->action == Action::VolumeDown || item->action == Action::SeekBack
            || item->action == Action::SeekForward))
            dispatch(item->action);
        return true;
    }

    void dispatch(Action action)
    {
        auto *pb = Playback::create(nullptr, nullptr);
        auto *bar = m_shell->m_playBar;
        switch (action) {
        case Action::Play: pb->togglePlay(); break;
        case Action::Back: pb->previous(); break;
        case Action::Forward: pb->next(false); break;
        case Action::SeekBack: pb->seekBack(); break;
        case Action::SeekForward: pb->seekForward(); break;
        case Action::VolumeUp:
        case Action::VolumeDown:
            pb->stepVolume(action == Action::VolumeUp ? pb->volumeStep() : -pb->volumeStep());
            QWTip::show(QStringLiteral("音量 %1%").arg(qRound(pb->volume() * 100)));
            break;
        case Action::Mute:
            pb->toggleMute();
            QWTip::show(pb->muted() ? QStringLiteral("已静音") : QStringLiteral("取消静音"));
            break;
        case Action::AbLoop: {
            const bool start = pb->abA() < 0 || pb->abArmed();
            pb->setAbPoint(start ? 0 : 1);
            QWTip::show(start ? QStringLiteral("已设置 A-B 起点") : QStringLiteral("已设置 A-B 终点"));
            break;
        }
        case Action::Favorite: m_shell->openCurrentFavoritePicker(); break;
        case Action::Lyrics: emit bar->toggleLyricsRequested(); break;
        case Action::Playlist:
        case Action::PlayerOptions:
            if (m_shell->settingsViewVisible())
                m_shell->closeSettingsView();
            m_shell->m_lyricOverlay->nudgeMouseActivity();
            (action == Action::Playlist ? bar->queueButton() : bar->optionsButton())->click();
            break;
        }
    }

    ShellWindow *const m_shell;
    QPointer<QWidget> m_mouseFocus;
    bool m_altPending = false;
};

void ShellWindow::bindShortcuts()
{
    new Shortcuts(this);
}
