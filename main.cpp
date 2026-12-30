// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.
//
// Portions based on QWindowKit example code:
// Copyright (C) 2023-2024 Stdware Collections (https://www.github.com/stdware)
// Copyright (C) 2021-2023 wangwenx190 (Yuhang Zhao)
#include <QApplication>
#include <QCborMap>
#include <QColor>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QIcon>
#include <QList>
#include <QLocalSocket>
#include <QLockFile>
#include <QMetaObject>
#include <QMetaType>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVersionNumber>
#include <QtQml/qqml.h>
#include <QtQuick/QQuickWindow>
#include "cpp/LogManager.h"
#include "widgets/App.h"
#include "widgets/AppFont.h"
#include "widgets/Config.h"
#include "widgets/Style.h"
#include "widgets/AppSettings.h"
#include "desktopwidgets/DesktopWidgetsController.h"
#include "cpp/platform/WindowsAppIdentity.h"
#include "cpp/playback/Playback.h"
#include "cpp/daemon/DaemonHost.h"
#include "cpp/daemon/ProcessMode.h"
#include "cpp/ipc/IpcClient.h"
#include "cpp/ipc/IpcProtocol.h"
#include "cpp/webdav/WebDavStore.h"
#include "api/MusicApiService.h"

#if defined(Q_OS_MACOS)
#include "cpp/platform/mac/MacAppLifecycle.h"
#include <mach-o/dyld.h>
#include <vector>
#elif defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#if defined(Q_OS_UNIX)
#include <QSocketNotifier>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <csignal>
#include <cstring>

// Daemon Unix 终止信号自管道（SIGTERM/SIGINT/SIGHUP → quitAll）：处理函数里只做
// async-signal-safe 的 write，主线程经 QSocketNotifier 读到后转投 quitAll。
// 默认处置会直接终止进程，跳过 quitAll 的收尾（保存队列/停音源宿主/卸频谱
// 共享内存 wan-spec-*：macOS kern.sysv.shmmni=32 上限下，残留段攒满后
// SpectrumShm 创建会全局失败——现场复现过并需手动 ipcrm 清理）。
static int g_daemonSignalPipe[2] = {-1, -1};

static void wanDaemonSignalHandler(int signum)
{
    const char byte = static_cast<char>(signum);
    if (g_daemonSignalPipe[1] >= 0)
        ::write(g_daemonSignalPipe[1], &byte, 1);
}
#endif

extern void qml_register_types_WanMusic();

static void registerLyricTypes()
{
    qml_register_types_WanMusic();
    // 外部歌词插件的设置页按 QueMusic 1.0 契约导入宿主控件。
    // 转发到同一模块，避免重复创建 Theme、Style 等单例。
    qmlRegisterModule("QueMusic", 1, 0);
    qmlRegisterModuleImport("QueMusic", 1, "WanMusic", 1, 0);
}

// 歌词使用 Qt Quick 动画驱动和字形图集，相关环境变量必须在 QApplication 创建前设置。
static void applyQuickAnimationOptions(const QString &configPath)
{
    QString iniPath = configPath + QStringLiteral("/WanMusicProject/WanMusic.ini");
#if defined(Q_OS_MACOS)
    // macOS 上 QSettings::IniFormat 优先用 organizationDomain（com.wanmusicproject.wanmusic）建目录
    const QString macPath = configPath + QStringLiteral("/com.wanmusicproject.wanmusic/WanMusic.ini");
    if (QFileInfo::exists(macPath))
        iniPath = macPath;
#endif
    const SettingsFile file(iniPath);
    if (file.value(QStringLiteral("Options"), QStringLiteral("timerAnimator"), false).toBool())
        qputenv("QSG_NO_VSYNC", "1");
    if (!file.value(QStringLiteral("Options"), QStringLiteral("qmlAnimator"), false).toBool())
        qputenv("QSG_USE_SIMPLE_ANIMATION_DRIVER", "1");

    // Qt 6.12 回归规避：QSGRhiDistanceFieldGlyphCache/QSGAreaAllocator 在 maxTex=16384
    // (Metal 返回值) 下会把字形图集面积扩到 16384x16384，每次扩容都要新建等大的
    // CPU QByteArray 与 MTLTexture（实测渲染大量 CJK 字形时 phys_footprint 峰值可达
    // 1.2~2.2 GB、单块 Metal 纹理 260 MB）。限到 2048 后每张 R8 纹理仅 4 MB。
    // 用户显式设置的纹理上限优先。
    if (qEnvironmentVariableIsEmpty("QSG_DISTANCEFIELD_MAX_TEXTURE_SIZE"))
        qputenv("QSG_DISTANCEFIELD_MAX_TEXTURE_SIZE", "2048");
}

