// SPDX-License-Identifier: Apache-2.0
#include "SourceSession.h"
#include "SourceSessionManager.h"
#include "SourceStore.h"

#include <QDir>
#include <QEventLoop>
#include <QEvent>
#include <csignal>
#include <sys/types.h>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QtEndian>
#include <QtTest>

// The session tests run the real WanMusicPluginHost end to end. The host
// binary comes in as WAN_SOURCES_TEST_HOST_PATH (a cache entry that points at
// a built one, or the one this build made itself); the check is at run time,
// so a moc without the define still parses the class below.
#ifndef WAN_SOURCES_TEST_HOST_PATH
#define WAN_SOURCES_TEST_HOST_PATH ""
#endif

namespace {

bool save(const QString &path, const QByteArray &data)
{
    QFile out(path);
    const bool ok = out.open(QIODevice::WriteOnly | QIODevice::Truncate)
        && out.write(data) == data.size();
    out.close();
    return ok;
}

// The plugin fixtures live beside this test as real files: a moc of this
// build reads no raw strings well, and a plugin on disk is nearer the real
// thing anyway. The redirect one's port is filled in per run.
#ifndef WAN_SOURCES_FIXTURES_DIR
#define WAN_SOURCES_FIXTURES_DIR "tests/fixtures"
#endif

QByteArray fixture(const QString &name, const QString &port = QString())
{
    QString path = QStringLiteral(WAN_SOURCES_FIXTURES_DIR) + QLatin1Char('/') + name;
    if (!QFileInfo::exists(path))
        path = QStringLiteral("../") + path;
    QFile file(path);
    QByteArray bytes;
    if (file.open(QIODevice::ReadOnly))
        bytes = file.readAll();
    if (!port.isEmpty())
        bytes.replace("@PORT@", port.toUtf8());
    return bytes;
}

QString plugin(const QString &dir, const QString &name, const QString &port = QString())
{
    QDir().mkpath(dir);
    save(dir + QStringLiteral("/plugin.json"), fixture(name + QStringLiteral(".json")));
    save(dir + QStringLiteral("/index.js"), fixture(name + QStringLiteral(".js"), port));
    return dir;
}

// One RPC answer of a call, waited out in the loop. The answer may also come
// after the loop is gone (a request outliving its test) — the state is on the
// heap, and the guard is what tells the late callback the loop is gone.
struct RunState
{
    QVariantMap out;
    bool done = false;
};

// The same, for the web sign-in that the test itself answers.
struct WebState
{
    QVariantMap held;
    QVariantMap in;
    bool done = false;
    bool answered = false;
};

// Catch the helper's Starting transition before QProcess reports started.
// ChildAdded is emitted during construction, so objectNameChanged is the
// first point where it is safe to cast the child to QProcess.
class SpawnStartProbe final : public QObject
{
public:
    std::function<void(QProcess *)> onStarting;

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::ChildAdded) {
            auto *child = static_cast<QChildEvent *>(event)->child();
            connect(child, &QObject::objectNameChanged, this, [this, child](const QString &name) {
                if (name != QLatin1String("sourceHelperProcess"))
                    return;
                auto *process = qobject_cast<QProcess *>(child);
                if (!process)
                    return;
                connect(process, &QProcess::stateChanged, this,
                        [this, process](QProcess::ProcessState state) {
                            if (state == QProcess::Starting && onStarting)
                                onStarting(process);
                        });
            });
        }
        return QObject::eventFilter(watched, event);
    }
};

QVariantMap run(std::function<void(std::function<void(const QVariantMap &)>)> call,
                int timeoutMs = 20000)
{
    auto state = std::make_shared<RunState>();
    QEventLoop loop;
    QPointer<QEventLoop> guard(&loop);
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    call([state, guard](const QVariantMap &result) {
        state->done = true;
        state->out = result;
        if (guard)
            guard->quit();
    });
    if (!state->done && guard)
        loop.exec();
    QVariantMap out = state->out;
    out.insert(QStringLiteral("_done"), state->done);
    return out;
}
} // namespace

class SourceSessionTest final : public QObject
{
    Q_OBJECT
    QTemporaryDir m_home;
    SourceStore *m_store = nullptr;
    SourceInstaller *m_installer = nullptr;
    SourceSessionManager *m_manager = nullptr;
    int m_redirectPort = 0;

    static const char *hostPath() { return WAN_SOURCES_TEST_HOST_PATH; }

private slots:
    void initTestCase();
    void init();
    void cleanup();

    // The manager's and the sessions'.
    void catalogAndRevision();
    void catalogLocalized();
    void requestRoundTrip();
    void errorCodes();
    void timeout();
    void signInFlow();
    void abortSignInCancels();
    void signInPromptEvent();
    void webSignInNeedsUi();
    void waitForRedirectLands();
    void settingsReachConfigure();
    void installEmitsChangedOnce();
    void grantedRestartsHost();
    void programConsent();
    void revokeDuringSpawnStart();
    void spawnRelay();
    void idleStopsAndWakes();
    void repeatedFailuresPause();
    void playbackHandles();
    void remotePassthrough();
};

void SourceSessionTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    // The idle stop and the startup would otherwise take minutes.
    qputenv("WAN_SOURCES_IDLE_MS", "700");
    QVERIFY2(QFile::exists(QLatin1String(hostPath())), "the host binary is missing");
    QVERIFY(m_home.isValid());
    qputenv("HOME", m_home.path().toUtf8());
    // A run starts empty: whatever an earlier run left here would otherwise
    // decide what the sources and their settings look like.
    QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .removeRecursively();

    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/sources");
    plugin(root + QStringLiteral("/demo"), QStringLiteral("demo"));
    plugin(root + QStringLiteral("/basic"), QStringLiteral("basic"));
    plugin(root + QStringLiteral("/prompter"), QStringLiteral("prompter"));
    plugin(root + QStringLiteral("/webin"), QStringLiteral("web"));
    // One free loopback port for the redirect plugin's whole run.
    QTcpServer probe;
    QVERIFY(probe.listen(QHostAddress::LocalHost));
    m_redirectPort = probe.serverPort();
    probe.close();
    plugin(root + QStringLiteral("/redirect"), QStringLiteral("redirect"),
           QString::number(m_redirectPort));
    plugin(root + QStringLiteral("/broken"), QStringLiteral("broken"));
    plugin(root + QStringLiteral("/spawnable"), QStringLiteral("spawnable"));
    plugin(root + QStringLiteral("/remote"), QStringLiteral("remote"));
    plugin(root + QStringLiteral("/hangsign"), QStringLiteral("hangsign"));
    // One with a zh-CN locale file, as a real plugin ships: the catalog's
    // words come from the manifest translated by it (see catalogLocalized).
    plugin(root + QStringLiteral("/localized"), QStringLiteral("localized"));
    QDir().mkpath(root + QStringLiteral("/localized/locales"));
    save(root + QStringLiteral("/localized/locales/zh-CN.json"),
         fixture(QStringLiteral("localized-zh-CN.json")));
}

void SourceSessionTest::init()
{
    m_store = new SourceStore(this);
    m_installer = new SourceInstaller(m_store, this);
    m_installer->setHostProgram(QLatin1String(hostPath()));
    m_manager = new SourceSessionManager(m_store, m_installer, this);
    // The sessions (re)start over with the test's host path.
    m_manager->setHostProgram(QLatin1String(hostPath()));
}

void SourceSessionTest::cleanup()
{
    delete m_manager;
    m_manager = nullptr;
    m_installer = nullptr;
    m_store = nullptr;
}

void SourceSessionTest::catalogAndRevision()
{
    const auto catalog = m_manager->catalog();
    const auto sources = catalog.value(QStringLiteral("sources")).toList();
    QVERIFY(sources.size() >= 7);
    QVariantMap demo;
    for (const auto &entry : sources)
        if (entry.toMap().value(QStringLiteral("id")).toString() == QLatin1String("demo"))
            demo = entry.toMap();
    QCOMPARE(demo.value(QStringLiteral("name")).toString(), QLatin1String("Demo"));
    QCOMPARE(demo.value(QStringLiteral("playback")).toString(), QLatin1String("stream"));
    QCOMPARE(demo.value(QStringLiteral("enabled")).toBool(), true);
    QCOMPARE(demo.value(QStringLiteral("loggedIn")).toBool(), false);
    QVERIFY(catalog.value(QStringLiteral("revision")).toString().size() == 16);

    // The revision takes in the registry and every source's settings.json: a
    // setting write moves it now (the UI re-pulls on it), an enable/disable
    // does too, and both say changed() — once per turn, since the manager
    // merges the store's word with its own. Nothing that merely runs does.
    const QString before = m_manager->revision();
    QSignalSpy changed(m_manager, &SourceSessionManager::changed);
    m_manager->setSetting(QStringLiteral("demo"), QStringLiteral("greeting"), QStringLiteral("hey"));
    QTRY_COMPARE(changed.count(), 1);
    QVERIFY(m_manager->revision() != before);
    const QString withSetting = m_manager->revision();
    m_manager->setEnabled(QStringLiteral("basic"), false);
    QTRY_VERIFY(changed.count() >= 2);
    QVERIFY(m_manager->revision() != withSetting);
    m_manager->setEnabled(QStringLiteral("basic"), true);

    // The words' language is in the digest too: a switch is a real change of
    // what the catalog says, whatever the machine's locale was to begin with.
    m_manager->setLanguage(QStringLiteral("en"));
    const QString inEnglish = m_manager->revision();
    m_manager->setLanguage(QStringLiteral("zh-CN"));
    QVERIFY(m_manager->revision() != inEnglish);
}

