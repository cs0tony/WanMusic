// SPDX-License-Identifier: Apache-2.0
// Tests of the music sources' store: the manifest's rules, the files on disk,
// the archives' safety, the installer's work, and the GitHub client against a
// stub of its own.
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QSysInfo>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QtEndian>
#include <QtTest>
#include <zlib.h>

#include <memory>
#include <utility>

#include "SourceArchive.h"
#include "SourceError.h"
#include "SourceFile.h"
#include "SourceGitHub.h"
#include "SourceInstaller.h"
#include "SourceManifest.h"
#include "SourceStore.h"

namespace {

constexpr const char *goodManifestJson =
    "{\"id\":\"good\",\"name\":\"Good\",\"version\":\"1.0.0\","
    "\"permissions\":{\"network\":[\"api.example.com\"]}}";

// One entry of a zip the tests build themselves: store method only, which the
// reader must take, with a mode as a maker on some system would say it.
struct ZipEntry
{
    QString name;
    QByteArray data;
    quint16 madeBy = 3;            // 3 Unix, 0 FAT
    quint32 attributes = 0100644 << 16;
};

ZipEntry zipped(const QString &name, const QByteArray &data, int mode = 0644)
{
    ZipEntry entry;
    entry.name = name;
    entry.data = data;
    entry.attributes = quint32(0100000 | mode) << 16;
    return entry;
}

ZipEntry zippedDir(const QString &name, quint16 madeBy = 3)
{
    ZipEntry entry;
    entry.name = name;
    entry.madeBy = madeBy;
    entry.attributes = madeBy == 0 ? 0x10 : (0040755u << 16);
    return entry;
}

ZipEntry zippedLink(const QString &name, const QString &target)
{
    ZipEntry entry;
    entry.name = name;
    entry.data = target.toUtf8();
    entry.attributes = 0120777u << 16;
    return entry;
}

void put16(QByteArray &out, quint16 value)
{
    char raw[2];
    qToLittleEndian<quint16>(value, raw);
    out.append(raw, 2);
}

void put32(QByteArray &out, quint32 value)
{
    char raw[4];
    qToLittleEndian<quint32>(value, raw);
    out.append(raw, 4);
}

QByteArray makeZip(const QList<ZipEntry> &entries)
{
    QByteArray out;
    struct Central
    {
        quint32 offset = 0, crc = 0, packed = 0, raw = 0, attributes = 0;
        quint16 madeBy = 0, nameLength = 0;
        QByteArray name;
    };
    QList<Central> centrals;
    for (const auto &entry : entries) {
        const auto name = entry.name.toUtf8();
        Central central;
        central.offset = quint32(out.size());
        central.crc = entry.data.isEmpty()
            ? 0 : quint32(crc32(0L, reinterpret_cast<const Bytef *>(entry.data.constData()),
                  uInt(entry.data.size())));
        central.packed = central.raw = quint32(entry.data.size());
        central.madeBy = entry.madeBy;
        central.nameLength = quint16(name.size());
        central.attributes = entry.attributes;
        central.name = name;
        put32(out, 0x04034b50u);   // the local header
        put16(out, 20);            // what wrote it
        put16(out, 0);             // no flags
        put16(out, 0);             // store
        put16(out, 0); put16(out, 0);   // time and date
        put32(out, central.crc);
        put32(out, central.packed);
        put32(out, central.raw);
        put16(out, central.nameLength);
        put16(out, 0);             // no extra
        out.append(name);
        out.append(entry.data);
        centrals.append(central);
    }
    const auto directoryAt = quint32(out.size());
    for (const auto &central : centrals) {
        put32(out, 0x02014b50u);   // the central header
        put16(out, quint16(central.madeBy << 8));
        put16(out, 20);
        put16(out, 0);
        put16(out, 0);             // store
        put16(out, 0); put16(out, 0);
        put32(out, central.crc);
        put32(out, central.packed);
        put32(out, central.raw);
        put16(out, central.nameLength);
        put16(out, 0); put16(out, 0); put16(out, 0); put16(out, 0);
        put32(out, central.attributes);
        put32(out, central.offset);
        out.append(central.name);
    }
    const auto directorySize = quint32(out.size()) - directoryAt;
    put32(out, 0x06054b50u);       // the end
    put16(out, 0); put16(out, 0);
    put16(out, quint16(centrals.size()));
    put16(out, quint16(centrals.size()));
    put32(out, directorySize);
    put32(out, directoryAt);
    put16(out, 0);
    return out;
}

// The pieces of one JSON answer, separated as JSON wants.
QByteArray joined(const QList<QByteArray> &parts)
{
    QByteArray out;
    for (int i = 0; i < parts.size(); ++i) {
        if (i) out += ',';
        out += parts.at(i);
    }
    return out;
}

// Writes a file, its folders with it.
void writeFile(const QString &path, const QByteArray &body)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(body), qint64(body.size()));
}

QStringList leftovers(const QString &dir)
{
    auto list = QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    list.sort();
    return list;
}

// A GitHub of one's own: what it answers, and what it was asked, over a
// QTcpServer. One request goes over one connection, which it closes.
class GitHubStub
{
public:
    struct Request
    {
        QString path;       // as asked, query and all
        QByteArray authorization;
        QByteArray accept;
        QByteArray userAgent;
    };

    QByteArray searchAnswer = "{\"total_count\":0,\"items\":[]}";
    bool releaseNotFound = false;
    QByteArray releaseAnswer = "{}";
    bool commitNotFound = false;
    QByteArray commitAnswer = "{}";
    QByteArray archive = "fake archive bytes";
    int status = 0;             // when set, every answer carries it
    QHash<QString, int> statusByPath;
    QByteArray extraHeaders;    // more lines as they are, such as X-RateLimit-*
    bool hang = false;          // read what's asked, answer nothing

    GitHubStub()
    {
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (auto *socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    auto &pending = m_buffers[socket];
                    pending += socket->readAll();
                    if (!pending.contains("\r\n\r\n")) return;
                    const auto head = pending;
                    pending.clear();
                    requests.append(readRequest(head));
                    if (hang) return;
                    socket->write(answer(requests.size() - 1));
                    socket->disconnectFromHost();
                });
            }
        });
        QVERIFY(server.listen(QHostAddress::LocalHost));
    }

    QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); }

    // A mirror of the prefix-proxy kind at this stub.
    QString mirrorBase() const { return base() + QStringLiteral("/https://api.github.com"); }
    QString mirrorDownloadBase() const { return base() + QStringLiteral("/https://github.com"); }

    QList<Request> requests;

private:
    Request readRequest(const QByteArray &head)
    {
        Request request;
        const auto lines = head.split('\n');
        if (!lines.isEmpty()) {
            const auto parts = lines.first().simplified().split(' ');
            if (parts.size() >= 2) request.path = QString::fromUtf8(parts.at(1));
        }
        for (const auto &line : lines) {
            const int at = line.indexOf(':');
            if (at < 0) continue;
            const auto name = line.left(at).trimmed();
            const auto value = line.mid(at + 1).trimmed();
            if (name == "Authorization") request.authorization = value;
            else if (name == "Accept") request.accept = value;
            else if (name == "User-Agent") request.userAgent = value;
        }
        return request;
    }

    QByteArray answer(int at) const
    {
        const auto &request = requests.at(at);
        const auto path = request.path;
        QByteArray body;
        const int pathStatus = statusByPath.value(path);
        int code = pathStatus ? pathStatus : (status ? status : 200);
        const char *reason = "OK";
        if (status || pathStatus) {
            switch (code) {
            case 302: reason = "Found"; break;
            case 401: reason = "Unauthorized"; break;
            case 403: reason = "Forbidden"; break;
            case 404: reason = "Not Found"; break;
            case 429: reason = "Too Many Requests"; break;
            case 500: reason = "Internal Server Error"; break;
            default: reason = "Error"; break;
            }
        } else if (path.endsWith("/releases/latest")) {
            if (releaseNotFound) {
                code = 404;
                reason = "Not Found";
                body = "{}";
            } else {
                body = releaseAnswer;
            }
        } else if (path.endsWith("/commits/HEAD")) {
            if (commitNotFound) {
                code = 404;
                reason = "Not Found";
                body = "{}";
            } else {
                body = commitAnswer;
            }
        } else if (path.contains("/search/")) {
            body = searchAnswer;
        } else {
            body = archive;
        }
        QByteArray head;
        head += "HTTP/1.1 " + QByteArray::number(code) + ' ' + reason + "\r\n";
        head += "Content-Type: application/json\r\n";
        head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        head += "Connection: close\r\n";
        head += extraHeaders;
        head += "\r\n";
        return head + body;
    }

    QTcpServer server;
    QHash<QTcpSocket *, QByteArray> m_buffers;
};

// What a callback answered, once the event loop has run long enough for it.
// One that answered at once, as a cache hit or a refused input does, needs no
// wait; one on the network answers while the loop runs, or the clock gives up.
template <typename Start, typename Store>
void spin(Start &&start, Store &&store, int timeoutMs = 15000)
{
    QEventLoop loop;
    bool answered = false;
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    start([&loop, &store, &answered](auto &&...args) {
        answered = true;
        store(std::forward<decltype(args)>(args)...);
        loop.quit();
    });
    if (!answered) loop.exec();
}

// QVERIFY that says what the error was when it wasn't fine.
#define SOURCE_OK(error) QVERIFY2((error).ok(), qPrintable((error).message))

} // namespace

class tst_sources : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    // the manifest
    void manifestDefaults();
    void manifestBadId();
    void manifestBadMain();
    void manifestMinAppVersion();
    void manifestPermissions();
    void manifestRequestHeaders();
    void manifestInfoTranslated();
    void manifestListenerLanguage();
    void manifestVersionNumbers();
    void manifestIsNewer();
    void manifestLocalPaths();

    // the files of the store
    void storeRoundTrip();
    void storeDiscovery();
    void storeCommunityConfig();
    void storeCommunityCache();

    // permissions
    void permissionsGrown();
    void permissionsReach();

    // archives
    void zipSafety();
    void zipUnpacks();
    void copyFolderSafety();
    void pluginRootFinds();

    // installing
    void installFromFolder();
    void installFromZip();
    void installFromGitHub();
    void installRefusesBadArchives();
    void installWontTakeAnothersName();
    void updateKeepsData();
    void uninstallRemovesAll();
    void parseRepoForms();
    void checkUpdatesMultiple();
    void checkUpdatesCancellation();
    void checkUpdatesOwnerGone();
    void eraseHost();

    // GitHub, against the stub
    void githubSearch();
    void githubSearchMirrorAndToken();
    void githubRelease();
    void githubDownloadAndToken();
    void githubRefusedToken();
    void githubErrorKinds();
    void githubPickAsset();
    void githubCancel();

private:
    QString appData() const;

    std::unique_ptr<QTemporaryDir> m_home;   // each test gets one of its own
    std::unique_ptr<QTemporaryDir> m_scripts;   // where the fake host's scripts live
};

void tst_sources::initTestCase()
{
    // Nothing of the tests touches the app's own data.
    QStandardPaths::setTestModeEnabled(true);
    m_scripts = std::make_unique<QTemporaryDir>();
    QVERIFY(m_scripts->isValid());
    // A script that erases, one that fails, and one that takes too long.
    const auto script = [&](const QString &name, const QString &body) {
        const QString path = m_scripts->filePath(name);
        writeFile(path, body.toUtf8());
        QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner
            | QFileDevice::ExeOwner | QFileDevice::ReadGroup | QFileDevice::ExeGroup
            | QFileDevice::ReadOther);
        return path;
    };
    script("erase-ok", "#!/bin/sh\n"
        "asked=\"$*\"\n"
        "out=\"\"\nentry=\"\"\n"
        "while [ $# -gt 0 ]; do\n"
        "  case \"$1\" in\n"
        "    --erase) entry=\"$2\"; shift 2;;\n"
        "    --erase-out) out=\"$2\"; shift 2;;\n"
        "    *) shift;;\n"
        "  esac\n"
        "done\n"
        "printf '// args: %s\\nexport function suggest() { return [\"erased\"]; }\\n' \"$asked\" > \"$out\"\n");
    script("erase-fail", "#!/bin/sh\n"
        "echo 'boom: the TypeScript is no good' >&2\nexit 1\n");
    script("erase-slow", "#!/bin/sh\nsleep 5\n");
}

void tst_sources::init()
{
    m_home = std::make_unique<QTemporaryDir>();
    QVERIFY(m_home->isValid());
    qputenv("HOME", m_home->path().toUtf8());
    // Whatever this HOME's app data holds, none of it is this test's business.
    QDir(appData()).removeRecursively();
}

void tst_sources::cleanup()
{
    m_home.reset();
}

QString tst_sources::appData() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

