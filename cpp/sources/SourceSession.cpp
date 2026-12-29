// SPDX-License-Identifier: Apache-2.0
#include "SourceSession.h"

#include "../../plugin-host/Channel.h"
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include "../../plugin-host/LinuxNetwork.h"
#endif

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHostInfo>
#include <QLibraryInfo>
#include <QLocalSocket>
#include <QNetworkProxy>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>
#include <QUuid>

#include <utility>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
using namespace PluginChannel;
constexpr int StartupMs = 8000;
// The idle stop, overridable for the session tests, which can't wait minutes.
// Read at call time: a test sets the variable once main is already running.
int idleMs()
{
    const int value = qEnvironmentVariableIntValue("WAN_SOURCES_IDLE_MS");
    return value > 0 ? value : 90'000;
}
constexpr int MaxRequestMs = MaxDurationMs;
// The host answers a past-deadline request itself; ours is a backstop.
constexpr int TimeoutGraceMs = 5000;
constexpr int MaxLogLines = 8;
constexpr qint64 MaxStderrTail = 4 * 1024;

QString uniqueId()
{
    return QUuid::createUuid().toString(QUuid::Id128);
}

QProcessEnvironment childEnvironment()
{
    // Never inherit the parent environment wholesale (API keys, proxy
    // credentials, dynamic loader injection variables, and the like).
    QProcessEnvironment env;
    env.insert("LANG", "C");
#ifdef Q_OS_MACOS
    // The sandbox can read the deployed plugins but not arbitrary qt.conf files.
    const auto qt = QDir(QLibraryInfo::path(QLibraryInfo::PluginsPath)).canonicalPath();
    if (!qt.isEmpty() && qt != "/") env.insert("QT_PLUGIN_PATH", qt);
#endif
#ifdef Q_OS_WIN
    env.insert("SystemRoot", qEnvironmentVariable("SystemRoot"));
    env.insert("PATH", QDir::toNativeSeparators(QCoreApplication::applicationDirPath())
        + ";" + env.value("SystemRoot") + "\\System32");
#endif
    return env;
}

#ifdef Q_OS_WIN
// The host blocks on the private input pipe before loading any code. Keep the
// only job handle in Core so a Core crash also terminates the plugin process.
bool constrainWindowsHost(QProcess *process)
{
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS
        | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    const HANDLE child = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE,
                                     DWORD(process->processId()));
    const bool assigned = child && SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                                           &limits, sizeof(limits))
        && AssignProcessToJobObject(job, child);
    if (child) CloseHandle(child);
    if (!assigned) {
        CloseHandle(job);
        return false;
    }
    QObject::connect(process, &QObject::destroyed, [job] { CloseHandle(job); });
    return true;
}
#endif

#ifdef Q_OS_MACOS
// macOS development guard, not a substitute for signed App Sandbox entitlements.
// Keep package paths out of the profile source. sandbox-exec handles -D as data.
// The package is read-only, its data dir is the one writable place, and the
// network opens only when the manifest asks for it — the host still enforces
// the per-host allow-list itself.
bool constrainMacHost(QString &program, QStringList &args, const SourceManifest &manifest,
                      const QString &endpoint, const QString &dataDir, const QString &pluginDir)
{
    const QString tool = QStringLiteral("/usr/bin/sandbox-exec");
    const QString host = QFileInfo(program).canonicalFilePath();
    const QString package = QDir(pluginDir).canonicalPath();
    const QString data = QDir(dataDir).canonicalPath();
    const QString socket = QFileInfo(endpoint).canonicalFilePath();
    if (!QFileInfo(tool).isExecutable() || host.isEmpty() || package.isEmpty() || package == "/"
        || data.isEmpty() || data == "/" || socket.isEmpty())
        return false;
    QString profile = QStringLiteral(R"SB(
        (version 1)
        (deny default)
        (import "system.sb")
        (allow process-exec (literal (param "HOST")))
        (allow file-read-metadata sysctl-read)
        (allow file-read* file-map-executable (literal (param "HOST"))
            (subpath (param "LIBS")) (subpath (param "PLUGINS")))
        (allow file-read* (subpath (param "PKG")))
        (allow file-write* (subpath (param "DATA")))
        (allow network-outbound (literal (param "IPC")))
    )SB");
    // The host's own linked libraries outside the Qt prefixes — a Homebrew
    // OpenSSL, say — must be loadable. Read-only, and only the usual package
    // manager prefixes, so nothing else widens.
    QProcess otool;
    otool.start(QStringLiteral("/usr/bin/otool"), {QStringLiteral("-L"), host});
    otool.waitForFinished(3000);
    const auto linked = QString::fromUtf8(otool.readAllStandardOutput())
                            .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QStringList extraDirs;
    for (const auto &line : linked) {
        // "\t/path/to/lib.dylib (compatibility version ...)": the name first.
        const auto path = line.trimmed().section(QLatin1Char(' '), 0, 0);
        if (!path.startsWith(QLatin1String("/opt/homebrew/"))
            && !path.startsWith(QLatin1String("/usr/local/")))
            continue;
        const auto dir = QFileInfo(path).absolutePath();
        if (!extraDirs.contains(dir))
            extraDirs.append(dir);
    }
    for (const auto &dir : extraDirs) {
        // The opt/ names are symlinks into Cellar; the profile wants the
        // resolved path as well.
        profile += QStringLiteral("(allow file-read* file-map-executable (subpath \"%1\"))\n")
                       .arg(dir);
        const auto canonical = QDir(dir).canonicalPath();
        if (!canonical.isEmpty() && canonical != dir)
            profile += QStringLiteral("(allow file-read* file-map-executable (subpath \"%1\"))\n")
                           .arg(canonical);
    }
    if (!manifest.permissions.network.isEmpty()) {
        profile += QStringLiteral(R"SB(
            (allow network-outbound (remote tcp "*:443") (remote tcp "*:80")
                (literal "/private/var/run/mDNSResponder"))
            ; Secure Transport asks SecurityServer for system certificate evaluation.
            (allow mach-lookup (global-name "com.apple.trustd" "com.apple.trustd.agent"
                "com.apple.SecurityServer"))
        )SB");
    }
    const auto qtPath = [&host](QLibraryInfo::LibraryPath kind) {
        const auto path = QDir(QLibraryInfo::path(kind)).canonicalPath();
        return path.isEmpty() || path == "/" ? host : path;
    };
    args = QStringList{"-D", "HOST=" + host, "-D", "IPC=" + socket, "-D", "PKG=" + package,
                       "-D", "DATA=" + data, "-D", "LIBS=" + qtPath(QLibraryInfo::LibrariesPath),
                       "-D", "PLUGINS=" + qtPath(QLibraryInfo::PluginsPath),
                       "-p", profile, host} + args;
    program = tool;
    return true;
}
#endif

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
constexpr qint64 BrokerBuffer = 64 * 1024;