void SourceSessionTest::catalogLocalized()
{
    // 目录名称、导航标题、设置标签与帮助、选项标签按 locales/<语言>.json 翻译。
    // 切换语言时，缺译的文本和设置值保持原样。
    m_manager->setLanguage(QStringLiteral("en"));
    auto catalog = m_manager->catalog();
    const auto find = [&catalog](const QString &id) -> QVariantMap {
        for (const auto &entry : catalog.value(QStringLiteral("sources")).toList())
            if (entry.toMap().value(QStringLiteral("id")).toString() == id)
                return entry.toMap();
        return {};
    };
    const auto en = find(QStringLiteral("localized"));
    QCOMPARE(en.value(QStringLiteral("name")).toString(), QLatin1String("Localized Source"));
    const auto enNav = en.value(QStringLiteral("navigation")).toList();
    QCOMPARE(enNav.first().toMap().value(QStringLiteral("title")).toString(),
             QLatin1String("Daily picks"));

    m_manager->setLanguage(QStringLiteral("zh-CN"));
    catalog = m_manager->catalog();
    const auto zh = find(QStringLiteral("localized"));
    QCOMPARE(zh.value(QStringLiteral("name")).toString(), QStringLiteral("本地化源"));
    const auto zhNav = zh.value(QStringLiteral("navigation")).toList();
    QCOMPARE(zhNav.first().toMap().value(QStringLiteral("title")).toString(),
             QStringLiteral("每日推荐"));
    QCOMPARE(zhNav.first().toMap().value(QStringLiteral("page")).toString(),
             QLatin1String("daily"));
    QCOMPARE(zhNav.first().toMap().value(QStringLiteral("icon")).toString(),
             QLatin1String("calendar"));
    // 无 title 的内建项不带翻译，title 为空、字段原样（catalog 的 nav 键
    // 恒在，由 UI 按 builtin/page 分派）。
    QCOMPARE(zhNav.at(1).toMap().value(QStringLiteral("builtin")).toString(),
             QLatin1String("home"));
    QCOMPARE(zhNav.at(1).toMap().value(QStringLiteral("title")).toString(), QString());

    const auto settings = zh.value(QStringLiteral("settings")).toList();
    QCOMPARE(settings.first().toMap().value(QStringLiteral("label")).toString(),
             QStringLiteral("模式"));
    const auto option = settings.first().toMap()
                            .value(QStringLiteral("options")).toList().first().toMap();
    QCOMPARE(option.value(QStringLiteral("label")).toString(), QStringLiteral("自动"));
    QCOMPARE(option.value(QStringLiteral("value")).toString(), QLatin1String("auto"));

    m_manager->setLanguage(QStringLiteral("en"));
}

void SourceSessionTest::requestRoundTrip()
{
    const auto home = run([this](auto done) {
        m_manager->request(QStringLiteral("demo"), QStringLiteral("home"), {}, 0, done);
    });
    QCOMPARE(home.value(QStringLiteral("_done")).toBool(), true);
    QCOMPARE(home.value(QStringLiteral("ok")).toBool(), true);
    QCOMPARE(home.value(QStringLiteral("source")).toString(), QLatin1String("demo"));
    QCOMPARE(home.value(QStringLiteral("method")).toString(), QLatin1String("home"));
    QCOMPARE(home.value(QStringLiteral("value")).toMap().value(QStringLiteral("title")).toString(),
             QLatin1String("hey"));   // the greeting catalogAndRevision set

    const auto stream = run([this](auto done) {
        m_manager->request(QStringLiteral("demo"), QStringLiteral("stream"),
                           QVariantMap{{"id", "t2"}, {"quality", "lossless"}}, 0, done);
    });
    const auto descriptor = stream.value(QStringLiteral("value")).toMap();
    QCOMPARE(descriptor.value(QStringLiteral("url")).toString(), QLatin1String("https://audio.example/tone.mp3"));
    QCOMPARE(descriptor.value(QStringLiteral("quality")).toString(), QLatin1String("lossless"));
    QCOMPARE(descriptor.value(QStringLiteral("headers")).toMap().value("X-Demo").toString(),
             QLatin1String("yes"));

    // No such source answers at once, as unavailable.
    const auto missing = run([this](auto done) {
        m_manager->request(QStringLiteral("nosuch"), QStringLiteral("home"), {}, 0, done);
    });
    QCOMPARE(missing.value(QStringLiteral("ok")).toBool(), false);
    QCOMPARE(missing.value(QStringLiteral("error")).toMap().value("code").toString(),
             QLatin1String("unavailable"));
}

void SourceSessionTest::errorCodes()
{
    struct Row { const char *method; const char *code; const char *messagePart; };
    const Row rows[] = {
        {"throwSignIn", "signIn", "sign in first"},
        {"throwSetup", "setup", "needs setting"},
        {"throwUnavailable", "unavailable", "gone"},
        {"throwUnsupported", "unsupported", "no"},
        {"throwPlain", "engine", "plain words"},
    };
    for (const auto &row : rows) {
        const auto answer = run([this, &row](auto done) {
            m_manager->request(QStringLiteral("basic"), QLatin1String(row.method), {}, 0, done);
        });
        QCOMPARE(answer.value(QStringLiteral("_done")).toBool(), true);
        QCOMPARE(answer.value(QStringLiteral("ok")).toBool(), false);
        QCOMPARE(answer.value(QStringLiteral("error")).toMap().value("code").toString(),
                 QLatin1String(row.code));
        QVERIFY(answer.value(QStringLiteral("error")).toMap().value("message").toString()
                .contains(QLatin1String(row.messagePart)));
    }
    // A generic throw (no code) keeps its words under the host's own kind.
    const auto plain = run([this](auto done) {
        m_manager->request(QStringLiteral("basic"), QStringLiteral("throwPlain"), {}, 0, done);
    });
    QCOMPARE(plain.value(QStringLiteral("error")).toMap().value("code").toString(),
             QLatin1String("engine"));
}