void tst_sources::manifestDefaults()
{
    SourceManifest manifest;
    SourceError error;
    QVERIFY(SourceManifest::parse(R"({"id":"example"})", &manifest, &error));
    SOURCE_OK(error);
    QCOMPARE(manifest.id, "example");
    QCOMPARE(manifest.name, "example");          // the name defaults to the id
    QCOMPARE(manifest.main, "index.js");
    QCOMPARE(manifest.playback, "stream");
    QCOMPARE(manifest.version, QString());
    QVERIFY(!manifest.isRemote());
    QVERIFY(!manifest.isTypeScript());
    QVERIFY(manifest.permissions.network.isEmpty());
    QVERIFY(manifest.permissions.process.isEmpty());
    QVERIFY(!manifest.permissions.anyProcess());

    // Every field, of every kind.
    const auto json = R"({
        "id": "demo", "name": "Demo", "version": "1.2.3", "playback": "remote",
        "main": "source.ts", "icon": "icon.png",
        "permissions": {"network": ["api.example.com", "*.example.com"], "process": ["ffmpeg"]},
        "settings": [{"key": "apiKey", "label": "API Key", "help": "From your account",
                      "link": "https://example.com/keys", "type": "password"}],
        "navigation": [{"title": "Charts", "page": "charts", "icon": "chart"},
                       {"builtin": "home"}]
    })";
    QVERIFY(SourceManifest::parse(json, &manifest, &error));
    QCOMPARE(manifest.name, "Demo");
    QCOMPARE(manifest.version, "1.2.3");
    QVERIFY(manifest.isRemote());
    QVERIFY(manifest.isTypeScript());
    QCOMPARE(manifest.iconPath("/d"), QStringLiteral("/d/icon.png"));
    QCOMPARE(manifest.permissions.network.size(), 2);
    QCOMPARE(manifest.permissions.process, QStringList{"ffmpeg"});
    QCOMPARE(manifest.settings.size(), 1);
    QCOMPARE(manifest.settings.first().type, "password");
    QCOMPARE(manifest.settings.first().key, "apiKey");
    QCOMPARE(manifest.navigation.size(), 2);
    QCOMPARE(manifest.navigation.first().page, "charts");
    QCOMPARE(manifest.navigation.last().builtin, "home");
    QCOMPARE(manifest.info("en").value("name"), "Demo");

    // A folder with the entry and translations loads; the entry has to be there.
    QTemporaryDir dir;
    writeFile(dir.filePath("plugin.json"), R"({"id":"demo","main":"code.js"})");
    writeFile(dir.filePath("code.js"), "export const x = 1;");
    QVERIFY(SourceManifest::load(dir.path(), &manifest, &error));
    QCOMPARE(manifest.id, "demo");

    // No entry file says where it's missing.
    QFile(dir.filePath("code.js")).remove();
    error = {};
    QVERIFY(!SourceManifest::load(dir.path(), &manifest, &error));
    QCOMPARE(error.kind, SourceError::Kind::BadManifest);
    QVERIFY(error.message.contains("插件入口文件不存在"));

    // What isn't JSON says so, and the JSON of no object too.
    QVERIFY(!SourceManifest::parse("nope", &manifest, &error));
    QCOMPARE(error.kind, SourceError::Kind::BadManifest);
    QVERIFY(!SourceManifest::parse("[]", &manifest, &error));
    QCOMPARE(error.kind, SourceError::Kind::BadManifest);

    // The id of the app's own source is refused where it's loaded.
    writeFile(dir.filePath("plugin.json"), R"({"id":"local","main":"code.js"})");
    writeFile(dir.filePath("code.js"), "");
    error = {};
    QVERIFY(!SourceManifest::load(dir.path(), &manifest, &error));
    QCOMPARE(error.kind, SourceError::Kind::BadManifest);
}

void tst_sources::manifestBadId()
{
    SourceManifest manifest;
    SourceError error;
    for (const char *id : {"", "../up", "a b", "a/b", ".lead", "插件"}) {
        const auto json = QStringLiteral("{\"id\":\"%1\"}").arg(QString::fromUtf8(id));
        error = {};
        QVERIFY2(!SourceManifest::parse(json.toUtf8(), &manifest, &error), id);
        QCOMPARE(error.kind, SourceError::Kind::BadManifest);
        QVERIFY(error.message.contains("缺少 id") || error.message.contains("不能叫"));
    }
    // What the rule allows.
    for (const char *id : {"a", "A9", "a-b", "a_b", "a.b", "9x"})
        QVERIFY2(SourceManifest::isValidId(QString::fromUtf8(id)), id);
    for (const char *id : {"", "-lead", ".dot", "a b", "a/b", ".."})
        QVERIFY2(!SourceManifest::isValidId(QString::fromUtf8(id)), id);
}

void tst_sources::manifestBadMain()
{
    SourceManifest manifest;
    SourceError error;
    // One that leads out of the folder, or names another place, isn't one.
    // A backslash reaches isLocalPath through the JSON as \\\\.
    for (const char *main : {"../x.js", "/abs.js", "a:\\\\x.js", "..\\\\x.js"}) {
        const auto json = QStringLiteral("{\"id\":\"m\",\"main\":\"%1\"}").arg(QString::fromUtf8(main));
        error = {};
        QVERIFY2(!SourceManifest::parse(json.toUtf8(), &manifest, &error), main);
        QCOMPARE(error.kind, SourceError::Kind::BadManifest);
        QVERIFY(error.message.contains("main 必须是插件目录内的文件"));
    }
    // Dots in the middle fold to a file within the folder.
    QVERIFY(SourceManifest::parse(R"({"id":"m","main":"./a/../b.js"})", &manifest, &error));
    QCOMPARE(manifest.main, QStringLiteral("./a/../b.js"));
}

void tst_sources::manifestMinAppVersion()
{
    SourceManifest manifest;
    SourceError error;
    // One the app is as new as, and older ones, load.
    for (const char *v : {"0.1.27", "0.1.8", "0.1", "v0.1.27"}) {
        const auto json = QStringLiteral("{\"id\":\"m\",\"minAppVersion\":\"%1\"}").arg(v);
        error = {};
        QVERIFY2(SourceManifest::parse(json.toUtf8(), &manifest, &error), v);
        QCOMPARE(error.kind, SourceError::Kind::None);
    }
    // Reject a minAppVersion newer than the supported plugin API.
    for (const char *v : {"0.1.28", "0.2", "1.0", "0.1.27.1"}) {
        const auto json =
            QStringLiteral("{\"id\":\"newer\",\"name\":\"Newer\",\"minAppVersion\":\"%1\"}").arg(v);
        error = {};
        QVERIFY2(!SourceManifest::parse(json.toUtf8(), &manifest, &error), v);
        QCOMPARE(error.kind, SourceError::Kind::NeedsNewerApp);
        QVERIFY(error.message.contains("Newer"));
        QVERIFY(error.message.contains("0.1.27") || error.message.contains(v));
    }
    // What isn't a version at all is a bad manifest.
    for (const char *v : {"abc", "1.2.3-beta", "1..2", "0.1.x"}) {
        const auto json = QStringLiteral("{\"id\":\"m\",\"minAppVersion\":\"%1\"}").arg(v);
        error = {};
        QVERIFY2(!SourceManifest::parse(json.toUtf8(), &manifest, &error), v);
        QCOMPARE(error.kind, SourceError::Kind::BadManifest);
        QVERIFY(error.message.contains("minAppVersion"));
    }
}

void tst_sources::manifestPermissions()
{
    SourceManifest manifest;
    SourceError error;
    // A list of programs.
    QVERIFY(SourceManifest::parse(
        R"({"id":"m","permissions":{"network":["a.example.com"],"process":["bin/helper-*","ffmpeg"]}})",
        &manifest, &error));
    QCOMPARE(manifest.permissions.network, QStringList{"a.example.com"});
    QCOMPARE(manifest.permissions.process, (QStringList{"bin/helper-*", "ffmpeg"}));
    QVERIFY(!manifest.permissions.anyProcess());
    // true is any, false none, and null is nothing there.
    QVERIFY(SourceManifest::parse(R"({"id":"m","permissions":{"process":true}})", &manifest, &error));
    QVERIFY(manifest.permissions.anyProcess());
    QVERIFY(SourceManifest::parse(R"({"id":"m","permissions":{"process":false}})", &manifest, &error));
    QVERIFY(manifest.permissions.process.isEmpty());
    QVERIFY(SourceManifest::parse(R"({"id":"m","permissions":null})", &manifest, &error));
    QVERIFY(manifest.permissions.network.isEmpty());
    // Only a program list or true grants process permissions.
    error = {};
    QVERIFY(!SourceManifest::parse(R"({"id":"m","permissions":{"process":5}})", &manifest, &error));
    QCOMPARE(error.kind, SourceError::Kind::BadManifest);
    QVERIFY(error.message.contains("process 应为程序列表"));
    error = {};
    QVERIFY(!SourceManifest::parse(R"({"id":"m","permissions":{"network":"a"}})", &manifest, &error));
    QCOMPARE(error.kind, SourceError::Kind::BadManifest);
}

void tst_sources::manifestRequestHeaders()
{
    SourceManifest manifest;
    SourceError error;
    // Hosts within the network permission, with headers that can be set.
    QVERIFY(SourceManifest::parse(
        R"({"id":"m","permissions":{"network":["*.example.com","api.other.net"]},)"
        R"("requestHeaders":[{"hosts":["api.example.com","api.other.net"],"kinds":["image"],)"
        R"("headers":{"cookie":"music-token={storage:token}","referer":"https://example.com/"}}]})",
        &manifest, &error));
    QCOMPARE(manifest.requestHeaders.size(), 1);
    // A host of a setting counts as itself; * is no host of headers'.
    error = {};
    QVERIFY(SourceManifest::parse(
        R"({"id":"m","requestHeaders":[{"hosts":["{setting:server}"],"headers":{"x":"1"}}]})",
        &manifest, &error));
    error = {};
    QVERIFY(!SourceManifest::parse(
        R"({"id":"m","requestHeaders":[{"hosts":["*"],"headers":{"x":"1"}}]})", &manifest, &error));
    QVERIFY(error.message.contains("host 不是主机名"));
    // A host outside the permission is refused, as is a bad kind or a header
    // the app won't have set.
    error = {};
    QVERIFY(!SourceManifest::parse(
        R"({"id":"m","requestHeaders":[{"hosts":["img.example.com"],"headers":{"x":"1"}}]})",
        &manifest, &error));
    QVERIFY(error.message.contains("不在网络权限内"));
    error = {};
    QVERIFY(!SourceManifest::parse(
        R"({"id":"m","permissions":{"network":["a.com"]},)"
        R"("requestHeaders":[{"hosts":["a.com"],"kinds":["video"],"headers":{"x":"1"}}]})",
        &manifest, &error));
    QVERIFY(error.message.contains("kind"));
    error = {};
    QVERIFY(!SourceManifest::parse(
        R"({"id":"m","permissions":{"network":["a.com"]},)"
        R"("requestHeaders":[{"hosts":["a.com"],"headers":{"Content-Length":"5"}}]})",
        &manifest, &error));
    QVERIFY(error.message.contains("不能设置请求头"));
    // Neither hosts nor headers is nothing to send.
    error = {};
    QVERIFY(!SourceManifest::parse(
        R"({"id":"m","requestHeaders":[{"hosts":["a.com"]}]})", &manifest, &error));
    QVERIFY(error.message.contains("需要 hosts 和 headers"));
    error = {};
    QVERIFY(!SourceManifest::parse(R"({"id":"m","requestHeaders":"x"})", &manifest, &error));
    QCOMPARE(error.kind, SourceError::Kind::BadManifest);
    // A host of nothing, or with braces inside, is neither a host nor a setting.
    error = {};
    QVERIFY(!SourceManifest::parse(
        R"({"id":"m","requestHeaders":[{"hosts":["{setting:}"],"headers":{"x":"1"}}]})",
        &manifest, &error));
    error = {};
    QVERIFY(!SourceManifest::parse(
        R"({"id":"m","requestHeaders":[{"hosts":["{setting:a{b}"],"headers":{"x":"1"}}]})",
        &manifest, &error));
}

void tst_sources::manifestInfoTranslated()
{
    QTemporaryDir dir;
    writeFile(dir.filePath("plugin.json"), R"({
        "id": "demo", "name": "Example",
        "settings": [{"key": "apiKey", "label": "API Key", "help": "From your account page",
            "type": "select", "options": [{"value": "token", "label": "Token"}]}],
        "navigation": [{"title": "Charts", "page": "charts"}]
    })");
    writeFile(dir.filePath("index.js"), "");
    writeFile(dir.filePath("locales/zh-CN.json"),
        R"({"Example":"示例","API Key":"API 密钥","From your account page":"在你的账号页面获取",)"
        R"("Charts":"排行榜","Token":"令牌"})");
    SourceManifest manifest;
    SourceError error;
    QVERIFY(SourceManifest::load(dir.path(), &manifest, &error));
    const auto info = manifest.info("zh-CN");
    QCOMPARE(info.value("name"), "示例");
    const auto settings = info.value("settings").toList();
    QCOMPARE(settings.size(), 1);
    const auto setting = settings.first().toMap();
    QCOMPARE(setting.value("label"), "API 密钥");
    QCOMPARE(setting.value("help"), "在你的账号页面获取");
    QCOMPARE(setting.value("type"), "select");
    const auto options = setting.value("options").toList();
    QCOMPARE(options.first().toMap().value("label"), "令牌");
    QCOMPARE(options.first().toMap().value("value"), "token");   // values are never translated
    const auto navigation = info.value("navigation").toList();
    QCOMPARE(navigation.first().toMap().value("title"), "排行榜");
    // English says what the plugin wrote.
    QCOMPARE(manifest.info("en").value("name"), "Example");
    // host.t answers the text itself when there's no translation of it.
    QCOMPARE(manifest.text("zh-CN", "Nothing"), "Nothing");
    QCOMPARE(manifest.text("en", "Example"), "Example");
    // A locale that isn't JSON is a mistake the load reports.
    writeFile(dir.filePath("locales/zh-CN.json"), "{oops");
    error = {};
    QVERIFY(!SourceManifest::load(dir.path(), &manifest, &error));
    QCOMPARE(error.kind, SourceError::Kind::BadManifest);
    QVERIFY(error.message.contains("翻译文件"));
}