// A private loopback SOCKS5 broker for one host: DNS and the address checks
// stay here, TLS stays end-to-end in the plugin. The allow-list is the
// manifest's own, wildcard patterns included, which a name list can't say.
class SourceConnection final : public QObject
{
public:
    enum Phase { Greeting, Authentication, Request, Connecting, Streaming, Draining };
    static constexpr int NameLimit = 255;

    SourceConnection(QTcpSocket *socket, const SourceManifest &manifest, const QByteArray &token,
                     QObject *parent)
        : QObject(parent), local(socket), permissions(manifest.permissions), credential(token)
    {
        local->setParent(this);
        upstream.setProxy(QNetworkProxy::NoProxy);
        timeout.setSingleShot(true);
        timeout.start(10000);
        connect(&timeout, &QTimer::timeout, this, &QObject::deleteLater);
        for (auto *peer : {local, &upstream}) {
            peer->setReadBufferSize(BrokerBuffer);
            connect(peer, &QTcpSocket::bytesWritten, this, [this] { transfer(); });
        }
        connect(local, &QTcpSocket::errorOccurred, this, &QObject::deleteLater);
        connect(local, &QTcpSocket::disconnected, this, &QObject::deleteLater);
        connect(&upstream, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
            if (error != QAbstractSocket::RemoteHostClosedError || phase != Streaming)
                deleteLater();
        });
        connect(&upstream, &QTcpSocket::disconnected, this, [this] {
            if (phase != Streaming || local->state() != QAbstractSocket::ConnectedState)
                return deleteLater();
            // A server may close as soon as it sends the final TLS record;
            // drain both bounded queues before the plugin's socket goes.
            phase = Draining;
            if (upstream.bytesAvailable() && local->write(upstream.readAll()) < 0)
                return deleteLater();
            local->disconnectFromHost();
        });
        connect(&upstream, &QTcpSocket::connected, this, [this] {
            local->write(QByteArray::fromHex("05000001000000000000"));
            phase = Streaming;
            transfer();
        });
        connect(&upstream, &QTcpSocket::readyRead, this, [this] { transfer(); });
        connect(local, &QTcpSocket::readyRead, this, [this] { read(); });
        read();
    }