void SourceSessionTest::timeout()
{
    QElapsedTimer clock;
    clock.start();
    const auto answer = run([this](auto done) {
        m_manager->request(QStringLiteral("basic"), QStringLiteral("slow"),
                           QVariantMap{{"ms", 5000}}, 400, done);
    });
    QCOMPARE(answer.value("_done").toBool(), true);
    QCOMPARE(answer.value("ok").toBool(), false);
    QCOMPARE(answer.value("error").toMap().value("code").toString(), QLatin1String("timeout"));
    QVERIFY(clock.elapsed() < 6000);
}

void SourceSessionTest::signInFlow()
{
    QSignalSpy state(m_manager, &SourceSessionManager::stateChanged);
    const auto in = run([this](auto done) {
        m_manager->signIn(QStringLiteral("demo"), done);
    });
    QCOMPARE(in.value("ok").toBool(), true);
    QCOMPARE(in.value("value").toMap().value("name").toString(), QLatin1String("Demo Listener"));
    QVERIFY(state.count() >= 1);

    // The catalog shows what the session remembers.
    const auto catalog = m_manager->catalog();
    for (const auto &entry : catalog.value(QStringLiteral("sources")).toList()) {
        const auto source = entry.toMap();
        if (source.value(QStringLiteral("id")).toString() != QLatin1String("demo"))
            continue;
        QCOMPARE(source.value(QStringLiteral("loggedIn")).toBool(), true);
        QCOMPARE(source.value(QStringLiteral("nickname")).toString(), QLatin1String("Demo Listener"));
        QCOMPARE(source.value(QStringLiteral("avatar")).toString(), QLatin1String("http://img.example/me.png"));
    }

    const auto out = run([this](auto done) {
        m_manager->signOut(QStringLiteral("demo"), done);
    });
    QCOMPARE(out.value("ok").toBool(), true);
    QVERIFY(state.count() >= 2);
    const auto after = m_manager->catalog();
    for (const auto &entry : after.value(QStringLiteral("sources")).toList()) {
        const auto source = entry.toMap();
        if (source.value(QStringLiteral("id")).toString() == QLatin1String("demo"))
            QCOMPARE(source.value(QStringLiteral("loggedIn")).toBool(), false);
    }
}

