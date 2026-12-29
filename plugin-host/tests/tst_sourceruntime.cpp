// SPDX-License-Identifier: Apache-2.0
#include "Channel.h"
#include "SourceRuntime.h"
#include "TypeErasure.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>
#include <QtTest>
#include <algorithm>
#include <functional>

namespace {
constexpr int HelloMs = 40000; // a TypeScript entry is erased first, which takes a moment

QByteArray frameBytes(const QVariantMap &message)
{
    const auto data = QCborValue::fromVariant(message).toCbor();
    QByteArray bytes(4, '\0');
    qToBigEndian(quint32(data.size()), bytes.data());
    return bytes + data;
}

bool save(const QString &path, const QByteArray &data)
{
    QFile out(path);
    const bool ok = out.open(QIODevice::WriteOnly | QIODevice::Truncate) && out.write(data) == data.size();
    out.close();
    return ok;
}

// Core's first frame, before the hello: what the listener set and speaks, and
// whether they let the plugin start programs.
QVariantMap configure(const QVariantMap &settings = {}, const QString &language = {}, bool granted = false)
{
    return {{"type", "configure"}, {"settings", settings}, {"language", language}, {"granted", granted}};
}

// A value of the CBOR null kind: JSON null, as the protocol carries it.
bool isNull(const QVariant &value)
{
    return !value.isValid() || value.isNull() || value == QVariant::fromValue(nullptr);
}

// A local catalog for the handshake, localization and end-to-end tests.
constexpr char demoJson[] = R"JSON({
  "id": "demo", "name": "Demo", "version": "1.0.0", "main": "index.js", "playback": "stream", "permissions": {}
})JSON";

constexpr char demoLocale[] = R"JSON({
  "Welcome": "欢迎",
  "Picked for you": "为你挑选"
})JSON";

constexpr char demoIndex[] = R"JS(
const artist = { id: "a1", name: "Harbor Trio" };
const album = { id: "r1", name: "Low Tide", artists: [artist], released: "2026-01-01" };
const tracks = [1, 2, 3].map(n => ({
  id: "t" + n, name: "Song " + n, artists: [artist], album, duration: 12000
}));
const favourites = { id: "p1", name: "Favourites", mine: true, trackCount: tracks.length };

export function signIn() {
  const listener = { id: "me", name: "Guest" };
  host.storage.set("account", listener);
  return listener;
}

export function setSetting({ key }) {
  console.log("Changed setting", key);
}

export function home() {
  const title = host.setting("greeting") || host.t("Welcome");
  return { title, sections: [{ title: host.t("Picked for you"), tracks }] };
}

export function search({ query = "", kind = "tracks", offset = 0 }) {
  const matches = [];
  if (offset <= 0) {
    const term = query.toLowerCase();
    for (const track of tracks) {
      if (track.name.toLowerCase().includes(term)) matches.push(track);
    }
  }
  return { [kind]: matches, more: false };
}

export function playlists() {
  return [favourites];
}

function unavailable(id) {
  const error = new Error("Unknown catalog ID " + id);
  error.code = "unavailable";
  throw error;
}

export function playlist({ id }) {
  if (id !== favourites.id) unavailable(id);
  return { ...favourites, tracks };
}

export function stream({ id, quality }) {
  if (!tracks.some(track => track.id === id)) unavailable(id);
  const path = host.dir.startsWith("/") ? host.dir : "/" + host.dir;
  return { url: "file://" + encodeURI(path) + "/tone.mp3", type: "mp3", quality };
}
)JS";

// The little plugin most tests ask, with one of everything the runtime does.
constexpr char basicJson[] = R"JSON({
  "id": "basic", "name": "Basic", "main": "index.js", "playback": "stream",
  "permissions": {"network": ["*.signin.example", "api.signin.example"]}
})JSON";

constexpr char basicIndex[] = R"JS(
let ticks = 0;
setInterval(() => ++ticks, 20);
export function echo(x) { return x; }
export function nothing() {}
export async function slow({ ms }) {
  await new Promise((resolve) => setTimeout(resolve, ms));
  return "woke";
}
export function throwSignIn() { throw Object.assign(new Error("sign in first"), { code: "signIn" }); }
export function throwSetup() { throw Object.assign(new Error("needs setting"), { code: "setup" }); }
export function throwUnavailable() { throw Object.assign(new Error("gone"), { code: "unavailable" }); }
export function throwUnsupported() { throw Object.assign(new Error("no"), { code: "unsupported" }); }
export function throwPlain() { throw new Error("plain words"); }
export function throwText() { throw "just words"; }
export function throwNumber() { throw 42; }
export function hostBits() {
  return { platform: host.platform, arch: host.arch, dir: host.dir, dataDir: host.dataDir, language: host.language() };
}
export function crypto({ key, text }) { return { md5: host.crypto.md5(text), aes: host.crypto.aesEcbEncrypt(key, text) }; }
export function storage({ op, key, value }) {
  if (op === "set") { host.storage.set(key, value); return null; }
  if (op === "remove") { host.storage.remove(key); return null; }
  return host.storage.get(key) ?? null;
}
export function setting({ key }) { return host.setting(key) ?? null; }
export function translated({ text }) { return { text: host.t(text), language: host.language() }; }
export function tickCount() { return ticks; }
export function prompt() { host.signInPrompt({ qr: "https://qr.example/scan", text: "scan me" }); return "shown"; }
export async function openIt({ url }) {
  try {
    await host.openURL(url);
    return "opened";
  } catch (e) {
    return "refused: " + e.message;
  }
}
export function redirect(options) { return host.waitForRedirect(options); }
export async function signInNow(options) {
  try {
    return await host.webSignIn(options);
  } catch (e) {
    return { error: e.message };
  }
}
export function loop() { for (;;) {} }
export function memory() {
  // One string the engine may not hold: the allocation says no at once.
  const text = "x".repeat(300 * 1024 * 1024);
  return text.length;
}
export function stall() { return new Promise(() => {}); }
export function removeDir({ name }) { host.removeDataDir(name); return true; }
)JS";

// A process-permission plugin: one manifest per line of the matrix of who may start what.
QByteArray spawnJson(const QString &programs)
{
    const QString permissions = programs.isEmpty() ? QString() : QStringLiteral(R"("process": %1)").arg(programs);
    return QStringLiteral(R"JSON({
  "id": "spawnable", "name": "Spawnable", "main": "index.js", "playback": "stream", "permissions": {%1}
})JSON").arg(permissions).toUtf8();
}