private:
    void transfer()
    {
        if (phase != Streaming) return;
        for (auto *from : {local, &upstream}) {
            auto *to = from == local ? &upstream : local;
            const auto capacity = BrokerBuffer - to->bytesToWrite();
            if (from->bytesAvailable() && capacity > 0) {
                timeout.start(60000);
                if (to->write(from->read(capacity)) < 0)
                    deleteLater();
            }
        }
    }

    void read()
    {
        if (phase == Streaming) return transfer();
        if (phase == Connecting || phase == Draining) return;
        while (local->bytesAvailable() >= 2) {
            const auto packet = local->peek(2 + NameLimit + 8);
            const auto len = quint8(packet[1]);
            if (phase == Greeting) {
                if (packet.size() < 2 + len) return;
                if (packet[0] != 5 || !packet.mid(2, len).contains(char(2))) return drop();
                local->read(2 + len);
                local->write(QByteArray::fromHex("0502"));
                phase = Authentication;
            } else if (phase == Authentication) {
                if (packet.size() < 3 + len) return;
                const auto count = quint8(packet[2 + len]);
                if (packet.size() < 3 + len + count) return;
                if (packet[0] != 1 || packet.mid(2, len) != "wanmusic"
                    || packet.mid(3 + len, count) != credential) return drop();
                local->read(3 + len + count);
                local->write(QByteArray::fromHex("0100"));
                phase = Request;
            } else {
                // CONNECT with a DNS name only; never a numeric destination,
                // BIND or UDP ASSOCIATE, and only what the manifest reaches.
                if (packet.size() < 5) return;
                if (!packet.startsWith(QByteArray::fromHex("05010003"))) return drop();
                const auto count = quint8(packet[4]);
                if (packet.size() < 7 + count) return;
                const auto port = qFromBigEndian<quint16>(packet.constData() + 5 + count);
                const auto name = QString::fromLatin1(packet.mid(5, count)).toLower();
                if ((port != 443 && port != 80) || !QHostAddress(name).isNull() || count > NameLimit)
                    return drop();
                for (const auto c : name)
                    if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-' && c != '.')
                        return drop();
                if (!SourceManifest::reaches(permissions, name)) return drop();
                local->read(7 + count);
                phase = Connecting;
                QHostInfo::lookupHost(name, this, [this, port](const QHostInfo &answer) {
                    for (const auto &address : answer.addresses()) {
                        if (address.isGlobal() && !address.isPrivateUse() && !address.isMulticast()
                            && !address.isInSubnet(QHostAddress("100.64.0.0"), 10)
                            && !address.isInSubnet(QHostAddress("::ffff:0:0"), 96)) {
                            upstream.connectToHost(address, port);
                            return;
                        }
                    }
                    deleteLater();
                });
                return;
            }
        }
    }

    void drop() { deleteLater(); }

    QTcpSocket *local;
    QTcpSocket upstream;
    SourcePermissions permissions;
    QByteArray credential;
    QTimer timeout;
    Phase phase = Greeting;
};
#endif
} // namespace

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
class SourceBroker final : public QObject
{
public:
    quint16 listen(const SourceManifest &manifest, const QByteArray &nonce)
    {
        server.setProxy(QNetworkProxy::NoProxy);
        if (!server.listen(QHostAddress::LocalHost, 0)) return 0;
        const QByteArray token = LinuxNetwork::password(nonce);
        connect(&server, &QTcpServer::newConnection, this, [this, manifest, token] {
            while (auto *socket = server.nextPendingConnection()) {
                if (count >= 16) {
                    socket->abort();
                    socket->deleteLater();
                    continue;
                }
                ++count;
                auto *connection = new SourceConnection(socket, manifest, token, this);
                connect(connection, &QObject::destroyed, this, [this] { --count; });
            }
        });
        return server.serverPort();
    }

private:
    QTcpServer server;
    int count = 0;
};
#endif

SourceSession::SourceSession(SourceStore *store, const QString &id, const QString &hostProgram,
                             const QString &language, QObject *parent)
    : QObject(parent), m_store(store), m_id(id), m_hostProgram(hostProgram), m_language(language)
{
    SourceManifest::load(store->pluginDir(id), &m_manifest, nullptr,
                         language == QStringLiteral("en") ? QStringList() : QStringList{language});
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    m_server.setMaxPendingConnections(1);
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (auto *connection = m_server.nextPendingConnection()) {
            if (m_socket || !m_child) {
                connection->abort();
                connection->deleteLater();
                continue;
            }
            m_socket = connection;
            m_socket->setReadBufferSize(MaxFrame + 4);
            connect(m_socket, &QLocalSocket::disconnected, this, [this] { fail(); });
            connect(m_socket, &QLocalSocket::readyRead, this, [this] { drain(); });
            // The host's first meal, before its hello: the top level reads its
            // settings through it, so it must be in before the module runs.
            PluginChannel::write(m_socket, configureFrame());
            m_socket->flush();
            drain();
        }
    });
    m_startup.setSingleShot(true);
    connect(&m_startup, &QTimer::timeout, this, [this] { fail(); });
    m_idle.setSingleShot(true);
    connect(&m_idle, &QTimer::timeout, this, [this] {
        if (qEnvironmentVariableIsSet("WAN_TRACE"))
            qWarning() << "[source]" << m_id << "idle tick, pending" << m_pending.size();
        if (m_pending.isEmpty() && m_webWaits.isEmpty() && m_redirectWaits.isEmpty())
            stopInternal(false, true);
        else
            bumpIdle();
    });
}

SourceSession::~SourceSession()
{
    stopInternal(false, false);
}

void SourceSession::wake()
{
    if (m_state == State::Idle)
        launch();
}