void SourceSessionTest::abortSignInCancels()
{
    // hangsign 的 signIn 永不回来：中止后，正在等的登录调用以 cancel 收场
    // （契约 api.sourceAbortSignIn），而不是一直挂到五分钟的超时。
    QSignalSpy prompts(m_manager, &SourceSessionManager::signInPrompt);
    auto state = std::make_shared<RunState>();
    QEventLoop loop;
    QPointer<QEventLoop> guard(&loop);
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(20000);
    m_manager->signIn(QStringLiteral("hangsign"), [state, guard](const QVariantMap &result) {
        state->done = true;
        state->out = result;
        if (guard)
            guard->quit();
    }, QStringLiteral("active"));
    // The session is up, and the prompt says the host has the request in,
    // before the word of abort goes out.
    auto *session = m_manager->sessionForId(QStringLiteral("hangsign"));
    QTRY_VERIFY_WITH_TIMEOUT(session && session->running(), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(prompts.count() >= 1, 15000);
    QVERIFY(!m_manager->abortSignIn(QStringLiteral("hangsign"), {}));
    QVERIFY(!m_manager->abortSignIn(QStringLiteral("hangsign"), QStringLiteral("other")));
    QVERIFY(m_manager->abortSignIn(QStringLiteral("hangsign"), QStringLiteral("active")));
    if (!state->done && guard)
        loop.exec();
    QCOMPARE(state->done, true);
    QCOMPARE(state->out.value("ok").toBool(), false);
    QCOMPARE(state->out.value("error").toMap().value("code").toString(),
             QLatin1String("cancel"));

    // Nothing in the air any more: the aborts say so and touch nothing.
    QCOMPARE(session->abortSignIn(QStringLiteral("active")), false);
    QCOMPARE(m_manager->abortSignIn(QStringLiteral("hangsign"), QStringLiteral("active")), false);
    QCOMPARE(m_manager->abortSignIn(QStringLiteral("nosuch"), QStringLiteral("active")), false);
}

void SourceSessionTest::signInPromptEvent()
{
    QSignalSpy prompts(m_manager, &SourceSessionManager::signInPrompt);
    const auto in = run([this](auto done) {
        m_manager->signIn(QStringLiteral("prompter"), done);
    });
    QCOMPARE(in.value("ok").toBool(), true);
    QCOMPARE(in.value("value").toMap().value("name").toString(), QLatin1String("Prompted"));
    QVERIFY(prompts.count() >= 1);
    const auto prompt = prompts.at(0).at(1).toMap();
    QCOMPARE(prompt.value(QStringLiteral("qr")).toString(), QLatin1String("QRCODEDATA"));
    QCOMPARE(prompt.value(QStringLiteral("text")).toString(), QLatin1String("scan me"));
}

void SourceSessionTest::webSignInNeedsUi()
{
    // No sink, no UI: the plugin hears that this build can't open the page.
    // (The manager always wires its sink — the event to the UI — so the
    // no-UI case is a cleared one.)
    auto *session = m_manager->sessionForId(QStringLiteral("webin"));
    QVERIFY(session);
    session->setWebSignInSink({});
    const auto refused = run([this](auto done) {
        m_manager->signIn(QStringLiteral("webin"), done);
    }, 30000);
    if (qEnvironmentVariableIsSet("WAN_TRACE"))
        qWarning() << "refused:" << refused;
    QCOMPARE(refused.value("ok").toBool(), false);
    QVERIFY2(refused.value("error").toMap().value("message").toString()
                .contains(QStringLiteral("web sign-in is not available")),
             qPrintable(refused.value("error").toMap().value("message").toString()));

    // The UI's word: a sink takes the ask, and its cookie answers it.
    auto state = std::make_shared<WebState>();
    session->setWebSignInSink([state](const QVariantMap &ask) { state->held = ask; });
    QEventLoop loop;
    QPointer<QEventLoop> guard(&loop);
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    QTimer asker;
    asker.setInterval(50);
    connect(&asker, &QTimer::timeout, this, [this, state] {
        if (state->held.isEmpty() || state->answered)
            return;
        state->answered = true;
        m_manager->resolveWebSignIn(QStringLiteral("webin"),
                                    state->held.value(QStringLiteral("requestId")).toString(),
                                    QStringLiteral("demo=cookie123"), QString());
    });
    asker.start();
    m_manager->signIn(QStringLiteral("webin"), [state, guard](const QVariantMap &result) {
        state->in = result;
        state->done = true;
        if (guard)
            guard->quit();
    });
    if (!state->done && guard)
        loop.exec();
    asker.stop();
    session->setWebSignInSink({});
    const auto &held = state->held;
    const auto &in = state->in;
    QCOMPARE(held.value(QStringLiteral("url")).toString(), QLatin1String("https://signin.example/in"));
    QCOMPARE(state->done, true);
    QCOMPARE(in.value("ok").toBool(), true);
    QVERIFY(in.value("value").toMap().value("name").toString()
            .startsWith(QLatin1String("Cookie:demo=cookie")));
}

void SourceSessionTest::waitForRedirectLands()
{
    // The plugin listens; the browser (here, a raw socket) lands the redirect.
    QByteArray reply;
    const auto in = run([this, &reply](auto done) {
        QTimer::singleShot(800, this, [this, &reply] {
            auto *socket = new QTcpSocket(this);
            connect(socket, &QTcpSocket::connected, this, [socket] {
                socket->write("GET /cb?token=abc123&state=zz HTTP/1.0\r\n\r\n");
            });
            connect(socket, &QTcpSocket::readyRead, this, [&reply, socket] {
                reply += socket->readAll();
            });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            socket->connectToHost(QHostAddress::LocalHost, quint16(m_redirectPort));
        });
        m_manager->signIn(QStringLiteral("redirect"), done);
    }, 30000);
    QVERIFY(reply.contains("signed in"));
    QCOMPARE(in.value("ok").toBool(), true);
    QCOMPARE(in.value("value").toMap().value("name").toString(), QLatin1String("Redirected"));
    QCOMPARE(in.value("value").toMap().value("id").toString(), QLatin1String("cb:abc123"));
}

void SourceSessionTest::settingsReachConfigure()
{
    // The listener's language is the machine's by default; the test wants a
    // word it knows.
    m_manager->setLanguage(QStringLiteral("en"));
    const auto plain = run([this](auto done) {
        m_manager->request(QStringLiteral("demo"), QStringLiteral("cfg"), {}, 0, done);
    });
    QCOMPARE(plain.value("value").toString(), QLatin1String("|en"));

    QVERIFY(m_manager->setSetting(QStringLiteral("demo"), QStringLiteral("apiKey"),
                                  QStringLiteral("secret")));
    const auto set = run([this](auto done) {
        m_manager->request(QStringLiteral("demo"), QStringLiteral("cfg"), {}, 0, done);
    });
    QCOMPARE(set.value("value").toString(), QLatin1String("secret|en"));

    // The language goes out with the configure too, and the manifest's own
    // words turn with it.
    m_manager->setLanguage(QStringLiteral("zh-CN"));
    const auto zh = run([this](auto done) {
        m_manager->request(QStringLiteral("demo"), QStringLiteral("cfg"), {}, 0, done);
    });
    QCOMPARE(zh.value("value").toString(), QLatin1String("secret|zh-CN"));
    m_manager->setLanguage(QStringLiteral("en"));
}

void SourceSessionTest::installEmitsChangedOnce()
{
    // 安装和卸载各自触发的 store 与 manager 通知，在同一轮事件循环里合并成一次 api.sourceChanged。
    const QString folder = m_home.path() + QStringLiteral("/instone-source");
    QDir().mkpath(folder);
    save(folder + QStringLiteral("/plugin.json"),
         QByteArrayLiteral("{\"id\":\"instone\",\"name\":\"Inst One\",\"version\":\"1.0.0\","
                           "\"main\":\"index.js\",\"playback\":\"stream\",\"permissions\":{}}"));
    save(folder + QStringLiteral("/index.js"),
         QByteArrayLiteral("export function home() { return {}; }\n"));

    const auto fetched = run([this, &folder](auto done) {
        m_manager->install(folder, done);
    });
    QCOMPARE(fetched.value("ok").toBool(), true);
    const int handle = fetched.value("handle").toInt();
    QVERIFY(handle > 0);

    QSignalSpy changed(m_manager, &SourceSessionManager::changed);
    const auto confirmed = run([this, handle](auto done) {
        m_manager->confirmInstall(handle, done);
    });
    QCOMPARE(confirmed.value("ok").toBool(), true);
    QTRY_COMPARE(changed.count(), 1);

    const auto removed = run([this](auto done) {
        m_manager->uninstall(QStringLiteral("instone"), done);
    });
    QCOMPARE(removed.value("ok").toBool(), true);
    QTRY_COMPARE(changed.count(), 2);
    QVERIFY(!QFileInfo::exists(m_store->pluginDir(QStringLiteral("instone"))));
}

void SourceSessionTest::grantedRestartsHost()
{
    auto *session = m_manager->sessionForId(QStringLiteral("demo"));
    QVERIFY(session);
    QVERIFY(m_manager->setGranted(QStringLiteral("demo"), true));
    QTRY_VERIFY_WITH_TIMEOUT(session->running(), 15000);
    const auto after = run([this](auto done) {
        m_manager->request(QStringLiteral("demo"), QStringLiteral("home"), {}, 0, done);
    });
    QCOMPARE(after.value("ok").toBool(), true);
    QVERIFY(m_manager->setGranted(QStringLiteral("demo"), false));
    QTRY_VERIFY_WITH_TIMEOUT(session->running(), 15000);
}

void SourceSessionTest::programConsent()
{
    const QString id = QStringLiteral("spawnable");
#if defined(Q_OS_UNIX)
    const auto processRunning = [](qint64 targetPid) {
        if (targetPid <= 0)
            return false;
        QProcess ps;
        ps.start(QStringLiteral("ps"), {QStringLiteral("-p"), QString::number(targetPid),
                                          QStringLiteral("-o"), QStringLiteral("comm=")});
        return ps.waitForFinished(3000) && ps.exitStatus() == QProcess::NormalExit
            && ps.exitCode() == 0 && !ps.readAllStandardOutput().trimmed().isEmpty();
    };
#endif
    QVERIFY(!m_store->granted(id));
    const auto denied = run([this, &id](auto done) {
        m_manager->request(id, QStringLiteral("run"),
                           QVariantMap{{"command", "cat"}, {"args", QVariantList()}}, 0, done);
    });
    QCOMPARE(denied.value("ok").toBool(), false);
    QVERIFY(!denied.value("error").toMap().value("message").toString().isEmpty());

    auto *session = m_manager->sessionForId(id);
    QVERIFY(session);
#if defined(Q_OS_UNIX)
    const qint64 deniedHostPid = session->hostPid();
#endif
    QVERIFY(m_manager->setGranted(id, true));
#if defined(Q_OS_UNIX)
    if (deniedHostPid > 0)
        QTRY_VERIFY_WITH_TIMEOUT(!processRunning(deniedHostPid), 5000);
#endif
    QVERIFY(m_store->granted(id));
    SourceStore reloaded;
    QVERIFY(reloaded.granted(id));
#if defined(Q_OS_UNIX)
    // The cross-platform portion checks consent and persistence. On Unix,
    // additionally verify that a launched helper actually ends on revocation.
    const auto allowed = run([this, &id](auto done) {
        m_manager->request(id, QStringLiteral("run"),
                           QVariantMap{{"command", "cat"}, {"args", QVariantList()}}, 0, done);
    });
    QCOMPARE(allowed.value("ok").toBool(), true);
    const qint64 pid = allowed.value("value").toMap().value("pid").toLongLong();
    QVERIFY(pid > 0);
    QVERIFY(processRunning(pid));
    // A failed second start must answer even while the first helper is alive.
    const auto missing = run([this, &id](auto done) {
        m_manager->request(id, QStringLiteral("run"),
                           QVariantMap{{"command", "missing-test-program"},
                                       {"args", QVariantList()}}, 0, done);
    }, 5000);
    QVERIFY(missing.value("_done").toBool());
    QCOMPARE(missing.value("ok").toBool(), false);
    QVERIFY(!missing.value("error").toMap().value("message").toString().isEmpty());
    QVERIFY(processRunning(pid));

    const qint64 allowedHostPid = session->hostPid();
#endif
    QVERIFY(m_manager->setGranted(id, false));
#if defined(Q_OS_UNIX)
    QTRY_VERIFY_WITH_TIMEOUT(!processRunning(pid), 5000);
    if (allowedHostPid > 0)
        QTRY_VERIFY_WITH_TIMEOUT(!processRunning(allowedHostPid), 5000);
#endif
    QVERIFY(!m_store->granted(id));
    SourceStore revoked;
    QVERIFY(!revoked.granted(id));
    const auto deniedAgain = run([this, &id](auto done) {
        m_manager->request(id, QStringLiteral("run"),
                           QVariantMap{{"command", "cat"}, {"args", QVariantList()}}, 0, done);
    });
    QCOMPARE(deniedAgain.value("ok").toBool(), false);
#if defined(Q_OS_UNIX)
    const qint64 hostPid = session->hostPid();
#endif
    session->stop();
#if defined(Q_OS_UNIX)
    if (hostPid > 0)
        QTRY_VERIFY_WITH_TIMEOUT(!processRunning(hostPid), 5000);
#endif
    // stop() posts process cleanup; let the host's finished signal settle
    // before cleanup() destroys the session fixture.
    QTest::qWait(600);
}

void SourceSessionTest::revokeDuringSpawnStart()
{
#if defined(Q_OS_UNIX)
    const QString id = QStringLiteral("spawnable");
    auto *session = m_manager->sessionForId(id);
    QVERIFY(session);
    QVERIFY(m_manager->setGranted(id, true));
    SpawnStartProbe probe;
    QPointer<QProcess> helper;
    bool intercepted = false;
    probe.onStarting = [this, &id, &helper, &intercepted](QProcess *process) {
        if (intercepted)
            return;
        intercepted = true;
        helper = process;
        m_manager->setGranted(id, false);
    };
    session->installEventFilter(&probe);
    const auto result = run([this, &id](auto done) {
        m_manager->request(id, QStringLiteral("run"),
                           QVariantMap{{"command", "cat"}, {"args", QVariantList()}}, 0, done);
    });
    session->removeEventFilter(&probe);
    QVERIFY(result.value("_done").toBool());
    QVERIFY(intercepted);
    QCOMPARE(result.value("ok").toBool(), false);
    QVERIFY(!m_store->granted(id));
    QTRY_VERIFY_WITH_TIMEOUT(!helper || helper->state() == QProcess::NotRunning, 5000);
    const auto deniedAgain = run([this, &id](auto done) {
        m_manager->request(id, QStringLiteral("run"),
                           QVariantMap{{"command", "cat"}, {"args", QVariantList()}}, 0, done);
    });
    QCOMPARE(deniedAgain.value("ok").toBool(), false);
    session->stop();
    QTest::qWait(600);
#else
    QSKIP("helper process transition probe requires cat on Unix");
#endif
}

void SourceSessionTest::spawnRelay()
{
    QVERIFY(m_manager->setGranted(QStringLiteral("spawnable"), true));
    const auto relay = run([this](auto done) {
        m_manager->request(QStringLiteral("spawnable"), QStringLiteral("relay"),
                           QVariantMap{{"command", "cat"}, {"args", QVariantList()},
                                       {"feed", "ping-through-the-relay\n"}}, 0, done);
    }, 30000);
    QCOMPARE(relay.value("ok").toBool(), true);
    const auto value = relay.value("value").toMap();
    QCOMPARE(value.value("line").toString(), QLatin1String("ping-through-the-relay"));
    QCOMPARE(value.value("code").toInt(), 0);

    // A program that isn't granted to the manifest is refused by the host.
    const auto denied = run([this](auto done) {
        m_manager->request(QStringLiteral("spawnable"), QStringLiteral("run"),
                           QVariantMap{{"command", "curl"}, {"args", QVariantList()}}, 0, done);
    }, 30000);
    QCOMPARE(denied.value("ok").toBool(), false);
    QVERIFY(!denied.value("error").toMap().value("message").toString().isEmpty());
    m_manager->setGranted(QStringLiteral("spawnable"), false);
}

void SourceSessionTest::idleStopsAndWakes()
{
    auto *session = m_manager->sessionForId(QStringLiteral("demo"));
    QVERIFY(session);
    const auto first = run([this](auto done) {
        m_manager->request(QStringLiteral("demo"), QStringLiteral("home"), {}, 0, done);
    });
    QCOMPARE(first.value("ok").toBool(), true);
    QTRY_VERIFY_WITH_TIMEOUT(session->running(), 15000);
    // Idle: the host stops itself, and the next ask starts it over.
    QTRY_VERIFY_WITH_TIMEOUT(!session->running() && session->state() == SourceSession::State::Idle,
                             15000);
    const auto second = run([this](auto done) {
        m_manager->request(QStringLiteral("demo"), QStringLiteral("home"), {}, 0, done);
    });
    QCOMPARE(second.value("ok").toBool(), true);
}

void SourceSessionTest::repeatedFailuresPause()
{
    // Three deaths inside a minute pause the source; nothing starts it again
    // on its own. The host is killed out from under the session, the way a
    // crash outside the plugin's words would look.
    auto *session = m_manager->sessionForId(QStringLiteral("broken"));
    QVERIFY(session);
    QSignalSpy paused(session, &SourceSession::pausedChanged);
    for (int i = 0; i < 3; ++i) {
        run([this](auto done) {
            m_manager->request(QStringLiteral("broken"), QStringLiteral("echo"), {}, 0, done);
        }, 20000);
        qint64 pid = session->hostPid();
        if (!pid) {
            // The host comes up with the request; wait for the pid to exist.
            QTRY_VERIFY_WITH_TIMEOUT((pid = session->hostPid()) > 0, 15000);
        }
        ::kill(pid_t(pid), SIGKILL);
        // The session notices and counts the death.
        QTRY_VERIFY_WITH_TIMEOUT(session->hostPid() == 0
            || session->state() == SourceSession::State::Idle, 15000);
    }
    QTRY_COMPARE(paused.count(), 1);
    QCOMPARE(session->paused(), true);
    // Paused answers at once, without another spawn.
    const auto answer = run([this](auto done) {
        m_manager->request(QStringLiteral("broken"), QStringLiteral("echo"), {}, 0, done);
    }, 3000);
    QCOMPARE(answer.value("ok").toBool(), false);
    QCOMPARE(answer.value("error").toMap().value("code").toString(), QLatin1String("engine"));
    QCOMPARE(session->state(), SourceSession::State::Paused);
}

void SourceSessionTest::playbackHandles()
{
    // The queue's row source is a stable handle the store's ledger keeps.
    const int demoHandle = m_manager->handleFor(QStringLiteral("demo"));
    QVERIFY(demoHandle > 0);
    QCOMPARE(m_manager->idFor(demoHandle), QLatin1String("demo"));
    QCOMPARE(m_manager->handleFor(QStringLiteral("demo")), demoHandle);
    QVERIFY(!m_manager->sessionForId(QStringLiteral("webdav")));
    QVERIFY(m_manager->session(demoHandle) != nullptr);
    QCOMPARE(m_manager->isRemote(demoHandle), false);

    // A remote source says so, once its host has said hello.
    const int remoteHandle = m_manager->handleFor(QStringLiteral("remote"));
    QVERIFY(remoteHandle > 0);
    QVERIFY(remoteHandle != demoHandle);
    run([this](auto done) {
        m_manager->request(QStringLiteral("remote"), QStringLiteral("remotePause"), {}, 0, done);
    });
    QCOMPARE(m_manager->isRemote(remoteHandle), true);
    // remote 源 id 清单：UI 的 playback.remote* 命令不带源 id，守护侧按活动源
    // 路由，恰有一个 remote 源时兜底用它（Playback::remoteSession）
    QCOMPARE(m_manager->remoteIds(), QStringList{QStringLiteral("remote")});
}

void SourceSessionTest::remotePassthrough()
{
    // Remote playback uses the same session manager request channel as streaming.
    const auto state = run([this](auto done) {
        m_manager->request(QStringLiteral("remote"), QStringLiteral("remoteState"), {}, 0, done);
    });
    const auto value = state.value("value").toMap();
    QCOMPARE(value.value("playing").toBool(), true);
    QCOMPARE(value.value("trackId").toString(), QLatin1String("t1"));
    QCOMPARE(value.value("position").toLongLong(), qint64(1000));
    QCOMPARE(value.value("volume").toInt(), 40);
    const auto devices = run([this](auto done) {
        m_manager->request(QStringLiteral("remote"), QStringLiteral("remoteDevices"), {}, 0, done);
    });
    QCOMPARE(devices.value("value").toList().size(), 1);
    const auto play = run([this](auto done) {
        m_manager->request(QStringLiteral("remote"), QStringLiteral("remotePlay"),
                           QVariantMap{{"ids", QStringList{"t1"}}, {"start", 1}, {"position", 0}},
                           0, done);
    });
    QCOMPARE(play.value("value").toInt(), 1);

    // The rest of the remote command set, with the daemon's payload keys.
    const auto resume = run([this](auto done) {
        m_manager->request(QStringLiteral("remote"), QStringLiteral("remoteResume"), {}, 0, done);
    });
    QCOMPARE(resume.value("value").toString(), QLatin1String("playing"));
    const auto seek = run([this](auto done) {
        m_manager->request(QStringLiteral("remote"), QStringLiteral("remoteSeek"),
                           QVariantMap{{"position", qlonglong(5000)}}, 0, done);
    });
    QCOMPARE(seek.value("value").toLongLong(), qint64(5000));
    const auto volume = run([this](auto done) {
        m_manager->request(QStringLiteral("remote"), QStringLiteral("remoteVolume"),
                           QVariantMap{{"percent", 30}}, 0, done);
    });
    QCOMPARE(volume.value("value").toInt(), 30);
    const auto use = run([this](auto done) {
        m_manager->request(QStringLiteral("remote"), QStringLiteral("remoteUse"),
                           QVariantMap{{"device", "room"}}, 0, done);
    });
    QCOMPARE(use.value("value").toString(), QLatin1String("room"));

    // 歌词：音源应答 {lines:[{start,end,text,translation,words}]}
    const auto lyrics = run([this](auto done) {
        m_manager->request(QStringLiteral("remote"), QStringLiteral("lyrics"),
                           QVariantMap{{"id", "t1"}}, 0, done);
    });
    const auto lyricValue = lyrics.value("value").toMap().value("lines").toList();
    QCOMPARE(lyricValue.size(), 2);
    QCOMPARE(lyricValue.at(0).toMap().value("text").toString(), QLatin1String("hello"));
    QCOMPARE(lyricValue.at(0).toMap().value("words").toList().size(), 2);
}

QTEST_MAIN(SourceSessionTest)
#include "tst_sourcesession.moc"
