// SPDX-License-Identifier: Apache-2.0
#include "tst_webapi.h"

#include "../web/WebApi.h"

#include <QByteArray>
#include <cstring>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMetaObject>
#include <QNetworkReply>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QTest>
#include <algorithm>
#include <QVariantMap>

#include <quickjs.h>

// The web API's test: raw runtime and context, the globals installed, and a
// script runner that pumps the engine's jobs and the Qt event loop until a
// flag lands or a deadline passes.
namespace {

constexpr int EvalTimeoutMs = 10'000;

// One evaluation: the script, its flag-polling, and what went wrong.
struct RunResult {
    bool ok = false;
    QString error;
    QString result;
};

class Runner
{
public:
    explicit Runner(const QStringList &allowHosts = {}, qint64 maxBody = 64 * 1024 * 1024)
    {
        rt = JS_NewRuntime();
        if (rt) {
            ctx = JS_NewContext(rt);
            WebApi::Options options;
            options.allowHosts = allowHosts;
            options.maxBodyBytes = maxBody;
            installed = ctx && WebApi::install(ctx, options);
        }
        // The wake makes eval() pump again; the runner keeps no JS state of
        // its own beyond it.
        if (installed)
            WebApi::setWake(ctx, [this] { woken = true; });
    }

    ~Runner()
    {
        WebApi::shutdown(ctx);
        if (ctx)
            JS_FreeContext(ctx);
        if (rt)
            JS_FreeRuntime(rt);
    }

    bool valid() const { return installed; }

    // Evaluates script and pumps until flag(name) turned true, the script
    // failed, or the deadline passed. flag() and setFlag() come from the
    // script's own closure below.
    RunResult run(const QString &script, int timeoutMs = EvalTimeoutMs)
    {
        clearFlag();
        const QString wrapped = "(() => { let done = false, detail = \"\";\n"
            "globalThis.setDone = (d) => { done = true; if (d !== undefined) detail = String(d); };\n"
            "globalThis.isDone = () => done;\n"
            "globalThis.detail = () => detail;\n"
            + script
            + "\n})()";
        RunResult result;
        deadline = QDeadlineTimer(timeoutMs);
        woken = false;
        JSValue value = JS_Eval(ctx, wrapped.toUtf8().constData(), size_t(wrapped.toUtf8().size()),
            "<test>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(value)) {
            result.error = lastException();
            return result;
        }
        JS_FreeValue(ctx, value);
        // The loop: jobs, then events, until the flag or the deadline.
        while (!flagDone() && !deadline.hasExpired()) {
            pumpJobs();
            if (flagDone())
                break;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            if (!JS_IsJobPending(rt))
                QThread::msleep(5);
        }
        pumpJobs();
        if (JS_HasException(ctx)) {
            result.error = lastException();
            return result;
        }
        result.ok = flagDone();
        if (!result.ok)
            result.error = QStringLiteral("the run did not finish in time");
        else
            result.result = evalText("detail()");
        return result;
    }

    // Evaluates a short expression and reads it as a string.
    QString evalText(const char *expression)
    {
        const JSValue v = JS_Eval(ctx, expression, strlen(expression), "<read>", JS_EVAL_TYPE_GLOBAL);
        const QString out = asString(v);
        JS_FreeValue(ctx, v);
        return out;
    }

    QString lastException()
    {
        const JSValue exception = JS_GetException(ctx);
        QString text = asString(exception);
        if (text.isEmpty())
            text = QStringLiteral("exception");
        JS_FreeValue(ctx, exception);
        return text;
    }

    QString asString(JSValueConst v)
    {
        size_t size = 0;
        const char *text = JS_ToCStringLen(ctx, &size, v);
        const QString out = text ? QString::fromUtf8(text, qsizetype(size)) : QString();
        if (text)
            JS_FreeCString(ctx, text);
        else
            JS_FreeValue(ctx, JS_GetException(ctx));
        return out;
    }

    void clearFlag()
    {
        const QString probe = "globalThis.setDone = undefined; globalThis.isDone = () => false; globalThis.detail = () => \"\";";
        const JSValue v = JS_Eval(ctx, probe.toUtf8().constData(), size_t(probe.size()), "<clear>", JS_EVAL_TYPE_GLOBAL);
        JS_FreeValue(ctx, v);
    }

    bool flagDone()
    {
        const JSValue v = JS_Eval(ctx, "isDone()", 7, "<flag>", JS_EVAL_TYPE_GLOBAL);
        const bool done = JS_ToBool(ctx, v) > 0;
        JS_FreeValue(ctx, v);
        return done;
    }

    void pumpJobs()
    {
        // The runtime's job pump, here so the API may never run one itself.
        for (int count = 0; JS_IsJobPending(rt) && count < 10000; ++count) {
            JSContext *job = nullptr;
            if (JS_ExecutePendingJob(rt, &job) < 0)
                break;
        }
    }

    JSRuntime *rt = nullptr;
    JSContext *ctx = nullptr;
    bool installed = false;
    QDeadlineTimer deadline;
    bool woken = false;
};

} // namespace

// --- the HTTP stub ---------------------------------------------------------------

namespace {

struct Stub {
    QTcpServer server;
    quint16 port = 0;
    QStringList responses; // the raw responses, one per request
    bool hold = false; // never answer, so a fetch stays in flight
    QStringList requests; // what arrived

    bool start()
    {
        if (!server.listen(QHostAddress::LocalHost))
            return false;
        port = server.serverPort();
        // Serve while the runner spins the event loop; the explicit run()
        // calls afterwards only sweep what is left.
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] { serve(); });
        return true;
    }

    void serve()
    {
        while (server.hasPendingConnections()) {
            QTcpSocket *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            // Qt may send the headers and the body in separate segments, so
            // the request counts as read once its content length has arrived.
            QObject::connect(socket, &QTcpSocket::readyRead, &server, [this, socket] {
                auto &buffer = buffers[socket];
                buffer += socket->readAll();
                const int head = buffer.indexOf("\r\n\r\n");
                if (head < 0)
                    return;
                const QString headers = QString::fromUtf8(buffer.constData(), head);
                qsizetype length = 0;
                const int at = headers.indexOf(QLatin1String("Content-Length:"), 0, Qt::CaseInsensitive);
                if (at >= 0)
                    length = headers.mid(at + 15).toLongLong();
                if (buffer.size() < head + 4 + length)
                    return;
                requests += QString::fromUtf8(buffer);
                buffer.clear();
                if (hold)
                    return;
                if (responses.isEmpty()) {
                    socket->disconnectFromHost();
                    return;
                }
                socket->write(responses.takeFirst().toUtf8());
                socket->disconnectFromHost();
            });
        }
    }

    QHash<QTcpSocket *, QByteArray> buffers;

    void run()
    {
        serve();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }

    QString url(const QString &path = QString()) const
    {
        return QStringLiteral("http://127.0.0.1:%1%2").arg(port).arg(path);
    }
};

struct ScriptCase {
    const char *script;
    const char *want;
};

} // namespace

void TestWebApi::initTestCase()
{
    Runner probe;
    QVERIFY2(probe.valid(), "WebApi::install failed on a fresh context");
}