constexpr char spawnIndex[] = R"JS(
export function run({ command, args }) {
  const p = host.spawn(command, args);
  return { started: true };
}
export async function relay({ command, args, feed }) {
  const p = await host.spawn(command, args);
  if (feed) p.write(feed);
  p.closeStdin();
  const line = await p.readLine();
  const code = await p.wait();
  return { line, code, errors: p.errorOutput() };
}
export async function killIt({ command, args }) {
  const p = await host.spawn(command, args);
  p.kill();
  const code = await p.wait();
  const more = await p.readLine();
  return { code, more };
}
)JS";

// A TypeScript entry, and the twin a plain .js one answers the same as.
constexpr char twinJson[] = R"JSON({
  "id": "twin", "name": "Twin", "main": "index.ts", "playback": "remote", "permissions": {}
})JSON";

constexpr char twinJsManifest[] = R"JSON({
  "id": "twin", "name": "Twin", "main": "index.js", "playback": "remote", "permissions": {}
})JSON";

constexpr char twinTs[] = R"TS(
interface Named { id: string; name?: string }
const greeting: string = "from ts";
export function ping(n: number): number { return n + 1; }
export async function later(ms: number): Promise<string> {
  await new Promise((resolve) => setTimeout(resolve, ms));
  return greeting;
}
export function tag(x: Named): string { return `${x.name ?? "none"}-${x.id}`; }
)TS";

constexpr char twinJs[] = R"JS(
const greeting = "from ts";
export function ping(n) { return n + 1; }
export async function later(ms) {
  await new Promise((resolve) => setTimeout(resolve, ms));
  return greeting;
}
export function tag(x) { return `${x.name ?? "none"}-${x.id}`; }
)JS";

constexpr char enumTs[] = R"TS(
export enum Color { Red = 1, Green }
export function color(): number { return Color.Green; }
)TS";

constexpr char paramTs[] = R"TS(
class Box { constructor(public size: number) {} }
export function size(): number { return new Box(3).size; }
)TS";

// A plugin whose top level waits, and one that imports, which a plugin can't.
constexpr char awaitingJson[] = R"JSON({
  "id": "waiter", "name": "Waiter", "main": "index.js", "playback": "stream", "permissions": {}
})JSON";

constexpr char awaitingIndex[] = R"JS(
const value = await new Promise((resolve) => setTimeout(() => resolve("arrived"), 80));
export function arrived() { return value; }
export function imported() { return "unused"; }
)JS";

constexpr char importingJson[] = R"JSON({
  "id": "importer", "name": "Importer", "main": "index.js", "playback": "stream", "permissions": {}
})JSON";

// The fake Core: the host's channel, its configure, and the answers it owes.
class Peer
{
public:
    QLocalServer server;
    QProcess host;
    QLocalSocket *client = nullptr;
    QVariantMap hello;
    QByteArray challenge;

    ~Peer()
    {
        if (host.state() != QProcess::NotRunning) {
            host.kill();
            host.waitForFinished(3000);
        }
    }

    bool launch(const QString &dir, const QString &data, const QVariantMap &config = configure(),
                const QStringList &extra = {}, bool withChallenge = false, bool expectHello = true)
    {
        if (!server.listen(QUuid::createUuid().toString(QUuid::Id128))) {
            qWarning() << "launch: the test socket couldn't listen";
            return false;
        }
        QStringList args{"--plugin", dir, "--data", data, "--socket", server.serverName()};
        if (withChallenge) {
            challenge = QUuid::createUuid().toByteArray(QUuid::Id128);
            args << "--challenge";
        }
        args += extra;
        host.setProgram(qEnvironmentVariable("WAN_TEST_HOST"));
        host.setArguments(args);
        host.setProcessChannelMode(QProcess::ForwardedChannels);
        host.start();
        if (!host.waitForStarted(5000)) {
            qWarning() << "launch: the host didn't start";
            return false;
        }
        if (withChallenge) {
            if (host.write(challenge) != challenge.size())
                return false;
            host.closeWriteChannel();
            // The read of it holds the host before it connects, so the bytes
            // go out now, not whenever the event loop comes around.
            host.waitForBytesWritten(3000);
        }
        if (!server.waitForNewConnection(10000)) {
            qWarning() << "launch: the host never connected; state" << host.state() << "exit" << host.exitCode();
            return false;
        }
        client = server.nextPendingConnection();
        if (!client)
            return false;
        send(config);
        hello = receive(HelloMs);
        if (!expectHello)
            // A launch that fails on purpose: the host's word is its exit.
            return false;
        if (hello.value("type").toString() != "hello"
            || hello.value("protocol").toInt() != PluginChannel::ProtocolVersion
            || hello.value("nonce").toByteArray() != challenge)
            qWarning() << "launch failed; host state" << host.state() << "exit" << host.exitCode()
                       << "error" << host.error() << "hello" << hello << "challenge size" << challenge.size();
        return hello.value("type").toString() == "hello"
            && hello.value("protocol").toInt() == PluginChannel::ProtocolVersion
            && hello.value("nonce").toByteArray() == challenge;
    }

    // One request, answered with the result of its id. The relay handles
    // Core's side of a service frame; pump runs between the waits. The last
    // say is the request's own timeoutMs, when the test gives one.
    QVariantMap call(const QString &id, const QString &method, const QVariant &args = {}, int timeoutMs = 30000,
                     const std::function<bool(Peer *, const QVariantMap &)> &relay = {},
                     const std::function<void(Peer *)> &pump = {}, int requestTimeoutMs = -1)
    {
        QVariantMap request{{"type", "request"}, {"id", id}, {"method", method}};
        if (args.isValid())
            request["args"] = args;
        if (requestTimeoutMs > 0)
            request["timeoutMs"] = requestTimeoutMs;
        send(request);
        const QDeadlineTimer timer(timeoutMs);
        for (;;) {
            if (pump)
                pump(this);
            auto frame = receive(qBound(1, int(timer.remainingTime()), 100));
            if (frame.isEmpty()) {
                if (timer.hasExpired())
                    return {};
                continue;
            }
            if (relay && relay(this, frame))
                continue;
            if (frame.value("type").toString() == "result" && frame.value("id").toString() == id)
                return frame;
            if (qEnvironmentVariableIsSet("WAN_TRACE"))
                qWarning() << "frame" << frame;
        }
    }

    void send(const QVariantMap &frame)
    {
        if (client) {
            client->write(frameBytes(frame));
            client->flush();
        }
    }

