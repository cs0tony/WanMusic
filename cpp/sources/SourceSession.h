// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "SourceManifest.h"
#include "SourceStore.h"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QLocalServer>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QTimer>
#include <QVariantMap>

#include <functional>
#include <memory>

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
class SourceBroker;
#endif

class QLocalSocket;
class QTcpServer;

// One plugin host process for one enabled music source. The daemon owns it
// alone: it spawns WanMusicPluginHost over a private socket with
// a nonce handshake, carries protocol v2
// frames, and answers the host's service asks of the machine — its programs,
// its browser asks, its open URL. Everything is for the thread this object
// lives on.
//
// Requests end once, with a code: "" with a value when the plugin answered,
// else the plugin's own code or a host one (unavailable, unsupported, setup,
// signIn, timeout, interrupt, engine, cancel).
class SourceSession final : public QObject
{
    Q_OBJECT
public:
    enum class State { Idle, Starting, Running, Paused };

    using Done = std::function<void(const QString &code, const QString &message, const QVariant &value)>;
    // A webSignIn the host asked and this build can't open a browser for: the
    // manager takes it to the UI, and the UI's cookie header comes back
    // through resolveWebSignIn().
    using WebSignInSink = std::function<void(const QVariantMap &request)>;

    SourceSession(SourceStore *store, const QString &id, const QString &hostProgram,
                  const QString &language, QObject *parent = nullptr);
    ~SourceSession() override;

    QString id() const { return m_id; }
    State state() const { return m_state; }
    bool running() const { return m_state == State::Running; }
    bool paused() const { return m_state == State::Paused; }
    QString playback() const { return m_playback; }          // stream, remote, or ""
    QStringList exports() const { return m_exports; }
    bool exportsKnown() const { return m_exportsKnown; }
    SourceManifest manifest() const { return m_manifest; }

    bool loggedIn() const { return m_loggedIn; }
    QString nickname() const { return m_nickname; }
    QString avatar() const { return m_avatar; }

    // The host starts on the first ask (or on wake()); the idle stop comes
    // 90 seconds after the last ask ends.
    void wake();
    // One ask of the plugin. args may be an invalid QVariant, meaning none.
    // timeoutMs is the host's deadline too; 0 takes the protocol default.
    void request(const QString &method, const QVariant &args, int timeoutMs, Done done,
                 const QString &signInCall = {});
    // The listener's sign-in: a long call, then account() to re-read the state.
    void signIn(Done done, const QString &call = {});
    void signOut(Done done);
    // Ends an unfinished sign-in with the host's cancel frame; false when none
    // of them is in the air. The waiting call answers with the code "cancel".
    bool abortSignIn(const QString &call);
    // Re-reads loggedIn/nickname/avatar from the plugin, when it runs.
    void refreshAccount();

    // The store keeps the words; the host is told at once. A change of
    // granted restarts it: its fetch allow-hosts are fixed at the start.
    void setSetting(const QString &key, const QString &value);
    bool setGranted(bool on);
    // The listener's language goes out with every configure.
    void setLanguage(const QString &language);

    // The UI's word on a webSignIn the manager took to it. False when no ask
    // of that id waits; the ask then ends in its own time.
    bool resolveWebSignIn(const QString &requestId, const QString &cookie, const QString &error);
    void setWebSignInSink(WebSignInSink sink) { m_webSignInSink = std::move(sink); }

    void stop();   // a clean shutdown frame, then the process goes
    // The host process's id, 0 when none runs; for the tests that kill it.
    qint64 hostPid() const { return m_child && m_child->state() != QProcess::NotRunning
        ? m_child->processId() : 0; }

signals:
    void runningChanged();
    void pausedChanged();   // three failures in a minute; nothing starts again on its own
    void signInPrompt(const QVariantMap &prompt);
    void accountChanged();
    void logLine(int level, const QString &text);   // 0 info, 1 warn, 2 error

private:
    struct Pending
    {
        Done done;
        QTimer *timer = nullptr;
        QVariantMap frame;
    };

    void launch();
    void send(const QVariantMap &frame);
    void drain();
    void onFrame(const QVariantMap &frame);
    void greet(const QVariantMap &hello);
    void flushPending();
    void fail();                      // a crash or a bad frame: a failure of the minute
    void stopInternal(bool fault, bool answerPending);
    void answer(const QString &wire, const QString &code, const QString &message, const QVariant &value);
    void bumpIdle();

    // The host's asks of the machine.
    bool dispatchService(const QVariantMap &frame);
    void serviceOpenUrl(const QString &requestId, const QVariantMap &frame);
    void serviceWebSignIn(const QString &requestId, const QVariantMap &frame);
    void serviceWaitForRedirect(const QString &requestId, const QVariantMap &frame);
    void serviceSpawn(const QString &requestId, const QVariantMap &frame);
    void serveRedirect(const QString &requestId, QTcpServer *server, const QString &path,
                       const QString &page);
    void endRedirect(const QString &requestId, const QVariant &query, const QString &error);

    QVariantMap configureFrame() const;

    SourceStore *m_store;
    QString m_id;
    QString m_hostProgram;
    QString m_language;
    SourceManifest m_manifest;
    State m_state = State::Idle;

    QLocalServer m_server;
    QPointer<QLocalSocket> m_socket;
    QProcess *m_child = nullptr;
    QByteArray m_nonce;
    QTimer m_startup;
    QTimer m_idle;
    QHash<QString, Pending> m_pending;         // wire id → who waits
    QHash<QString, QString> m_signIns;        // host wire id -> initiating UI call
    struct Spawned
    {
        QProcess *process = nullptr;
    };
    QSet<QProcess *> m_startingSpawns;          // pending spawnResult, tracked before start()
    QHash<int, Spawned> m_spawned;             // pid → the plugin's program
    quint64 m_spawnGeneration = 0;              // invalidates callbacks after a host restart

    // A webSignIn waits for the UI; a redirect waits for the browser.
    struct WebWait { QTimer *timer = nullptr; };
    QHash<QString, WebWait> m_webWaits;
    struct RedirectWait { QTimer *timer = nullptr; QTcpServer *server = nullptr; };
    QHash<QString, RedirectWait> m_redirectWaits;
    QHash<QString, QString> m_cookies;         // a webSignIn's answer, by its ask's URL
    QHash<QString, QString> m_webSignInUrls;   // a waiting ask's URL, by its id
    WebSignInSink m_webSignInSink;
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    std::unique_ptr<SourceBroker> m_broker;
#endif

    QString m_playback;
    QStringList m_exports;
    bool m_exportsKnown = false;
    bool m_loggedIn = false;
    QString m_nickname, m_avatar;

    int m_failures = 0;
    QDeadlineTimer m_failureWindow;
};