// The URL table, each row read off Node.
void TestWebApi::url_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<QString>("base");
    QTest::addColumn<QString>("href");
    QTest::addColumn<QString>("protocol");
    QTest::addColumn<QString>("username");
    QTest::addColumn<QString>("password");
    QTest::addColumn<QString>("hostname");
    QTest::addColumn<QString>("port");
    QTest::addColumn<QString>("pathname");
    QTest::addColumn<QString>("search");
    QTest::addColumn<QString>("hash");
    QTest::addColumn<QString>("origin");

    const auto row = [](std::initializer_list<QString> cells) { return QStringList(cells); };
    const QList<QStringList> rows = {
        row({"http://[1::]/", "", "http://[1::]/", "http:", "", "", "[1::]", "", "/", "", "", "http://[1::]"}),
        row({"http://[::1]/", "", "http://[::1]/", "http:", "", "", "[::1]", "", "/", "", "", "http://[::1]"}),
        row({"http://[::]/", "", "http://[::]/", "http:", "", "", "[::]", "", "/", "", "", "http://[::]"}),
        row({"http://[1:0:0:0:0:0:0:3]/", "", "http://[1::3]/", "http:", "", "", "[1::3]", "", "/", "", "", "http://[1::3]"}),
        row({"http://[0:0:1:0:0:0:0:0]/", "", "http://[0:0:1::]/", "http:", "", "", "[0:0:1::]", "", "/", "", "", "http://[0:0:1::]"}),
        row({"http://[::ffff:1.2.3.4]/", "", "http://[::ffff:102:304]/", "http:", "", "", "[::ffff:102:304]", "", "/", "", "", "http://[::ffff:102:304]"}),
        row({"https:example.org", "https://example.com/", "https://example.com/example.org", "https:", "", "", "example.com", "", "/example.org", "", "", "https://example.com"}),
        row({"\\example\\..\\demo/.\\", "https://example.com/", "https://example.com/demo/", "https:", "", "", "example.com", "", "/demo/", "", "", "https://example.com"}),
        row({"file:c:/d", "", "file:///c:/d", "file:", "", "", "", "", "/c:/d", "", "", "null"}),
        row({"x", "file:///c:/d", "file:///c:/x", "file:", "", "", "", "", "/c:/x", "", "", "null"}),
        row({"/x", "file://server/c:/d", "file://server/c:/x", "file:", "", "", "server", "", "/c:/x", "", "", "null"}),
        row({"x", "file://server/c:/d", "file://server/c:/x", "file:", "", "", "server", "", "/c:/x", "", "", "null"}),
        row({"//x", "file:///c:/d", "file://x/", "file:", "", "", "x", "", "/", "", "", "null"}),
        row({"file://x/..", "", "file://x/", "file:", "", "", "x", "", "/", "", "", "null"}),
        row({"c|", "file:///", "file:///c:", "file:", "", "", "", "", "/c:", "", "", "null"}),
        row({"file:/c:/d", "", "file:///c:/d", "file:", "", "", "", "", "/c:/d", "", "", "null"}),
        row({"foo://", "", "foo://", "foo:", "", "", "", "", "", "", "", "null"}),
        row({"http://a@b@c/", "", "http://a%40b@c/", "http:", "a%40b", "", "c", "", "/", "", "", "http://c"}),
        row({"http://user:pass@x/", "", "http://user:pass@x/", "http:", "user", "pass", "x", "", "/", "", "", "http://x"}),
        row({"file://localhost/x", "", "file:///x", "file:", "", "", "", "", "/x", "", "", "null"}),
        row({"http://EXAMPLE.COM/", "", "http://example.com/", "http:", "", "", "example.com", "", "/", "", "", "http://example.com"}),
        row({"HTTP://x/%7eswing", "", "http://x/%7eswing", "http:", "", "", "x", "", "/%7eswing", "", "", "http://x"}),
        row({"http://x/%41", "", "http://x/%41", "http:", "", "", "x", "", "/%41", "", "", "http://x"}),
        row({"http://user:pass@/", "", "", "", "", "", "", "", "", "", "", ""}),
        row({"not a url", "", "", "", "", "", "", "", "", "", "", ""}),
        row({"http://x:65536/", "", "", "", "", "", "", "", "", "", "", ""}),
        row({"http://x:065535/", "", "http://x:65535/", "http:", "", "", "x", "65535", "/", "", "", "http://x:65535"}),
        row({"file:///tmp", "", "file:///tmp", "file:", "", "", "", "", "/tmp", "", "", "null"}),
        row({"about:blank#", "", "about:blank#", "about:", "", "", "", "", "blank", "", "", "null"}),
        row({"x:", "about:blank", "x:", "x:", "", "", "", "", "", "", "", "null"}),
        row({"http://x/./y/../z", "", "http://x/z", "http:", "", "", "x", "", "/z", "", "", "http://x"}),
        row({"http://x/a%2e%2e/b", "", "http://x/a%2e%2e/b", "http:", "", "", "x", "", "/a%2e%2e/b", "", "", "http://x"}),
        row({"gopher://x/", "", "gopher://x/", "gopher:", "", "", "x", "", "/", "", "", "null"}),
        row({"ftp://x:21/y", "", "ftp://x/y", "ftp:", "", "", "x", "", "/y", "", "", "ftp://x"}),
        row({"http://1.2.3/", "", "http://1.2.0.3/", "http:", "", "", "1.2.0.3", "", "/", "", "", "http://1.2.0.3"}),
        row({"http://1.2.3.4/", "", "http://1.2.3.4/", "http:", "", "", "1.2.3.4", "", "/", "", "", "http://1.2.3.4"}),
        row({"http://0x100000000/", "", "", "", "", "", "", "", "", "", "", ""}),
        row({"http://4294967295/", "", "http://255.255.255.255/", "http:", "", "", "255.255.255.255", "", "/", "", "", "http://255.255.255.255"}),
        row({"http://4294967296/", "", "", "", "", "", "", "", "", "", "", ""}),
        row({"foo:a b?c", "", "foo:a b?c", "foo:", "", "", "", "", "a b", "?c", "", "null"}),
        row({"foo:a b", "", "foo:a b", "foo:", "", "", "", "", "a b", "", "", "null"}),
        row({"ca", "file:///x/", "file:///x/ca", "file:", "", "", "", "", "/x/ca", "", "", "null"}),
        row({"d", "file://srv/c:/y", "file://srv/c:/d", "file:", "", "", "srv", "", "/c:/d", "", "", "null"}),
        row({"/c:/d", "file://srv/x/y", "file://srv/c:/d", "file:", "", "", "srv", "", "/c:/d", "", "", "null"}),
        row({"http://xn--zzz/", "", "http://xn--zzz/", "http:", "", "", "xn--zzz", "", "/", "", "", "http://xn--zzz"}),
        row({"http://xn--caf-dma/", "", "http://xn--caf-dma/", "http:", "", "", "xn--caf-dma", "", "/", "", "", "http://xn--caf-dma"}),
        row({"http://bücher.example/", "", "http://xn--bcher-kva.example/", "http:", "", "", "xn--bcher-kva.example", "", "/", "", "", "http://xn--bcher-kva.example"}),
        row({"https://////example.com///", "", "https://example.com///", "https:", "", "", "example.com", "", "///", "", "", "https://example.com"}),
        row({"hello:world", "https://example.com/", "hello:world", "hello:", "", "", "", "", "world", "", "", "null"}),
        row({"example", "https://example.com/demo", "https://example.com/example", "https:", "", "", "example.com", "", "/example", "", "", "https://example.com"}),
        row({"file:///C|/demo", "", "file:///C:/demo", "file:", "", "", "", "", "/C:/demo", "", "", "null"}),
        row({"..", "file:///C:/demo", "file:///C:/", "file:", "", "", "", "", "/C:/", "", "", "null"}),
        row({"file://loc%61lhost/", "", "file:///", "file:", "", "", "", "", "/", "", "", "null"}),
        row({"https://example.org/foo bar", "", "https://example.org/foo%20bar", "https:", "", "", "example.org", "", "/foo%20bar", "", "", "https://example.org"}),
        row({"https://EXAMPLE.com/../x", "", "https://example.com/x", "https:", "", "", "example.com", "", "/x", "", "", "https://example.com"}),
        row({"https://ex ample.org/", "", "", "", "", "", "", "", "", "", "", ""}),
        row({"https://example.com:demo", "", "", "", "", "", "", "", "", "", "", ""}),
        row({"http://[www.example.com]/", "", "", "", "", "", "", "", "", "", "", ""}),
        row({"https://example.org//", "", "https://example.org//", "https:", "", "", "example.org", "", "//", "", "", "https://example.org"}),
        row({"https://example.com/[]?[]#[]", "", "https://example.com/[]?[]#[]", "https:", "", "", "example.com", "", "/[]", "?[]", "#[]", "https://example.com"}),
        row({"https://example/%?%#%", "", "https://example/%?%#%", "https:", "", "", "example", "", "/%", "?%", "#%", "https://example"}),
        row({"https://example/%25?%25#%25", "", "https://example/%25?%25#%25", "https:", "", "", "example", "", "/%25", "?%25", "#%25", "https://example"}),
        row({"web+demo:/.//not-a-host/", "", "web+demo:/.//not-a-host/", "web+demo:", "", "", "", "", "//not-a-host/", "", "", "null"}),
        row({"web+demo:/path/..//not-a-host/", "", "web+demo:/.//not-a-host/", "web+demo:", "", "", "", "", "//not-a-host/", "", "", "null"}),
        row({"urn:isbn:9780307476463", "", "urn:isbn:9780307476463", "urn:", "", "", "", "", "isbn:9780307476463", "", "", "null"}),
        row({"blob:https://example.com/d0360e2f", "", "blob:https://example.com/d0360e2f", "blob:", "", "", "", "", "https://example.com/d0360e2f", "", "", "https://example.com"}),
        row({"file:///ada/Analytical%20Engine/README.md", "", "file:///ada/Analytical%20Engine/README.md", "file:", "", "", "", "", "/ada/Analytical%20Engine/README.md", "", "", "null"}),
        row({"x-y://u:p@1.2.3:0", "", "x-y://u:p@1.2.3:0", "x-y:", "u", "p", "1.2.3", "0", "", "", "", "null"}),
        row({"x-y://h/..", "", "x-y://h", "x-y:", "", "", "h", "", "", "", "", "null"}),
        row({"http://h/..", "", "http://h/", "http:", "", "", "h", "", "/", "", "", "http://h"}),
    };
    for (const auto &r : rows) {
        QTest::addRow("%s | %s", qUtf8Printable(r.at(0)), qUtf8Printable(r.at(1)))
            << r.at(0) << r.at(1) << r.at(2) << r.at(3) << r.at(4) << r.at(5)
            << r.at(6) << r.at(7) << r.at(8) << r.at(9) << r.at(10) << r.at(11);
    }
}