    QVariantMap receive(int timeoutMs = 5000)
    {
        if (!client)
            return {};
        const QDeadlineTimer timer(timeoutMs);
        while (client->bytesAvailable() < 4) {
            if (!client->waitForReadyRead(qMax(1, int(timer.remainingTime()))) || timer.hasExpired())
                return {};
        }
        const auto n = qFromBigEndian<quint32>(client->peek(4).constData());
        if (!n || n > PluginChannel::MaxFrame)
            return {};
        while (client->bytesAvailable() < qint64(n) + 4) {
            if (!client->waitForReadyRead(qMax(1, int(timer.remainingTime()))) || timer.hasExpired())
                return {};
        }
        client->skip(4);
        return QCborValue::fromCbor(client->read(qint64(n))).toMap().toVariantMap();
    }

    bool stop()
    {
        send({{"type", "shutdown"}});
        return host.waitForFinished(10000) && host.exitStatus() == QProcess::NormalExit && host.exitCode() == 0;
    }
};

// Core's side of spawn: it starts the program, relays what it writes, and says
// how it ended, as the protocol has it.
class Program
{
public:
    explicit Program(const QString &dir) : pluginDir(dir) {}
    QProcess process;
    QString pluginDir;
    int pid = 0;
    bool started = false;
    bool ended = false;

    bool handle(Peer *peer, const QVariantMap &frame)
    {
        const QString type = frame.value("type").toString();
        if (type == "spawn") {
            process.setProgram(QStandardPaths::findExecutable(frame.value("command").toString(),
                                                               {QCoreApplication::applicationDirPath()}));
            process.setArguments(frame.value("args").toStringList());
            process.setWorkingDirectory(pluginDir);
            process.setProcessChannelMode(QProcess::SeparateChannels);
            process.start();
            const auto id = frame.value("id").toString();
            if (!process.waitForStarted(3000)) {
                qWarning() << "spawn failed" << process.program() << process.errorString();
                peer->send({{"type", "spawnResult"}, {"id", id}, {"ok", false}, {"message", "couldn't start"}});
                return true;
            }
            started = true;
            ended = false;
            pid = process.processId();
            peer->send({{"type", "spawnResult"}, {"id", id}, {"ok", true}, {"pid", pid}});
            return true;
        }
        // What the plugin's program object asked of its program.
        if (type == "spawnWrite")
            process.write(frame.value("text").toByteArray());
        else if (type == "spawnClose")
            process.closeWriteChannel();
        else if (type == "spawnKill")
            process.kill();
        else
            return false;
        return true;
    }

    // What came out since last time, as the host expects it, once it's over.
    void drain(Peer *peer)
    {
        if (!started)
            return;
        // The program speaks through notifiers of this test's own loop, which
        // the blocking wait of the call doesn't run: a short spin serves them.
        QTest::qWait(2);
        while (process.canReadLine()) {
            const auto line = process.readLine();
            peer->send({{"type", "spawnLine"}, {"pid", pid}, {"line", QString::fromUtf8(line.trimmed())}});
        }
        if (ended || process.state() != QProcess::NotRunning)
            return;
        ended = true;
        for (const auto &line : process.readAllStandardOutput().split('\n'))
            if (!line.trimmed().isEmpty())
                peer->send({{"type", "spawnLine"}, {"pid", pid}, {"line", QString::fromUtf8(line.trimmed())}});
        peer->send({{"type", "spawnStderr"}, {"pid", pid}, {"tail", process.readAllStandardError()}});
        peer->send({{"type", "spawnLine"}, {"pid", pid}});
        // Ended by a signal is no code of its own, as Go reports it.
        const int code = process.exitStatus() == QProcess::CrashExit ? -1 : process.exitCode();
        peer->send({{"type", "spawnExit"}, {"pid", pid}, {"code", code}});
    }
};

QString plugin(const QString &dir, const QByteArray &json, const QByteArray &index, const QString &name = "index.js")
{
    const bool made = QDir().mkpath(dir);
    const bool manifest = made && save(dir + "/plugin.json", json);
    const bool entry = made && save(dir + "/" + name, index);
    Q_ASSERT(manifest && entry);
    return dir;
}

// A run of the host on its own: the one-shot eraser.
void oneShot(QProcess *erase, const QString &in, const QString &out)
{
    erase->setProcessChannelMode(QProcess::SeparateChannels);
    erase->start(qEnvironmentVariable("WAN_TEST_HOST"), {"--erase", in, "--erase-out", out});
}
} // namespace

class SourceRuntimeTest final : public QObject
{
    Q_OBJECT
    QTemporaryDir dir;

private slots:
    void initTestCase()
    {
        QVERIFY(dir.isValid());
        QVERIFY2(!qEnvironmentVariableIsEmpty("WAN_TEST_HOST"), "the test needs the host binary at WAN_TEST_HOST");
        const QString demo = plugin(dir.filePath("demo"), demoJson, demoIndex);
        QVERIFY(QDir().mkpath(demo + "/locales"));
        QVERIFY(save(demo + "/locales/zh-CN.json", demoLocale));
        plugin(dir.filePath("basic"), basicJson, basicIndex);
        plugin(dir.filePath("spawnable"),
               spawnJson(QStringLiteral("[\"wan_test_spawn_helper\"]")), spawnIndex);
        plugin(dir.filePath("spawnless"), spawnJson(QString()), spawnIndex);
        plugin(dir.filePath("ungranted"), spawnJson(QStringLiteral("[\"cat\"]")), spawnIndex);
#ifdef Q_OS_WIN
        plugin(dir.filePath("windows-spawn"),
               spawnJson(QStringLiteral("[\"cmd\", \"bin/helper-*\"]")), spawnIndex);
#endif
        plugin(dir.filePath("twin-ts"), twinJson, twinTs, "index.ts");
        plugin(dir.filePath("twin-js"), twinJsManifest, twinJs);
        plugin(dir.filePath("awaiting"), awaitingJson, awaitingIndex);
        plugin(dir.filePath("importer"), importingJson, "import './dep.js';\nexport function ping() { return 1 }");
        QVERIFY(save(dir.filePath("importer/dep.js"), "export const hidden = true"));
    }