// daemon 和 UI均将 QSettings 与数据目录一起隔离。
static QString resolveConfigRoot()
{
    QString configPath = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    const QString dataOverride = qEnvironmentVariable("WANMUSIC_DATA_DIR");
    if (!dataOverride.isEmpty())
        configPath = dataOverride;
    return configPath;
}

static void applyCoreMetadata()
{
    QCoreApplication::setOrganizationName(QStringLiteral("WanMusicProject"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("com.wanmusicproject.wanmusic"));
    QCoreApplication::setApplicationName(QStringLiteral("WanMusic"));
    // 版本号由 CMake 注入（WANMUSIC_VERSION 宏，来源于 CMakeLists 的 project VERSION），不再手写
    QCoreApplication::setApplicationVersion(QStringLiteral(WANMUSIC_VERSION));
}

static void setupApplicationMetadata(QApplication &application)
{
    applyCoreMetadata();
    // QIcon 只识别 ":/xxx" 资源路径（"qrc:/xxx" 会加载失败）
#if defined(Q_OS_WIN)
    application.setWindowIcon(QIcon(QStringLiteral(":/WanMusic/resources/icon.ico")));
#elif defined(Q_OS_MACOS)
    // Dock 图标双轨策略（画布生成与规范依据见 packaging/make-icons.py）：
    // - macOS 26+ 的 bundle 由系统渲染 icon.icns。设置 windowIcon 会使 Qt Cocoa
    //   覆盖 NSApp 图标，导致启动时闪过通用图标且全出血图标被再次放大。
    // - macOS 15 及更早：系统不会自动裁圆角，设置 legacy 留白圆角画布兜底；
    //   26+ 的未打包开发运行则用 modern 画布，系统会裁成标准 squircle。
    const bool bundled = QCoreApplication::applicationDirPath()
                             .endsWith(QLatin1String("/Contents/MacOS"));
    const bool macOS26Plus = QSysInfo::productVersion()
                                 .section(u'.', 0, 0)
                                 .toInt() >= 26;
    if (!bundled || !macOS26Plus) {
        const QString iconPath = macOS26Plus
            ? QStringLiteral(":/WanMusic/resources/app/icon-macos-canvas-modern.png")
            : QStringLiteral(":/WanMusic/resources/app/icon-macos-canvas-legacy.png");
        application.setWindowIcon(QIcon(iconPath));
    }
#else
    application.setWindowIcon(QIcon(QStringLiteral(":/WanMusic/resources/icon.png")));
#endif
    // Wayland app_id / Flatpak / 桌面集成：必须与 .desktop 文件名、AppStream <id> 一致
    application.setDesktopFileName(QStringLiteral("io.github.WanMusicProject.WanMusic"));
}

static QString currentExecutablePath(const char *argv0)
{
#if defined(Q_OS_MACOS)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size > 0) {
        std::vector<char> buf(size, '\0');
        if (_NSGetExecutablePath(buf.data(), &size) == 0) {
            const QString raw = QFile::decodeName(buf.data());
            const QString canonical = QFileInfo(raw).canonicalFilePath();
            return canonical.isEmpty() ? raw : canonical;
        }
    }
#elif defined(Q_OS_WIN)
    wchar_t buf[32768];
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len > 0 && len < std::size(buf))
        return QString::fromWCharArray(buf, static_cast<int>(len));
#elif defined(Q_OS_LINUX)
    const QString target = QFileInfo(QStringLiteral("/proc/self/exe")).symLinkTarget();
    if (!target.isEmpty())
        return target;
#endif
    return argv0 ? QFileInfo(QString::fromLocal8Bit(argv0)).absoluteFilePath() : QString();
}

static bool probeDaemonAlive(const QString &serverName, int timeoutMs = 150)
{
    QLocalSocket probe;
    probe.connectToServer(serverName, QIODevice::ReadWrite);
    const bool ok = probe.waitForConnected(timeoutMs);
    probe.abort();
    return ok;
}

