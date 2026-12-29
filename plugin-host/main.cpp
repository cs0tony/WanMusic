// SPDX-License-Identifier: Apache-2.0
#include "Channel.h"
#include "Package.h"
#include "SourceRuntime.h"
#include "TypeErasure.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalSocket>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <cstdio>
#ifdef Q_OS_WIN
#include <cstdio>
#endif
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include "LinuxNetwork.h"
#include "LinuxSandbox.h"
#endif

namespace {
using namespace PluginChannel;

// The host for one source plugin: it reads the package, runs the module in
// a runtime of its own, and carries the channel's frames between Core and it.
class Host final : public QObject
{
    Q_OBJECT
public:
    bool start(const QString &directory, const QString &data, const QString &server, const QString &language,
               const QString &erased, QByteArray nonce, quint16 brokerPort)
    {
        const QString root = QDir(directory).canonicalPath();
        if (root.isEmpty() || !QDir::isAbsolutePath(data) || server.isEmpty())
            return false;
        // The plugin's data is its own to keep: made now, so the top level and
        // the storage have it, and so a sandbox may hold the rest of the disk.
        QDir().mkpath(data);
        QFile::setPermissions(data, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QString dataRoot = QDir(data).canonicalPath();
        if (dataRoot.isEmpty())
            return false;
        SourceRuntime::Options options;
        options.directory = root;
        options.dataDir = dataRoot;
        options.language = language;
        options.erasedFile = erased;
        SourceRuntime::Package package;
        QString error;
        if (!SourceRuntime::prepare(options, &package, &error))
            return false;
        this->nonce = nonce;
        packageId = package.id;
        playback = package.playback;
        // Connect only to the fresh, private transport supplied by Core, before
        // anything of the machine is given up.
        socket.setReadBufferSize(MaxFrame + 4);
        socket.connectToServer(server);
        if (!socket.waitForConnected(3000))
            return false;
        connect(&socket, &QLocalSocket::disconnected, this, &QCoreApplication::quit);
        connect(&socket, &QLocalSocket::bytesWritten, this, [this] { socket.flush(); });
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        if (brokerPort) {
            if (nonce.isEmpty())
                return false;
            QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::Socks5Proxy, "127.0.0.1", brokerPort,
                                                             "wanmusic",
                                                             QString::fromLatin1(LinuxNetwork::password(nonce))));
        }
        const auto restrictions = LinuxSandbox::enter(root, dataRoot, brokerPort);
        if (restrictions == LinuxSandbox::Result::Failed)
            return false;
#endif
        runtime = new SourceRuntime(options, package, this);
        connect(runtime, &SourceRuntime::frame, this, &Host::send);
        connect(runtime, &SourceRuntime::stirred, this, [this] { socket.flush(); });
        connect(runtime, &SourceRuntime::started, this, &Host::greet);
        connect(&socket, &QLocalSocket::readyRead, this, &Host::read);
        connect(&socket, &QLocalSocket::bytesWritten, this, [this] { socket.flush(); });
        // Core's configure comes first, before the hello: the top level reads
        // its settings through it, so it is taken before the module runs. What
        // else arrived in the meantime waits for the usual dispatch.
        const QDeadlineTimer waiting(1000);
        while (socket.state() == QLocalSocket::ConnectedState && socket.bytesAvailable() == 0
               && !waiting.hasExpired())
            socket.waitForReadyRead(int(waiting.remainingTime()));
        QList<QVariantMap> held;
        while (socket.bytesAvailable() > 0) {
            QVariantMap frame;
            if (PluginChannel::read(&socket, frame) != Read::Message)
                return false;
            if (frame.value("type").toString() == "configure")
                runtime->configure(frame);
            else
                held << frame;
        }
        // The started signal carries the hello, now or once the top level is done.
        if (!runtime->start(&error))
            return false;
        serving = true;
        for (const auto &frame : held)
            if (!dispatch(frame))
                return false;
        return true;
    }

private slots:
    // The module is up: what it does is what Core is told, and the challenge
    // proves it came from the process Core started.
    void greet(bool ok, const QString &)
    {
        if (!ok) {
            QCoreApplication::exit(2);
            return;
        }
        QVariantMap hello{{"type", "hello"},     {"protocol", ProtocolVersion}, {"nonce", nonce},
                          {"id", packageId},     {"exports", runtime->exports()},
                          {"playback", playback}};
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        hello["linuxRestricted"] = restrictions == LinuxSandbox::Result::Applied;
#endif
        send(hello);
        runtime->poke();
    }

private:
    void send(const QVariantMap &message)
    {
        // A request's answer is over: its id is free for Core's next one.
        if (message.value("type").toString() == "result")
            inFlight.remove(message.value("id").toString());
        if (!PluginChannel::write(&socket, message)) {
            closing = true;
            QCoreApplication::exit(3);
        }
    }

    void read()
    {
        while (!closing) {
            // The engine is the only judge of when a frame may come in: while
            // it starts or runs, the frame waits for the next turn of the loop.
            if (!serving || runtime->busy()) {
                if (socket.bytesAvailable() > 0)
                    QMetaObject::invokeMethod(this, &Host::read, Qt::QueuedConnection);
                return;
            }
            QVariantMap frame;
            const auto status = PluginChannel::read(&socket, frame);
            if (status == Read::Incomplete)
                return;
            if (status == Read::Invalid || !dispatch(frame)) {
                closing = true;
                QCoreApplication::exit(3);
                return;
            }
        }
    }