    // The hello says what the plugin is and does; the challenge proves the
    // host is the process Core started.
    void helloAndChallenge()
    {
        Peer peer;
        QElapsedTimer timer;
        timer.start();
        QVERIFY(peer.launch(dir.filePath("demo"), dir.filePath("demo-data"), configure(), {}, true));
        qInfo() << "handshake ms" << timer.elapsed();
        QProcess ps;
        ps.start("ps", {"-o", "rss=", "-p", QString::number(peer.host.processId())});
        if (ps.waitForFinished(1000))
            qInfo() << "host RSS KiB" << ps.readAllStandardOutput().trimmed().toLongLong();
        const auto hello = peer.hello;
        QCOMPARE(hello.value("id").toString(), "demo");
        QCOMPARE(hello.value("playback").toString(), "stream");
        const auto exports = hello.value("exports").toStringList();
        QVERIFY(exports.contains("home"));
        QVERIFY(exports.contains("stream"));
        QVERIFY(exports.contains("signIn"));
        QVERIFY(exports.contains("setSetting"));
        QVERIFY(!exports.contains("default"));
        QVERIFY(std::is_sorted(exports.cbegin(), exports.cend()));
        QVERIFY(peer.stop());
        // playback as the manifest has it, even when the plugin doesn't stream.
        const QString remote = plugin(dir.filePath("remote"), R"JSON({
  "id": "remote", "name": "Remote", "main": "index.js", "playback": "remote", "permissions": {}
})JSON", "export function ping() { return 1 }");
        Peer other;
        QVERIFY(other.launch(remote, dir.filePath("remote-data")));
        QCOMPARE(other.hello.value("playback").toString(), "remote");
        QCOMPARE(other.hello.value("id").toString(), "remote");
        QVERIFY(other.stop());
    }

    void calls()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        // With arguments, without them, sync, async, and a bare undefined.
        auto answer = peer.call("a", "echo", QVariantMap{{"n", 42}, {"text", "hello"}});
        QVERIFY(answer.value("ok").toBool());
        QCOMPARE(answer.value("value").toMap().value("n").toInt(), 42);
        QCOMPARE(answer.value("value").toMap().value("text").toString(), "hello");
        answer = peer.call("b", "echo");
        QVERIFY(answer.value("ok").toBool());
        QVERIFY(isNull(answer.value("value")));
        answer = peer.call("c", "nothing");
        QVERIFY(answer.value("ok").toBool());
        QVERIFY(isNull(answer.value("value")));
        answer = peer.call("d", "slow", QVariantMap{{"ms", 60}});
        QVERIFY(answer.value("ok").toBool());
        QCOMPARE(answer.value("value").toString(), "woke");
        QVERIFY(peer.stop());
    }

    // The runtime preserves plugin error codes for the caller.
    void errorCodes()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        for (const auto &[method, code, message] : QList<std::tuple<QString, QString, QString>>{
                 {"throwSignIn", "signIn", "sign in first"},
                 {"throwSetup", "setup", "needs setting"},
                 {"throwUnavailable", "unavailable", "gone"},
                 {"throwUnsupported", "unsupported", "no"},
                 {"throwPlain", "", "plain words"},
                 {"throwText", "", "just words"},
                 {"throwNumber", "", "42"}}) {
            const auto answer = peer.call("e-" + method, method);
            QVERIFY2(!answer.value("ok").toBool(), qPrintable(method));
            QCOMPARE(answer.value("error").toString(), code);
            QCOMPARE(answer.value("message").toString(), message);
        }
        // What the plugin doesn't export, it doesn't do.
        const auto missing = peer.call("missing", "zzz");
        QVERIFY(!missing.value("ok").toBool());
        QCOMPARE(missing.value("error").toString(), "unsupported");
        QVERIFY(peer.stop());
    }

    // The storage is the plugin's own, and it outlives the host.
    void storageRestarts()
    {
        const QString data = dir.filePath("storage-data");
        {
            Peer peer;
            QVERIFY(peer.launch(dir.filePath("basic"), data));
            auto answer = peer.call("s1", "storage", QVariantMap{{"op", "set"}, {"key", "token"}, {"value", "abc"}});
            QVERIFY(answer.value("ok").toBool());
            answer = peer.call("s2", "storage",
                               QVariantMap{{"op", "set"}, {"key", "gone"}, {"value", QVariantMap{{"n", 1}}}});
            QVERIFY(answer.value("ok").toBool());
            answer = peer.call("s3", "storage", QVariantMap{{"op", "get"}, {"key", "token"}});
            QCOMPARE(answer.value("value").toString(), "abc");
            QVERIFY(QFile::exists(data + "/storage.json"));
            QVERIFY(peer.stop());
        }
        {
            Peer peer;
            QVERIFY(peer.launch(dir.filePath("basic"), data));
            auto answer = peer.call("s4", "storage", QVariantMap{{"op", "get"}, {"key", "token"}});
            QCOMPARE(answer.value("value").toString(), "abc");
            answer = peer.call("s5", "storage", QVariantMap{{"op", "get"}, {"key", "gone"}});
            QCOMPARE(answer.value("value").toMap().value("n").toInt(), 1);
            answer = peer.call("s6", "storage", QVariantMap{{"op", "remove"}, {"key", "gone"}});
            QVERIFY(answer.value("ok").toBool());
            answer = peer.call("s7", "storage", QVariantMap{{"op", "get"}, {"key", "gone"}});
            QVERIFY(isNull(answer.value("value")));
            QVERIFY(peer.stop());
        }
    }

    // configure replaces what the listener set, as they change it.
    void settingsAndLanguage()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("settings-data"), configure({{"token", "one"}}, "en")));
        auto answer = peer.call("t1", "setting", QVariantMap{{"key", "token"}});
        QCOMPARE(answer.value("value").toString(), "one");
        answer = peer.call("t2", "translated", QVariantMap{{"text", "Welcome"}});
        QCOMPARE(answer.value("value").toMap().value("text").toString(), "Welcome");
        // The next configure takes at once, without the plugin starting over.
        QVERIFY(QDir().mkpath(dir.filePath("basic/locales")));
        QVERIFY(save(dir.filePath("basic/locales/zh-CN.json"), demoLocale));
        peer.send(configure({{"token", "two"}}, "zh-CN"));
        answer = peer.call("t3", "setting", QVariantMap{{"key", "token"}});
        QCOMPARE(answer.value("value").toString(), "two");
        answer = peer.call("t4", "translated", QVariantMap{{"text", "Welcome"}});
        QCOMPARE(answer.value("value").toMap().value("text").toString(), "欢迎");
        QCOMPARE(answer.value("value").toMap().value("language").toString(), "zh-CN");
        QVERIFY(peer.stop());
    }

    // The plugin's translations come with --language.
    void languageFromStart()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("demo"), dir.filePath("demo-data-zh"), configure(), {"--language", "zh-CN"}));
        const auto answer = peer.call("l1", "home");
        QCOMPARE(answer.value("value").toMap().value("title").toString(), "欢迎");
        QVERIFY(peer.stop());
    }

    // Where the host is, as the plugin sees it.
    void hostBits()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        const auto answer = peer.call("h1", "hostBits");
        QVERIFY(answer.value("ok").toBool());
        const auto bits = answer.value("value").toMap();
        QVERIFY(bits.value("platform").toString() == "darwin" || bits.value("platform").toString() == "linux"
                || bits.value("platform").toString() == "windows");
        QVERIFY(bits.value("arch").toString() == "arm64" || bits.value("arch").toString() == "amd64"
                || bits.value("arch").toString() == "386" || bits.value("arch").toString() == "arm");
        QCOMPARE(bits.value("dir").toString(), QDir(dir.filePath("basic")).canonicalPath());
        QCOMPARE(bits.value("dataDir").toString(), QDir(dir.filePath("basic-data")).canonicalPath());
        QCOMPARE(bits.value("language").toString(), "en");
        QVERIFY(peer.stop());
    }

    // The hashes and the cipher, against answers openssl gave first.
    void crypto()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        auto answer = peer.call("c1", "crypto", QVariantMap{{"key", "0123456789abcdef"}, {"text", "abc"}});
        QCOMPARE(answer.value("value").toMap().value("md5").toString(),
                 QString::fromLatin1(QCryptographicHash::hash("abc", QCryptographicHash::Md5).toHex()));
        // AES-ECB with PKCS#7 padding, in hex: the key's length picks the variant.
        const auto aes = [&](const QString &key, const QString &text) {
            const auto out = peer.call("c", "crypto", QVariantMap{{"key", key}, {"text", text}});
            return out.value("value").toMap().value("aes").toString();
        };
        QCOMPARE(aes("0123456789abcdef", "example"),
                 "590eb4b6c1240bfdd8cbba544983b87a");
        QCOMPARE(aes("0123456789abcdef01234567", "example"),
                 "e3439ee4b629cb1de3cf4540718ec64c");
        QCOMPARE(aes("0123456789abcdef0123456789abcdef", "example"),
                 "de38105fa6dfc01488614de820e0b864");
        // An empty text pads to a whole block of its own.
        QCOMPARE(aes("0123456789abcdef", ""), "377222e061a924c591cd9c27ea163ed4");
        const auto bad = peer.call("c9", "crypto", QVariantMap{{"key", "short"}, {"text", "example"}});
        QVERIFY(!bad.value("ok").toBool());
        QCOMPARE(bad.value("message").toString(), "the AES key must be 16, 24 or 32 bytes");
        QVERIFY(peer.stop());
    }

    // Opening a page: the host asks, and Core's answer is what the plugin gets.
    void urlOpening()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        QString askedUrl;
        const auto relay = [&askedUrl](Peer *p, const QVariantMap &frame) {
            if (frame.value("type").toString() != "openURL")
                return false;
            askedUrl = frame.value("url").toString();
            if (askedUrl == "https://signin.example/ok")
                p->send({{"type", "urlResult"}, {"id", frame.value("id").toString()}, {"ok", true}});
            else
                p->send({{"type", "urlResult"}, {"id", frame.value("id").toString()}, {"ok", false}, {"message", "denied"}});
            return true;
        };
        auto answer = peer.call("u1", "openIt", QVariantMap{{"url", "https://signin.example/ok"}}, 30000, relay);
        QVERIFY(answer.value("ok").toBool());
        QCOMPARE(askedUrl, "https://signin.example/ok");
        QCOMPARE(answer.value("value").toString(), "opened");
        answer = peer.call("u2", "openIt", QVariantMap{{"url", "https://signin.example/no"}}, 30000, relay);
        QCOMPARE(answer.value("value").toString(), "refused: denied");
        // Only pages: the rest is refused before Core is asked.
        answer = peer.call("u3", "openIt", QVariantMap{{"url", "file:///etc/passwd"}});
        QCOMPARE(answer.value("value").toString(), "refused: not a web address: file:///etc/passwd");
        answer = peer.call("u4", "openIt", QVariantMap{{"url", "not a url"}});
        QCOMPARE(answer.value("value").toString(), "refused: not a web address: not a url");
        QVERIFY(peer.stop());
    }

    // What the sign-in window shows while signIn goes on, and no answer to it.
    void signInPrompt()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        QVariantMap prompt;
        const auto relay = [&prompt](Peer *p, const QVariantMap &frame) {
            if (frame.value("type").toString() != "signInPrompt")
                return false;
            prompt = frame.value("prompt").toMap();
            return true;
        };
        const auto answer = peer.call("p1", "prompt", {}, 30000, relay);
        QVERIFY(answer.value("ok").toBool());
        QCOMPARE(answer.value("value").toString(), "shown");
        QCOMPARE(prompt.value("qr").toString(), "https://qr.example/scan");
        QCOMPARE(prompt.value("text").toString(), "scan me");
        QVERIFY(peer.stop());
    }

    // The end of a browser sign-in: Core listens, and its answer is the query.
    void waitForRedirect()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        QString path, page;
        int port = 0;
        qint64 timeout = 0;
        const auto relay = [&](Peer *p, const QVariantMap &frame) {
            if (frame.value("type").toString() != "waitForRedirect")
                return false;
            path = frame.value("path").toString();
            page = frame.value("page").toString();
            port = frame.value("port").toInt();
            timeout = frame.value("timeout").toLongLong();
            p->send({{"type", "redirectResult"},
                     {"id", frame.value("id").toString()},
                     {"query", QVariantMap{{"code", "abc"}, {"state", "xyz"}}}});
            return true;
        };
        const auto answer = peer.call("r1", "redirect", QVariantMap{{"port", 8765}, {"path", "/back"}}, 30000, relay);
        QVERIFY(answer.value("ok").toBool());
        QCOMPARE(port, 8765);
        QCOMPARE(path, "/back");
        // The page the browser shows, and the wait, are the host's defaults.
        QCOMPARE(page, "You're signed in. You can close this page.");
        QCOMPARE(timeout, 300000);
        QCOMPARE(answer.value("value").toMap().value("code").toString(), "abc");
        // Core's word of a failure rejects the plugin's promise.
        const auto denied = peer.call("r2", "redirect", QVariantMap{{"port", 8766}}, 30000, [](Peer *p, const QVariantMap &frame) {
            if (frame.value("type").toString() != "waitForRedirect")
                return false;
            p->send({{"type", "redirectResult"}, {"id", frame.value("id").toString()}, {"error", "the port is taken"}});
            return true;
        });
        QVERIFY(!denied.value("ok").toBool());
        QCOMPARE(denied.value("message").toString(), "the port is taken");
        QVERIFY(peer.stop());
        // Without the network permission it is refused before anything is asked.
        const QString closed = plugin(dir.filePath("closed"), R"JSON({
  "id": "closed", "name": "Closed", "main": "index.js", "playback": "stream", "permissions": {}
})JSON", R"JS(
export function redirect(o) { return host.waitForRedirect(o); }
export async function signInNow(options) {
  try {
    return await host.webSignIn(options);
  } catch (e) {
    return { error: e.message };
  }
}
)JS");
        Peer without;
        QVERIFY(without.launch(closed, dir.filePath("closed-data")));
        const auto refused = without.call("r3", "redirect", QVariantMap{{"port", 8767}});
        QVERIFY(!refused.value("ok").toBool());
        QCOMPARE(refused.value("message").toString(), "waitForRedirect needs the network permission");
        QVERIFY(without.stop());
    }

    // A sign-in on a page of the service's own, validated before Core sees it.
    void webSignIn()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        QVariantMap asked;
        const auto relay = [&asked](Peer *p, const QVariantMap &frame) {
            if (frame.value("type").toString() != "webSignIn")
                return false;
            asked = frame;
            p->send({{"type", "webSignInResult"}, {"id", frame.value("id").toString()}, {"cookie", "a=1; b=2"}});
            return true;
        };
        const QVariantMap options{{"url", "https://signin.example/auth"},
                                  {"cookiesOf", "https://api.signin.example/me"},
                                  {"until", QStringList{"sessid"}},
                                  {"userAgent", "MyGo/1"}};
        const auto answer = peer.call("w1", "signInNow", options, 30000, relay);
        QVERIFY(answer.value("ok").toBool());
        QCOMPARE(answer.value("value").toMap().value("cookie").toString(), "a=1; b=2");
        QCOMPARE(asked.value("url").toString(), options.value("url").toString());
        QCOMPARE(asked.value("until").toStringList(), QStringList{"sessid"});
        // Check the errors returned by the host before it forwards a request.
        const auto check = [&](const QVariantMap &bad) { return peer.call("w", "signInNow", bad).value("value").toMap().value("error").toString(); };
        QCOMPARE(check({{"url", "http://signin.example/auth"},
                        {"cookiesOf", "https://api.signin.example/me"},
                        {"until", QStringList{"s"}}}),
                 "not a secure web address to sign in on: http://signin.example/auth");
        QCOMPARE(check({{"url", "https://signin.example/auth"},
                        {"cookiesOf", "https://other.example/me"},
                        {"until", QStringList{"s"}}}),
                 "the plugin can't reach other.example, so it can't have its cookies");
        QCOMPARE(check({{"url", "https://signin.example/auth"}, {"cookiesOf", "https://api.signin.example/me"}}),
                 "webSignIn needs the names of the cookies that say it's done, as until");
        QVERIFY(peer.stop());
        // Without the network permission, nothing of a sign-in happens.
        Peer without;
        QVERIFY(without.launch(dir.filePath("closed"), dir.filePath("closed-data")));
        const auto refused = without.call("w2", "signInNow", options);
        QCOMPARE(refused.value("value").toMap().value("error").toString(), "webSignIn needs the network permission");
        QVERIFY(without.stop());
    }

    // Who may start what, and what a started program says back.
    void spawnMatrix()
    {
        // No process permission: nothing is asked of Core at all.
        {
            Peer peer;
            QVERIFY(peer.launch(dir.filePath("spawnless"), dir.filePath("spawnless-data")));
            const auto answer = peer.call("m1", "run", QVariantMap{{"command", "cat"}});
            QVERIFY(!answer.value("ok").toBool());
            QCOMPARE(answer.value("message").toString(), "spawn needs the process permission");
            QVERIFY(peer.stop());
        }
        // A permission the listener hasn't granted.
        {
            Peer peer;
            QVERIFY(peer.launch(dir.filePath("ungranted"), dir.filePath("ungranted-data"), configure({}, {}, false)));
            const auto answer = peer.call("m2", "run", QVariantMap{{"command", "cat"}});
            QVERIFY(!answer.value("ok").toBool());
            QCOMPARE(answer.value("message").toString(), "the listener hasn't allowed this plugin to start programs");
            QVERIFY(peer.stop());
        }
        // Granted, but the command isn't one of the programs named.
        {
            Peer peer;
            QVERIFY(peer.launch(dir.filePath("spawnable"), dir.filePath("spawnable-data"), configure({}, {}, true)));
            const auto answer = peer.call("m3", "run", QVariantMap{{"command", "curl"}});
            QVERIFY(!answer.value("ok").toBool());
            QCOMPARE(answer.value("message").toString(),
                     "curl isn't one of the programs in the plugin's process permission");
            QVERIFY(peer.stop());
        }
        // Success: the program runs, its lines come back, and its end too.
        {
            Peer peer;
            QVERIFY(peer.launch(dir.filePath("spawnable"), dir.filePath("spawnable-data"), configure({}, {}, true)));
            Program program(dir.filePath("spawnable"));
            const auto relay = [&program](Peer *p, const QVariantMap &frame) { return program.handle(p, frame); };
            const auto pump = [&program](Peer *p) { program.drain(p); };
            const QString helper = QStringLiteral("wan_test_spawn_helper");
            const auto answer = peer.call("m4", "relay",
                                          QVariantMap{{"command", helper}, {"args", QStringList{"echo"}},
                                                      {"feed", "hello from core\n"}}, 30000, relay, pump);
            QVERIFY2(answer.value("ok").toBool(), qPrintable(answer.value("message").toString()));
            QCOMPARE(answer.value("value").toMap().value("line").toString(), "hello from core");
            QCOMPARE(answer.value("value").toMap().value("code").toInt(), 0);
            // What it wrote to stderr, for saying why it stopped.
            const auto errors = peer.call("m5", "relay",
                                          QVariantMap{{"command", helper}, {"args", QStringList{"fail"}}},
                                          30000, relay, pump);
            QVERIFY2(errors.value("ok").toBool(), qPrintable(errors.value("message").toString()));
            QCOMPARE(errors.value("value").toMap().value("line").toString(), "out");
            QCOMPARE(errors.value("value").toMap().value("code").toInt(), 3);
            QVERIFY(errors.value("value").toMap().value("errors").toString().contains("bad"));
            // Killed: no code of its own, and no more lines after.
            const auto killed = peer.call("m6", "killIt",
                                          QVariantMap{{"command", helper}, {"args", QStringList{"wait"}}}, 30000, relay,
                                          pump);
            QVERIFY2(killed.value("ok").toBool(), qPrintable(killed.value("message").toString()));
            const auto done = killed.value("value").toMap();
            QVERIFY(done.value("code").toInt() != 0);
            QVERIFY(isNull(done.value("more")));
            QVERIFY(peer.stop());
        }
    }