static bool sendShowMainWindowToDaemon(const QString &serverName,
                                       const QString &startupFile,
                                       int connectTimeoutMs = 150,
                                       int replyTimeoutMs = 2000)
{
    QLocalSocket socket;
    socket.connectToServer(serverName, QIODevice::ReadWrite);
    if (!socket.waitForConnected(connectTimeoutMs)) {
        socket.abort();
        return false;
    }

    QCborMap params;
    if (!startupFile.isEmpty())
        params.insert(QStringLiteral("startupFile"), startupFile);

    constexpr qint64 kReqId = 1;
    const QByteArray frame = encodeFrame(makeRequest(kReqId, IpcMethod::AppShowMainWindow, params));
    if (!frame.isEmpty()) {
        socket.write(frame);
        socket.flush();
        socket.waitForBytesWritten(500);

        QByteArray readBuf;
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < replyTimeoutMs) {
            const int remaining = static_cast<int>(replyTimeoutMs - timer.elapsed());
            if (remaining <= 0)
                break;
            if (socket.bytesAvailable() == 0 && !socket.waitForReadyRead(remaining))
                break;
            readBuf.append(socket.readAll());
            while (true) {
                QCborMap msg;
                bool protoErr = false;
                if (!tryDecodeFrame(readBuf, msg, &protoErr))
                    break;
                if (msg.value(IpcField::Type).toString() == IpcType::Response
                    && msg.value(IpcField::Id).toInteger(0) == kReqId) {
                    socket.disconnectFromServer();
                    return true;
                }
            }
        }
    }

    socket.disconnectFromServer();
    return true;
}

enum class DaemonEnsureResult {
    LaunchUi,
    ForwardedToExisting,
    Failed,
};

static DaemonEnsureResult ensureDaemonRunning(const QString &exePath,
                                              const QString &startupFile,
                                              bool forceUiMode)
{
    const QString serverName = ipcServerName();
    // spawn 追踪（WANMUSIC_SPAWN_TRACE=1）：detached daemon 曾出现"探活成功
    // 即死且零日志"，逐分支埋点定位
    const bool spawnTrace = qEnvironmentVariableIsSet("WANMUSIC_SPAWN_TRACE");
    const auto trace = [spawnTrace](const QString &line) {
        if (!spawnTrace)
            return;
        QFile f(QStringLiteral("/Users/Shared/wanmusic-spawn-trace.log"));
        if (f.open(QIODevice::Append | QIODevice::Text))
            f.write((line + QLatin1Char('\n')).toUtf8());
    };
    trace(QStringLiteral("ensure begin server=%1 exe=%2 forceUi=%3")
              .arg(serverName, exePath, QString::number(forceUiMode)));

    if (!forceUiMode) {
        if (sendShowMainWindowToDaemon(serverName, startupFile, 150, 2000))
            return DaemonEnsureResult::ForwardedToExisting;
    } else if (probeDaemonAlive(serverName, 150)) {
        trace(QStringLiteral("probe1 hit -> LaunchUi"));
        return DaemonEnsureResult::LaunchUi;
    }
    trace(QStringLiteral("probe1 miss"));

    // 使用短生命周期文件锁避免双击连点同时拉起两个 Daemon
    QString lockDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (lockDir.isEmpty() || (!QDir(lockDir).exists() && !QDir().mkpath(lockDir)))
        lockDir = QDir::tempPath();
    const QString tag = QString::fromLatin1(
        QCryptographicHash::hash(serverName.toUtf8(), QCryptographicHash::Sha256).toHex().left(12));
    QLockFile lock(lockDir + QStringLiteral("/wanmusic-daemon-launch-") + tag + QStringLiteral(".lock"));
    lock.setStaleLockTime(10000);
    lock.tryLock(3000);

    // 拿到锁后复检一次：另一个并发启动实例可能刚刚把 Daemon 拉起
    if (!forceUiMode) {
        if (sendShowMainWindowToDaemon(serverName, startupFile, 150, 2000))
            return DaemonEnsureResult::ForwardedToExisting;
    } else if (probeDaemonAlive(serverName, 150)) {
        trace(QStringLiteral("probe2 hit -> LaunchUi"));
        return DaemonEnsureResult::LaunchUi;
    }

    const bool spawnOk = !exePath.isEmpty()
        && QProcess::startDetached(exePath, {QStringLiteral("--daemon")});
    trace(QStringLiteral("startDetached ok=%1 exe=%2").arg(QString::number(spawnOk), exePath));
    if (!spawnOk) {
        qWarning() << "[Launcher] Failed to start daemon process:" << exePath;
        return DaemonEnsureResult::Failed;
    }

    QElapsedTimer waitTimer;
    waitTimer.start();
    while (waitTimer.elapsed() < 4000) {
        if (probeDaemonAlive(serverName, 50)) {
            trace(QStringLiteral("waitloop probe hit at %1ms -> LaunchUi")
                      .arg(QString::number(waitTimer.elapsed())));
            return DaemonEnsureResult::LaunchUi;
        }
        QThread::msleep(25);
    }

    qWarning() << "[Launcher] Timed out waiting for daemon IPC socket:" << serverName;
    trace(QStringLiteral("waitloop timeout -> Failed"));
    return DaemonEnsureResult::Failed;
}