void SourceSession::launch()
{
    if (m_state != State::Idle)
        return;
    if (m_failureWindow.hasExpired()) {
        m_failureWindow.setRemainingTime(60'000);
        m_failures = 0;
    }
    if (m_failures >= 3) {
        m_state = State::Paused;
        emit pausedChanged();
        return;
    }
    const QString dir = m_store->pluginDir(m_id);
    const QString data = m_store->dataDir(m_id);
    // The data dir is the one place the sandbox lets the host write; it is
    // made here, where the whole disk is still ours.
    if (!QFileInfo(m_hostProgram).isExecutable() || !QFileInfo(dir + QStringLiteral("/plugin.json")).isFile()
        || !QDir().mkpath(data)
        || !m_server.listen(QStringLiteral("wan-") + uniqueId())) {
        fail();
        return;
    }
    QString program = m_hostProgram;
    QStringList args{"--plugin", dir, "--data", data,
                     "--socket", m_server.fullServerName(), "--language", m_language, "--challenge"};
#ifdef Q_OS_MACOS
    if (!constrainMacHost(program, args, m_manifest, m_server.fullServerName(), data, dir)) {
        fail();
        return;
    }
#endif

    m_child = new QProcess(this);
#if defined(Q_OS_UNIX) && QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    using Flag = QProcess::UnixProcessFlag;
    m_child->setUnixProcessParameters(Flag::CloseFileDescriptors | Flag::ResetIds
                                      | Flag::DisableCoreDumps);
#endif
    m_child->setProcessEnvironment(childEnvironment());
    m_child->setWorkingDirectory(QCoreApplication::applicationDirPath());
    m_child->setProcessChannelMode(QProcess::ForwardedChannels);
    connect(m_child, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) { fail(); });
    connect(m_child, &QProcess::finished, this, [this] { fail(); });
    quint32 words[8];
    QRandomGenerator::system()->fillRange(words);
    m_nonce = QByteArray(reinterpret_cast<const char *>(words), sizeof(words)).toHex().left(32);
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (!m_manifest.permissions.network.isEmpty()) {
        auto broker = std::make_unique<SourceBroker>();
        const auto port = broker->listen(m_manifest, m_nonce);
        if (!port) {
            fail();
            return;
        }
        m_broker = std::move(broker);
        args << "--broker-port" << QString::number(port);
    }
#endif
    connect(m_child, &QProcess::started, this, [this] {
#ifdef Q_OS_WIN
        if (!constrainWindowsHost(m_child)) {
            fail();
            return;
        }
#endif
        m_child->write(m_nonce);
        m_child->closeWriteChannel();
    });
    m_state = State::Starting;
    m_startup.start(StartupMs);
    if (qEnvironmentVariableIsSet("WAN_TRACE"))
        qWarning() << "[source]" << m_id << "launch:" << program << args.join(QLatin1Char(' '));
    m_child->start(program, args);
}

void SourceSession::send(const QVariantMap &frame)
{
    if (qEnvironmentVariableIsSet("WAN_TRACE"))
        qWarning() << "[source]" << m_id << "send:" << frame.value("type") << frame;
    if (!PluginChannel::write(m_socket, frame))
        fail();
}

void SourceSession::drain()
{
    while (m_socket && m_state == State::Running) {
        QVariantMap message;
        const auto status = PluginChannel::read(m_socket, message);
        if (status == Read::Incomplete)
            return;
        if (status == Read::Invalid) {
            fail();
            return;
        }
        onFrame(message);
    }
    // The one frame before the hello is the hello itself.
    if (m_socket && m_state == State::Starting) {
        QVariantMap message;
        if (PluginChannel::read(m_socket, message) == Read::Invalid)
            return fail();
        if (!message.isEmpty())
            onFrame(message);
    }
}

void SourceSession::onFrame(const QVariantMap &frame)
{
    const auto type = frame.value("type").toString();
    if (qEnvironmentVariableIsSet("WAN_TRACE")) {
        // The QR and sign-in result can carry credentials.
        if (type == "signInPrompt" || type == "result" || type == "webSignIn")
            qWarning() << "[source]" << m_id << "frame:" << type;
        else
            qWarning() << "[source]" << m_id << "frame:" << type << frame;
    }
    if (type == "hello") {
        if (m_state != State::Starting || m_nonce.isEmpty()
            || frame.value("protocol").toInt() != ProtocolVersion
            || frame.value("nonce").toByteArray() != m_nonce
            || frame.value("id").toString() != m_id) {
            fail();
            return;
        }
        greet(frame);
        return;
    }
    if (m_state != State::Running) {
        // Before the hello, only the hello may come.
        fail();
        return;
    }
    if (type == "result") {
        const auto wire = frame.value("id").toString();
        if (!m_pending.contains(wire))
            return;
        if (frame.value("ok").toBool())
            answer(wire, QString(), QString(), frame.value("value"));
        else
            // A plugin's own error without a code is one of the host's words:
            // a failure that isn't one of the named kinds is "engine".
            answer(wire, frame.value("error").toString().isEmpty()
                ? QStringLiteral("engine") : frame.value("error").toString(),
                frame.value("message").toString(), {});
        return;
    }
    if (type == "log") {
        static QDeadlineTimer window;
        static int count = 0;
        if (window.hasExpired()) {
            window.setRemainingTime(60'000);
            count = 0;
        }
        if (count < MaxLogLines) {
            ++count;
            emit logLine(frame.value("level").toInt(), m_id);
        }
        return;
    }
    if (type == "signInPrompt") {
        auto prompt = frame.value("prompt").toMap();
        const QString wire = frame.value("requestId").toString();
        if (!wire.isEmpty()) {
            if (!m_signIns.contains(wire))
                return; // already cancelled, even if a retry is now running
            prompt.insert("call", m_signIns.value(wire));
        }
        emit signInPrompt(prompt);
        return;
    }
    if (dispatchService(frame))
        return;
    if (type == "spawnLine" || type == "spawnExit" || type == "spawnStderr")
        return;   // these go the other way only; a stray one is no reason to end the plugin
    // A frame of another kind is no reason to end the plugin; the protocol grows.
}

void SourceSession::greet(const QVariantMap &hello)
{
    m_nonce.clear();
    m_server.close();
    m_startup.stop();
    m_exports = hello.value("exports").toStringList();
    m_exportsKnown = true;
    m_playback = hello.value("playback").toString();
    m_state = State::Running;
    emit runningChanged();
    flushPending();
    bumpIdle();
    refreshAccount();
}

void SourceSession::flushPending()
{
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        const int timeout = it.value().frame.value("timeoutMs").toInt() + TimeoutGraceMs;
        it.value().timer->start(timeout);
        send(it.value().frame);
    }
}