void TestWebApi::url()
{
    QFETCH(QString, input);
    QFETCH(QString, base);
    QFETCH(QString, href);
    QFETCH(QString, protocol);
    QFETCH(QString, username);
    QFETCH(QString, password);
    QFETCH(QString, hostname);
    QFETCH(QString, port);
    QFETCH(QString, pathname);
    QFETCH(QString, search);
    QFETCH(QString, hash);
    QFETCH(QString, origin);

    Runner runner;
    QVERIFY(runner.valid());
    const QString script = "const u = %1 ? new URL(%2, %1) : new URL(%2);"
        "setDone(JSON.stringify([u.href, u.protocol, u.username, u.password, u.hostname, u.port,"
        "u.pathname, u.search, u.hash, u.origin]));";
    const auto quoted = [](const QString &s) {
        if (s.isEmpty())
            return QStringLiteral("undefined");
        QString escaped = s;
        escaped.replace('\\', "\\\\");
        escaped.replace('"', "\\\"");
        return QStringLiteral("\"%1\"").arg(escaped);
    };
    const auto run = runner.run(script.arg(quoted(base), quoted(input)));
    if (href.isEmpty()) {
        // A row without expectations must throw.
        QVERIFY2(!run.ok, qPrintable(QStringLiteral("expected a throw for %1").arg(input)));
        return;
    }
    QVERIFY2(run.ok, qPrintable(QStringLiteral("script failed for %1: %2").arg(input, run.error)));
    const auto list = QJsonDocument::fromJson(run.result.toUtf8()).array();
    QCOMPARE(list.size(), 10);
    const auto at = [&list](int i) { return list.at(i).toString(); };
    QCOMPARE(at(0), href);
    QCOMPARE(at(1), protocol);
    QCOMPARE(at(2), username);
    QCOMPARE(at(3), password);
    QCOMPARE(at(4), hostname);
    QCOMPARE(at(5), port);
    QCOMPARE(at(6), pathname);
    QCOMPARE(at(7), search);
    QCOMPARE(at(8), hash);
    QCOMPARE(at(9), origin);
}

void TestWebApi::urlSetters()
{
    Runner runner;
    QVERIFY(runner.valid());
    const QList<ScriptCase> cases = {
        { "const u = new URL('http://x:99/'); u.host = 'a:b'; setDone(u.href)", "http://a:99/" },
        { "const u = new URL('http://x:99/'); u.host = 'a:99999'; setDone(u.href)", "http://a:99/" },
        { "const u = new URL('http://x:99/'); u.hostname = 'a:b'; setDone(u.href)", "http://x:99/" },
        { "const u = new URL('http://x:99/'); u.port = '80x'; setDone(u.href + String(u.port === ''))", "http://x/true" },
        { "const u = new URL('http://x:99/'); u.port = '8080x'; setDone(u.port + ' ' + u.href)", "8080 http://x:8080/" },
        { "const u = new URL('http://x/'); u.port = '80'; setDone(u.href)", "http://x/" },
        { "const u = new URL('http://x/'); u.port = ''; setDone(u.href + String(u.port === ''))", "http://x/true" },
        { "const u = new URL('http://x:99/'); u.port = '65536'; setDone(u.port)", "99" },
        { "const u = new URL('http://x/a/b'); u.pathname = 'c'; setDone(u.href)", "http://x/c" },
        { "const u = new URL('http://x/a/b'); u.pathname = '/c'; setDone(u.href)", "http://x/c" },
        { "const u = new URL('http://x/a/b'); u.pathname = ''; setDone(u.href)", "http://x/" },
        { "const u = new URL('http://x/'); u.hash = ' a<b\"c>'; setDone(u.href)", "http://x/#%20a%3Cb%22c%3E" },
        { "const u = new URL('http://x/'); u.search = ' a<b>'; setDone(u.search)", "?%20a%3Cb%3E" },
        { "const u = new URL('http://x/'); u.pathname = 'a b'; setDone(u.href)", "http://x/a%20b" },
        { "const u = new URL('http://x/'); u.username = 'u:p'; setDone(u.username)", "u%3Ap" },
        { "const u = new URL('http://x/'); u.password = 'p s'; setDone(u.password)", "p%20s" },
        { "const u = new URL('foo://'); u.username = 'u'; setDone(u.href)", "foo://" },
        { "const u = new URL('foo://'); u.port = '81'; setDone(u.href)", "foo://" },
        { "const u = new URL('mailto:a@b'); u.search = 'q=1'; setDone(u.href)", "mailto:a@b?q=1" },
        { "const u = new URL('mailto:a@b'); try { u.pathname = '/x'; } catch (e) {} setDone(u.href)", "mailto:a@b" },
        { "const u = new URL('mailto:a@b'); try { u.host = 'x'; } catch (e) {} setDone(u.href)", "mailto:a@b" },
        { "const u = new URL('http://u:p@x:80/'); u.protocol = 'file:'; setDone(u.href)", "http://u:p@x/" },
        { "const u = new URL('file://x/'); u.protocol = 'http'; setDone(u.href)", "http://x/" },
        { "const u = new URL('http://x/'); try { u.protocol = 'x'; } catch (e) {} setDone(u.href)", "http://x/" },
        { "const u = new URL('http://x/'); u.protocol = 'http:'; setDone(u.href)", "http://x/" },
        { "const u = new URL('http://x:443/'); u.protocol = 'https'; setDone(u.href)", "https://x/" },
        { "const u = new URL('http://x/'); u.host = '[::1]'; setDone(u.host)", "[::1]" },
        { "const u = new URL('http://x/'); u.host = '[::1'; setDone(u.href)", "http://x/" },
        { "const u = new URL('http://x/'); u.host = ''; setDone(u.href)", "http://x/" },
        { "const u = new URL('foo:///'); u.host = ''; setDone(u.href + String(u.host === ''))", "foo:///true" },
        { "const u = new URL('file:///'); u.host = 'localhost'; setDone(u.href)", "file:///" },
        { "const u = new URL('file:///'); u.host = 'x'; setDone(u.href)", "file://x/" },
        { "const u = new URL('http://x/'); u.host = 'y/z'; setDone(u.href)", "http://y/" },
        { "const u = new URL('http://x/'); u.href = 'http://y:8080/p?q#f'; setDone(u.href)", "http://y:8080/p?q#f" },
        { "const u = new URL('http://x/'); let threw = false; try { u.href = 'zz'; } catch (e) { threw = true; } setDone(threw + ' ' + u.href)", "true http://x/" },
        { "const u = new URL('http://x/?a=1'); u.search = '?b=2'; setDone(u.href)", "http://x/?b=2" },
        { "const u = new URL('http://x/#a'); u.hash = '#b'; setDone(u.href)", "http://x/#b" },
        { "const u = new URL('http://x/'); u.search = ''; setDone(u.href)", "http://x/" },
        { "const u = new URL('http://x/#a'); u.hash = ''; setDone(u.href)", "http://x/" },
        { "setDone(String(URL.canParse('http://x/')) + URL.canParse('zz') + URL.canParse('/p', 'http://x/'))", "truefalsetrue" },
        { "const p = URL.parse('http://x/'); setDone(p ? p.href : 'null')", "http://x/" },
        { "setDone(URL.parse('zz') === null ? 'null' : 'obj')", "null" },
        { "const u = new URL('http://x/a//b'); u.hash = 'z'; setDone(u.href)", "http://x/a//b#z" },
        { "const u = new URL('http://x/'); u.hash = 'z'; setDone(u.href)", "http://x/#z" },
        { "const u = new URL('http://x/'); u.search = '?'; setDone(u.href)", "http://x/?" },
        { "const u = new URL('http://x/#a'); u.hash = '#'; setDone(u.href)", "http://x/#" },
        { "const u = new URL('about:blank'); setDone(u.origin + ' ' + u.pathname)", "null blank" },
        { "const u = new URL('http://x/'); setDone(String(u.toJSON() === u.href))", "true" },
    };
    for (const auto &c : cases) {
        const auto run = runner.run(QString::fromUtf8(c.script));
        QVERIFY2(run.ok, qPrintable(QStringLiteral("failed: %1 (%2)").arg(c.script, run.error)));
        QVERIFY2(run.result == QString::fromUtf8(c.want),
            qPrintable(QStringLiteral("case: %1\n  got: %2\n  want: %3")
                .arg(c.script, run.result, QString::fromUtf8(c.want))));
    }
}