#ifdef WANMUSIC_ENABLE_UI_TESTS
#include "tests/ui/Ux121.inc"
#endif

static int runDaemon(int argc, char *argv[])
{
    setProcessMode(ProcessMode::Daemon);
    if (qEnvironmentVariableIsSet("WANMUSIC_SPAWN_TRACE")) {
        QFile trace(QStringLiteral("/Users/Shared/wanmusic-spawn-trace.log"));
        if (trace.open(QIODevice::Append | QIODevice::Text))
            trace.write(QString("runDaemon-enter pid=%1\n")
                            .arg(QString::number(QCoreApplication::applicationPid()))
                            .toUtf8());
    }

#if defined(Q_OS_UNIX)
    // 先装处置再起事件循环：任何时刻被 SIGTERM/SIGINT/SIGHUP 都能转投 quitAll
    // 走完收尾（频谱 shm 段随 destroy() 的最后一次 detach 由内核回收）。
    if (::pipe(g_daemonSignalPipe) == 0) {
        struct sigaction action;
        std::memset(&action, 0, sizeof(action));
        action.sa_handler = wanDaemonSignalHandler;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_RESTART;
        for (int sig : {SIGTERM, SIGINT, SIGHUP})
            ::sigaction(sig, &action, nullptr);
    }
#endif

    WindowsAppIdentity::applyProcessIdentity();

    QApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    setupApplicationMetadata(application);

    const QString configPath = resolveConfigRoot();
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, configPath);

    // Daemon 不构造 Style 单例；在任何 QSettings/AppSettings 读盘之前注册 QList<QColor>，
    // 防止 QVariant::load 报 unknown user type 并在 sync() 时将 Style/colorList 写坏为 @Invalid()
    qRegisterMetaType<QList<QColor>>("QList<QColor>");
    AppFont::apply(AppSettings::get<int>(QStringLiteral("Style"), "globalFont", 1),
                   AppSettings::get<QString>(QStringLiteral("Style"), "fontStyle", QString()));

#if defined(Q_OS_MACOS)
    // Daemon 进程绝不显示 Dock 图标与运行圆点，仅以菜单栏托盘常驻
    MacAppLifecycle::setDockIconVisible(false);
#endif

    LogManager::create(nullptr, nullptr);

    int exitCode = 0;
    {
        DaemonHost host;
        if (!host.start())
            return 0;
#ifdef WANMUSIC_ENABLE_UI_TESTS
        installUx121ShortcutFixture(host);
#endif

#if defined(Q_OS_MACOS)
        const QPointer<DaemonHost> liveHost(&host);
        MacAppLifecycle::installDelegate(
            [liveHost] { if (liveHost) liveHost->showUi(); },
            [liveHost] {
                if (liveHost)
                    QMetaObject::invokeMethod(liveHost.data(), &DaemonHost::quitAll, Qt::QueuedConnection);
            });
#endif

#if defined(Q_OS_UNIX)
        if (g_daemonSignalPipe[0] >= 0) {
            auto *signalNotifier = new QSocketNotifier(g_daemonSignalPipe[0], QSocketNotifier::Read, &host);
            const int signalReadFd = g_daemonSignalPipe[0];
            QObject::connect(signalNotifier, &QSocketNotifier::activated, &host,
                [&host, signalNotifier, signalReadFd] {
                    // 排空信号字节后转投 quitAll（重复信号由 m_quitting 幂等兜住）
                    signalNotifier->setEnabled(false);
                    char drained[16];
                    while (::read(signalReadFd, drained, sizeof(drained)) > 0) {}
                    signalNotifier->setEnabled(true);
                    QMetaObject::invokeMethod(&host, &DaemonHost::quitAll, Qt::QueuedConnection);
                });

            // macOS 实测兜底：QApplication(Cocoa 事件循环) 下 QSocketNotifier 对
            // 信号自管道可能不触发（隔离实例 TERM 后进程仍存活）。加低频轮询
            // 双通道保证退出；读端 O_NONBLOCK 防止空读卡住事件循环。
            ::fcntl(g_daemonSignalPipe[0], F_SETFL,
                    ::fcntl(g_daemonSignalPipe[0], F_GETFL) | O_NONBLOCK);
            auto *signalPoller = new QTimer(&host);
            signalPoller->setInterval(500);
            QObject::connect(signalPoller, &QTimer::timeout, &host, [&host] {
                char drained[16];
                if (::read(g_daemonSignalPipe[0], drained, sizeof(drained)) > 0) {
                    while (::read(g_daemonSignalPipe[0], drained, sizeof(drained)) > 0) {}
                    QMetaObject::invokeMethod(&host, &DaemonHost::quitAll, Qt::QueuedConnection);
                }
            });
            signalPoller->start();
        }
#endif

        exitCode = application.exec();
    }

    AppSettings::sync();
    delete MusicApiService::instance();
    return exitCode;
}

