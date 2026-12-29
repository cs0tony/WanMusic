// SPDX-License-Identifier: Apache-2.0
// Modified for WanMusic.

#include "App.h"

#include "Config.h"
#include "Favorites.h"
#include "ipc/IpcClient.h"
#include "ipc/IpcProtocol.h"
#include "Style.h"
#include "shell/ShellWindow.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QQmlEngine>
#include <QEvent>
#include <QShortcut>
#include <QScopedValueRollback>
#include <QStandardPaths>
#include <QTimer>

#if defined(Q_OS_MACOS)
#include "platform/mac/MacAppLifecycle.h"
#elif defined(Q_OS_WIN)
#include "platform/WindowsForeground.h"
#endif

namespace {
App *s_instance = nullptr;

} // namespace

App *App::create(QQmlEngine *, QJSEngine *)
{
    if (!s_instance) {
        s_instance = new App(QCoreApplication::instance());
        QQmlEngine::setObjectOwnership(s_instance, QQmlEngine::CppOwnership);
    }
    return s_instance;
}

App *App::instance()
{
    return s_instance;
}

App::App(QObject *parent)
    : QObject(parent)
{
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] {
        m_quitting = true;
        if (auto *owner = takeMainWindow())
            owner->deleteLater();
    });
    connect(IpcClient::instance(), &IpcClient::eventReceived, this, &App::onIpcEvent);
    connect(IpcClient::instance(), &IpcClient::disconnected, this, [this] {
        if (!m_quitting && !m_closingUi) {
            qInfo() << "[App] Daemon IPC 已断开，退出 UI 进程";
            m_quitting = true;
            finishUi();
        }
    });

#if defined(Q_OS_MACOS)
    // macOS 通过 NSApp.delegate 转发 Dock 重开和退出事件。窗口收进托盘并销毁后，
    // 默认的激活逻辑找不到可显示的窗口。退出时转到 quit()，确保保存窗口几何和播放队列。
    if (!QStandardPaths::isTestModeEnabled() && !MacAppLifecycle::installDelegate(
            [self = QPointer(this)] {
                if (self)
                    self->showMainWindow();
            },
            [self = QPointer(this)] { if (self) self->quit(); }))
        qWarning() << "[App] macOS Dock/Cmd+Q 生命周期代理安装失败";
#endif

    // 换字体：排队刷新，避免在 QML 赋值调用栈里改界面对象
    auto *style = Style::instance();
    const auto scheduleFontRefresh = [this] {
        QTimer::singleShot(0, this, &App::onGlobalFontChanged);
    };
    connect(style, &Style::globalFontChanged, this, scheduleFontRefresh);
    connect(style, &Style::fontStyleChanged, this, scheduleFontRefresh);

    // 延迟变档（「轻量程度」配套）：关窗驻留后延迟升级到更轻档位，任何一次窗口
    // 恢复显示都会取消；驻留期间设置被修改时经 Config 信号重新评估
    m_escalationTimer.setSingleShot(true);
    connect(&m_escalationTimer, &QTimer::timeout, this, &App::onEscalationTimerFired);
    if (Config *config = Config::instance()) {
        const auto rearm = [this] { armEscalationTimer(); };
        connect(config, &Config::lightweightLevelChanged, this, rearm);
        connect(config, &Config::escalationEnabledChanged, this, rearm);
        connect(config, &Config::escalationDelaySecChanged, this, rearm);
        connect(config, &Config::escalationTargetLevelChanged, this, rearm);
    }
}

App::~App()
{
    s_instance = nullptr;
}

void App::applyHelloPayload(const QCborMap &payload)
{
    if (payload.contains(QStringLiteral("trayAvailable")))
        m_remoteTrayAvailable = payload.value(QStringLiteral("trayAvailable")).toBool(true);

    applyRemoteMediaControls(payload);
}