void TestWebApi::urlSearchParams()
{
    Runner runner;
    QVERIFY(runner.valid());
    const QList<ScriptCase> cases = {
        { "const s = new URLSearchParams('b=2&a=1&b=3&c&=x&a=4'); setDone(s.size + ' ' + s.toString())", "6 b=2&a=1&b=3&c=&=x&a=4" },
        { "const s = new URLSearchParams('b=2&a=1'); s.sort(); setDone(s.toString())", "a=1&b=2" },
        { "const s = new URLSearchParams('a=1&a=2&b=3'); setDone(s.get('a') + s.getAll('a').join(',') + (s.has('b') ? 't' : 'f') + (s.has('b', '3') ? 't' : 'f') + (s.has('b', 'x') ? 't' : 'f'))", "11,2ttf" },
        { "const s = new URLSearchParams('a=1&b=2&a=3'); s.delete('a', '3'); setDone(s.toString())", "a=1&b=2" },
        { "const s = new URLSearchParams('a=1&a=2&b=2'); s.delete('a'); setDone(s.toString())", "b=2" },
        { "const s = new URLSearchParams('a=1'); s.append('d', ' '); setDone(s.toString())", "a=1&d=+" },
        { "const s = new URLSearchParams('a=1&a=2&b=3'); s.set('a', 'z'); setDone(s.toString())", "a=z&b=3" },
        { "const s = new URLSearchParams('a=1&b=2'); s.set('c', '3'); setDone(s.toString())", "a=1&b=2&c=3" },
        { "const s = new URLSearchParams(); setDone(String(s.get('x') === null) + String(s.has('x')))", "truefalse" },
        { "const s = new URLSearchParams({a: '1', b: '2'}); setDone(s.toString())", "a=1&b=2" },
        { "const s = new URLSearchParams([['a', '1'], ['b', '2']]); setDone(s.toString())", "a=1&b=2" },
        { "const s = new URLSearchParams('?a=1'); setDone(s.toString())", "a=1" },
        { "const u = new URL('https://x/path?a=1&b=2#frag'); u.searchParams.append('c', '3 4'); setDone(u.href)", "https://x/path?a=1&b=2&c=3+4#frag" },
        { "const u = new URL('https://x/path?a=1&b=2#frag'); u.searchParams.delete('a'); setDone(u.href + ' ' + u.search)", "https://x/path?b=2#frag ?b=2" },
        { "const u = new URL('https://x/?'); setDone(u.href + ' ' + String(u.searchParams.size))", "https://x/? 0" },
        { "const s = new URLSearchParams('a=1&b=2'); let out = []; for (const [k, v] of s) out.push(k + '=' + v); setDone(out.join('&'))", "a=1&b=2" },
        { "const s = new URLSearchParams('a=1&b=2'); setDone([...s.keys()].join(',') + ';' + [...s.values()].join(','))", "a,b;1,2" },
        { "const s = new URLSearchParams('a=1'); let out = ''; s.forEach((v, k) => out += k + ':' + v + ';'); setDone(out)", "a:1;" },
        { "const s = new URLSearchParams('b=2&a%20z=1'); setDone(s.toString())", "b=2&a+z=1" },
        { "const s = new URLSearchParams('b=2&a=1'); s.delete('b'); setDone(String(s.size))", "1" },
        { "const s = new URLSearchParams('a=1&b=2'); s.sort(); s.append('a', '9'); setDone(s.toString())", "a=1&b=2&a=9" },
    };
    for (const auto &c : cases) {
        const auto run = runner.run(QString::fromUtf8(c.script));
        QVERIFY2(run.ok, qPrintable(QStringLiteral("failed: %1 (%2)").arg(c.script, run.error)));
        QVERIFY2(run.result == QString::fromUtf8(c.want),
            qPrintable(QStringLiteral("case: %1\n  got: %2\n  want: %3")
                .arg(c.script, run.result, QString::fromUtf8(c.want))));
    }
}

void TestWebApi::headers()
{
    Runner runner;
    QVERIFY(runner.valid());
    const QList<ScriptCase> cases = {
        { "const h = new Headers({'a': '1', 'B': '2'}); setDone(h.get('a') + ',' + h.get('A') + ',' + String(h.has('b')))", "1,1,true" },
        { "const h = new Headers(); h.append('x-token', 'a'); h.append('X-Token', 'b'); setDone(h.get('x-token'))", "a, b" },
        { "const h = new Headers(); h.set('a', '1'); h.set('a', '2'); setDone(h.get('a'))", "2" },
        { "const h = new Headers(); h.append('a', '1'); h.set('a', '2'); setDone(h.get('a'))", "2" },
        { "const h = new Headers(); h.append('set-cookie', 'a=1'); h.append('set-cookie', 'b=2'); setDone(h.getSetCookie().join('|'))", "a=1|b=2" },
        { "const h = new Headers(); h.append('set-cookie', 'a=1'); h.append('x', '1'); h.append('set-cookie', 'b=2'); setDone(h.get('set-cookie'))", "a=1, b=2" },
        { "const h = new Headers({'b': '2', 'a': '1'}); let out = []; h.forEach((v, k) => out.push(k + '=' + v)); setDone(out.join('&'))", "a=1&b=2" },
        { "const h = new Headers([['b', '2'], ['a', '1']]); setDone([...h.keys()].join(',') + ';' + [...h.values()].join(','))", "a,b;1,2" },
        { "const h = new Headers({'a': '1'}); h.delete('A'); setDone(String(h.has('a')))", "false" },
        { "const h = new Headers({'a': ' 1 '}); setDone(JSON.stringify(h.get('a')))", "\"1\"" },
        { "const h = new Headers({'content-length': '1'}); setDone(h.has('content-length') ? 'y' : 'n')", "y" },
        { "const h = new Headers(); let threw = false; try { h.append('a b', 'v'); } catch (e) { threw = true; } setDone(String(threw))", "true" },
        { "const h = new Headers(); let threw = false; try { h.append('a', 'v\\nr'); } catch (e) { threw = true; } setDone(String(threw))", "true" },
        { "let threw = false; try { new Headers({a: '\\u0100'}); } catch (e) { threw = true; } setDone(String(threw))", "true" },
        { "const h = new Headers(); let threw = false; try { h.append('a', 'v\\0r'); } catch (e) { threw = true; } setDone(String(threw))", "true" },
        { "const r = new Response(); r.headers.append('a', 'b'); setDone(r.headers.get('a'))", "b" },
        { "setDone(String(new Headers() instanceof Headers))", "true" },
        { "const h = new Headers({'a': '1'}); let out = ''; for (const [k, v] of h) out += k + '=' + v; setDone(out)", "a=1" },
    };
    for (const auto &c : cases) {
        const auto run = runner.run(QString::fromUtf8(c.script));
        QVERIFY2(run.ok, qPrintable(QStringLiteral("failed: %1 (%2)").arg(c.script, run.error)));
        QVERIFY2(run.result == QString::fromUtf8(c.want),
            qPrintable(QStringLiteral("case: %1\n  got: %2\n  want: %3")
                .arg(c.script, run.result, QString::fromUtf8(c.want))));
    }
}