// Qt 接收到应用退出时会先尝试逐窗关闭。主窗口关闭可能只收起到托盘，
// 所以应用级退出在这里直接交给 App，统一通知 daemon 保存并结束。
class UiApplication final : public QApplication
{
public:
    using QApplication::QApplication;

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::Quit && App::instance()) {
            App::instance()->quit();
            return true;
        }
        return QApplication::event(event);
    }
};

#ifdef WANMUSIC_ENABLE_UI_TESTS
#include "tests/ui/Life116.inc"
#endif

static int runUiClient(int argc, char *argv[], const LaunchOptions &launch)
{
    setProcessMode(ProcessMode::UiClient);
    WindowsAppIdentity::applyProcessIdentity();

#ifdef Q_OS_WIN
    // Windows 的 ConfigLocation 会拼入组织名和应用名。读动画配置前就使用
    // 与守护进程写盘时相同的路径，已有安装版仍然沿用原来的配置文件。
    applyCoreMetadata();
#endif
    const QString configPath = resolveConfigRoot();
    applyQuickAnimationOptions(configPath);

    QApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    UiApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);

    QQuickWindow::setDefaultAlphaBuffer(true);
    setupApplicationMetadata(application);

    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, configPath);

    registerLyricTypes();

    // 必须在任何 QML Text 创建之前应用：Text 只在构造时继承应用字体
    Style::instance()->applyGlobalFont();

    // 在连接 IPC 之前预创建所有 UI 单例，保证各远程代理先订阅 IpcClient::eventReceived
    LogManager::create(nullptr, nullptr);
    Config::create(nullptr, nullptr);
    MusicApiService::create(nullptr, nullptr);
    WebDavStore::create(nullptr, nullptr);
    Playback::create(nullptr, nullptr);
    auto *app = App::create(nullptr, nullptr);

    const QString serverName = ipcServerName();
    bool connected = false;
    QElapsedTimer connectClock;
    connectClock.start();
    while (!connected && connectClock.elapsed() < 3000) {
        if (IpcClient::instance()->connectToServer(serverName, 500)) {
            connected = true;
            break;
        }
        QThread::msleep(30);
    }
    if (!connected) {
        qWarning() << "[UI] Failed to connect to daemon IPC server:" << serverName;
        delete MusicApiService::instance();
        return 1;
    }

    const auto hello = IpcClient::instance()->call(
        IpcMethod::AppHello,
        {
            {QStringLiteral("version"), kProtocolVersion},
            {QStringLiteral("primary"), true},
            {QStringLiteral("prewarm"), launch.uiPrewarm},
            {QStringLiteral("startupFile"), launch.startupFile},
            {QStringLiteral("pid"), QCoreApplication::applicationPid()}
        },
        3000);
    if (!hello.ok) {
        qWarning() << "[UI] AppHello handshake failed:" << hello.error;
        delete MusicApiService::instance();
        return 1;
    }

    if (hello.payload.value(QStringLiteral("forwarded")).toBool()) {
        delete MusicApiService::instance();
        return 0;
    }
    app->applyHelloPayload(hello.payload);
    // 主窗口创建前先消费随握手送达的快照。
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    // 命令行和文件关联打开的音频交给守护进程播放。
    if (!launch.startupFile.isEmpty()) {
        const QFileInfo fi(launch.startupFile);
        const QString name = QUrl::fromPercentEncoding(fi.fileName().toUtf8());
        IpcClient::instance()->notify(IpcMethod::PlaybackPlayLocalSong, {
            {QStringLiteral("path"), launch.startupFile},
            {QStringLiteral("name"), name}
        });
    }

    app->startUi(launch.uiPrewarm && !hello.payload.value(QStringLiteral("raise")).toBool());