void App::applyRemoteMediaControls(const QCborMap &payload)
{
    bool avail = m_remoteMediaAvailable;
    if (payload.contains(QStringLiteral("mediaControlsAvailable")))
        avail = payload.value(QStringLiteral("mediaControlsAvailable")).toBool(false);
    else if (payload.contains(QStringLiteral("available")))
        avail = payload.value(QStringLiteral("available")).toBool(false);

    bool enabled = m_remoteMediaEnabled;
    if (payload.contains(QStringLiteral("mediaControlsEnabled")))
        enabled = payload.value(QStringLiteral("mediaControlsEnabled")).toBool(false);
    else if (payload.contains(QStringLiteral("enabled")))
        enabled = payload.value(QStringLiteral("enabled")).toBool(false);

    QString name = m_remoteMediaName;
    if (payload.contains(QStringLiteral("mediaControlsName")))
        name = payload.value(QStringLiteral("mediaControlsName")).toString();
    else if (payload.contains(QStringLiteral("backendName")))
        name = payload.value(QStringLiteral("backendName")).toString();

    if (m_remoteMediaAvailable != avail) {
        m_remoteMediaAvailable = avail;
        emit mediaControlsAvailableChanged();
    }
    if (m_remoteMediaEnabled != enabled) {
        m_remoteMediaEnabled = enabled;
        emit mediaControlsEnabledChanged();
    }
    if (m_remoteMediaName != name) {
        m_remoteMediaName = name;
        emit mediaControlsNameChanged();
    }
}

void App::onIpcEvent(const QString &event, const QCborMap &payload)
{
    if (event == IpcEvent::AppRaise) {
        showMainWindow();
    } else if (event == IpcEvent::AppFavoritePicker) {
        // 握手、收起或建窗中收到的显式请求，在唯一主窗显示后消费一次。
        m_favoritePickerPending = true;
        showMainWindow();
    } else if (event == IpcEvent::AppToggleMainWindow) {
        toggleMainWindow();
    } else if (event == IpcEvent::AppQuit) {
        if (m_quitting)
            return;
        m_quitting = true;
        saveWindow();
        finishUi();
    } else if (event == IpcEvent::AppMediaControlsChanged) {
        applyRemoteMediaControls(payload);
    } else if (event == IpcEvent::FavoritesChanged) {
        // 宿主侧改了收藏（全局快捷键收藏等），提示本进程收藏模型重读数据库
        FavoritesModel::reloadAll();
    }
}

bool App::mediaControlsAvailable() const
{
    return m_remoteMediaAvailable;
}

bool App::mediaControlsEnabled() const
{
    return m_remoteMediaEnabled;
}

void App::setMediaControlsEnabled(bool on)
{
    if (m_remoteMediaEnabled != on) {
        m_remoteMediaEnabled = on;
        emit mediaControlsEnabledChanged();
    }
    IpcClient::instance()->notify(IpcMethod::AppSetMediaControlsEnabled, {
        {QStringLiteral("enabled"), on}
    });
}

QString App::mediaControlsName() const
{
    return m_remoteMediaName;
}

bool App::hasMainWindow() const
{
    return !m_widget.isNull();
}

QWindow *App::mainWindowHandle() const
{
    return m_widget ? m_widget->windowHandle() : nullptr;
}

QWindow::Visibility App::mainVisibility() const
{
    if (!m_widget)
        return QWindow::Hidden;
    if (!m_widget->isVisible())
        return QWindow::Hidden;
    if (m_widget->isMinimized())
        return QWindow::Minimized;
    if (m_widget->isFullScreen())
        return QWindow::FullScreen;
    return m_widget->isMaximized() ? QWindow::Maximized : QWindow::Windowed;
}

bool App::hasOtherVisibleWindows() const
{
    const QWindowList windows = QGuiApplication::topLevelWindows();
    for (QWindow *w : windows) {
        if (!w || w == mainWindowHandle() || w->type() == Qt::Popup || w->type() == Qt::ToolTip)
            continue;
        if (!w->isVisible())
            continue;
        if (w->property("isInternalAnchor").toBool())
            continue;
        return true;
    }
    return false;
}

void App::watchFloatingWindowsForAutoExit()
{
    const QWindowList windows = QGuiApplication::topLevelWindows();
    for (QWindow *w : windows) {
        if (!w || w == mainWindowHandle() || w->type() == Qt::Popup || w->type() == Qt::ToolTip
            || !w->isVisible() || w->property("isInternalAnchor").toBool())
            continue;
        if (m_watchedFloatingWindows.contains(w))
            continue;
        m_watchedFloatingWindows.insert(w);
        connect(w, &QWindow::visibleChanged, this, [this](bool visible) {
            if (!visible)
                checkAutoExitAfterFloatingClose();
        });
        connect(w, &QObject::destroyed, this, [this, obj = static_cast<QObject *>(w)] {
            m_watchedFloatingWindows.remove(obj);
            checkAutoExitAfterFloatingClose();
        });
    }
}