void tst_sources::manifestListenerLanguage()
{
    // 按偏好取第一个支持的基语种，中文统一用 zh-CN，否则回退英文。
    // 应用包的开发语言会影响 QLocale().name()，因此从 uiLanguages() 读用户偏好。
    const auto original = QLocale();
    QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
    QCOMPARE(SourceManifest::listenerLanguage(), QStringLiteral("zh-CN"));
    QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::Taiwan));   // 繁体也读 zh-CN
    QCOMPARE(SourceManifest::listenerLanguage(), QStringLiteral("zh-CN"));
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    QCOMPARE(SourceManifest::listenerLanguage(), QStringLiteral("en"));
    QLocale::setDefault(QLocale(QLocale::French, QLocale::France));
    QCOMPARE(SourceManifest::listenerLanguage(), QStringLiteral("en"));
    QLocale::setDefault(original);
}

void tst_sources::manifestVersionNumbers()
{
    // A tag parses when, after one lowercase v, every dot segment is a plain
    // positive number. Each segment takes a single leading sign, of which
    // only a plus may stay; a bad segment refuses the whole tag but leaves
    // the segments parsed before it in the list.
    struct Case { const char *tag; bool ok; QList<qint64> numbers; };
    const QList<Case> cases = {
        {"v1.2.3", true, {1, 2, 3}},
        {"1.2", true, {1, 2}},                          // no prefix needed
        {"007", true, {7}},                             // leading zeros fold
        {"+1", true, {1}},                              // a plus is a positive sign
        {"+1.2", true, {1, 2}},                         // every segment alone
        {"1.2.3.4.5", true, {1, 2, 3, 4, 5}},           // any count of segments
        {"9223372036854775807", true,
            {Q_INT64_C(9223372036854775807)}},          // the top of qint64 fits
        {"", false, {}},
        {"v", false, {}},                               // nothing after the prefix
        {"V1.2", false, {}},                            // only lowercase v comes off
        {"-1", false, {}},                              // a negative segment never passes
        {"+-1", false, {}},                             // a second sign is no digit
        {"+", false, {}},                               // a sign alone is nothing
        {"-", false, {}},
        {" 1", false, {}},                              // a space is no digit
        {"1 ", false, {}},                              // nor at the end
        {"1. 2", false, {1}},                           // the bad one is the second
        {"1.-2", false, {1}},                           // what parsed of it stays
        {"1..2", false, {1}},                           // an empty segment
        {"0.1.x", false, {0, 1}},                       // a non-digit segment
        {"1.2.3-beta", false, {1, 2}},                  // a labeled suffix
        {"99999999999999999999", false, {}},            // past qint64
    };
    for (const auto &c : cases) {
        // Whatever the caller had in the list is gone, whatever the outcome.
        QList<qint64> numbers {4, 5};
        const bool ok = SourceManifest::versionNumbers(QString::fromUtf8(c.tag), &numbers);
        QVERIFY2(ok == c.ok, QByteArray("versionNumbers(\"") + c.tag + "\") should return "
            + (c.ok ? "true" : "false"));
        QVERIFY2(numbers == c.numbers,
            QByteArray("numbers parsed from \"") + c.tag + "\"");
    }
    // Digits of another script (U+0661, U+0662) pass isDigit but place no
    // number, so the tag fails all the same.
    QList<qint64> numbers;
    QVERIFY(!SourceManifest::versionNumbers(QStringLiteral("\x661\x662"), &numbers));
    QVERIFY(numbers.isEmpty());
}

void tst_sources::manifestIsNewer()
{
    // Numeric versions compare by segments, then by prerelease precedence.
    // Unordered text such as commit hashes still signals a changed revision.
    struct Case { const char *latest; const char *installed; bool newer; };
    const QList<Case> cases = {
        {"v1.2.0", "v1.1.9", true},
        {"v1.10.0", "v1.9.0", true},            // by number: 10 over 9, not by text
        {"v1.1.0", "v1.2.0", false},
        {"v1.2", "1.2.0", false},               // a missing segment counts as zero
        {"1.2.1", "v1.2", true},
        {"v1.2.0", "v1.2.0", false},            // the same text is no update
        {"v1.2.3", "1.2.3", false},             // the same numbers, whatever the v
        {"+1.2", "1.1", true},                  // keep the existing numeric grammar
        {"1.+2", "1.2", false},
        {"1.0", "1.0.0.0", false},              // zeros pad out on either side
        {"abc123def456", "0123456789ab", true}, // two non-versions that differ
        {"abc123def456", "abc123def456", false},
        {"v1.0.0", "0123456789ab", true},       // a commit hash on the installed side
        {"abc", "1.0", true},                   // a tag that parses nowhere
        {"v2.0.0-beta", "v1.0.0", true},
        {"v1.0-beta", "v2.0", false},           // an older prerelease is not an update
        {"v1.0", "v1.0-beta", true},            // stable follows its prerelease
        {"v1.0-beta", "v1.0", false},
        {"v1.0-rc.2", "v1.0-rc.10", false},
        {"v1.0-rc.10", "v1.0-rc.2", true},
        {"v1.0-rc.1", "v1.0-beta.9", true},
        {"v1.0-alpha.1", "v1.0-alpha", true},
        {"v1.0-alpha", "v1.0-alpha.1", false},
        {"v1.0-alpha.2", "v1.0-alpha.beta", false}, // numeric label precedes text
        {"v1.0+build.2", "v1.0+build.1", false}, // build metadata does not order releases
        {"v1.0-rc.1+build.2", "v1.0-rc.1+build.1", false},
        {"v1.0-rc.2", "0123456789ab", true},   // a commit hash remains unordered
    };
    for (const auto &c : cases)
        QVERIFY2(SourceManifest::isNewer(QString::fromUtf8(c.latest),
                QString::fromUtf8(c.installed)) == c.newer,
            QByteArray("isNewer(\"") + c.latest + "\", \"" + c.installed + "\")");
}

void tst_sources::manifestLocalPaths()
{
    QVERIFY(SourceManifest::isLocalPath("index.js"));
    QVERIFY(SourceManifest::isLocalPath("bin/helper.js"));
    QVERIFY(SourceManifest::isLocalPath("./a/./b.js"));
    QVERIFY(SourceManifest::isLocalPath("a//b.js"));
    QVERIFY(SourceManifest::isLocalPath("a/../b.js"));   // folds to a file within
    for (const char *path : {"", "/abs.js", "../up.js", "a/../../up.js", "\\", "C:\\x.js", "a:stream"})
        QVERIFY2(!SourceManifest::isLocalPath(QString::fromUtf8(path)), path);
}

void tst_sources::storeRoundTrip()
{
    QString registry;
    {
        SourceStore store;
        QVERIFY(store.installed().isEmpty());
        writeFile(appData() + "/sources/good/plugin.json", goodManifestJson);
        writeFile(appData() + "/sources/good/index.js", "");
        QVERIFY(store.setSetting("good", "apiKey", "secret"));
        QCOMPARE(store.setting("good", "apiKey"), "secret");
        store.setGranted("good", true);
        QVERIFY(store.granted("good"));
        SourceInstalled entry;
        entry.id = "good";
        entry.name = "Good";
        entry.version = "1.0.0";
        entry.repo = "owner/repo";
        entry.installedAt = "now";
        entry.exports = QStringList{"search"};
        entry.enabled = true;
        store.registerInstalled(entry);
        store.setEnabled("good", false);
        QCOMPARE(store.installed("good").repo, "owner/repo");
        QVERIFY(!store.isEnabled("good"));
        registry = store.registryPath();
        // The registry is written whole, with everything it should say.
        QFile file(registry);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto document = QJsonDocument::fromJson(file.readAll());
        QVERIFY(document.isObject());
        QCOMPARE(document.object().value("plugins").toArray().size(), 1);
        const auto saved = document.object().value("plugins").toArray().first().toObject();
        QCOMPARE(saved.value("id"), QStringLiteral("good"));
        QCOMPARE(saved.value("repo"), QStringLiteral("owner/repo"));
        QCOMPARE(saved.value("version"), QStringLiteral("1.0.0"));
        QCOMPARE(saved.value("enabled"), false);
        QVERIFY(!saved.value("installedAt").toString().isEmpty());
        QCOMPARE(saved.value("exports").toArray().size(), 1);
    }
    // A store opened again reads the same.
    SourceStore again;
    QCOMPARE(again.setting("good", "apiKey"), "secret");
    QVERIFY(again.granted("good"));
    QCOMPARE(again.installed("good").version, "1.0.0");
    QCOMPARE(again.installed("good").exports, QStringList{"search"});
    QVERIFY(!again.isEnabled("good"));
    again.setEnabled("good", true);
    QVERIFY(again.isEnabled("good"));
    again.removeInstalled("good");
    // Its entry is forgotten; the folder on disk shows as one from nowhere.
    QCOMPARE(again.installed("good").repo, QStringLiteral("local"));
    QCOMPARE(again.setting("good", "apiKey"), "secret");   // its data stays
}

void tst_sources::storeDiscovery()
{
    SourceStore store;
    const auto sources = appData() + QStringLiteral("/sources");
    // A folder dropped in by hand is found, from nowhere and enabled.
    writeFile(sources + "/good/plugin.json", goodManifestJson);
    writeFile(sources + "/good/index.js", "");
    auto installed = store.installed();
    QCOMPARE(installed.size(), 1);
    QCOMPARE(installed.first().id, "good");
    QCOMPARE(installed.first().repo, "local");
    QCOMPARE(installed.first().version, QStringLiteral("1.0.0"));
    QVERIFY(installed.first().enabled);
    QVERIFY(store.isEnabled("good"));
    // A folder that isn't a plugin is left out; so is anything that's a dot.
    writeFile(sources + "/bad/plugin.json", "{oops");
    writeFile(sources + "/.installing-x/plugin.json", goodManifestJson);
    writeFile(sources + "/plain.txt", "x");
    installed = store.installed();
    QCOMPARE(installed.size(), 1);
    // What the listener chose stands over the scans.
    store.setEnabled("good", false);
    installed = store.installed();
    QCOMPARE(installed.size(), 1);
    QVERIFY(!installed.first().enabled);
    // A registry entry without a folder is forgotten on the next look.
    SourceInstalled ghost;
    ghost.id = "ghost";
    ghost.repo = "owner/repo";
    store.registerInstalled(ghost);
    // The next look finds no folder for it and forgets it.
    installed = store.installed();
    QCOMPARE(installed.size(), 1);
    QVERIFY(store.installed("ghost").id.isEmpty());
    // The app's own id can't be taken by a dropped-in one.
    writeFile(sources + "/local/plugin.json", R"({"id":"local","main":"x.js"})");
    writeFile(sources + "/local/x.js", "");
    installed = store.installed();
    QCOMPARE(installed.size(), 1);
    // One that broke keeps its entry, so it still knows where it came from,
    // and comes back as itself when it's fixed.
    SourceInstalled githubEntry;
    githubEntry.id = "good";
    githubEntry.repo = "owner/repo";
    githubEntry.version = "v9";
    store.registerInstalled(githubEntry);
    QFile(sources + "/good/plugin.json").remove();
    QVERIFY(store.installed().isEmpty());
    // The entry stays, as the registry file shows.
    QFile registryFile(store.registryPath());
    QVERIFY(registryFile.open(QIODevice::ReadOnly));
    const auto registry = QJsonDocument::fromJson(registryFile.readAll()).object();
    QCOMPARE(registry.value("plugins").toArray().size(), 1);
    QCOMPARE(registry.value("plugins").toArray().first().toObject().value("repo"),
        QStringLiteral("owner/repo"));
    writeFile(sources + "/good/plugin.json", goodManifestJson);
    installed = store.installed();
    QCOMPARE(installed.size(), 1);
    QCOMPARE(installed.first().repo, QStringLiteral("owner/repo"));
}

void tst_sources::storeCommunityConfig()
{
    {
        SourceStore store;
        SourceGitHub::Config config;
        config.apiBase = "https://mirror.example/https://api.github.com";
        config.downloadBase = "https://mirror.example/https://github.com";
        config.token = "secret";
        store.setCommunityConfig(config);
        QCOMPARE(store.github()->config().apiBase, config.apiBase);
        QCOMPARE(store.github()->config().downloadBase, config.downloadBase);
        QCOMPARE(store.github()->config().token, QStringLiteral("secret"));
    }
    SourceStore again;
    QCOMPARE(again.communityConfig().token, QStringLiteral("secret"));
    QCOMPARE(again.communityConfig().apiBase,
        QStringLiteral("https://mirror.example/https://api.github.com"));
    // Empty bases mean the defaults.
    SourceGitHub::Config cleared;
    again.setCommunityConfig(cleared);
    QCOMPARE(again.github()->config().apiBase, SourceGitHub::defaultApiBase());
    QCOMPARE(again.github()->config().downloadBase, SourceGitHub::defaultDownloadBase());
}