#ifdef WANMUSIC_ENABLE_UI_TESTS
    runLifecycleChecks(app, launch.uiPrewarm);
#endif

    // 首次运行才写注册表/快捷方式
    QTimer::singleShot(0, &application, [] { WindowsAppIdentity::ensureShellIntegration(); });

    const int exitCode = application.exec();
    // UiClient 不调用 AppSettings::sync()，避免覆盖 Daemon 独占写入的 WanMusic.ini
    qInfo() << "[UI][生命周期] 事件循环已退出 code=" << exitCode << "，进程即将结束";
    delete MusicApiService::instance();
    return exitCode;
}

int main(int argc, char *argv[])
{
    const LaunchOptions launch = parseLaunchOptions(argc, argv);

    // 记录 detached daemon 是否进入 main，以区分 exec 失败与进程启动后退出。
    if (qEnvironmentVariableIsSet("WANMUSIC_SPAWN_TRACE")) {
        QFile trace(QStringLiteral("/Users/Shared/wanmusic-spawn-trace.log"));
        if (trace.open(QIODevice::Append | QIODevice::Text))
            trace.write(QString("main-enter pid=%1 mode=daemon=%2 ui=%3 argv0=%4\n")
                            .arg(QString::number(QCoreApplication::applicationPid()),
                                 QString::number(launch.daemon), QString::number(launch.ui),
                                 argc > 0 ? QString::fromLocal8Bit(argv[0]) : QString())
                            .toUtf8());
    }

    // 隔离数据目录：设置 WANMUSIC_TEST_HOME 时全部
    // QStandardPaths 落点进各自 "test" 子目录（macOS QStandardPaths 走
    // NSHomeDirectory，不受 $HOME 影响，test 模式是官方隔离开关）。
    // 不设置时行为与正式版完全一致。
    if (qEnvironmentVariableIsSet("WANMUSIC_TEST_HOME"))
        QStandardPaths::setTestModeEnabled(true);
#ifdef WANMUSIC_ENABLE_UI_TESTS
    qInfo() << "[test-home] set =" << qEnvironmentVariableIsSet("WANMUSIC_TEST_HOME")
            << "appData =" << QStandardPaths::writableLocation(
                QStandardPaths::AppDataLocation)
            << "override =" << qEnvironmentVariable("WANMUSIC_DATA_DIR");

    if (launch.ipcSelfTest) {
        QCoreApplication app(argc, argv);
        applyCoreMetadata();
        const bool ok = runIpcSelfTest();
        qInfo().noquote() << "[ipc-self-test]" << (ok ? "PASS" : "FAIL");
        return ok ? 0 : 1;
    }

    if (launch.selfCheck) {
        setProcessMode(ProcessMode::Daemon);
        QCoreApplication app(argc, argv);
        applyCoreMetadata();

        MusicApiService *api = MusicApiService::create(nullptr, nullptr);
        const QVariantMap report = api->selfCheck();
        const bool ok = report.value(QStringLiteral("ok")).toBool();
        qInfo().noquote() << "[self-check]" << (ok ? "PASS" : "FAIL")
                          << "passed=" << report.value(QStringLiteral("passed")).toInt()
                          << "failed=" << report.value(QStringLiteral("failed")).toInt()
                          << "elapsed=" << report.value(QStringLiteral("elapsedMs")).toInt()
                          << "ms";
        const QStringList issues = report.value(QStringLiteral("issues")).toStringList();
        for (const QString &issue : issues)
            qWarning().noquote() << "[self-check]" << issue;
        delete api;
        return ok ? 0 : 1;
    }
#endif

    if (launch.daemon)
        return runDaemon(argc, argv);

    // 普通启动交由已有 daemon 唤起窗口。仅 daemon 主动启动的 UI 直接握手。
    const QString exePath = currentExecutablePath(argc > 0 ? argv[0] : nullptr);
    const auto ensured = ensureDaemonRunning(exePath, launch.startupFile,
                                             launch.ui || launch.uiPrewarm);
    if (ensured == DaemonEnsureResult::ForwardedToExisting)
        return 0;
    if (ensured == DaemonEnsureResult::Failed)
        return 1;

    return runUiClient(argc, argv, launch);
}