QVariantMap SourceSession::configureFrame() const
{
    return {{"type", "configure"}, {"settings", m_store->settings(m_id)},
            {"language", m_language}, {"granted", m_store->granted(m_id)}};
}

void SourceSession::request(const QString &method, const QVariant &args, int timeoutMs, Done done,
                            const QString &signInCall)
{
    if (method.isEmpty() || method.size() > 128 || m_pending.size() >= MaxPending) {
        if (done)
            done(QStringLiteral("engine"), QStringLiteral("too many requests in flight"), {});
        return;
    }
    if (m_state == State::Paused) {
        if (done)
            done(QStringLiteral("engine"), QStringLiteral("the source is paused after failures"), {});
        return;
    }
    const auto wire = uniqueId();
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    const int timeout = qBound(1000, timeoutMs > 0 ? timeoutMs : DefaultDurationMs, MaxRequestMs);
    connect(timer, &QTimer::timeout, this, [this, wire] {
        // The host should have ended it; if its word never came, the answer is ours.
        if (m_pending.contains(wire))
            answer(wire, QStringLiteral("timeout"), QStringLiteral("the request took too long"), {});
    });
    QVariantMap frame{{"type", "request"}, {"id", wire}, {"method", method}, {"timeoutMs", timeout}};
    if (args.isValid())
        frame.insert(QStringLiteral("args"), args);
    if (method == QLatin1String("signIn"))
        m_signIns.insert(wire, signInCall);
    m_pending.insert(wire, {std::move(done), timer, frame});
    bumpIdle();
    if (m_state == State::Running) {
        timer->start(timeout + TimeoutGraceMs);
        send(frame);
    } else {
        // It goes out with the others once the hello has come.
        timer->start(timeout + TimeoutGraceMs + StartupMs);
        wake();
    }
}

void SourceSession::signIn(Done done, const QString &call)
{
    request(QStringLiteral("signIn"), {}, MaxDurationMs,
            [this, done](const QString &code, const QString &message, const QVariant &value) {
        if (done)
            done(code, message, value);
        if (code.isEmpty())
            refreshAccount();
    }, call);
}

// Settle locally as well as sending cancel: a result already in transit must
// not refresh the account or complete a later attempt.
bool SourceSession::abortSignIn(const QString &call)
{
    bool aborted = false;
    if (call.isEmpty()) return false;
    const auto wires = m_signIns.keys(call);
    for (const auto &wire : wires) {
        if (!m_signIns.remove(wire))
            continue;
        if (m_state == State::Running)
            send({{"type", "cancel"}, {"id", wire}});
        if (m_pending.contains(wire))
            answer(wire, QStringLiteral("cancel"), QStringLiteral("the sign-in was aborted"), {});
        aborted = true;
    }
    return aborted;
}

void SourceSession::signOut(Done done)
{
    request(QStringLiteral("signOut"), {}, DefaultDurationMs,
            [this, done](const QString &code, const QString &message, const QVariant &value) {
        if (code.isEmpty()) {
            m_loggedIn = false;
            m_nickname.clear();
            m_avatar.clear();
            emit accountChanged();
        }
        if (done)
            done(code, message, value);
    });
}

void SourceSession::refreshAccount()
{
    if (m_state != State::Running)
        return;
    request(QStringLiteral("account"), {}, DefaultDurationMs,
            [this](const QString &code, const QString &message, const QVariant &value) {
        Q_UNUSED(code);
        Q_UNUSED(message);
        const auto account = value.toMap();
        // Nothing (null) is nobody; an error leaves the state as it stands.
        const bool present = !account.isEmpty();
        const auto name = account.value(QStringLiteral("name")).toString();
        const auto avatar = account.value(QStringLiteral("imageUrl")).toString();
        if (m_loggedIn != present || m_nickname != name || m_avatar != avatar) {
            m_loggedIn = present;
            m_nickname = name;
            m_avatar = avatar;
            emit accountChanged();
        }
    });
}

void SourceSession::setSetting(const QString &key, const QString &value)
{
    if (!m_store->setSetting(m_id, key, value))
        return;
    if (m_state == State::Running)
        send(configureFrame());
}