#ifdef Q_OS_WIN
    void windowsProgramNames()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("windows-spawn"), dir.filePath("windows-spawn-data"),
                            configure({}, {}, true)));
        int forwarded = 0;
        // A failed Core response proves the host accepted the permission
        // without starting a real program on the test machine.
        const auto rejectSpawn = [&forwarded](Peer *p, const QVariantMap &frame) {
            if (frame.value("type").toString() != QLatin1String("spawn")) return false;
            ++forwarded;
            p->send({{"type", "spawnResult"}, {"id", frame.value("id")},
                     {"ok", false}, {"message", "probe stopped before launch"}});
            return true;
        };
        const auto accepted = [&](const QString &id, const QString &command) {
            const int before = forwarded;
            const auto result = peer.call(id, "relay", QVariantMap{{"command", command}}, 30000, rejectSpawn);
            QCOMPARE(forwarded, before + 1);
            QCOMPARE(result.value("message").toString(), QStringLiteral("probe stopped before launch"));
        };
        accepted("w1", QStringLiteral("CMD.EXE"));       // bare names fold case and optional .exe
        accepted("w2", QStringLiteral("bin\\HELPER-test.exe")); // slash and case fold for paths

        const auto denied = peer.call("w3", "relay",
            QVariantMap{{"command", QStringLiteral("bin\\other.exe")}}, 30000, rejectSpawn);
        QCOMPARE(forwarded, 2);
        QVERIFY(!denied.value("ok").toBool());
        QVERIFY(denied.value("message").toString().contains("isn't one of the programs"));
        QVERIFY(peer.stop());
    }