void App::checkAutoExitAfterFloatingClose()
{
    if (m_quitting || m_closingUi || hasMainWindow() || m_collapsing)
        return;
    // 低档驻留：主窗口已销毁、浮窗也全关，进程仍按档位常驻，不退出
    const int level = Config::instance()->lightweightLevel();
    if (level >= LightweightLevel::High && !hasOtherVisibleWindows())
        QTimer::singleShot(0, this, [this, level] {
            if (!hasMainWindow())
                exitUiToTray(level == LightweightLevel::High);
        });
}

bool App::eventFilter(QObject *watched, QEvent *event)
{
    // 直接观察拥有窗口的 QWidget。歌词渲染可能销毁先前的 QWidgetWindow。
    if (watched == m_widget && (event->type() == QEvent::Move || event->type() == QEvent::Resize)
        && mainVisibility() == QWindow::Windowed)
        m_normalGeometry = m_widget->geometry();
    if (watched == m_widget && event->type() == QEvent::Close && !m_quitting && !m_closingUi) {
        event->ignore();
        requestClose();
        return true;
    }
    return QObject::eventFilter(watched, event);
}

// QWidget 自己拥有 windowHandle()，销毁时必须交还给 QWidget。
QObject *App::takeMainWindow()
{
    auto *widget = m_widget.data();
    m_widget.clear();
    if (widget) {
        widget->removeEventFilter(this);
        widget->hide();
    }
    return widget;
}

void App::finishUi()
{
    m_escalationTimer.stop();
    if (auto *owner = takeMainWindow())
        owner->deleteLater();
#if defined(Q_OS_MACOS)
    MacAppLifecycle::setDockIconVisible(false);
#endif
    if (m_ready)
        QCoreApplication::exit(0);
    else
        QTimer::singleShot(0, this, [] { QCoreApplication::exit(0); });
#if defined(Q_OS_MACOS)
    MacAppLifecycle::wakeEventLoop();
#endif
}

void App::exitUiToTray(bool respawn)
{
    if (m_quitting || m_closingUi)
        return;
    m_closingUi = true;
    saveWindow();
    if (IpcClient::instance()->isConnected()) {
        // respawn=false：预热替补延迟自退用——daemon 不得再次拉起替补，否则
        // 「换血 → 延迟自退 → 再换血」会无限循环
        IpcClient::instance()->call(IpcMethod::AppUiClosing,
                                    {{QStringLiteral("respawn"), respawn}}, 500);
        IpcClient::instance()->disconnectFromServer();
    }

    finishUi();
}

void App::requestClose()
{
    // 全平台统一遵循「关闭主窗口后驻留托盘」开关（Config.closeToManage）：
    // 关闭开关时点窗口关闭直接退出整个应用；开启且托盘可用时按「轻量程度」驻留后台——
    //   无=仅隐藏窗口（主窗存活，重开瞬时）；低=销毁窗口进程驻留（热重建）；
    //   高=换血（UI 进程退出，daemon 依档位拉起预热替补）；极高=UI 进程退出。
    // macOS 各档统一切 Accessory 撤掉 Dock 图标与运行圆点。
    if (m_quitting || m_closingUi || m_closePending || !hasMainWindow())
        return;
    if (!Config::instance()->closeToManage() || !trayAvailable()) {
        quit();
        return;
    }
    // 退出平台 closeEvent 栈后再决定释放层级；期间若唤起则取消收起。
    m_closePending = true;
    QTimer::singleShot(0, this, [this] {
        if (!m_closePending)
            return;
        m_closePending = false;
        if (!hasMainWindow() || m_quitting || m_closingUi)
            return;
        const auto level = Config::instance()->lightweightLevel();
        if (level == LightweightLevel::None) {
            hideMainWindow();
        } else if (level == LightweightLevel::Low) {
            collapseToTray();
        } else if (hasOtherVisibleWindows()) {
            watchFloatingWindowsForAutoExit();
            collapseToTray();
        } else {
            exitUiToTray(level == LightweightLevel::High);
        }
    });
}