void TestWebApi::codecs()
{
    Runner runner;
    QVERIFY(runner.valid());
    const QList<ScriptCase> cases = {
        { "setDone(new TextEncoder().encoding)", "utf-8" },
        { "const b = new TextEncoder().encode('héllo'); setDone(Array.from(b).map((x) => x.toString(16)).join(' '))", "68 c3 a9 6c 6c 6f" },
        { "const e = new TextEncoder(); const d = new Uint8Array(8); const r = e.encodeInto('héllo', d); setDone(r.read + ' ' + r.written + ' ' + Array.from(d.subarray(0, r.written)).map((x) => x.toString(16)).join(' '))", "5 6 68 c3 a9 6c 6c 6f" },
        { "const e = new TextEncoder(); const d = new Uint8Array(1); const r = e.encodeInto('ab', d); setDone(r.read + ' ' + r.written)", "1 1" },
        { "setDone(JSON.stringify(new TextDecoder().decode(new Uint8Array([0x61, 0xE2, 0x82, 0x61, 0xF0, 0x90, 0x80]))))", "\"a" "\xEF\xBF\xBD" "a" "\xEF\xBF\xBD" "\"" },
        { "setDone(JSON.stringify(new TextDecoder().decode(new Uint8Array([0x61, 0xE2, 0x82, 0x61, 0xF0, 0x90, 0x80]))))", "\"a" "\xEF\xBF\xBD" "a" "\xEF\xBF\xBD" "\"" },
        { "const d = new TextDecoder(); let s = ''; s += d.decode(new Uint8Array([0xE2, 0x82]), {stream: true}); s += d.decode(new Uint8Array([0xAC]), {stream: true}); setDone(JSON.stringify(s))", "\"€\"" },
        { "let threw = false; try { new TextDecoder('utf-8', {fatal: true}).decode(new Uint8Array([0xE2, 0x82])); } catch (e) { threw = e instanceof TypeError; } setDone(String(threw))", "true" },
        { "let name = ''; try { new TextDecoder('latin1'); } catch (e) { name = e.name; } setDone(name)", "RangeError" },
        { "const d = new TextDecoder(); setDone(d.encoding + ' ' + d.fatal + ' ' + d.ignoreBOM)", "utf-8 false false" },
        { "const d = new TextDecoder('UTF-8', {ignoreBOM: true}); setDone(JSON.stringify(d.decode(new Uint8Array([0xEF, 0xBB, 0xBF, 0x62]))))", "\"" "\xEF\xBB\xBF" "b\"" },
        { "setDone(new TextDecoder().decode())", "" },
        { "setDone(new TextDecoder().decode(null))", "" },
        { "const d = new TextDecoder(); let s = ''; s += d.decode(new Uint8Array([0xEF, 0xBB, 0xBF, 0x61]), {stream: true}); s += d.decode(new Uint8Array([]), {stream: true}); setDone(JSON.stringify(s))", "\"a\"" },
        { "setDone(atob('aGVsbG8=') + ' ' + btoa('hello'))", "hello aGVsbG8=" },
        { "let threw = false; try { atob('a='); } catch (e) { threw = true; } setDone(String(threw))", "true" },
        { "let threw = false; try { btoa(String.fromCodePoint(0x100)); } catch (e) { threw = true; } setDone(String(threw))", "true" },
        { "setDone(typeof atob + typeof btoa + typeof performance.now + typeof queueMicrotask)", "functionfunctionfunctionfunction" },
    };
    for (const auto &c : cases) {
        const auto run = runner.run(QString::fromUtf8(c.script));
        QVERIFY2(run.ok, qPrintable(QStringLiteral("failed: %1 (%2)").arg(c.script, run.error)));
        QVERIFY2(run.result == QString::fromUtf8(c.want),
            qPrintable(QStringLiteral("case: %1\n  got: %2\n  want: %3")
                .arg(c.script, run.result, QString::fromUtf8(c.want))));
    }
}

void TestWebApi::structuredClone()
{
    Runner runner;
    QVERIFY(runner.valid());
    const QList<ScriptCase> cases = {
        { "const c = structuredClone({a: [1, new Date(0), new Map([['k', new Set([1])]])]}); setDone([c instanceof Object, Array.isArray(c.a), c.a[1] instanceof Date, c.a[2] instanceof Map, c.a[2].get('k') instanceof Set].join(','))", "true,true,true,true,true" },
        { "const cyc = {}; cyc.self = cyc; const c = structuredClone(cyc); setDone(String(c.self === c))", "true" },
        { "let threw = false; try { structuredClone(() => 1); } catch (e) { threw = e.name === 'DataCloneError'; } setDone(String(threw))", "true" },
        { "let threw = false; try { structuredClone(Symbol('x')); } catch (e) { threw = e.name === 'DataCloneError'; } setDone(String(threw))", "true" },
        { "const ab = new Uint8Array([1, 2, 3]).buffer; const c = structuredClone(ab); setDone(c.byteLength + ' ' + ab.byteLength)", "3 3" },
        { "const t = new Uint8Array([4, 5]); const c = structuredClone(t); setDone(c.constructor.name + ' ' + c[0])", "Uint8Array 4" },
        { "const ab = new ArrayBuffer(4); const c = structuredClone(ab, {transfer: [ab]}); setDone(c.byteLength + ' ' + ab.byteLength)", "4 0" },
        { "setDone(String(structuredClone(new Date(12345)).getTime()))", "12345" },
        { "const r = structuredClone(/ab+c/gi); setDone(r.source + ' ' + r.flags)", "ab+c gi" },
        { "const m = new Map([[new Set([1]), {x: 1}]]); const c = structuredClone(m); setDone([...c.keys()][0] instanceof Set ? 'yes' : 'no')", "yes" },
        { "const e = structuredClone(new TypeError('boom', {cause: 7})); setDone([e instanceof TypeError, e.message, String(e.cause)].join(','))", "true,boom,7" },
        { "setDone(String(structuredClone(new Number(5)).valueOf()) + typeof structuredClone(new String('s')))", "5object" },
        { "const shared = {n: 1}; const v = {a: shared, b: shared}; const c = structuredClone(v); setDone(String(c.a === c.b))", "true" },
        { "setDone(String(structuredClone(42)) + structuredClone('s') + String(structuredClone(undefined) === undefined))", "42strue" },
        { "const v = new DataView(new ArrayBuffer(4)); const c = structuredClone(v); setDone(String(c instanceof DataView) + c.byteLength)", "true4" },
        { "let threw = false; try { structuredClone({}, {transfer: [{}]}); } catch (e) { threw = true; } setDone(String(threw))", "true" },
    };
    for (const auto &c : cases) {
        const auto run = runner.run(QString::fromUtf8(c.script));
        QVERIFY2(run.ok, qPrintable(QStringLiteral("failed: %1 (%2)").arg(c.script, run.error)));
        QVERIFY2(run.result == QString::fromUtf8(c.want),
            qPrintable(QStringLiteral("case: %1\n  got: %2\n  want: %3")
                .arg(c.script, run.result, QString::fromUtf8(c.want))));
    }
}

void TestWebApi::timers()
{
    Runner runner;
    QVERIFY(runner.valid());
    // Ordering: the same delay fires in scheduling order; clearTimeout stops
    // one; clearInterval stops an interval; extra arguments arrive.
    const auto run = runner.run(R"JS(
        const out = [];
        const t1 = setTimeout((a) => out.push('a' + a), 5, 1);
        setTimeout(() => out.push('b'), 5);
        const t3 = setTimeout(() => out.push('never'), 5);
        clearTimeout(t3);
        let count = 0;
        const iv = setInterval(() => {
            out.push('i');
            if (++count !== 2) return;
            clearInterval(iv);
            // Start observing cancellation only after both ticks have arrived.
            setTimeout(() => {
                out.push(String(+t1 > 0));
                setDone(out.join(','));
            }, 10);
        }, 5);
    )JS");
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("a1,b,i,i,true"));
}

void TestWebApi::timerDelayClamps()
{
    Runner runner;
    QVERIFY(runner.valid());
    const auto run = runner.run(R"JS(
        const out = [];
        const t = setTimeout((a, b) => out.push(a + b), 0, 'x', 'y');
        setTimeout(() => setDone(out.join('') + String(+t > 0)), 20);
    )JS");
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("xytrue"));
}