bool SourceSession::setGranted(bool on)
{
    const bool had = m_store->granted(m_id);
    if (had == on)
        return true;
    if (!m_store->setGranted(m_id, on))
        return false;
    // The host's fetch allow-hosts are fixed at its start: it starts over.
    stopInternal(false, true);
    wake();
    return true;
}

void SourceSession::setLanguage(const QString &language)
{
    if (qEnvironmentVariableIsSet("WAN_TRACE"))
        qWarning() << "[source]" << m_id << "setLanguage" << m_language << "->" << language;
    if (m_language == language || language.isEmpty())
        return;
    m_language = language;
    SourceManifest::load(m_store->pluginDir(m_id), &m_manifest, nullptr,
                         language == QStringLiteral("en") ? QStringList() : QStringList{language});
    if (m_state == State::Running)
        send(configureFrame());
}

bool SourceSession::resolveWebSignIn(const QString &requestId, const QString &cookie,
                                     const QString &error)
{
    const auto wait = m_webWaits.take(requestId);
    if (!wait.timer)
        return false;
    wait.timer->stop();
    wait.timer->deleteLater();
    if (!cookie.isEmpty())
        m_cookies.insert(m_webSignInUrls.take(requestId), cookie);
    else
        m_webSignInUrls.remove(requestId);
    send(cookie.isEmpty()
        ? QVariantMap{{"type", "webSignInResult"}, {"id", requestId}, {"error", error}}
        : QVariantMap{{"type", "webSignInResult"}, {"id", requestId}, {"cookie", cookie}});
    bumpIdle();
    return true;
}

void SourceSession::stop()
{
    stopInternal(false, true);
}

void SourceSession::fail()
{
    ++m_failures;
    if (qEnvironmentVariableIsSet("WAN_TRACE"))
        qWarning() << "[source]" << m_id << "fail #" << m_failures << "state" << int(m_state);
    if (m_failureWindow.hasExpired()) {
        m_failureWindow.setRemainingTime(60'000);
        m_failures = 1;
    }
    const bool wasRunningOrStarting = m_state == State::Running || m_state == State::Starting;
    stopInternal(true, true);
    if (m_failures >= 3 && wasRunningOrStarting) {
        m_state = State::Paused;
        emit pausedChanged();
        emit logLine(2, m_id);
    }
}

void SourceSession::stopInternal(bool fault, bool answerPending)
{
    m_startup.stop();
    m_idle.stop();
    m_server.close();
    m_nonce.clear();
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    m_broker.reset();
#endif
    const bool wasRunning = m_state == State::Running;
    const bool wasStarting = m_state == State::Starting;
    m_state = State::Idle;
    for (auto it = m_webWaits.begin(); it != m_webWaits.end();) {
        it.value().timer->stop();
        it.value().timer->deleteLater();
        it = m_webWaits.erase(it);
    }
    for (auto it = m_redirectWaits.begin(); it != m_redirectWaits.end();) {
        it.value().timer->stop();
        it.value().server->deleteLater();
        it = m_redirectWaits.erase(it);
    }
    if (auto *conn = m_socket.data()) {
        m_socket = nullptr;
        conn->disconnect(this);
        if (!fault && wasRunning) {
            PluginChannel::write(conn, {{"type", "shutdown"}});
            conn->flush();
        }
        conn->disconnectFromServer();
        conn->deleteLater();
    }
    if (auto *process = std::exchange(m_child, nullptr)) {
        process->disconnect(this);
        if (process->state() == QProcess::NotRunning) {
            process->deleteLater();
        } else {
            connect(process, &QProcess::finished, process, &QObject::deleteLater);
            if (fault || wasStarting)
                process->kill();
            QTimer::singleShot(500, process, &QProcess::kill);
        }
    }
    // A spawn still in Starting belongs to this host too. Retire the entire
    // generation before stopping processes so none of their late signals can
    // write a reply to a new host connection.
    ++m_spawnGeneration;
    const auto startingSpawns = std::exchange(m_startingSpawns, {});
    const auto spawned = std::exchange(m_spawned, {});
    const auto retire = [this](QProcess *process) {
        process->disconnect(this);
        process->setParent(nullptr); // may finish after this session is destroyed
        connect(process, &QProcess::started, process, [process] { process->kill(); });
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError) {
            if (process->state() == QProcess::NotRunning)
                process->deleteLater();
        });
        if (process->state() == QProcess::Running)
            process->kill();
        else if (process->state() == QProcess::NotRunning)
            process->deleteLater();
    };
    for (auto *process : startingSpawns)
        retire(process);
    for (const auto &entry : spawned)
        retire(entry.process);
    if (!answerPending)
        return;
    m_signIns.clear();
    const auto pending = std::exchange(m_pending, {});
    for (auto it = pending.begin(); it != pending.end(); ++it) {
        it.value().timer->stop();
        it.value().timer->deleteLater();
        if (it.value().done)
            it.value().done(fault ? QStringLiteral("engine") : QStringLiteral("cancel"),
                            fault ? QStringLiteral("the source stopped responding")
                                  : QStringLiteral("the source was stopped"),
                            {});
    }
    if (wasRunning || wasStarting)
        emit runningChanged();
}