// 主窗口显隐切换（全局快捷键 mainWindow）：「隐」不是隐藏窗口，而是复用窗口关闭的
// 同一条路径（requestClose → 关窗销毁 / 退出 UI 进程或整个应用，遵循 closeToManage 开关）；
// 不可见、已销毁或最小化时走 showMainWindow 恢复。收起进行中（主窗已移交销毁）时
// showMainWindow 经 m_showPending 在销毁完成后接力显示。
void App::toggleMainWindow()
{
    const auto visibility = mainVisibility();
    if (visibility != QWindow::Hidden && visibility != QWindow::Minimized) {
        requestClose();
        return;
    }
    showMainWindow();
}

void App::showMainWindow()
{
    if (m_quitting || m_closingUi || m_presenting)
        return;
    m_closePending = false;
    if (!m_ready || m_collapsing) {
        m_showPending = true;
        return;
    }
    const QScopedValueRollback<bool> presenting(m_presenting, true);
    m_prewarm = false;
    m_showPending = false;
    m_escalationTimer.stop();
    const bool creating = !hasMainWindow();
    if (creating) {
        QElapsedTimer createClock;
        createClock.start();
        m_widget = new ShellWindow;
        m_widget->installEventFilter(this);
        new QShortcut(QKeySequence::Quit, m_widget, this, &App::quit);
        new QShortcut(QKeySequence::Close, m_widget, this, &App::requestClose);
        qInfo() << "[App] 主窗口创建耗时" << createClock.elapsed() << "ms";
        auto geometry = m_pendingGeometry;
        m_pendingGeometry = {};
        const auto *cfg = Config::instance();
        if (geometry.isEmpty() && cfg->rememberWindow() && cfg->winW() > 0 && cfg->winH() > 0)
            geometry = QRect(cfg->winX(), cfg->winY(), cfg->winW(), cfg->winH());
        if (!geometry.isEmpty())
            m_widget->setGeometry(geometry);
        m_normalGeometry = m_widget->geometry();
    }

#if defined(Q_OS_MACOS)
    MacAppLifecycle::setDockIconVisible(true);
#endif
    if (creating || !m_widget->isVisible()) {
        if (m_restoreVisibility == QWindow::Maximized)
            m_widget->showMaximized();
        else if (m_restoreVisibility == QWindow::FullScreen)
            m_widget->showFullScreen();
        else
            m_widget->showNormal();
    } else if (mainVisibility() == QWindow::Minimized) {
        m_widget->setWindowState(m_widget->windowState() & ~Qt::WindowMinimized);
    }
    m_widget->raise();
    if (auto *handle = mainWindowHandle()) {
        handle->requestActivate();
#if defined(Q_OS_WIN)
        WindowsForeground::activateWindow(handle);
#elif defined(Q_OS_MACOS)
        MacAppLifecycle::activateApplication();
#endif
    }
    if (m_favoritePickerPending && m_widget) {
        m_favoritePickerPending = false;
        m_widget->openCurrentFavoritePicker();
    }
}

void App::onGlobalFontChanged()
{
    Style::instance()->applyGlobalFont();
}

void App::collapseToTray()
{
    if (!hasMainWindow() || m_collapsing)
        return;

    saveWindow();
    m_restoreVisibility = mainVisibility();
    m_pendingGeometry = m_normalGeometry;

    m_collapsing = true;
    auto *window = takeMainWindow();
    connect(window, &QObject::destroyed, this, [this] {
        m_collapsing = false;
        if (m_showPending) {
            m_showPending = false;
            QTimer::singleShot(0, this, &App::showMainWindow);
            return;
        }
        // 高档和极高档等最后一个浮窗关闭后再结束 UI 进程。
        if (!m_quitting && !m_closingUi && !hasMainWindow() && !hasOtherVisibleWindows()
            && Config::instance()->lightweightLevel() >= LightweightLevel::High) {
            checkAutoExitAfterFloatingClose();
            return;
        }
#if defined(Q_OS_MACOS)
        // 主窗口已销毁且托盘常驻：撤掉 macOS Dock 图标与运行圆点（Accessory），
        // 菜单栏托盘成为唯一入口；桌面歌词/迷你播放器等浮窗不受影响。
        if (!m_quitting && !hasMainWindow() && trayAvailable())
            MacAppLifecycle::setDockIconVisible(false);
#endif
        // 收起完成：按设置武装「延迟变档」计时器（档位/目标非法时内部自行取消）
        armEscalationTimer();
    });
    window->deleteLater();

}