void tst_sources::storeCommunityCache()
{
    GitHubStub stub;
    QList<QByteArray> items;
    for (int i = 0; i < 30; ++i)
        items.append(R"({"full_name":"a/p","name":"p","owner":{"login":"a"}})");
    stub.searchAnswer = R"({"total_count":31,"items":[)" + joined(items) + "]}";
    SourceStore store;
    store.setCommunityConfig(SourceGitHub::Config{stub.base(), stub.base(), ""});
    SourceError error;
    SourceCommunityPage page;
    spin([&](auto done) { store.community("", 1, done); },
        [&](const SourceError &e, const SourceCommunityPage p) {
            error = e;
            page = p;
        });
    SOURCE_OK(error);
    QCOMPARE(page.listings.size(), 30);
    QVERIFY(page.more);
    QCOMPARE(stub.requests.size(), 1);
    QVERIFY(stub.requests.first().path.startsWith("/search/repositories?"));
    QVERIFY(stub.requests.first().path.contains("sort=stars"));
    QVERIFY(stub.requests.first().path.contains("page=1"));
    // The cache answers within the hour: nothing is asked again.
    spin([&](auto done) { store.community("", 1, done); },
        [&](const SourceError &e, const SourceCommunityPage p) {
            error = e;
            page = p;
        });
    SOURCE_OK(error);
    QCOMPARE(stub.requests.size(), 1);
    QCOMPARE(page.listings.size(), 30);
    // Another page goes to GitHub, with what was searched for.
    spin([&](auto done) { store.community(" radio ", 2, done); },
        [&](const SourceError &e, const SourceCommunityPage p) {
            error = e;
            page = p;
        });
    QCOMPARE(stub.requests.size(), 2);
    QVERIFY(stub.requests.last().path.contains("page=2"));
    const auto url = QUrl(QStringLiteral("http://x") + stub.requests.last().path);
    QCOMPARE(QUrlQuery(url.query()).queryItemValue("q"),
        QStringLiteral("radio topic:mygo-music-plugin archived:false"));
    // Forgetting it sends the same ask again.
    store.clearCommunityCache();
    spin([&](auto done) { store.community("", 1, done); },
        [&](const SourceError &e, const SourceCommunityPage) { error = e; });
    QCOMPARE(stub.requests.size(), 3);
}

void tst_sources::permissionsGrown()
{
    const SourcePermissions none;
    SourcePermissions had;
    had.network = QStringList{"api.example.com"};
    had.process = QStringList{"ffmpeg"};
    SourcePermissions wants;
    wants.network = had.network;
    wants.process = had.process;
    QVERIFY(!SourceManifest::permissionsGrown(none, none));
    QVERIFY(!SourceManifest::permissionsGrown(had, wants));
    wants.network.append("api.other.net");
    QVERIFY(SourceManifest::permissionsGrown(had, wants));
    wants.network = had.network;
    wants.process.append("bin/helper-*");
    QVERIFY(SourceManifest::permissionsGrown(had, wants));
    // * has all of everything.
    SourcePermissions starred;
    starred.network = QStringList{"*"};
    starred.process = QStringList{"*"};
    QVERIFY(!SourceManifest::permissionsGrown(starred, wants));
    QVERIFY(SourceManifest::permissionsGrown(had, starred));
    QVERIFY(SourceManifest::permissionsGrown(none, starred));
    QVERIFY(!SourceManifest::permissionsGrown(starred, starred));
}

void tst_sources::permissionsReach()
{
    SourcePermissions permissions;
    permissions.network = QStringList{"*.example.com", "api.other.net"};
    QVERIFY(SourceManifest::reaches(permissions, "api.example.com"));
    QVERIFY(SourceManifest::reaches(permissions, "a.b.example.com"));
    QVERIFY(SourceManifest::reaches(permissions, "api.other.net"));
    QVERIFY(!SourceManifest::reaches(permissions, "example.com"));   // a domain isn't below its wildcard
    QVERIFY(!SourceManifest::reaches(permissions, "other.net"));
    SourcePermissions any;
    any.network = QStringList{"*"};
    QVERIFY(SourceManifest::reaches(any, "anything.net"));
    QVERIFY(SourceManifest::coversPattern(permissions, "*.a.example.com"));
    QVERIFY(SourceManifest::coversPattern(permissions, "api.example.com"));
    QVERIFY(!SourceManifest::coversPattern(permissions, "*"));
}

void tst_sources::zipSafety()
{
    QTemporaryDir dir;
    int unzipAt = 0;
    const auto unzip = [&](const QByteArray &bytes, SourceLimits limits = {}) {
        // The archive is a file on disk, as one arrives from a download, and
        // each goes into a folder of its own: one refused may have unpacked
        // what came before the reason to refuse it.
        const auto path = dir.filePath(QStringLiteral("archive-%1.zip").arg(++unzipAt));
        writeFile(path, bytes);
        SourceError error;
        const auto where = dir.filePath(QStringLiteral("out-%1").arg(unzipAt));
        const bool ok = SourceArchive::unzip(path, where, &error, limits);
        return qMakePair(ok, error);
    };
    // One writing outside the folder, an absolute path, a parent, a drive, a
    // backslash, an empty name: none of it lands anywhere.
    for (const char *name : {"../../escaped", "/etc/passwd", "..", "a/../../b", "C:\\x", "a\\..\\b", ""}) {
        const auto result =
            unzip(makeZip({zipped(QString::fromUtf8(name), "x"), zipped("plugin.json", goodManifestJson)}));
        QVERIFY2(!result.first, name);
        QVERIFY2(result.second.kind == SourceError::Kind::UnsafeArchive,
            qPrintable(QStringLiteral("%1: %2").arg(name, result.second.message)));
        QVERIFY(!QFileInfo::exists(dir.filePath("escaped")));
    }
    // A link in it, however it's said, is refused.
    auto result = unzip(makeZip({zipped("plugin.json", goodManifestJson), zippedLink("l", "/etc/passwd")}));
    QVERIFY(!result.first);
    QCOMPARE(result.second.kind, SourceError::Kind::UnsafeArchive);
    // Too much in one zip, in its entries, or unpacked.
    result = unzip(makeZip({zipped("big", QByteArray(3000, 'x'))}), SourceLimits{10000, 100, 100});
    QVERIFY(!result.first);
    QCOMPARE(result.second.kind, SourceError::Kind::TooLarge);
    result = unzip(makeZip({zipped("a", "x"), zipped("b", "y")}), SourceLimits{10000, 10000, 1});
    QVERIFY(!result.first);
    QCOMPARE(result.second.kind, SourceError::Kind::TooLarge);
    result = unzip(makeZip({zipped("a", "x")}), SourceLimits{1, 10000, 10});
    QVERIFY(!result.first);
    QCOMPARE(result.second.kind, SourceError::Kind::TooLarge);
    // Twice the same entry, or one that differs only in case, is refused.
    result = unzip(makeZip({zipped("a", "x"), zipped("a", "y")}));
    QVERIFY(!result.first);
    result = unzip(makeZip({zipped("A", "x"), zipped("a", "y")}));
    QVERIFY(!result.first);
    // An entry whose CRC its data doesn't have is corrupt.
    auto broken = makeZip({zipped("a", "hello"), zipped("plugin.json", goodManifestJson)});
    const int central = broken.indexOf(QByteArrayLiteral("PK\x01\x02"));
    QVERIFY(central > 0);
    broken[central + 16] = char(broken.at(central + 16) ^ 0x40);   // its CRC is at 16
    result = unzip(broken);
    QVERIFY(!result.first);
    QVERIFY(result.second.message.contains("校验不符"));
    // What isn't a zip, or ends in the middle, isn't one.
    result = unzip("not a zip");
    QVERIFY(!result.first);
    QCOMPARE(result.second.kind, SourceError::Kind::UnsafeArchive);
    result = unzip(broken.left(broken.size() - 8));
    QVERIFY(!result.first);
    QCOMPARE(result.second.kind, SourceError::Kind::UnsafeArchive);
    // A folder that already holds something isn't unpacked into.
    writeFile(dir.filePath("full/there"), "x");
    {
        writeFile(dir.filePath("archive-full.zip"), makeZip({zipped("a", "x")}));
        SourceError error;
        QVERIFY(!SourceArchive::unzip(dir.filePath("archive-full.zip"), dir.filePath("full"), &error));
        QCOMPARE(error.kind, SourceError::Kind::Io);
    }
}

void tst_sources::zipUnpacks()
{
    QTemporaryDir dir;
    writeFile(dir.filePath("archive.zip"), makeZip({
        zipped("plugin.json", goodManifestJson),
        zipped("index.js", "export function suggest() { return [\"hi\"]; }"),
        zipped("bin/tool", "#!/bin/sh\n", 0755),
        zippedDir("bin"),
        zippedDir("empty/"),
    }));
    const auto out = dir.filePath("out");
    SourceError error;
    QVERIFY2(SourceArchive::unzip(dir.filePath("archive.zip"), out, &error),
        qPrintable(error.message));
    SOURCE_OK(error);
    QFile plugin(out + "/plugin.json");
    QVERIFY(plugin.open(QIODevice::ReadOnly));
    QCOMPARE(plugin.readAll(), QByteArray(goodManifestJson));
    QFile tool(out + "/bin/tool");
    QVERIFY(tool.open(QIODevice::ReadOnly));
    QCOMPARE(tool.readAll(), QByteArray("#!/bin/sh\n"));
    QVERIFY(tool.permissions() & QFileDevice::ExeOwner);
    QVERIFY(tool.permissions() & QFileDevice::ExeGroup);
    QFile entry(out + "/index.js");
    QVERIFY(entry.open(QIODevice::ReadOnly));
    QVERIFY(!(entry.permissions() & QFileDevice::ExeOwner));
    QVERIFY(QFileInfo(out + "/empty").isDir());
    // Nothing wrote itself outside.
    QVERIFY(!QFileInfo::exists(dir.filePath("plugin.json")));

    // A folder and a file of a zip made on Windows are read by their DOS bits.
    ZipEntry dos = zipped("run.bat", "@echo off\r\n");
    dos.madeBy = 0;
    dos.attributes = 0x20;
    writeFile(dir.filePath("dos.zip"),
        makeZip({dos, zippedDir("folder", 0), zipped("plugin.json", goodManifestJson)}));
    QVERIFY2(SourceArchive::unzip(dir.filePath("dos.zip"), out + "-dos", &error),
        qPrintable(error.message));
    QVERIFY(QFileInfo(out + "-dos/folder").isDir());
    QFile batch(out + "-dos/run.bat");
    QVERIFY(batch.open(QIODevice::ReadOnly));
    QVERIFY(!(batch.permissions() & QFileDevice::ExeOwner));
}

void tst_sources::copyFolderSafety()
{
    QTemporaryDir dir;
    const auto root = dir.filePath("good");
    writeFile(root + "/plugin.json", goodManifestJson);
    writeFile(root + "/index.js", "");
    writeFile(root + "/bin/tool", "#!/bin/sh\n");
    QFile::setPermissions(root + "/bin/tool", QFileDevice::ReadOwner | QFileDevice::WriteOwner
        | QFileDevice::ExeOwner | QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther);
    writeFile(root + "/.git/HEAD", "ref: refs/heads/main\n");
    // A link in the folder is refused.
    if (QFile::link(root + "/index.js", root + "/l")) {
        SourceError error;
        QVERIFY(!SourceArchive::copyFolder(root, dir.filePath("out"), &error));
        QCOMPARE(error.kind, SourceError::Kind::UnsafeArchive);
        QFile(root + "/l").remove();
    }
    // What's hidden stays behind; the program stays executable.
    SourceError error;
    QVERIFY(SourceArchive::copyFolder(root, dir.filePath("clean"), &error));
    SOURCE_OK(error);
    QVERIFY(QFileInfo(dir.filePath("clean/bin/tool")).isFile());
    QVERIFY(QFile(dir.filePath("clean/bin/tool")).permissions() & QFileDevice::ExeOwner);
    QVERIFY(!QFileInfo(dir.filePath("clean/.git")).exists());
    // Too many files, and too much in them, are refused.
    SourceLimits limits;
    limits.files = 1;
    QVERIFY(!SourceArchive::copyFolder(root, dir.filePath("out-small"), &error, limits));
    QCOMPARE(error.kind, SourceError::Kind::TooLarge);
    limits = SourceLimits{};
    limits.unpacked = 4;
    QVERIFY(!SourceArchive::copyFolder(root, dir.filePath("out-small2"), &error, limits));
    QCOMPARE(error.kind, SourceError::Kind::TooLarge);
    // Not a folder says so.
    QVERIFY(!SourceArchive::copyFolder(dir.filePath("none"), dir.filePath("out2"), &error));
    QCOMPARE(error.kind, SourceError::Kind::BadInput);
    // A folder that isn't empty is refused, as unzip's target is.
    writeFile(dir.filePath("full/there"), "x");
    QVERIFY(!SourceArchive::copyFolder(root, dir.filePath("full"), &error));
    QCOMPARE(error.kind, SourceError::Kind::Io);
}

void tst_sources::pluginRootFinds()
{
    QTemporaryDir dir;
    SourceError error;
    // Nowhere: it says what's wrong.
    QVERIFY(SourceArchive::pluginRoot(dir.path(), &error).isEmpty());
    QCOMPARE(error.kind, SourceError::Kind::BadManifest);
    // At the top.
    writeFile(dir.filePath("plugin.json"), goodManifestJson);
    QCOMPARE(SourceArchive::pluginRoot(dir.path(), &error), dir.path());
    // In the one folder there, as GitHub's archives have it.
    const auto out = dir.filePath("out");
    QDir().mkpath(out);
    writeFile(out + "/plugin.json", goodManifestJson);
    QCOMPARE(SourceArchive::pluginRoot(out, &error), out);
    QDir().mkpath(out + "/owner-repo-sha");
    QFile(out + "/plugin.json").rename(out + "/owner-repo-sha/plugin.json");
    QCOMPARE(SourceArchive::pluginRoot(out, &error), out + "/owner-repo-sha");
    // Two folders, or one without it: it's not a plugin.
    QDir().mkpath(out + "/another");
    QVERIFY(SourceArchive::pluginRoot(out, &error).isEmpty());
}