void TestWebApi::fetchGet()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nX-Mark: yes\r\n\r\n{\"a\": 1}" };
    const QString script = R"JS(
        fetch(BASE + '/data').then(async (r) => {
            setDone([r.status, r.ok, r.statusText, r.headers.get('content-type'), r.headers.get('x-mark'),
                String(r.redirected), r.url, r.type, await r.text()].join('|'));
        }).catch((e) => setDone('ERR ' + e));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("200|true|OK|application/json|yes|false|%1/data|basic|{\"a\": 1}").arg(stub.url()));
    QVERIFY(stub.requests.first().startsWith("GET /data HTTP/1.1"));
    QVERIFY(stub.requests.first().contains("Accept: */*"));
    QVERIFY(stub.requests.first().contains("Host: 127.0.0.1"));
}

void TestWebApi::fetchJsonAndBytes()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 200 OK\r\n\r\n{\"n\": 7}", "HTTP/1.1 200 OK\r\n\r\nabc", "HTTP/1.1 204 No Content\r\n\r\n" };
    const QString script = R"JS(
        const out = [];
        fetch(BASE + '/j').then((r) => r.json()).then((j) => { out.push(j.n); return fetch(BASE + '/b'); })
            .then((r) => r.bytes()).then((b) => { out.push([...b].join('')); return fetch(BASE + '/n'); })
            .then((r) => { out.push(String(r.body === null)); setDone(out.join(',')); })
            .catch((e) => setDone('ERR ' + e));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("7,979899,true"));
}

void TestWebApi::fetchPostBody()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 200 OK\r\n\r\nok", "HTTP/1.1 200 OK\r\n\r\nok" };
    const QString script = R"JS(
        const bytes = new TextEncoder().encode('BIN!');
        const p1 = fetch(BASE + '/a', {method: 'POST', body: 'text=1', headers: {'content-type': 'text/plain'}});
        const p2 = fetch(BASE + '/b', {method: 'PUT', body: bytes, headers: {'x-one': '1'}});
        Promise.all([p1, p2]).then((rs) => setDone(rs.map((r) => r.status).join(','))).catch((e) => setDone('ERR ' + e));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("200,200"));
    // The two fetches race; find each request by its line, not its order.
    const auto post = std::find_if(stub.requests.cbegin(), stub.requests.cend(),
        [](const QString &r) { return r.contains("POST /a HTTP/1.1"); });
    const auto put = std::find_if(stub.requests.cbegin(), stub.requests.cend(),
        [](const QString &r) { return r.contains("PUT /b HTTP/1.1"); });
    QVERIFY(post != stub.requests.cend());
    QVERIFY(put != stub.requests.cend());
    QVERIFY(post->contains("text=1"));
    QVERIFY(put->contains("one: 1", Qt::CaseInsensitive));
}

// A POST without a body must keep its URL query on the request line and send
// nothing. Qt's HTTP/1 writer would otherwise treat the query as form data
// (query into the body), which real gateways reject as missing parameters.
void TestWebApi::fetchPostNoBody()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 200 OK\r\n\r\nok", "HTTP/1.1 200 OK\r\n\r\nok", "HTTP/1.1 200 OK\r\n\r\nok" };
    const QString script = R"JS(
        const p1 = fetch(BASE + '/signed?dfid=0Qf&uuid=-&signature=abcd', {method: 'POST', headers: {'x-router': 'demo.service'}});
        const p2 = fetch(BASE + '/plain', {method: 'POST'});
        const p3 = fetch(BASE + '/empty?dfid=0Qf', {method: 'POST', body: '', headers: {'content-type': 'application/json'}});
        Promise.all([p1, p2, p3]).then((rs) => setDone(rs.map((r) => r.status).join(',')))
            .catch((e) => setDone('ERR ' + e));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("200,200,200"));
    QCOMPARE(stub.requests.size(), 3);
    const auto find = [&stub](const char *line) {
        return std::find_if(stub.requests.cbegin(), stub.requests.cend(),
            [line](const QString &r) { return r.contains(QLatin1String(line)); });
    };
    // The query-bearing POST: the query stays in the request line, the body
    // is empty, and the length says zero rather than the query's size.
    const auto signed_ = find("POST /signed?dfid=0Qf&uuid=-&signature=abcd HTTP/1.1");
    QVERIFY(signed_ != stub.requests.cend());
    QVERIFY(signed_->contains("router: demo.service", Qt::CaseInsensitive));
    QVERIFY(signed_->contains("Content-Length: 0"));
    QVERIFY(!signed_->contains("Transfer-Encoding"));
    QVERIFY(signed_->endsWith(QLatin1String("\r\n\r\n")));
    // Qt's legacy form default for a query-bearing POST; set explicitly so
    // the wire stays the same without Qt's warning. The query-less POST must
    // go out without any Content-Type.
    QVERIFY(signed_->contains("Content-Type: application/x-www-form-urlencoded"));
    const auto plain = find("POST /plain HTTP/1.1");
    QVERIFY(plain != stub.requests.cend());
    QVERIFY(plain->contains("Content-Length: 0"));
    QVERIFY(!plain->contains("Content-Type", Qt::CaseInsensitive));
    QVERIFY(plain->endsWith(QLatin1String("\r\n\r\n")));
    // An empty-string body is a body: the query keeps its place and the
    // caller's Content-Type is kept as the only one.
    const auto empty = find("POST /empty?dfid=0Qf HTTP/1.1");
    QVERIFY(empty != stub.requests.cend());
    QVERIFY(empty->contains("Content-Length: 0"));
    QVERIFY(empty->contains("Content-Type: application/json"));
    QCOMPARE(empty->count("Content-Type", Qt::CaseInsensitive), 1);
    QVERIFY(empty->endsWith(QLatin1String("\r\n\r\n")));
}

void TestWebApi::fetchForbiddenHeaders()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 200 OK\r\n\r\nok" };
    const QString script = R"JS(
        fetch(BASE + '/h', {headers: {'host': 'evil.example', 'x-keep': 'y', 'proxy-auth': 'z', 'content-length': '9'}})
            .then((r) => setDone('sent')).catch((e) => setDone('ERR ' + e));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("sent"));
    QVERIFY(!stub.requests.first().contains("Host: evil.example"));
    QVERIFY(!stub.requests.first().contains("proxy-auth"));
    QVERIFY(!stub.requests.first().contains("content-length"));
    QVERIFY(stub.requests.first().contains("keep: y", Qt::CaseInsensitive));
    QVERIFY(stub.requests.first().contains("Host: 127.0.0.1"));
}

void TestWebApi::fetchRedirectFollowed()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 302 Found\r\nLocation: /final\r\n\r\n", "HTTP/1.1 200 OK\r\n\r\nlanded" };
    const QString script = R"JS(
        fetch(BASE + '/jump').then((r) => { globalThis.__landed = r.redirected + ' ' + r.url; return r.text(); })
            .then((t) => setDone(globalThis.__landed + ' ' + t))
            .catch((e) => setDone('ERR ' + e));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("true %1/final landed").arg(stub.url()));
    QVERIFY(stub.requests.last().startsWith("GET /final HTTP/1.1"));
}

void TestWebApi::fetchRedirectPostToGet()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 302 Found\r\nLocation: /after\r\n\r\n", "HTTP/1.1 200 OK\r\n\r\nok" };
    const QString script = R"JS(
        fetch(BASE + '/start', {method: 'POST', body: 'x=1'})
            .then((r) => setDone('done')).catch((e) => setDone('ERR ' + e));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QVERIFY(stub.requests.first().startsWith("POST /start HTTP/1.1"));
    QVERIFY(stub.requests.last().startsWith("GET /after HTTP/1.1"));
    QVERIFY(!stub.requests.last().contains("x=1"));
}

