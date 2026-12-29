// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "SourceError.h"
#include "SourceInstaller.h"
#include "SourceManifest.h"
#include "SourceSession.h"
#include "SourceStore.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <functional>

// The daemon's one owner of the source plugin hosts: it keeps a session per
// enabled source, answers the UI's RPC about them, and hands playback the
// handles it resolves tracks by. All methods are for the thread this object
// lives on.
class SourceSessionManager final : public QObject
{
    Q_OBJECT
public:
    // One RPC answer: {ok, value?, error?:{code,message}, source, method}.
    using Done = std::function<void(const QVariantMap &result)>;

    SourceSessionManager(SourceStore *store, SourceInstaller *installer, QObject *parent = nullptr);
    ~SourceSessionManager() override;

    // For tests: which WanMusicPluginHost to run. The sessions start over, so
    // the ones already made take the new program.
    void setHostProgram(const QString &path) { m_hostProgram = path; syncSessions(true); }
    void setLanguage(const QString &code);

    // The digest of sources.json and of every source's settings.json: what
    // api.sourceChanged carries, so the UI knows its catalog is stale (a
    // setting write moves it; what merely runs doesn't).
    QString revision() const;
    // {sources:[SourceInfo], revision}, as the frozen contract has it.
    QVariantMap catalog();

    bool request(const QString &id, const QString &method, const QVariant &args, int timeoutMs,
                 Done done);
    // A sign-in is the same call with the listener's five minutes.
    bool signIn(const QString &id, Done done, const QString &call = {});
    bool signOut(const QString &id, Done done);
    // Ends an unfinished sign-in (contract api.sourceAbortSignIn); false when
    // none of that source is in the air. The waiting call ends with "cancel".
    bool abortSignIn(const QString &id, const QString &call);

    bool setSetting(const QString &id, const QString &key, const QString &value);
    bool setEnabled(const QString &id, bool on);
    bool setGranted(const QString &id, bool on);
    // The UI's cookie header (or its error) for a webSignIn it took over.
    bool resolveWebSignIn(const QString &id, const QString &requestId, const QString &cookie,
                          const QString &error);

    // Installing, updating, taking out.
    void install(const QString &input, Done done);
    bool confirmInstall(int handle, Done done);
    void discardInstall(int handle) { m_installer->discard(handle); }
    void checkUpdates(Done done);
    void update(const QString &id, Done done);
    void uninstall(const QString &id, Done done);
    bool openDataDir(const QString &id);
    void setCommunity(const QString &apiBase, const QString &downloadBase, const QString &token);
    void community(const QString &query, int page, Done done);

    // Playback's side: the queue's row source is one of these handles.
    int handleFor(const QString &id) const;
    QString idFor(int handle) const;
    SourceSession *session(int handle) const;
    SourceSession *sessionForId(const QString &id) const;
    bool isEnabled(int handle) const;
    bool isRemote(int handle) const;
    // All enabled sources whose hello said playback=="remote"：UI 的 playback.remote*
    // 命令不带源 id，守护侧按活动源路由，恰有一个 remote 源时兜底用它
    QStringList remoteIds() const;
    // Starts the hosts of everything enabled (the daemon does this once).
    void ensureStarted();
    void shutdown();

signals:
    // The catalog or a source's account changed; the UI re-pulls the catalog.
    void changed();
    void signInPrompt(const QString &id, const QVariantMap &prompt);
    void stateChanged(const QString &id, bool loggedIn, const QString &nickname,
                      const QString &avatar);
    // {id?, handle?, stage, done, total} of a download or an erase.
    void progress(const QVariantMap &payload);
    // {source, requestId, url, cookies, userAgent}: no browser here; the UI
    // answers with api.sourceWebSignIn.
    void webSignInNeeded(const QVariantMap &request);
    // A source paused itself after repeated failures, or can't start.
    void failure(const QString &id, const QString &message);

private:
    void syncSessions(bool dropExisting = false);
    SourceSession *sessionFor(const QString &id) const;   // null when gone or disabled
    QVariantMap result(const QString &id, const QString &method, const QString &code,
                       const QString &message, const QVariant &value) const;
    void wireSession(SourceSession *session);
    // One api.sourceChanged for every change of this turn: the store's touch
    // and the manager's own word about one install/uninstall/update collapse
    // into one emission.
    void emitChanged();

    SourceStore *m_store;
    SourceInstaller *m_installer;
    QString m_hostProgram;
    QString m_language;
    QHash<QString, SourceSession *> m_sessions;
    QString m_progressId;   // whose download the installer's signal is about
    bool m_changedQueued = false;
};