void SourceSession::answer(const QString &wire, const QString &code, const QString &message,
                           const QVariant &value)
{
    const auto pending = m_pending.take(wire);
    m_signIns.remove(wire);
    if (pending.timer) {
        pending.timer->stop();
        pending.timer->deleteLater();
    }
    bumpIdle();
    if (pending.done)
        pending.done(code, message, value);
}

void SourceSession::bumpIdle()
{
    if (m_state != State::Running) {
        m_idle.stop();
        return;
    }
    if (m_pending.isEmpty() && m_webWaits.isEmpty() && m_redirectWaits.isEmpty())
        m_idle.start(idleMs());
    else
        m_idle.stop();
}

bool SourceSession::dispatchService(const QVariantMap &frame)
{
    const auto type = frame.value("type").toString();
    if (qEnvironmentVariableIsSet("WAN_TRACE"))
        qWarning() << "[source]" << m_id << "dispatch:" << type << "running" << (m_state == State::Running);
    const bool service = type == "openURL" || type == "webSignIn" || type == "waitForRedirect";
    if (service) {
        const auto requestId = frame.value("id").toString();
        if (requestId.isEmpty() || requestId.size() > 128) {
            fail();
            return true;
        }
        if (type == "openURL")
            serviceOpenUrl(requestId, frame);
        else if (type == "webSignIn")
            serviceWebSignIn(requestId, frame);
        else
            serviceWaitForRedirect(requestId, frame);
        return true;
    }
    if (type == "spawn") {
        const auto requestId = frame.value("id").toString();
        if (requestId.isEmpty() || requestId.size() > 128) {
            fail();
            return true;
        }
        serviceSpawn(requestId, frame);
        return true;
    }
    if (type == "spawnWrite" || type == "spawnClose" || type == "spawnKill") {
        const auto spawned = m_spawned.constFind(int(frame.value("pid").toInt()));
        if (spawned == m_spawned.cend())
            return true;
        auto *process = spawned.value().process;
        if (type == "spawnWrite")
            process->write(frame.value("text").toByteArray());
        else if (type == "spawnClose")
            process->closeWriteChannel();
        else
            process->kill();
        return true;
    }
    return false;
}

void SourceSession::serviceOpenUrl(const QString &requestId, const QVariantMap &frame)
{
    const auto url = QUrl(frame.value("url").toString(), QUrl::StrictMode);
    bool ok = (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http"))
        && url.isValid() && !url.host().isEmpty();
    if (ok)
        ok = QDesktopServices::openUrl(url);
    send(ok ? QVariantMap{{"type", "urlResult"}, {"id", requestId}, {"ok", true}}
            : QVariantMap{{"type", "urlResult"}, {"id", requestId}, {"ok", false},
                          {"message", QStringLiteral("the page couldn't be opened")}});
}

void SourceSession::serviceWebSignIn(const QString &requestId, const QVariantMap &frame)
{
    if (!m_webSignInSink) {
        // No browser of this build's own, and the UI hasn't taken the ask over.
        send({{"type", "webSignInResult"}, {"id", requestId},
              {"error", QStringLiteral("web sign-in is not available in this build")}});
        return;
    }
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [this, requestId] {
        resolveWebSignIn(requestId, QString(), QStringLiteral("the sign-in page was not confirmed"));
    });
    m_webWaits.insert(requestId, {timer});
    m_webSignInUrls.insert(requestId, frame.value("url").toString());
    // The wait never passes the longest request, whatever the plugin said.
    qint64 wait = frame.value("timeout").toLongLong();
    if (wait <= 0)
        wait = MaxDurationMs;
    timer->start(qMin(wait, qint64(MaxDurationMs)));
    QVariantMap ask{{"source", m_id}, {"requestId", requestId},
                    {"url", frame.value("url").toString()},
                    {"cookies", m_cookies.value(frame.value("cookiesOf").toString())},
                    {"until", frame.value("until")},
                    {"userAgent", frame.value("userAgent").toString()}};
    m_idle.stop();
    m_webSignInSink(ask);
}

void SourceSession::serviceWaitForRedirect(const QString &requestId, const QVariantMap &frame)
{
    auto *server = new QTcpServer(this);
    server->setProxy(QNetworkProxy::NoProxy);
    const int want = int(frame.value("port").toInt());
    if (!(want > 0 ? server->listen(QHostAddress::LocalHost, quint16(want))
                   : server->listen(QHostAddress::LocalHost))) {
        server->deleteLater();
        send({{"type", "redirectResult"}, {"id", requestId},
              {"error", QStringLiteral("the redirect port couldn't be listened on")}});
        return;
    }
    const QString path = frame.value("path").toString();
    const QString page = frame.value("page").toString();
    connect(server, &QTcpServer::newConnection, this,
            [this, requestId, server, path, page] { serveRedirect(requestId, server, path, page); });
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [this, requestId] {
        endRedirect(requestId, {}, QStringLiteral("no redirect came in time"));
    });
    qint64 wait = frame.value("timeout").toLongLong();
    if (wait <= 0)
        wait = MaxDurationMs;
    m_redirectWaits.insert(requestId, {timer, server});
    timer->start(qMin(wait, qint64(MaxDurationMs)));
    m_idle.stop();
}