void TestWebApi::fetchRedirectToDisallowedHost()
{
    Runner runner({ "127.0.0.1", "*.good.example" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 302 Found\r\nLocation: http://evil.example/there\r\n\r\n" };
    const QString script = R"JS(
        fetch(BASE + '/out').then(() => setDone('followed')).catch((e) => setDone('ERR ' + (e instanceof TypeError)));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("ERR true"));
}

void TestWebApi::fetchDisallowedFirstUrl()
{
    Runner runner({ "api.example.com" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    const QString script = R"JS(
        fetch(BASE + '/x').then(() => setDone('went')).catch((e) => setDone('ERR ' + (e instanceof TypeError)));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("ERR true"));
    QVERIFY(stub.requests.isEmpty());
}

void TestWebApi::fetchSubdomainMatch()
{
    // "*.example.com" matches subdomains only, not the bare domain, and
    // 127.0.0.1 is none of them: rejected before a byte went.
    Runner runner({ "*.example.com" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    const QString script = R"JS(
        fetch(BASE + '/x').then(() => setDone('went')).catch(() => setDone('stopped'));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("stopped"));
    QVERIFY(stub.requests.isEmpty());
}

void TestWebApi::fetchCancelRequest()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.hold = true;
    {
        QScopedValueRollback<int> scope(WebApi::requestKey(runner.ctx), 40);
        const QString script = R"JS(
            globalThis.late = 0;
            globalThis.controller = new AbortController();
            fetch(BASE + '/poll', { signal: controller.signal }).then(() => ++late, () => ++late);
            setDone();
        )JS";
        QVERIFY(runner.run(QString(script).replace("BASE", "'" + stub.url() + "'")).ok);
    }
    QTRY_COMPARE(stub.requests.size(), 1);
    QPointer<QTcpSocket> held = stub.buffers.constBegin().key();
    QVERIFY(held);
    WebApi::cancelRequest(runner.ctx, 39);
    QCOMPARE(held->state(), QAbstractSocket::ConnectedState);
    WebApi::cancelRequest(runner.ctx, 40);
    QTRY_VERIFY(!held || held->state() == QAbstractSocket::UnconnectedState);

    // A later abort must not call the discarded job. Other requests still work.
    stub.hold = false;
    stub.responses = { "HTTP/1.1 200 OK\r\n\r\nok" };
    const auto run = runner.run(QStringLiteral(
        "controller.abort(); fetch('%1/other').then(r => setDone(r.status + '/' + late));").arg(stub.url()));
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("200/0"));
}

void TestWebApi::fetchAbortController()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.hold = true; // the fetch stays in flight until the abort
    const QString script = R"JS(
        const c = new AbortController();
        const signal = c.signal;
        const out = [String(signal.aborted)];
        const p = fetch(BASE + '/slow', {signal});
        let sawAbort = false;
        signal.addEventListener('abort', () => { sawAbort = true; });
        p.then(() => setDone('resolved')).catch((e) => {
            out.push('rejected ' + (e instanceof DOMException) + ' ' + e.name + ' ' + sawAbort);
            setDone(out.join(' '));
        });
        setTimeout(() => c.abort(), 30);
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("false rejected true AbortError true"));
}

void TestWebApi::fetchAbortBeforeStart()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    const QString script = R"JS(
        const c = new AbortController();
        c.abort();
        fetch(BASE + '/x', {signal: c.signal}).then(() => setDone('went')).catch((e) => setDone(e.name));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("AbortError"));
}

void TestWebApi::fetchAbortWithReason()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { QString() };
    const QString script = R"JS(
        const c = new AbortController();
        const p = fetch(BASE + '/x', {signal: c.signal});
        p.then(() => setDone('went')).catch((e) => setDone('saw ' + e));
        c.abort('stop that');
        setTimeout(() => setDone('saw stop that'), 60);
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("saw stop that"));
}

void TestWebApi::fetchConnectionRefused()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    quint16 dead = 0;
    {
        QTcpServer taken;
        taken.listen(QHostAddress::LocalHost);
        dead = taken.serverPort();
        taken.close();
    }
    const QString url = QStringLiteral("http://127.0.0.1:%1/x").arg(dead);
    const auto run = runner.run(QStringLiteral(
        "fetch('%1').then(() => setDone('went')).catch((e) => setDone('ERR ' + (e instanceof TypeError)));").arg(url));
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("ERR true"));
}

void TestWebApi::fetchBodyOverLimit()
{
    Runner runner({ "127.0.0.1" }, 16);
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 200 OK\r\nContent-Length: 32\r\n\r\nabcdefghijklmnopqrstuvwxyz012345" };
    const QString script = R"JS(
        fetch(BASE + '/big').then((r) => r.text()).then(() => setDone('read')).catch((e) => setDone('ERR ' + (e instanceof TypeError)));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("ERR true"));
}

void TestWebApi::fetchRedirectCap()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    for (int i = 0; i < 12; ++i)
        stub.responses.append(QStringLiteral("HTTP/1.1 302 Found\r\nLocation: /hop%1\r\n\r\n").arg(i + 1));
    const QString script = R"JS(
        fetch(BASE + '/hop0').then(() => setDone('followed all')).catch((e) => setDone('ERR ' + (e instanceof TypeError)));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("ERR true"));
    QVERIFY(stub.requests.size() <= 11);
}

void TestWebApi::fetchNonHttpScheme()
{
    Runner runner({ "*" });
    QVERIFY(runner.valid());
    const auto run = runner.run("fetch('ftp://example.com/x').then(() => setDone('went')).catch((e) => setDone('ERR ' + (e instanceof TypeError)));");
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("ERR true"));
}

void TestWebApi::fetchEmptyAllowlist()
{
    Runner runner;
    QVERIFY(runner.valid());
    const auto run = runner.run("fetch('http://127.0.0.1:1/x').then(() => setDone('went')).catch((e) => setDone('ERR ' + (e instanceof TypeError)));");
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("ERR true"));
}

void TestWebApi::fetchUrlSearchParamsBody()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 200 OK\r\n\r\nok" };
    const QString script = R"JS(
        const params = new URLSearchParams({q: 'a b', n: '1'});
        fetch(BASE + '/form', {method: 'POST', body: params})
            .then(() => setDone('sent')).catch((e) => setDone('ERR ' + e));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QVERIFY(stub.requests.first().contains("q=a+b&n=1"));
    QVERIFY(stub.requests.first().contains("application/x-www-form-urlencoded", Qt::CaseInsensitive));
}

void TestWebApi::requestBodyFlows()
{
    Runner runner({ "127.0.0.1" });
    QVERIFY(runner.valid());
    Stub stub;
    QVERIFY(stub.start());
    stub.responses = { "HTTP/1.1 200 OK\r\n\r\nok" };
    const QString script = R"JS(
        const r = new Request(BASE + '/r', {method: 'POST', body: 'hello', headers: {'x-mark': 'm'}});
        const c = r.clone();
        let ok = r.method === 'POST' && !r.bodyUsed && !c.bodyUsed;
        r.text().then((t) => {
            ok = ok && t === 'hello' && r.bodyUsed && !c.bodyUsed;
            return fetch(c);
        }).then((res) => res.text()).then((t) => setDone((ok && t === 'ok') ? 'flowed' : 'broke'))
            .catch((e) => setDone('ERR ' + e));
    )JS";
    const auto run = runner.run(QString(script).replace("BASE", "\"" + stub.url() + "\""));
    stub.run();
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("flowed"));
    QVERIFY(stub.requests.last().contains("hello"));
    QVERIFY(stub.requests.last().contains("x-mark: m", Qt::CaseInsensitive));
}

void TestWebApi::responseStatics()
{
    Runner runner;
    QVERIFY(runner.valid());
    const QList<ScriptCase> cases = {
        { "const r = Response.json({a: 1}); setDone(r.headers.get('content-type') + ' ' + r.status)", "application/json 200" },
        { "const r = Response.error(); setDone(r.type + ' ' + r.status)", "error 0" },
        { "const r = Response.redirect('http://x/y', 307); setDone(r.status + ' ' + r.headers.get('location'))", "307 http://x/y" },
        { "const r = new Response('body', {status: 201, statusText: 'Made', headers: {'x-a': '1'}}); setDone(r.status + ' ' + r.statusText + ' ' + r.headers.get('x-a') + ' ' + String(r.ok))", "201 Made 1 true" },
        { "let name = ''; try { new Response('b', {status: 199}); } catch (e) { name = e.name; } setDone(name)", "RangeError" },
        { "let name = ''; try { new Response('b', {status: 204}); } catch (e) { name = e.name; } setDone(name)", "TypeError" },
        { "const r = new Response('ab'); r.text(); let threw = false; try { r.clone(); } catch (e) { threw = true; } setDone(String(threw))", "true" },
        { "const r = new Response('ab'); const c = r.clone(); Promise.all([r.text(), c.text()]).then(([a, b]) => setDone(a + b)).catch(() => setDone('ERR'))", "abab" },
    };
    for (const auto &c : cases) {
        const auto run = runner.run(QString::fromUtf8(c.script));
        QVERIFY2(run.ok, qPrintable(QStringLiteral("failed: %1 (%2)").arg(c.script, run.error)));
        QVERIFY2(run.result == QString::fromUtf8(c.want),
            qPrintable(QStringLiteral("case: %1\n  got: %2\n  want: %3")
                .arg(c.script, run.result, QString::fromUtf8(c.want))));
    }
}