void tst_sources::installFromFolder()
{
    QTemporaryDir dir;
    const auto root = dir.filePath("good");
    writeFile(root + "/plugin.json", goodManifestJson);
    writeFile(root + "/index.js", "export function suggest() { return [\"hi\"]; }");
    writeFile(root + "/bin/tool", "#!/bin/sh\n");
    QFile::setPermissions(root + "/bin/tool", QFileDevice::ReadOwner | QFileDevice::WriteOwner
        | QFileDevice::ExeOwner | QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther);
    writeFile(root + "/.git/HEAD", "ref: refs/heads/main\n");
    const auto sources = appData() + QStringLiteral("/sources");
    SourceStore store;
    SourceInstaller installer(&store);
    SourceError error;
    SourcePending pending;
    spin([&](auto done) { installer.fetch(root, done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        });
    SOURCE_OK(error);
    QCOMPARE(pending.id, "good");
    QCOMPARE(pending.name, "Good");
    QCOMPARE(pending.version, "1.0.0");
    QCOMPARE(pending.repo, QString());
    QCOMPARE(pending.path, root);
    QCOMPARE(pending.manifest.permissions.network, QStringList{"api.example.com"});
    // Nothing shows before it's installed, whatever is on its way beside it.
    QVERIFY(store.installed().isEmpty());
    // Installing puts it in place, with its program runnable and its git left out.
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    const auto installed = store.installed();
    QCOMPARE(installed.size(), 1);
    QCOMPARE(installed.first().id, "good");
    QCOMPARE(installed.first().repo, "local");
    QCOMPARE(installed.first().version, QStringLiteral("1.0.0"));
    QVERIFY(store.isEnabled("good"));
    QVERIFY(QFileInfo(sources + "/good/bin/tool").isFile());
    QVERIFY(QFile(sources + "/good/bin/tool").permissions() & QFileDevice::ExeOwner);
    QVERIFY(!QFileInfo(sources + "/good/.git").exists());
    // Nothing is left of the tmp.
    QCOMPARE(leftovers(sources), QStringList{"good"});
    // Installing it again replaces it, from nowhere.
    spin([&](auto done) { installer.fetch(root, done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        });
    SOURCE_OK(error);
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QCOMPARE(store.installed().size(), 1);
    // A folder that isn't a plugin says why, and nothing is left of it.
    writeFile(dir.filePath("empty/plugin.json"), "{}");
    writeFile(dir.filePath("empty/index.js"), "");
    spin([&](auto done) { installer.fetch(dir.filePath("empty"), done); },
        [&](const SourceError &e, const SourcePending) { error = e; });
    QCOMPARE(error.kind, SourceError::Kind::BadManifest);
    QCOMPARE(leftovers(sources), QStringList{"good"});
    // A path that's nothing, and one that's neither plugin nor repository.
    spin([&](auto done) { installer.fetch(dir.filePath("nowhere"), done); },
        [&](const SourceError &e, const SourcePending) { error = e; });
    QCOMPARE(error.kind, SourceError::Kind::BadInput);
    spin([&](auto done) { installer.fetch("https://example.com/a/b", done); },
        [&](const SourceError &e, const SourcePending) { error = e; });
    QCOMPARE(error.kind, SourceError::Kind::BadInput);
    QCOMPARE(leftovers(sources), QStringList{"good"});
}

void tst_sources::installFromZip()
{
    QTemporaryDir dir;
    const auto zipPath = dir.filePath("good.zip");
    writeFile(zipPath,
        makeZip({zipped("good/plugin.json", goodManifestJson), zipped("good/index.js", ""),
            zipped("good/bin/tool", "#!/bin/sh\n", 0755)}));
    SourceStore store;
    SourceInstaller installer(&store);
    SourceError error;
    SourcePending pending;
    spin([&](auto done) { installer.fetch(zipPath, done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        });
    SOURCE_OK(error);
    QCOMPARE(pending.id, "good");
    QCOMPARE(pending.path, zipPath);
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QCOMPARE(store.installed().size(), 1);
    QVERIFY(QFileInfo(appData() + "/sources/good/bin/tool").isFile());
}

void tst_sources::installFromGitHub()
{
    GitHubStub stub;
    stub.releaseNotFound = true;
    stub.commitAnswer = "{\"sha\":\"0123456789abcdef0123\"}";
    stub.archive = makeZip({zipped("plugin.json", goodManifestJson), zipped("index.js", "")});
    const auto sources = appData() + QStringLiteral("/sources");
    SourceStore store;
    store.setCommunityConfig(SourceGitHub::Config{stub.base(), stub.base(), ""});
    SourceInstaller installer(&store);
    // A link of ours says which repository; then it goes as one written in the field.
    const auto link = QStringLiteral("mygo-music://install-plugin?repo=owner/repo");
    SourceError error;
    SourcePending pending;
    spin([&](auto done) { installer.fetch(link, done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        });
    SOURCE_OK(error);
    QCOMPARE(pending.version, "0123456789ab");   // no release: the latest commit
    QCOMPARE(pending.repo, "owner/repo");
    QCOMPARE(pending.manifest.permissions.network, QStringList{"api.example.com"});
    // The API was asked as GitHub is asked: of the release, then of the commit,
    // then for the zipball of it.
    QCOMPARE(stub.requests.size(), 3);
    QVERIFY(stub.requests.at(0).path.endsWith("/repos/owner/repo/releases/latest"));
    QVERIFY(stub.requests.at(1).path.endsWith("/repos/owner/repo/commits/HEAD"));
    QVERIFY(stub.requests.at(2).path.endsWith("/repos/owner/repo/zipball/0123456789abcdef0123"));
    // Installing says where it's from.
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QCOMPARE(store.installed().size(), 1);
    QCOMPARE(store.installed("good").repo, QStringLiteral("owner/repo"));
    QCOMPARE(store.installed("good").version, QStringLiteral("0123456789ab"));
    QVERIFY(QFileInfo(sources + "/good/plugin.json").isFile());

    // Checking one, and all of them, finds what the repository has now, which
    // the update takes without asking GitHub again.
    stub.commitAnswer = "{\"sha\":\"fedcba9876543210fedcba9876543210\"}";
    spin([&](auto done) { installer.checkUpdate("good", done); },
        [&](const SourceError &e, const SourceRelease r) {
            error = e;
            QCOMPARE(r.version, QStringLiteral("fedcba987654"));
        });
    SOURCE_OK(error);
    QVariantList updates;
    spin([&](auto done) { installer.checkUpdates(done); },
        [&](const SourceError &e, const QVariantList list) {
            error = e;
            updates = list;
        });
    SOURCE_OK(error);
    QCOMPARE(updates.size(), 1);
    QCOMPARE(updates.first().toMap().value("new"), QStringLiteral("fedcba987654"));
    spin([&](auto done) { installer.update("good", done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            QCOMPARE(p.id, "good");
            QVERIFY(!p.permissionsGrown);   // nothing more is asked
        });
    SOURCE_OK(error);
    QCOMPARE(store.installed("good").version, QStringLiteral("fedcba987654"));
    // The update replaced the whole folder: what the old had is gone.
    QCOMPARE(leftovers(sources + "/good"), (QStringList{"index.js", "plugin.json"}));

    // An update asking for more than the listener allowed asks again first,
    // and nothing is in place until they say so.
    stub.archive = makeZip({zipped("plugin.json",
        R"({"id":"good","name":"Good","version":"2.0.0",)"
        R"("permissions":{"network":["api.example.com","api.other.net"]}})"),
        zipped("index.js", "")});
    spin([&](auto done) { installer.update("good", done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
            QCOMPARE(p.id, "good");
            QVERIFY(p.permissionsGrown);
        });
    SOURCE_OK(error);
    QCOMPARE(store.installed("good").version, QStringLiteral("fedcba987654"));
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QCOMPARE(store.installed("good").version, QStringLiteral("fedcba987654"));
    QCOMPARE(store.installed("good").repo, QStringLiteral("owner/repo"));

    // A repository that's nothing says there's none.
    stub.commitNotFound = true;
    spin([&](auto done) { installer.fetch("owner/repo", done); },
        [&](const SourceError &e, const SourcePending) { error = e; });
    QCOMPARE(error.kind, SourceError::Kind::NoRepo);
    QCOMPARE(leftovers(sources), QStringList{"good"});
}

void tst_sources::installRefusesBadArchives()
{
    const QList<QByteArray> archives = {
        // A file outside the plugin.
        makeZip({zipped("../../escaped", "x"), zipped("plugin.json", goodManifestJson),
            zipped("index.js", "")}),
        // A link in it.
        makeZip({zipped("plugin.json", goodManifestJson), zippedLink("l", "/etc/passwd"),
            zipped("index.js", "")}),
        // Nothing that's a plugin.
        makeZip({zipped("README.md", "hello")}),
        // The app's own id, or one that names a path.
        makeZip({zipped("plugin.json", R"({"id":"local"})"), zipped("index.js", "")}),
        makeZip({zipped("plugin.json", R"({"id":"../up"})"), zipped("index.js", "")}),
    };
    for (const auto &zip : archives) {
        GitHubStub stub;
        stub.archive = zip;
        SourceStore store;
        store.setCommunityConfig(SourceGitHub::Config{stub.base(), stub.base(), ""});
        SourceInstaller installer(&store);
        SourceError error;
        // No release, so it's the latest commit, whose zipball is the bad archive.
        stub.releaseNotFound = true;
        stub.commitAnswer = "{\"sha\":\"0123456789abcdef0123\"}";
        spin([&](auto done) { installer.fetch("owner/repo", done); },
            [&](const SourceError &e, const SourcePending) { error = e; });
        QVERIFY2(!error.ok(), error.message.toUtf8());
        QVERIFY(leftovers(appData() + "/sources").isEmpty());
        QVERIFY(!QFileInfo::exists(appData() + "/escaped"));
    }
}

void tst_sources::installWontTakeAnothersName()
{
    GitHubStub stub;
    stub.releaseAnswer = R"({"tag_name":"v1","zipball_url":")" + stub.base().toUtf8()
        + R"(/zip","assets":[]})";
    stub.archive = makeZip({zipped("plugin.json", goodManifestJson), zipped("index.js", "")});
    SourceStore store;
    store.setCommunityConfig(SourceGitHub::Config{stub.base(), stub.base(), ""});
    SourceInstaller installer(&store);
    SourceError error;
    SourcePending pending;
    spin([&](auto done) { installer.fetch("owner/repo", done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        });
    SOURCE_OK(error);
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    // One from this machine can't take its name, and with it what it signed in to.
    QTemporaryDir dir;
    const auto root = dir.filePath("good");
    writeFile(root + "/plugin.json", goodManifestJson);
    writeFile(root + "/index.js", "");
    spin([&](auto done) { installer.fetch(root, done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        });
    SOURCE_OK(error);
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    QVERIFY(!error.ok());
    QVERIFY(error.message.contains("已安装了叫 good 的来源"));
    // The one from GitHub stays, as it was.
    QCOMPARE(store.installed("good").repo, QStringLiteral("owner/repo"));
    QVERIFY(QFileInfo(appData() + "/sources/good/plugin.json").isFile());
    QCOMPARE(leftovers(appData() + "/sources"), QStringList{"good"});
}

void tst_sources::updateKeepsData()
{
    QTemporaryDir dir;
    const auto root = dir.filePath("good");
    writeFile(root + "/plugin.json", goodManifestJson);
    writeFile(root + "/index.js", "");
    writeFile(root + "/old-only", "x");
    SourceStore store;
    SourceInstaller installer(&store);
    SourceError error;
    SourcePending pending;
    spin([&](auto done) { installer.fetch(root, done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        });
    SOURCE_OK(error);
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QVERIFY(store.setSetting("good", "kept", "yes"));
    // The new version brings a file of its own, and the old one's file goes.
    writeFile(root + "/plugin.json",
        R"({"id":"good","name":"Good","version":"2.0.0","main":"code.js"})");
    QFile(root + "/index.js").rename(root + "/code.js");
    QFile(root + "/old-only").remove();
    writeFile(root + "/new-file", "y");
    spin([&](auto done) { installer.fetch(root, done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        });
    SOURCE_OK(error);
    QCOMPARE(pending.version, "2.0.0");
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QCOMPARE(store.setting("good", "kept"), "yes");   // its settings stay
    QCOMPARE(store.installed("good").version, QStringLiteral("2.0.0"));
    QVERIFY(QFileInfo(appData() + "/sources/good/new-file").isFile());
    QVERIFY(!QFileInfo(appData() + "/sources/good/old-only").exists());
    QVERIFY(QFileInfo(appData() + "/sources/good/code.js").isFile());
    // A source from this machine isn't updated from GitHub.
    spin([&](auto done) { installer.update("good", done); },
        [&](const SourceError &e, const SourcePending) { error = e; });
    QCOMPARE(error.kind, SourceError::Kind::BadInput);
    spin([&](auto done) { installer.checkUpdate("good", done); },
        [&](const SourceError &e, const SourceRelease) { error = e; });
    QCOMPARE(error.kind, SourceError::Kind::BadInput);
}

void tst_sources::uninstallRemovesAll()
{
    QTemporaryDir dir;
    const auto root = dir.filePath("good");
    writeFile(root + "/plugin.json", goodManifestJson);
    writeFile(root + "/index.js", "");
    SourceStore store;
    SourceInstaller installer(&store);
    SourceError error;
    SourcePending pending;
    spin([&](auto done) { installer.fetch(root, done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        });
    SOURCE_OK(error);
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QVERIFY(store.setSetting("good", "x", "y"));
    // Taking it out leaves nothing of it: not its package, not its data.
    spin([&](auto done) { installer.uninstall("good", done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QVERIFY(!QFileInfo::exists(appData() + "/sources/good"));
    QVERIFY(!QFileInfo::exists(appData() + "/source-data/good"));
    QVERIFY(!QFileInfo::exists(appData() + "/source-erased/good"));
    QVERIFY(store.installed("good").id.isEmpty());
    // Removing what's not there is no error.
    spin([&](auto done) { installer.uninstall("good", done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
}

void tst_sources::parseRepoForms()
{
    // Every way of naming a repository comes down to owner/repo, spelled as
    // it was given.
    struct Form { const char *input; const char *repo; };
    const QList<Form> forms = {
        {"owner/repo", "owner/repo"},
        {"  owner/repo  ", "owner/repo"},                       // whitespace aside
        {"https://github.com/owner/repo", "owner/repo"},
        {"https://github.com/owner/repo.git", "owner/repo"},    // the .git comes off
        {"owner/repo.git", "owner/repo"},                       // no host needed for that
        {"owner/repo.GIT", "owner/repo"},                       // the suffix folds case
        {"owner/repo.git/", "owner/repo"},                      // a slash before the suffix
        {"github.com/owner/repo/", "owner/repo"},               // no scheme, trailing slash
        {"HTTPS://GitHub.com/owner/repo", "owner/repo"},        // prefixes fold case
        {"http://github.com/owner/repo", "owner/repo"},         // plain http too
        {"https://www.github.com/o-1/r_2.x", "o-1/r_2.x"},      // www., and marks in names
        {"www.github.com/owner/repo", "owner/repo"},            // a bare www. host
        {"https://github.com/owner/repo/tree/main/src", "owner/repo"},   // page path goes
        {"https://github.com/owner/repo/releases/tag/v1", "owner/repo"},
        {"https://github.com/owner/repo?tab=readme#install", "owner/repo"},  // query, anchor
        {"git@github.com:owner/repo.git", "owner/repo"},        // the scp-style form
        {"Owner/Repo", "Owner/Repo"},                           // the spelling stays
        {".dot/repo", ".dot/repo"},                             // a leading dot is a name
    };
    for (const auto &form : forms) {
        const auto repo = SourceInstaller::parseRepo(QString::fromUtf8(form.input));
        QVERIFY2(repo == QLatin1String(form.repo),
            QByteArray("parseRepo(\"") + form.input + "\") gave \"" + repo.toUtf8() + "\"");
    }
    // What names no repository of one owner and one name is refused as bad
    // input, by the kind and the empty result alike.
    for (const char *input : {"", "owner", "a/b/c", "https://example.com/demo",
            "https://example.com/a/b", "http://example.com/demo",
            "https://www.example.com/demo", "www.example.com/demo",
            "https://github.com.evil.test/owner/repo",
            "https://gitlab.com/a/b", "https://github.com/owner", "https://github.com/",
            "../x", "a/..", "a../b", "a/..b", "owner/repo//", "owner/repo.git/x",
            "github.com/owner/", "git@github.com:owner/repo/tree/x"}) {
        SourceError error;
        const auto repo = SourceInstaller::parseRepo(QString::fromUtf8(input), &error);
        QVERIFY2(repo.isEmpty(), input);
        QVERIFY2(error.kind == SourceError::Kind::BadInput, input);
    }
    // The refusal says which text it was, trimmed the way it was taken in,
    // with nothing more to tell.
    SourceError error;
    QVERIFY(SourceInstaller::parseRepo(QStringLiteral("  https://example.com/a/b "), &error)
        .isEmpty());
    QCOMPARE(error.message, QStringLiteral("不是 GitHub 的仓库：https://example.com/a/b"));
    QVERIFY(error.detail.isEmpty());
    QVERIFY(SourceInstaller::parseRepo(QString(), &error).isEmpty());
    QCOMPARE(error.message, QStringLiteral("不是 GitHub 的仓库："));
    // Without an error sink the answer is just empty all the same.
    QVERIFY(SourceInstaller::parseRepo(QStringLiteral("a/b/c")).isEmpty());
    // The install links of both schemes, and what isn't one.
    QCOMPARE(SourceInstaller::linkRepo("mygo-music://install-plugin?repo=owner/repo"),
        QStringLiteral("owner/repo"));
    QCOMPARE(SourceInstaller::linkRepo("wanmusic://install-plugin?repo=owner/repo"),
        QStringLiteral("owner/repo"));
    QCOMPARE(SourceInstaller::linkRepo("mygo-music:install-plugin?repo=a/b"), QStringLiteral("a/b"));
    QVERIFY(SourceInstaller::linkRepo("mygo-music://other-action?repo=a/b").isEmpty());
    QVERIFY(SourceInstaller::linkRepo("https://github.com/owner/repo").isEmpty());
    QVERIFY(SourceInstaller::isInstallLink("wanmusic://install-plugin?repo=a/b"));
}

void tst_sources::checkUpdatesMultiple()
{
    GitHubStub stub;
    stub.releaseAnswer = R"({"tag_name":"3.0","zipball_url":"https://github.com/a/b/archive.zip"})";
    SourceStore store;
    store.setCommunityConfig({stub.base(), stub.base(), {}});
    for (const auto &id : {QStringLiteral("alpha"), QStringLiteral("beta")}) {
        writeFile(store.pluginDir(id) + QStringLiteral("/plugin.json"),
                  QStringLiteral(R"({"id":"%1","name":"%1","main":"index.js"})")
                      .arg(id).toUtf8());
        writeFile(store.pluginDir(id) + QStringLiteral("/index.js"), {});
        SourceInstalled entry;
        entry.id = entry.name = id;
        entry.repo = id + QStringLiteral("/source");
        entry.version = id == QLatin1String("alpha") ? QStringLiteral("1.0") : QStringLiteral("3.0");
        store.registerInstalled(entry);
    }
    SourceInstaller installer(&store);
    QVariantList updates;
    SourceError error;
    int calls = 0;
    spin([&](auto done) { installer.checkUpdates(done); },
         [&](const SourceError &e, const QVariantList &list) {
             ++calls;
             error = e;
             updates = list;
         });
    SOURCE_OK(error);
    QCOMPARE(calls, 1);
    QCOMPARE(stub.requests.size(), 2);
    QCOMPARE(updates.size(), 2);
    QCOMPARE(updates.at(0).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("alpha"));
    QCOMPARE(updates.at(0).toMap().value(QStringLiteral("new")).toString(), QStringLiteral("3.0"));
    QCOMPARE(updates.at(1).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("beta"));
    QVERIFY(!updates.at(1).toMap().contains(QStringLiteral("new")));

    stub.statusByPath.insert(QStringLiteral("/repos/alpha/source/releases/latest"), 500);
    updates.clear();
    spin([&](auto done) { installer.checkUpdates(done); },
         [&](const SourceError &e, const QVariantList &list) {
             ++calls;
             error = e;
             updates = list;
         });
    QCOMPARE(calls, 2);
    QCOMPARE(error.kind, SourceError::Kind::Http);
    QCOMPARE(updates.size(), 2);
    QCOMPARE(updates.at(0).toMap().value(QStringLiteral("error")).toString(),
             SourceError::kindName(error.kind));
    QCOMPARE(updates.at(1).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("beta"));
    QVERIFY(!updates.at(1).toMap().contains(QStringLiteral("error")));

    stub.statusByPath.clear();
    stub.statusByPath.insert(QStringLiteral("/repos/beta/source/releases/latest"), 500);
    updates.clear();
    spin([&](auto done) { installer.checkUpdates(done); },
         [&](const SourceError &e, const QVariantList &list) {
             ++calls;
             error = e;
             updates = list;
         });
    QCOMPARE(calls, 3);
    QCOMPARE(error.kind, SourceError::Kind::Http);
    QCOMPARE(updates.size(), 2);
    QCOMPARE(updates.at(0).toMap().value(QStringLiteral("new")).toString(), QStringLiteral("3.0"));
    QCOMPARE(updates.at(1).toMap().value(QStringLiteral("error")).toString(),
             SourceError::kindName(error.kind));
    QTest::qWait(30);
    QCOMPARE(calls, 3);
}

void tst_sources::checkUpdatesCancellation()
{
    GitHubStub stub;
    stub.hang = true;
    stub.releaseAnswer = R"({"tag_name":"3.0","zipball_url":"https://github.com/a/b/archive.zip"})";
    SourceStore store;
    store.setCommunityConfig({stub.base(), stub.base(), {}});
    for (const auto &id : {QStringLiteral("alpha"), QStringLiteral("beta")}) {
        writeFile(store.pluginDir(id) + QStringLiteral("/plugin.json"),
                  QStringLiteral(R"({"id":"%1","name":"%1","main":"index.js"})")
                      .arg(id).toUtf8());
        writeFile(store.pluginDir(id) + QStringLiteral("/index.js"), {});
        SourceInstalled entry;
        entry.id = entry.name = id;
        entry.repo = id + QStringLiteral("/source");
        entry.version = QStringLiteral("1.0");
        store.registerInstalled(entry);
    }
    SourceInstaller installer(&store);
    SourceError error;
    QVariantList updates;
    int calls = 0;
    installer.checkUpdates([&](const SourceError &e, const QVariantList &list) {
        error = e;
        updates = list;
        ++calls;
    });
    QTRY_COMPARE(stub.requests.size(), 1);
    stub.hang = false;
    store.github()->cancelAll();
    QTRY_COMPARE(calls, 1);
    QCOMPARE(error.kind, SourceError::Kind::Cancelled);
    QCOMPARE(stub.requests.size(), 1);
    QCOMPARE(updates.size(), 2);
    QCOMPARE(updates.at(0).toMap().value(QStringLiteral("error")).toString(),
             SourceError::kindName(SourceError::Kind::Cancelled));
    QCOMPARE(updates.at(1).toMap().value(QStringLiteral("error")).toString(),
             SourceError::kindName(SourceError::Kind::Cancelled));
    QTest::qWait(30);
    QCOMPARE(calls, 1);
}

void tst_sources::checkUpdatesOwnerGone()
{
    GitHubStub stub;
    stub.hang = true;
    SourceStore store;
    store.setCommunityConfig({stub.base(), stub.base(), {}});
    writeFile(store.pluginDir(QStringLiteral("alpha")) + QStringLiteral("/plugin.json"),
              R"({"id":"alpha","name":"alpha","main":"index.js"})");
    writeFile(store.pluginDir(QStringLiteral("alpha")) + QStringLiteral("/index.js"), {});
    SourceInstalled entry;
    entry.id = entry.name = QStringLiteral("alpha");
    entry.repo = QStringLiteral("alpha/source");
    entry.version = QStringLiteral("1.0");
    store.registerInstalled(entry);
    int calls = 0;
    auto installer = std::make_unique<SourceInstaller>(&store);
    installer->checkUpdates([&](const SourceError &, const QVariantList &) { ++calls; });
    QTRY_COMPARE(stub.requests.size(), 1);
    installer.reset();
    store.github()->cancelAll();
    QTest::qWait(30);
    QCOMPARE(calls, 0);

    installer = std::make_unique<SourceInstaller>(&store);
    installer->checkUpdate(QStringLiteral("alpha"),
        [&](const SourceError &, const SourceRelease &) { ++calls; });
    QTRY_COMPARE(stub.requests.size(), 2);
    installer.reset();
    store.github()->cancelAll();
    QTest::qWait(30);
    QCOMPARE(calls, 0);
}

void tst_sources::eraseHost()
{
    QTemporaryDir dir;
    const auto sources = appData() + QStringLiteral("/sources");
    // A TypeScript entry, which only the host can bring to JavaScript.
    const auto root = dir.filePath("good");
    writeFile(root + "/plugin.json",
        R"({"id":"good","name":"Good","main":"index.ts","version":"1.0.0"})");
    writeFile(root + "/index.ts", "export function suggest() { return []; }");
    QFile entryFile(root + "/index.ts");
    QVERIFY(entryFile.open(QIODevice::ReadOnly));
    const auto sha = SourceStore::erasedSha(entryFile.readAll());
    SourceStore store;
    SourceInstaller installer(&store);
    installer.setHostProgram(m_scripts->filePath("erase-ok"));
    SourceError error;
    SourcePending pending;
    spin([&](auto done) { installer.fetch(root, done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        });
    SOURCE_OK(error);
    QCOMPARE(pending.id, "good");
    spin([&](auto done) { installer.confirm(pending.handle, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    // What the host erased went under the hash of the entry's bytes, saying
    // what it was asked for: the entry, by --erase, and where to write, by
    // --erase-out.
    QFile cache(appData() + "/source-erased/good/" + sha + ".js");
    QVERIFY(cache.open(QIODevice::ReadOnly));
    const auto erased = cache.readAll();
    QVERIFY(erased.contains("index.ts"));
    QVERIFY(erased.contains("--erase"));
    QVERIFY(erased.contains("--erase-out"));
    QVERIFY(erased.contains(".installing-"));   // the entry as it was unpacked
    QVERIFY(erased.contains("unpacked/index.ts"));
    // What the store reads back is what the host wrote.
    QCOMPARE(store.readErased("good", sha), erased);

    // One the host can't erase fails the install with the host's line.
    installer.setHostProgram(m_scripts->filePath("erase-fail"));
    spin([&](auto done) { installer.fetch(root, done); },
        [&](const SourceError &e, const SourcePending) { error = e; });
    QCOMPARE(error.kind, SourceError::Kind::Host);
    QCOMPARE(error.message, QStringLiteral("boom: the TypeScript is no good"));
    QCOMPARE(leftovers(sources), QStringList{"good"});

    // One that takes too long is stopped, and that fails too.
    installer.setHostProgram(m_scripts->filePath("erase-slow"));
    installer.setEraseTimeoutMs(300);
    spin([&](auto done) { installer.fetch(root, done); },
        [&](const SourceError &e, const SourcePending) { error = e; }, 10000);
    QCOMPARE(error.kind, SourceError::Kind::Host);
    QVERIFY(error.message.contains("太久"));
    // Nothing was installed by either.
    QCOMPARE(store.installed().size(), 1);

    // A host that isn't anywhere fails the install as well.
    installer.setHostProgram(m_scripts->filePath("none"));
    installer.setEraseTimeoutMs(60 * 1000);
    spin([&](auto done) { installer.fetch(root, done); },
        [&](const SourceError &e, const SourcePending) { error = e; });
    QCOMPARE(error.kind, SourceError::Kind::Host);
    // A JavaScript entry never asks for a host, so even a slow one is no wait.
    const auto jsRoot = dir.filePath("plain");
    writeFile(jsRoot + "/plugin.json", goodManifestJson);
    writeFile(jsRoot + "/index.js", "");
    installer.setHostProgram(m_scripts->filePath("erase-slow"));
    installer.setEraseTimeoutMs(300);
    spin([&](auto done) { installer.fetch(jsRoot, done); },
        [&](const SourceError &e, const SourcePending p) {
            error = e;
            pending = p;
        }, 10000);
    SOURCE_OK(error);
    QCOMPARE(pending.id, "good");
    installer.discard(pending.handle);
    QCOMPARE(leftovers(sources), QStringList{"good"});
}

void tst_sources::githubSearch()
{
    GitHubStub stub;
    stub.searchAnswer = R"({"total_count":3,"items":[)"
        R"({"full_name":"a/mygo-music-plugin-radio","name":"mygo-music-plugin-radio",)"
        R"("description":null,"html_url":"https://github.com/a/mygo-music-plugin-radio",)"
        R"("stargazers_count":7,"owner":{"login":"a","avatar_url":"https://avatars/a"}},)"
        R"({"full_name":"b/MyGo-Music-podcasts","name":"MyGo-Music-podcasts",)"
        R"("description":"Podcasts","stargazers_count":2,"owner":{"login":"b"}},)"
        R"({"full_name":"c/mygo-music-","name":"mygo-music-","owner":{"login":"c"}}]})";
    SourceGitHub github;
    github.setConfig({stub.base(), stub.base(), ""});
    SourceError error;
    SourceCommunityPage page;
    spin([&](auto done) { github.search(" radio ", 1, done); },
        [&](const SourceError &e, const SourceCommunityPage p) {
            error = e;
            page = p;
        });
    SOURCE_OK(error);
    QCOMPARE(page.listings.size(), 3);
    QVERIFY(!page.more);
    QCOMPARE(page.listings.at(0).repo, "a/mygo-music-plugin-radio");
    QCOMPARE(page.listings.at(0).name, "radio");
    QCOMPARE(page.listings.at(0).owner, "a");
    QCOMPARE(page.listings.at(0).avatar, QStringLiteral("https://avatars/a"));
    QCOMPARE(page.listings.at(0).stars, 7);
    QCOMPARE(page.listings.at(1).name, "podcasts");
    QCOMPARE(page.listings.at(1).description, QStringLiteral("Podcasts"));
    QCOMPARE(page.listings.at(2).name, "mygo-music-");   // a name that's only the app's stays
    QVERIFY(page.listings.at(2).url.isEmpty());
    // How the search was asked.
    const auto &request = stub.requests.first();
    QVERIFY(request.path.startsWith("/search/repositories?"));
    QVERIFY(request.path.contains("sort=stars"));
    QVERIFY(request.path.contains("per_page=30"));
    QVERIFY(request.path.contains("page=1"));
    const auto url = QUrl(QStringLiteral("http://x") + request.path);
    QCOMPARE(QUrlQuery(url.query()).queryItemValue("q"),
        QStringLiteral("radio topic:mygo-music-plugin archived:false"));
    QCOMPARE(request.userAgent, QByteArray("WanMusic"));
    QCOMPARE(request.accept, QByteArray("application/vnd.github+json"));
    QVERIFY(request.authorization.isEmpty());

    // A page fills and says more comes after it, up to the thousand.
    QList<QByteArray> items;
    for (int i = 0; i < 30; ++i)
        items.append(R"({"full_name":"a/p","name":"p","owner":{"login":"a"}})");
    const auto pageOf = [&](int total, int at) {
        stub.searchAnswer = R"({"total_count":)" + QByteArray::number(total) + R"(,"items":[)"
            + joined(items) + "]}";
        spin([&](auto done) { github.search("", at, done); },
            [&](const SourceError &e, const SourceCommunityPage p) {
                error = e;
                page = p;
            });
        SOURCE_OK(error);
    };
    pageOf(31, 1);
    QCOMPARE(page.listings.size(), 30);
    QVERIFY(page.more);
    pageOf(30, 1);
    QVERIFY(!page.more);
    pageOf(5000, 33);
    QVERIFY(page.more);
    pageOf(5000, 34);
    QVERIFY(!page.more);
    QVERIFY(stub.requests.last().path.contains("page=34"));
}

void tst_sources::githubSearchMirrorAndToken()
{
    GitHubStub stub;
    SourceGitHub github;
    // A mirror of the prefix-proxy kind: the origin URL goes after the mirror's,
    // and the token is asked with, for the search needs one under a mirror.
    github.setConfig({stub.mirrorBase(), stub.mirrorDownloadBase(), "secret"});
    SourceError error;
    spin([&](auto done) { github.search("", 1, done); },
        [&](const SourceError &e, const SourceCommunityPage) { error = e; });
    SOURCE_OK(error);
    QCOMPARE(stub.requests.size(), 1);
    QVERIFY(stub.requests.first().path.startsWith("/https://api.github.com/search/repositories?"));
    QCOMPARE(stub.requests.first().authorization, QByteArray("Bearer secret"));
    QCOMPARE(stub.requests.first().accept, QByteArray("application/vnd.github+json"));
    // The same through a base that is only the stub's.
    github.setConfig({stub.base(), stub.base(), "secret"});
    spin([&](auto done) { github.search("", 1, done); },
        [&](const SourceError &e, const SourceCommunityPage) { error = e; });
    QCOMPARE(stub.requests.size(), 2);
    QVERIFY(stub.requests.last().path.startsWith("/search/repositories?"));
    QCOMPARE(stub.requests.last().authorization, QByteArray("Bearer secret"));
    // What the URLs are built as, with the defaults, is what GitHub names.
    github.setConfig({});
    QCOMPARE(github.apiUrl("/repos/a/b").toString(),
        QStringLiteral("https://api.github.com/repos/a/b"));
    QCOMPARE(github.mapUrl("https://api.github.com/repos/a/b/zipball/v1").toString(),
        QStringLiteral("https://api.github.com/repos/a/b/zipball/v1"));
    QCOMPARE(github.mapUrl("https://github.com/a/b/releases/download/v1/x.zip").toString(),
        QStringLiteral("https://github.com/a/b/releases/download/v1/x.zip"));
    // Under mirrors, what GitHub names goes where the mirror stands.
    github.setConfig({stub.mirrorBase(), stub.mirrorDownloadBase(), ""});
    QCOMPARE(github.apiUrl("/repos/a/b").toString(), stub.mirrorBase() + QStringLiteral("/repos/a/b"));
    QCOMPARE(github.mapUrl("https://api.github.com/repos/a/b/zipball/v1").toString(),
        stub.mirrorBase() + QStringLiteral("/repos/a/b/zipball/v1"));
    QCOMPARE(github.mapUrl("https://github.com/a/b/releases/download/v1/x.zip").toString(),
        stub.mirrorDownloadBase() + QStringLiteral("/a/b/releases/download/v1/x.zip"));
    // A URL of another host stays as it is.
    QCOMPARE(github.mapUrl("https://example.com/x.zip").toString(),
        QStringLiteral("https://example.com/x.zip"));
}

void tst_sources::githubRelease()
{
    GitHubStub stub;
    stub.releaseAnswer = R"({"tag_name":"v1.2.0",)"
        R"("zipball_url":"https://api.github.com/repos/owner/repo/zipball/v1.2.0",)"
        R"("assets":[{"name":"plugin-android-arm64.zip",)"
        R"("browser_download_url":"https://github.com/owner/repo/releases/download/v1.2.0/plugin-android-arm64.zip",)"
        R"("url":"https://api.github.com/repos/owner/repo/releases/assets/0"}]})";
    SourceGitHub github;
    github.setConfig({stub.base(), stub.base(), ""});
    SourceError error;
    SourceRelease release;
    spin([&](auto done) { github.latestRelease("owner/repo", done); },
        [&](const SourceError &e, const SourceRelease r) {
            error = e;
            release = r;
        });
    SOURCE_OK(error);
    QCOMPARE(release.version, "v1.2.0");
    QCOMPARE(release.repo, "owner/repo");
    // A zip for another platform alone leaves the source: the zipball of it.
    QCOMPARE(release.url, QStringLiteral("https://api.github.com/repos/owner/repo/zipball/v1.2.0"));
    QVERIFY(stub.requests.first().path.endsWith("/repos/owner/repo/releases/latest"));

    // With one for this machine, it's that one, by the name it's known by.
    const auto asset = QStringLiteral("plugin-%1-%2.zip")
        .arg(SourceGitHub::platformOs(), SourceGitHub::platformArch());
    stub.releaseAnswer = QStringLiteral(R"({"tag_name":"v1.2.0",)"
        R"("zipball_url":"https://api.github.com/repos/owner/repo/zipball/v1.2.0",)"
        R"("assets":[{"name":"%1",)"
        R"("browser_download_url":"https://github.com/owner/repo/releases/download/v1.2.0/%1",)"
        R"("url":"https://api.github.com/repos/owner/repo/releases/assets/0"},)"
        R"({"name":"plugin.zip",)"
        R"("browser_download_url":"https://github.com/owner/repo/releases/download/v1.2.0/plugin.zip",)"
        R"("url":"https://api.github.com/repos/owner/repo/releases/assets/1"}]})").arg(asset).toUtf8();
    spin([&](auto done) { github.latestRelease("owner/repo", done); },
        [&](const SourceError &e, const SourceRelease r) {
            error = e;
            release = r;
        });
    SOURCE_OK(error);
    QCOMPARE(release.url,
        QStringLiteral("https://github.com/owner/repo/releases/download/v1.2.0/%1").arg(asset));

    // No release: the latest commit of the default branch, by its first dozen.
    stub.releaseNotFound = true;
    stub.commitAnswer = "{\"sha\":\"0123456789abcdef0123\"}";
    spin([&](auto done) { github.latestRelease("owner/repo", done); },
        [&](const SourceError &e, const SourceRelease r) {
            error = e;
            release = r;
        });
    SOURCE_OK(error);
    QCOMPARE(release.version, "0123456789ab");
    // As GitHub names it, whatever the bases are: it's mapped when it's used.
    QCOMPARE(release.url,
        QStringLiteral("https://api.github.com/repos/owner/repo/zipball/0123456789abcdef0123"));
    QVERIFY(stub.requests.last().path.endsWith("/repos/owner/repo/commits/HEAD"));
    // Neither release nor commits: there is no such public repository.
    stub.commitNotFound = true;
    spin([&](auto done) { github.latestRelease("owner/repo", done); },
        [&](const SourceError &e, const SourceRelease) { error = e; });
    QCOMPARE(error.kind, SourceError::Kind::NoRepo);
}

void tst_sources::githubDownloadAndToken()
{
    GitHubStub stub;
    stub.archive = "the archive bytes";
    // With the listener's token, an asset of a release downloads from the API,
    // as itself rather than its description.
    SourceGitHub github;
    github.setConfig({stub.base(), stub.base(), "secret"});
    stub.releaseAnswer = R"({"tag_name":"v1","zipball_url":")" + stub.base().toUtf8()
        + R"(/zip","assets":[{"name":"plugin.zip","browser_download_url":")"
        + stub.base().toUtf8() + R"(/asset/plugin.zip","url":")"
        + stub.base().toUtf8() + R"(/repos/owner/repo/releases/assets/0"}]})";
    SourceError error;
    SourceRelease release;
    spin([&](auto done) { github.latestRelease("owner/repo", done); },
        [&](const SourceError &e, const SourceRelease r) {
            error = e;
            release = r;
        });
    SOURCE_OK(error);
    QCOMPARE(release.url, stub.base() + QStringLiteral("/repos/owner/repo/releases/assets/0"));
    QTemporaryDir dir;
    const auto dest = dir.filePath("archive.zip");
    spin([&](auto done) { github.download(release.url, dest, done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QFile saved(dest);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QCOMPARE(saved.readAll(), stub.archive);
    // The asset came from the API, as itself, with the token.
    QVERIFY(stub.requests.last().path.endsWith("/repos/owner/repo/releases/assets/0"));
    QCOMPARE(stub.requests.last().accept, QByteArray("application/octet-stream"));
    QCOMPARE(stub.requests.last().authorization, QByteArray("Bearer secret"));

    // Without a token, an asset downloads from its page, and carries none.
    github.setConfig({stub.base(), stub.base(), ""});
    spin([&](auto done) { github.latestRelease("owner/repo", done); },
        [&](const SourceError &e, const SourceRelease r) {
            error = e;
            release = r;
        });
    SOURCE_OK(error);
    QCOMPARE(release.url, stub.base() + QStringLiteral("/asset/plugin.zip"));
    spin([&](auto done) { github.download(release.url, dest + "-2", done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QVERIFY(stub.requests.last().path.startsWith("/asset/plugin.zip"));
    QVERIFY(stub.requests.last().authorization.isEmpty());
    // A zipball is taken without the Accept of an asset.
    stub.releaseAnswer = R"({"tag_name":"v1","zipball_url":")" + stub.base().toUtf8()
        + R"(/zip","assets":[]})";
    spin([&](auto done) { github.latestRelease("owner/repo", done); },
        [&](const SourceError &e, const SourceRelease r) { release = r; });
    spin([&](auto done) { github.download(release.url, dest + "-3", done); },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    QVERIFY(stub.requests.last().path.endsWith("/zip"));
    QVERIFY(stub.requests.last().accept.isEmpty());

    // A redirect goes where GitHub says, without the token.
    GitHubStub redirect;
    redirect.status = 302;
    redirect.extraHeaders = "Location: " + stub.base().toUtf8() + "/real\r\n";
    github.setConfig({redirect.base(), redirect.base(), "secret"});
    spin([&](auto done) {
            github.download("https://api.github.com/repos/owner/repo/zipball/v1",
                dir.filePath("redirected.zip"), done);
        },
        [&](const SourceError &e) { error = e; });
    SOURCE_OK(error);
    { QFile redirected(dir.filePath("redirected.zip")); QVERIFY(redirected.open(QIODevice::ReadOnly)); QCOMPARE(redirected.readAll(), stub.archive); }
    QCOMPARE(redirect.requests.size(), 1);
    QCOMPARE(redirect.requests.first().authorization, QByteArray("Bearer secret"));
    QCOMPARE(stub.requests.last().path, QStringLiteral("/real"));
    QVERIFY(stub.requests.last().authorization.isEmpty());   // the token goes nowhere else
}

void tst_sources::githubRefusedToken()
{
    GitHubStub stub;
    stub.status = 401;
    SourceGitHub github;
    github.setConfig({stub.base(), stub.base(), "expired"});
    SourceError error;
    spin([&](auto done) { github.search("", 1, done); },
        [&](const SourceError &e, const SourceCommunityPage) { error = e; });
    // The token was tried, refused, and nothing after carries it.
    QCOMPARE(error.kind, SourceError::Kind::Unauthorized);
    QVERIFY(github.tokenRefused());
    QCOMPARE(stub.requests.size(), 2);
    QCOMPARE(stub.requests.first().authorization, QByteArray("Bearer expired"));
    QVERIFY(stub.requests.last().authorization.isEmpty());
    spin([&](auto done) { github.search("", 1, done); },
        [&](const SourceError &e, const SourceCommunityPage) { error = e; });
    QCOMPARE(stub.requests.size(), 3);
    QVERIFY(stub.requests.last().authorization.isEmpty());
}

void tst_sources::githubErrorKinds()
{
    // 404 is a thing that isn't there.
    {
        GitHubStub stub;
        stub.status = 404;
        SourceGitHub github;
        github.setConfig({stub.base(), stub.base(), ""});
        SourceError error;
        spin([&](auto done) { github.search("", 1, done); },
            [&](const SourceError &e, const SourceCommunityPage) { error = e; });
        QCOMPARE(error.kind, SourceError::Kind::NotFound);
        QCOMPARE(error.status, 404);
    }
    // The quota spent is its own thing to say, with how long to wait.
    {
        GitHubStub stub;
        stub.status = 403;
        stub.extraHeaders = QByteArray("X-RateLimit-Remaining: 0\r\nX-RateLimit-Reset: ")
            + QByteArray::number(QDateTime::currentSecsSinceEpoch() + 90) + "\r\n";
        SourceGitHub github;
        github.setConfig({stub.base(), stub.base(), ""});
        SourceError error;
        spin([&](auto done) { github.search("", 1, done); },
            [&](const SourceError &e, const SourceCommunityPage) { error = e; });
        QCOMPARE(error.kind, SourceError::Kind::RateLimited);
        QCOMPARE(error.status, 403);
        QVERIFY(error.retryAfter > 0 && error.retryAfter <= 90);
    }
    // Another 403 is a refusal, and 429 is the quota again.
    {
        GitHubStub stub;
        stub.status = 403;
        SourceGitHub github;
        github.setConfig({stub.base(), stub.base(), ""});
        SourceError error;
        spin([&](auto done) { github.search("", 1, done); },
            [&](const SourceError &e, const SourceCommunityPage) { error = e; });
        QCOMPARE(error.kind, SourceError::Kind::Forbidden);
        stub.status = 429;
        spin([&](auto done) { github.search("", 1, done); },
            [&](const SourceError &e, const SourceCommunityPage) { error = e; });
        QCOMPARE(error.kind, SourceError::Kind::RateLimited);
    }
    // Anything else HTTP says what it answered, and what isn't the JSON it
    // should be says so.
    {
        GitHubStub stub;
        stub.status = 500;
        SourceGitHub github;
        github.setConfig({stub.base(), stub.base(), ""});
        SourceError error;
        spin([&](auto done) { github.search("", 1, done); },
            [&](const SourceError &e, const SourceCommunityPage) { error = e; });
        QCOMPARE(error.kind, SourceError::Kind::Http);
        QCOMPARE(error.status, 500);
        stub.status = 0;
        stub.searchAnswer = "<html>not json</html>";
        spin([&](auto done) { github.search("", 1, done); },
            [&](const SourceError &e, const SourceCommunityPage) { error = e; });
        QCOMPARE(error.kind, SourceError::Kind::Malformed);
    }
    // Nothing to talk to is the network's kind.
    {
        QTcpServer gone;
        QVERIFY(gone.listen(QHostAddress::LocalHost));
        const auto port = gone.serverPort();
        gone.close();   // nothing answers there now
        SourceGitHub github;
        github.setConfig({QStringLiteral("http://127.0.0.1:%1").arg(port), "", ""});
        SourceError error;
        spin([&](auto done) { github.search("", 1, done); },
            [&](const SourceError &e, const SourceCommunityPage) { error = e; }, 15000);
        QCOMPARE(error.kind, SourceError::Kind::Offline);
        // Nor a base that's nothing at all.
        github.setConfig({QStringLiteral("not a url"), "", ""});
        spin([&](auto done) { github.search("", 1, done); },
            [&](const SourceError &e, const SourceCommunityPage) { error = e; }, 15000);
        QCOMPARE(error.kind, SourceError::Kind::Offline);
    }
}

void tst_sources::githubPickAsset()
{
    // A complete platform and architecture field wins. A generic ZIP must
    // not name a different CPU. This table runs Windows release names too,
    // regardless of the platform on which the test binary runs.
    struct Pick { QStringList names; const char *os; const char *arch; int at; };
    const QList<Pick> picks = {
        {{"x-linux-amd64.zip", "x-darwin-arm64.zip", "x.zip"}, "darwin", "arm64", 1},
        {{"x.zip", "x-darwin-arm64.zip"}, "darwin", "arm64", 1},   // general won't hide the exact one
        {{"music.zip", "x-darwin-arm64.zip"}, "darwin", "arm64", 1},
        {{"a.zip", "b.zip"}, "darwin", "arm64", 0},                // the first general stands
        {{"plugin.zip", "notes.txt"}, "darwin", "arm64", 0},       // a txt is no asset; plain zip is general
        {{"x-linux-amd64.zip"}, "darwin", "arm64", -1},            // another platform's zip is no general
        {{"x-darwin-arm64.zip"}, "linux", "amd64", -1},            // nor this machine's zip for another
        {{"x-darwin-x86.zip"}, "darwin", "arm64", -1},             // platform without architecture either
        {{"x-darwin-windows.zip"}, "linux", "amd64", -1},          // two other platforms at once
        {{"x-linux-1386.zip"}, "linux", "386", -1},                // digits do not make an arch field
        {{"x-linux-arm64.zip", "x-linux-arm.zip"}, "linux", "arm", 1},
        {{"x-linux-arm_64.zip", "x-linux-arm.zip"}, "linux", "arm", 1},
        {{"x-linux-arm-64.zip", "x-linux-arm.zip"}, "linux", "arm", 1},
        {{"x-linux-arm.64.zip", "x-linux-arm.zip"}, "linux", "arm", 1},
        {{"x-linux-x86_64.zip", "x-linux-i386.zip"}, "linux", "386", 1},
        {{"x-linux-x86-64.zip", "x-linux-i386.zip"}, "linux", "386", 1},
        {{"x-linux-x86.64.zip", "x-linux-i386.zip"}, "linux", "386", 1},
        {{"x-arm64.zip", "x.zip"}, "linux", "arm", 1},   // wrong-CPU ZIP is not generic
        {{"x-arm64.zip"}, "linux", "arm", -1},
        {{"x-arm.zip", "x.zip"}, "linux", "arm", 0},
        {{"x-arm64.zip"}, "linux", "arm64", 0}, // matching arch without OS remains usable
        {{"x-linux-arm-64.zip"}, "linux", "arm64", 0},
        {{"x-linux-x86-64.zip"}, "linux", "amd64", 0},
        {{"x-linux-aarch64.zip"}, "linux", "arm64", 0},
        {{"x-linux-armhf.zip"}, "linux", "arm", 0},
        {{"x-linux-i386.zip"}, "linux", "386", 0},
        {{"x-linux-i686.zip"}, "linux", "386", 0},
        {{"x-linux-x86.zip"}, "linux", "386", 0},
        {{"x-windows-amd64.zip"}, "windows", "amd64", 0},
        {{"x-windows-x86_64.zip"}, "windows", "amd64", 0},
        {{"x-win64-x64.zip"}, "windows", "amd64", 0},
        {{"x-windows-arm64.zip", "x-windows-amd64.zip"}, "windows", "amd64", 1},
        {{"x-macos-aarch64.zip"}, "darwin", "arm64", 0},
        {{"plugin-android-arm64.zip"}, "darwin", "arm64", -1},
        {{"plugin-freebsd-arm64.zip", "plugin.zip"}, "darwin", "arm64", 1},
        {{"plugin-openbsd-arm64.zip", "plugin-arm64.zip"}, "darwin", "arm64", 1},
        {{"x-darwin-arm64.tar.gz"}, "darwin", "arm64", -1},        // not a zip at all
        {{"X-DARWIN-ARM64.ZIP"}, "darwin", "arm64", 0},            // the name folds case
        {{"x-darwin-arm64.zip"}, "DARWIN", "ARM64", -1},           // only the name folds, not the words
        {{}, "darwin", "arm64", -1},                               // nothing to pick from
    };
    for (const auto &pick : picks) {
        // The caller passes lowercase words; letters of any other case miss,
        // the names being matched as they arrive.
        const int at = SourceGitHub::pickAsset(pick.names,
            QLatin1String(pick.os), QLatin1String(pick.arch));
        const auto why = QStringLiteral("pickAsset({%1}, %2, %3)")
            .arg(pick.names.join(QLatin1Char(',')), QLatin1String(pick.os),
                QLatin1String(pick.arch));
        QVERIFY2(at == pick.at, why.toUtf8().constData());
    }
    QCOMPARE(SourceGitHub::shortName("mygo-music-plugin-radio"), QStringLiteral("radio"));
    QCOMPARE(SourceGitHub::shortName("MyGo-Music-podcasts"), QStringLiteral("podcasts"));
    QCOMPARE(SourceGitHub::shortName("mygo-music-"), QStringLiteral("mygo-music-"));
    QCOMPARE(SourceGitHub::searchQuery(" radio "),
        QStringLiteral("radio topic:mygo-music-plugin archived:false"));
    QCOMPARE(SourceGitHub::topic(), QStringLiteral("mygo-music-plugin"));
#if defined(Q_OS_LINUX)
    QCOMPARE(SourceGitHub::platformOs(), QStringLiteral("linux"));
#elif defined(Q_OS_WIN)
    QCOMPARE(SourceGitHub::platformOs(), QStringLiteral("windows"));
#elif defined(Q_OS_MACOS)
    QCOMPARE(SourceGitHub::platformOs(), QStringLiteral("darwin"));
#endif
    const auto cpu = QSysInfo::currentCpuArchitecture();
    if (cpu == "x86_64")
        QCOMPARE(SourceGitHub::platformArch(), QStringLiteral("amd64"));
    else if (cpu == "arm64" || cpu == "aarch64")
        QCOMPARE(SourceGitHub::platformArch(), QStringLiteral("arm64"));
}

void tst_sources::githubCancel()
{
    GitHubStub stub;
    stub.hang = true;
    SourceGitHub github;
    github.setConfig({stub.base(), stub.base(), ""});
    bool answered = false;
    QEventLoop loop;
    github.search("", 1, [&](const SourceError &error, const SourceCommunityPage) {
        QCOMPARE(error.kind, SourceError::Kind::Cancelled);
        answered = true;
        loop.quit();
    });
    QTimer::singleShot(200, &github, [&] { github.cancelAll(); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    QVERIFY(answered);
}

QTEST_GUILESS_MAIN(tst_sources)
#include "tst_sources.moc"