    bool dispatch(const QVariantMap &frame)
    {
        const auto type = frame.value("type").toString();
        if (type == "configure") {
            runtime->configure(frame);
            runtime->poke();
            return true;
        }
        if (type == "shutdown") {
            closing = true;
            for (const auto &id : inFlight)
                runtime->abort(id, "cancel", "the host is going down");
            socket.flush();
            QCoreApplication::quit();
            return true;
        }
        if (type == "urlResult" || type == "webSignInResult" || type == "redirectResult" || type == "spawnResult") {
            const auto id = frame.value("id").toString();
            if (id.isEmpty() || id.size() > 128)
                return false;
            runtime->serviceResult(frame);
            return true;
        }
        if (type == "spawnLine" || type == "spawnExit" || type == "spawnStderr") {
            runtime->serviceResult(frame);
            return true;
        }
        const auto id = frame.value("id").toString();
        if (id.isEmpty() || id.size() > 128)
            return false;
        if (type == "cancel") {
            runtime->abort(id, "cancel", "the request was cancelled");
            return true;
        }
        if (type != "request")
            return true; // a frame of another kind is no reason to end a plugin
        const auto method = frame.value("method").toString();
        if (method.isEmpty() || method.size() > 128 || inFlight.contains(id))
            return false;
        if (inFlight.size() >= MaxPending) {
            send({{"type", "result"}, {"id", id}, {"ok", false}, {"error", "engine"},
                  {"message", "too many requests in flight"}});
            return true;
        }
        inFlight.insert(id);
        runtime->request(frame);
        return true;
    }

    QLocalSocket socket;
    SourceRuntime *runtime = nullptr;
    QSet<QString> inFlight;
    QByteArray nonce;
    QString packageId, playback;
    bool serving = false; // the engine is up; frames may go in
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    LinuxSandbox::Result restrictions = LinuxSandbox::Result::Applied;
#endif
    bool closing = false;
};
} // namespace

// The one-shot turn: a TypeScript entry comes in, the JavaScript it holds goes
// out. Nothing of the plugin runs, and no channel is opened.
static int erase(const QString &in, const QString &out)
{
    QFile source(in);
    QByteArray bytes;
    if (!source.open(QIODevice::ReadOnly) || (bytes = source.read(Package::MaxSourceBytes + 1)).isEmpty()
        || bytes.size() > Package::MaxSourceBytes) {
        std::fputs("the TypeScript file can't be read, or is empty, or is over 8 MiB\n", stderr);
        return 4;
    }
    QByteArray erased;
    QString error;
    if (!TypeErasure::erase(QFileInfo(in).fileName(), bytes, &erased, &error)) {
        std::fputs(error.isEmpty() ? "the TypeScript can't be erased\n" : qPrintable(error + QLatin1Char('\n')),
                   stderr);
        return 4;
    }
    QFile target(out);
    if (!target.open(QIODevice::WriteOnly | QIODevice::Truncate) || target.write(erased) != erased.size()) {
        std::fputs("the JavaScript couldn't be written\n", stderr);
        return 4;
    }
    return 0;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCommandLineParser cli;
    cli.addHelpOption();
    cli.addOption({"plugin", "Absolute path to a verified plugin directory", "directory"});
    cli.addOption({"data", "Absolute path to the plugin's own data directory", "directory"});
    cli.addOption({"socket", "Private Core socket", "socket"});
    cli.addOption({"challenge", "Read a one-use handshake token from the parent pipe"});
    cli.addOption({"erased", "A TypeScript entry already erased, by Core", "file"});
    cli.addOption({"language", "The listener's language: en or zh-CN", "code"});
    cli.addOption({"erase", "Erase one TypeScript file and exit", "file"});
    cli.addOption({"erase-out", "Where the erased JavaScript goes", "file"});
    quint16 brokerPort = 0;
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    cli.addOption({"broker-port", "Private loopback broker supplied by Core", "port"});
#endif
#ifdef Q_OS_WIN
    // QCommandLineParser::showHelp may display a modal window without a
    // console. The host is also checked by unattended packaging jobs.
    if (app.arguments().size() == 2 && app.arguments().at(1) == "--help") {
        std::fputs(cli.helpText().toUtf8().constData(), stdout);
        return 0;
    }
#endif
    cli.process(app);
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    brokerPort = cli.value("broker-port").toUShort();
#endif
    if (cli.isSet("erase")) {
        if (!cli.isSet("erase-out")) {
            std::fputs("--erase needs --erase-out\n", stderr);
            return 4;
        }
        return erase(cli.value("erase"), cli.value("erase-out"));
    }
    const QString language = cli.value("language").isEmpty() ? QStringLiteral("en") : cli.value("language");
    static const QRegularExpression code("^[a-z]{2,3}(-[A-Za-z0-9]{2,8})*$");
    if (!code.match(language).hasMatch()) {
        std::fputs("the language is en or zh-CN\n", stderr);
        return 2;
    }
    QByteArray nonce;
    if (cli.isSet("challenge")) {
        QFile pipe;
        if (!pipe.open(stdin, QIODevice::ReadOnly) || (nonce = pipe.read(33)).size() != 32)
            return 2;
    }
    Host host;
    if (!host.start(cli.value("plugin"), cli.value("data"), cli.value("socket"), language, cli.value("erased"), nonce,
                    brokerPort))
        return 2;
    return app.exec();
}

#include "main.moc"