#endif

    // What the plugin queues on its own runs on, across requests.
    void intervals()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        const auto first = peer.call("i1", "tickCount");
        QVERIFY(first.value("ok").toBool());
        QTest::qWait(300);
        const auto second = peer.call("i2", "tickCount");
        QVERIFY(second.value("value").toInt() > first.value("value").toInt());
        QVERIFY(peer.stop());
    }

    // A top level that awaits finishes before the hello.
    void topLevelAwait()
    {
        Peer peer;
        QElapsedTimer timer;
        timer.start();
        QVERIFY(peer.launch(dir.filePath("awaiting"), dir.filePath("awaiting-data")));
        QVERIFY2(timer.elapsed() >= 70, qPrintable(QString::number(timer.elapsed())));
        const auto answer = peer.call("a1", "arrived");
        QCOMPARE(answer.value("value").toString(), "arrived");
        QVERIFY(peer.stop());
    }

    // Code that never returns is cut off, and the next request still works.
    void interruptThenAlive()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        QElapsedTimer timer;
        timer.start();
        const auto stuck = peer.call("x1", "loop", {}, 30000);
        QVERIFY(!stuck.value("ok").toBool());
        QCOMPARE(stuck.value("error").toString(), "interrupt");
        QVERIFY(timer.elapsed() >= 900);
        const auto alive = peer.call("x2", "echo", QVariantMap{{"n", 7}});
        QVERIFY(alive.value("ok").toBool());
        QCOMPARE(alive.value("value").toMap().value("n").toInt(), 7);
        QVERIFY(peer.stop());
    }

    // A request outliving its own timeout ends as timeout, engine alive.
    void timeouts()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        const auto answer = peer.call("o1", "stall", {}, 10000, {}, {}, 200);
        QVERIFY(!answer.value("ok").toBool());
        QCOMPARE(answer.value("error").toString(), "timeout");
        const auto alive = peer.call("o2", "echo", QVariantMap{{"n", 1}});
        QVERIFY(alive.value("ok").toBool());
        QVERIFY(peer.stop());
    }

    void cancel()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        peer.send({{"type", "request"}, {"id", "n1"}, {"method", "stall"}});
        QTest::qWait(100);
        peer.send({{"type", "cancel"}, {"id", "n1"}});
        const QDeadlineTimer timer(10000);
        QVariantMap answer;
        while (timer.remainingTime() > 0) {
            answer = peer.receive(int(timer.remainingTime()));
            if (answer.value("type").toString() == "result" && answer.value("id").toString() == "n1")
                break;
        }
        QVERIFY(!answer.value("ok").toBool());
        QCOMPARE(answer.value("error").toString(), "cancel");
        const auto alive = peer.call("n2", "echo", QVariantMap{{"n", 2}});
        QVERIFY(alive.value("ok").toBool());
        QVERIFY(peer.stop());
    }

    // Holding more than the engine may ends the request as engine, and the
    // host lives on: the memory is garbage when the plugin lets go.
    void memoryLimit()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        const auto answer = peer.call("y1", "memory", {}, 30000);
        QVERIFY(!answer.value("ok").toBool());
        QCOMPARE(answer.value("error").toString(), "engine");
        QVERIFY(answer.value("message").toString().contains("memory"));
        const auto alive = peer.call("y2", "echo", QVariantMap{{"n", 3}});
        QVERIFY(alive.value("ok").toBool());
        QVERIFY(peer.stop());
    }

    // A folder of the plugin's data can be removed; the rest of it can't.
    void removeDataDir()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("removing-data")));
        QVERIFY(QDir().mkpath(dir.filePath("removing-data/sub/deep")));
        QVERIFY(save(dir.filePath("removing-data/sub/deep/keep.txt"), "x"));
        auto answer = peer.call("d1", "removeDir", QVariantMap{{"name", "sub"}});
        QVERIFY(answer.value("ok").toBool());
        QVERIFY(!QDir(dir.filePath("removing-data/sub")).exists());
        answer = peer.call("d2", "removeDir", QVariantMap{{"name", ".."}});
        QVERIFY(!answer.value("ok").toBool());
        QCOMPARE(answer.value("message").toString(), "not a folder of the plugin's data: ..");
        answer = peer.call("d3", "removeDir", QVariantMap{{"name", "."}});
        QVERIFY(!answer.value("ok").toBool());
        QCOMPARE(answer.value("message").toString(), "not a folder of the plugin's data: .");
        // A name that comes back inside, as filepath.IsLocal reads it, stands.
        QVERIFY(QDir().mkpath(dir.filePath("removing-data/b")));
        QVERIFY(save(dir.filePath("removing-data/b/keep.txt"), "x"));
        answer = peer.call("d4", "removeDir", QVariantMap{{"name", "a/../b"}});
        QVERIFY(answer.value("ok").toBool());
        QVERIFY(!QDir(dir.filePath("removing-data/b")).exists());
        QVERIFY(peer.stop());
    }

    // The channel: an unreadable frame ends the host with exit 3.
    void badFrame()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        peer.client->write(QByteArray::fromHex("ffffffff"));
        peer.client->flush();
        QVERIFY(peer.host.waitForFinished(10000));
        QCOMPARE(peer.host.exitCode(), 3);
    }

    void shutdown()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("basic"), dir.filePath("basic-data")));
        QVERIFY(peer.stop());
    }

    // A plugin is one file: anything it imports is refused at the start.
    void importsRefused()
    {
        Peer peer;
        QVERIFY(!peer.launch(dir.filePath("importer"), dir.filePath("importer-data"), configure(), {}, false, false));
        QVERIFY(peer.hello.isEmpty());
        QVERIFY(peer.host.waitForFinished(10000));
        QCOMPARE(peer.host.exitCode(), 2);
    }

    // A TypeScript entry runs as the JavaScript it already is.
    void typeScript()
    {
        // Erased in the host's own turn; the plain twin answers the same.
        QVariantMap first, second;
        QVERIFY(ask("twin-ts", dir.filePath("twin-ts-data"), {}, first, second));
        QCOMPARE(first.value("value").toInt(), 2);
        QCOMPARE(second.value("value").toString(), "from ts");
        QVERIFY(ask("twin-js", dir.filePath("twin-js-data"), {}, first, second));
        QCOMPARE(first.value("value").toInt(), 2);
        QCOMPARE(second.value("value").toString(), "from ts");
        // Erased in Core's one-shot turn, and handed back, answers the same.
        QVERIFY(save(dir.filePath("twin-src.ts"), twinTs));
        QElapsedTimer timer;
        timer.start();
        QProcess erase;
        oneShot(&erase, dir.filePath("twin-src.ts"), dir.filePath("twin-erased.js"));
        QVERIFY(erase.waitForFinished(60000));
        QCOMPARE(erase.exitCode(), 0);
        qInfo() << "one-shot erase ms" << timer.elapsed();
        QVERIFY(QFile::exists(dir.filePath("twin-erased.js")));
        QVERIFY(ask("twin-ts", dir.filePath("twin-ts-data2"), {"--erased", dir.filePath("twin-erased.js")}, first, second));
        QCOMPARE(first.value("value").toInt(), 2);
        QCOMPARE(second.value("value").toString(), "from ts");
        // What would lose code that runs is refused, by what and where it is.
        QByteArray out;
        QString error;
        QVERIFY(!TypeErasure::erase("enum.ts", enumTs, &out, &error));
        QVERIFY(error.contains("an enum"));
        QVERIFY(error.contains("enum.ts:2"));
        QVERIFY(!TypeErasure::erase("param.ts", paramTs, &out, &error));
        QVERIFY(error.contains("a parameter property"));
        QVERIFY(error.contains("param.ts:2"));
        // The one-shot mode refuses the same: one line on stderr, and exit 4.
        QVERIFY(save(dir.filePath("enum-src.ts"), enumTs));
        QProcess refused;
        oneShot(&refused, dir.filePath("enum-src.ts"), dir.filePath("enum-out.js"));
        QVERIFY(refused.waitForFinished(60000));
        QCOMPARE(refused.exitCode(), 4);
        QVERIFY(!QFile::exists(dir.filePath("enum-out.js")));
        QVERIFY(QString::fromUtf8(refused.readAllStandardError()).contains("an enum"));
    }

    // The whole demo plugin, as Core would drive it.
    void demoEndToEnd()
    {
        Peer peer;
        QVERIFY(peer.launch(dir.filePath("demo"), dir.filePath("demo-data")));
        auto answer = peer.call("g1", "home");
        QVERIFY(answer.value("ok").toBool());
        const auto home = answer.value("value").toMap();
        QCOMPARE(home.value("title").toString(), "Welcome");
        QCOMPARE(home.value("sections").toList().at(0).toMap().value("title").toString(), "Picked for you");
        answer = peer.call("g2", "search", QVariantMap{{"query", "song 2"}, {"kind", "tracks"}, {"offset", 0}});
        QCOMPARE(answer.value("value").toMap().value("tracks").toList().at(0).toMap().value("name").toString(), "Song 2");
        answer = peer.call("g3", "search", QVariantMap{{"query", "song 2"}, {"kind", "tracks"}, {"offset", 1}});
        QVERIFY(answer.value("value").toMap().value("tracks").toList().isEmpty());
        answer = peer.call("g4", "playlists");
        QCOMPARE(answer.value("value").toList().at(0).toMap().value("name").toString(), "Favourites");
        answer = peer.call("g5", "playlist", QVariantMap{{"id", "p1"}});
        QCOMPARE(answer.value("value").toMap().value("tracks").toList().size(), 3);
        answer = peer.call("g6", "playlist", QVariantMap{{"id", "no"}});
        QCOMPARE(answer.value("error").toString(), "unavailable");
        answer = peer.call("g7", "stream", QVariantMap{{"id", "t1"}, {"quality", "high"}});
        QVERIFY(answer.value("value").toMap().value("url").toString().endsWith("/tone.mp3"));
        QCOMPARE(answer.value("value").toMap().value("type").toString(), "mp3");
        QCOMPARE(answer.value("value").toMap().value("quality").toString(), "high");
        // A log the plugin made comes through as the protocol has it.
        bool logged = false;
        const auto answer2 = peer.call("g8", "setSetting", QVariantMap{{"key", "greeting"}, {"value", "hey"}}, 30000,
                                       [&logged](Peer *p, const QVariantMap &frame) {
                                           if (frame.value("type").toString() != "log")
                                               return false;
                                           logged = frame.value("requestId").toString() == "g8"
                                               && frame.value("level").toInt() == 0;
                                           return false;
                                       });
        QVERIFY(answer2.value("ok").toBool());
        QVERIFY(logged);
        QVERIFY(peer.stop());
    }

private:
    // Two calls on one launch of a plugin; the extras go to the host's CLI.
    bool ask(const QString &which, const QString &data, const QStringList &extra, QVariantMap &first,
             QVariantMap &second)
    {
        Peer peer;
        if (!peer.launch(dir.filePath(which), data, configure(), extra))
            return false;
        first = peer.call("k1", "ping", QVariant(1));
        second = peer.call("k2", "later", QVariant(40));
        if (qEnvironmentVariableIsSet("WAN_TRACE"))
            qWarning() << "twin answers" << first << second;
        return peer.stop();
    }
};

QTEST_GUILESS_MAIN(SourceRuntimeTest)
#include "tst_sourceruntime.moc"