// 「轻量程度」四档与延迟变档

// 「无」档：仅隐藏主窗口。主窗与绘制资源原地保留，重开走 showMainWindow 的
// 可见分支（showNormal）瞬时恢复；主窗对象仍然存活，浮窗自动退出逻辑亦不会误触发。
void App::hideMainWindow()
{
    if (!hasMainWindow() || m_collapsing)
        return;

    saveWindow();
    m_restoreVisibility = mainVisibility();
    m_widget->hide();
#if defined(Q_OS_MACOS)
    // 与其余档位统一：窗口不在就撤掉 Dock 图标与运行圆点（Accessory）
    if (trayAvailable())
        MacAppLifecycle::setDockIconVisible(false);
#endif
    armEscalationTimer();
}

// 预热替补待命（--ui-prewarm）：进程已完成 IPC 握手与快照水合但不建主窗口，
// 撤掉 macOS Dock 图标进入无窗口待命；被唤起走 AppRaise → showMainWindow（建窗口
// 时切回 Regular）。若延迟变档配置有效（目标只可能是极高），到期后静默自退且
// respawn=false，daemon 不再替补，进程链到此终止。
void App::startUi(bool prewarm)
{
    m_ready = true;
    if (!prewarm || m_showPending) {
        showMainWindow();
        return;
    }
    m_prewarm = true;
#if defined(Q_OS_MACOS)
    MacAppLifecycle::setDockIconVisible(false);
#endif
    qInfo() << "[App][生命周期] 预热替补就绪（无主窗口待命）";
    armEscalationTimer();
}

// 变档目标有效性判定：变档关闭 / 目标未严格大于当前档位（设置可能在驻留期间被改）
// 时返回 -1。
int App::effectiveEscalationTarget() const
{
    const Config *config = Config::instance();
    if (!config || !config->escalationEnabled())
        return -1;
    int target = config->escalationTargetLevel();
    if (target <= config->lightweightLevel() || (m_prewarm && target <= LightweightLevel::High))
        return -1;
    return target;
}

void App::armEscalationTimer()
{
    if (effectiveEscalationTarget() < 0 || m_quitting || m_closingUi || m_collapsing) {
        m_escalationTimer.stop();
        return;
    }
    // 主窗口仍可见（含最小化）时不武装；「无」档的隐藏窗口视为已收起
    if (mainVisibility() != QWindow::Hidden) {
        m_escalationTimer.stop();
        return;
    }
    m_escalationTimer.start(qMax(1, Config::instance()->escalationDelaySec()) * 1000);
}

void App::onEscalationTimerFired()
{
    if (m_quitting || m_closingUi || m_collapsing)
        return;
    const int target = effectiveEscalationTarget();
    if (target < 0)
        return;

    qInfo() << "[App][生命周期] 延迟变档触发: 档位" << Config::instance()->lightweightLevel()
            << "->" << target;

    if (target == LightweightLevel::Low) {
        // 无 → 低：销毁主窗口、进程驻留。
        collapseToTray();
        return;
    }
    // 高 / 极高：本次目标档位决定是否拉预热替补。
    if (hasOtherVisibleWindows()) {
        // MV 窗等浮窗还开着：推迟到浮窗全部关闭后再退出
        watchFloatingWindowsForAutoExit();
        return;
    }
    exitUiToTray(target == LightweightLevel::High && !m_prewarm);
}

void App::quit()
{
    if (m_quitting || m_closingUi)
        return;
    m_quitting = true;
    QMetaObject::invokeMethod(this, [this] { finalizeQuit(); }, Qt::QueuedConnection);
}

void App::finalizeQuit()
{
    saveWindow();
    if (IpcClient::instance()->isConnected()) {
        IpcClient::instance()->call(IpcMethod::AppQuitAll, {}, 800);
        IpcClient::instance()->disconnectFromServer();
    }
    finishUi();
}

bool App::trayAvailable() const
{
    return m_remoteTrayAvailable;
}

void App::saveWindow()
{
    Config *config = Config::instance();
    if (!hasMainWindow() || !config->rememberWindow() || m_normalGeometry.width() <= 0)
        return;

    config->set_winX(m_normalGeometry.x());
    config->set_winY(m_normalGeometry.y());
    config->set_winW(m_normalGeometry.width());
    config->set_winH(m_normalGeometry.height());
}