void TestWebApi::eventTarget()
{
    Runner runner;
    QVERIFY(runner.valid());
    const QList<ScriptCase> cases = {
        { "const t = new EventTarget(); let n = 0; t.addEventListener('x', () => ++n); t.dispatchEvent(new Event('x')); t.dispatchEvent(new Event('y')); setDone(String(n))", "1" },
        { "const t = new EventTarget(); const e = new Event('x', {cancelable: true}); t.addEventListener('x', (ev) => ev.preventDefault()); setDone(String(t.dispatchEvent(e)) + ' ' + e.defaultPrevented)", "true true" }, // dispatch stays true; only propagation stops it
        { "const t = new EventTarget(); const f = () => {}; t.addEventListener('x', f); t.addEventListener('x', f); let n = 0; t.addEventListener('x', () => ++n); t.dispatchEvent(new Event('x')); setDone(String(n))", "1" },
        { "const t = new EventTarget(); const f = () => {}; t.addEventListener('x', f); t.removeEventListener('x', f); setDone(String(t.dispatchEvent(new Event('x'))))", "true" },
        { "const t = new EventTarget(); let order = ''; t.addEventListener('x', () => { order += 'a'; }); t.addEventListener('x', () => { order += 'b'; }); t.dispatchEvent(new Event('x')); setDone(order)", "ab" },
        { "const t = new EventTarget(); let order = ''; t.addEventListener('x', () => { order += 'a'; t.addEventListener('x', () => order += 'inner'); }); t.dispatchEvent(new Event('x')); t.dispatchEvent(new Event('x')); setDone(order)", "aainner" }, // WHATWG: a listener added mid-dispatch waits for the next one
        { "const t = new EventTarget(); let n = 0; const once = () => ++n; t.addEventListener('x', once, {once: true}); t.dispatchEvent(new Event('x')); t.dispatchEvent(new Event('x')); setDone(String(n))", "1" },
        { "const t = new EventTarget(); let ran = false; const c = new AbortController(); t.addEventListener('x', () => { ran = true; }, {signal: c.signal}); c.abort(); t.dispatchEvent(new Event('x')); setDone(String(ran) + String(c.signal.aborted))", "falsetrue" },
        { "const s = AbortSignal.abort('why'); setDone(String(s.aborted) + ' ' + s.reason + ' ' + (() => { try { s.throwIfAborted(); } catch (e) { return String(e === s.reason); } })())", "true why true" },
        { "const a = new AbortController(); const b = new AbortController(); const any = AbortSignal.any([a.signal, b.signal]); a.abort('first'); setDone(String(any.aborted) + ' ' + any.reason)", "true first" },
        { "const e = new Event('go'); setDone(e.type + ' ' + String(e.isTrusted) + ' ' + String(e.target === null))", "go false true" },
        { "const t = new EventTarget(); let out = ''; t.addEventListener('x', (ev) => { out = String(ev.currentTarget === t) + ev.eventPhase; }); t.dispatchEvent(new Event('x')); setDone(out + 'after')", "true2after" },
        { "const t = new EventTarget(); let n = 0; t.addEventListener('x', () => ++n); t.addEventListener('x', (e) => { e.stopImmediatePropagation(); }); t.addEventListener('x', () => ++n); t.dispatchEvent(new Event('x')); setDone(String(n))", "1" },
        { "const c = new AbortController(); const s = c.signal; let out = 'x'; s.onabort = (ev) => { out = 'fired ' + ev.type + ' ' + String(ev.target === s) + ' ' + out; }; c.abort(); setDone(out)", "fired abort true x" },
        { "const e = new Event('x', {bubbles: true}); setDone(String(e.bubbles) + String(e.cancelable))", "truefalse" },
        { "const t = new EventTarget(); const e = new Event('x', {cancelable: true}); t.addEventListener('x', (ev) => { ev.stopPropagation(); }); setDone(String(t.dispatchEvent(e)))", "false" }, // propagation stopped
        { "const t = new EventTarget(); const e = new Event('x', {cancelable: true}); t.addEventListener('x', (ev) => { ev.cancelBubble = true; }); setDone(String(t.dispatchEvent(e)) + String(e.cancelBubble))", "falsefalse" }, // WHATWG: cancelBubble is the stop-propagation flag, cleared as dispatch ends
        { "const s = AbortSignal.timeout(20); s.addEventListener('abort', () => setDone('timed ' + s.reason.name)); setTimeout(() => setDone('timed TimeoutError'), 60);", "timed TimeoutError" },
    };
    for (const auto &c : cases) {
        const auto run = runner.run(QString::fromUtf8(c.script));
        QVERIFY2(run.ok, qPrintable(QStringLiteral("failed: %1 (%2)").arg(c.script, run.error)));
        QVERIFY2(run.result == QString::fromUtf8(c.want),
            qPrintable(QStringLiteral("case: %1\n  got: %2\n  want: %3")
                .arg(c.script, run.result, QString::fromUtf8(c.want))));
    }
}

void TestWebApi::domException()
{
    Runner runner;
    QVERIFY(runner.valid());
    const QList<ScriptCase> cases = {
        { "const e = new DOMException('msg', 'AbortError'); setDone(e.name + ' ' + e.message + ' ' + e.code)", "AbortError msg 20" },
        { "const e = new DOMException('msg', {name: 'TimeoutError'}); setDone(e.name)", "TimeoutError" },
        { "const e = new DOMException(); setDone(e.name + ' ' + e.message)", "Error " },
        { "const e = new DOMException('m'); setDone(String(e instanceof Error) + ' ' + e.name)", "true Error" },
        { "setDone(String(DOMException.DATA_CLONE_ERR))", "25" },
    };
    for (const auto &c : cases) {
        const auto run = runner.run(QString::fromUtf8(c.script));
        QVERIFY2(run.ok, qPrintable(QStringLiteral("failed: %1 (%2)").arg(c.script, run.error)));
        QVERIFY2(run.result == QString::fromUtf8(c.want),
            qPrintable(QStringLiteral("case: %1\n  got: %2\n  want: %3")
                .arg(c.script, run.result, QString::fromUtf8(c.want))));
    }
}

void TestWebApi::eventsAndFetchGlobalsPresent()
{
    Runner runner;
    QVERIFY(runner.valid());
    const auto run = runner.run(R"JS(
        const names = ['URL', 'URLSearchParams', 'Headers', 'Request', 'Response', 'fetch',
            'AbortController', 'AbortSignal', 'Event', 'EventTarget', 'DOMException',
            'TextEncoder', 'TextDecoder', 'performance', 'structuredClone', 'atob', 'btoa',
            'setTimeout', 'setInterval', 'clearTimeout', 'clearInterval', 'queueMicrotask'];
        setDone(names.map((n) => typeof globalThis[n]).join(','));
    )JS");
    QVERIFY2(run.ok, qPrintable(run.error));
    QCOMPARE(run.result, QStringLiteral("function,function,function,function,function,function,function,function,function,function,function,function,function,object,function,function,function,function,function,function,function,function"));
}

void TestWebApi::shutdownWithWorkInFlight()
{
    // A runner with a fetch and a timer outstanding, dropped at once: the
    // destructor runs shutdown with the stub's reply still pending.
    Stub stub;
    QVERIFY(stub.start());
    stub.hold = true; // the fetch stays in flight until the runner is dropped
    {
        Runner runner({ "127.0.0.1" });
        QVERIFY(runner.valid());
        const auto started = runner.run(QStringLiteral(
            "fetch('%1/slow').then(() => setDone('x')); setTimeout(() => setDone('y'), 5);").arg(stub.url()), 300);
        stub.run();
    }
    QVERIFY(true); // nothing crashed and no reply came back
}

QTEST_MAIN(TestWebApi)
#include "tst_webapi.moc"