// One redirect landing: the page goes out, and the first match's query ends
// the wait. Other landings get the page too, but the answer is taken.
void SourceSession::serveRedirect(const QString &requestId, QTcpServer *server, const QString &path,
                                  const QString &page)
{
    while (auto *peer = server->nextPendingConnection()) {
        connect(peer, &QTcpSocket::readyRead, this, [this, requestId, server, path, page, peer] {
            if (!peer->canReadLine())
                return;
            const auto request = peer->readLine().trimmed();
            const auto parts = request.split(' ');
            if (parts.size() < 2)
                return;
            const auto target = QUrl(parts.at(1));
            const bool matched = path.isEmpty() || target.path() == path;
            const QByteArray body = (matched ? page : QStringLiteral("not found")).toUtf8();
            peer->write(matched ? "HTTP/1.0 200 OK\r\n" : "HTTP/1.0 404 Not Found\r\n");
            peer->write("Content-Type: text/plain; charset=utf-8\r\nConnection: close\r\nContent-Length: "
                        + QByteArray::number(body.size()) + "\r\n\r\n");
            peer->write(body);
            peer->flush();
            peer->disconnectFromHost();
            if (!matched || !m_redirectWaits.contains(requestId))
                return;
            QVariantMap query;
            const auto items = QUrlQuery(target).queryItems(QUrl::FullyDecoded);
            for (const auto &item : items)
                if (!query.contains(item.first))
                    query.insert(item.first, item.second);
            endRedirect(requestId, query, QString());
            server->close();
        });
    }
}

void SourceSession::endRedirect(const QString &requestId, const QVariant &query, const QString &error)
{
    const auto wait = m_redirectWaits.take(requestId);
    if (!wait.timer)
        return;
    wait.timer->stop();
    wait.timer->deleteLater();
    wait.server->close();
    wait.server->deleteLater();
    send(error.isEmpty()
        ? QVariantMap{{"type", "redirectResult"}, {"id", requestId}, {"query", query}}
        : QVariantMap{{"type", "redirectResult"}, {"id", requestId}, {"error", error}});
    bumpIdle();
}

void SourceSession::serviceSpawn(const QString &requestId, const QVariantMap &frame)
{
    auto *process = new QProcess(this);
    process->setObjectName(QStringLiteral("sourceHelperProcess"));
    const quint64 generation = m_spawnGeneration;
    const auto processId = std::make_shared<int>(0);
    m_startingSpawns.insert(process);
    process->setProcessChannelMode(QProcess::SeparateChannels);
    // The plugin folder is the program's working directory.
    process->setWorkingDirectory(m_store->pluginDir(m_id));
    process->setProgram(frame.value("command").toString());
    process->setArguments(frame.value("args").toStringList());
    connect(process, &QProcess::started, this, [this, requestId, process, processId, generation] {
        if (generation != m_spawnGeneration || !m_startingSpawns.remove(process)) {
            process->kill();
            return;
        }
        const auto pid = int(process->processId());
        *processId = pid;
        m_spawned.insert(pid, {process});
        send({{"type", "spawnResult"}, {"id", requestId}, {"ok", true}, {"pid", pid}});
    });
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process, processId, generation] {
        const int pid = *processId;
        if (generation != m_spawnGeneration || m_spawned.value(pid).process != process)
            return;
        while (process->canReadLine())
            send({{"type", "spawnLine"}, {"pid", pid},
                  {"line", QString::fromUtf8(process->readLine().trimmed())}});
    });
    connect(process, &QProcess::finished, this, [this, requestId, process, processId, generation]
                                                    (int code, QProcess::ExitStatus status) {
        if (generation != m_spawnGeneration)
            return;
        if (m_startingSpawns.remove(process)) {
            send({{"type", "spawnResult"}, {"id", requestId}, {"ok", false},
                  {"message", QStringLiteral("the program couldn't be started")}});
            process->deleteLater();
            return;
        }
        const int pid = *processId;
        if (m_spawned.value(pid).process != process) {
            process->deleteLater();
            return;
        }
        // What came out since the last readyRead, as the protocol has it.
        for (const auto &line : process->readAllStandardOutput().split('\n'))
            if (!line.trimmed().isEmpty())
                send({{"type", "spawnLine"}, {"pid", pid},
                      {"line", QString::fromUtf8(line.trimmed())}});
        send({{"type", "spawnStderr"}, {"pid", pid},
              {"tail", process->readAllStandardError().right(MaxStderrTail)}});
        send({{"type", "spawnLine"}, {"pid", pid}, {"line", QVariant()}});   // null: no more
        // Ended by a signal is no code of its own, as Go reports it.
        send({{"type", "spawnExit"}, {"pid", pid},
              {"code", status == QProcess::CrashExit ? -1 : code}});
        m_spawned.remove(pid);
        process->deleteLater();
    });
    connect(process, &QProcess::errorOccurred, this,
            [this, requestId, process, generation](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || generation != m_spawnGeneration
            || !m_startingSpawns.remove(process))
            return;
        send({{"type", "spawnResult"}, {"id", requestId}, {"ok", false},
              {"message", QStringLiteral("the program couldn't be started")}});
        process->deleteLater();
    });
    process->start();
}
