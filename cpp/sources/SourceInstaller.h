// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <memory>

#include "SourceError.h"
#include "SourceGitHub.h"
#include "SourceManifest.h"
#include "SourceStore.h"

// A source downloaded and checked, waiting for the listener to say whether to
// install it. The installer keeps what's behind the handle until it's confirmed
// or discarded; nothing of it is in place yet.
struct SourcePending
{
    int handle = 0;
    QString id;          // the manifest's id
    QString name;
    QString version;     // the release tag, the commit, or plugin.json's for local
    QString repo;        // owner/repo, or empty when it came from this machine
    QString path;        // the folder or zip it came from
    SourceManifest manifest;
    bool permissionsGrown = false;   // an update asking for more than the listener allowed

    QVariantMap toVariant() const;
};

// Installing music sources: from a GitHub repository (its latest release, else
// its latest commit), from a zip, or from a folder on this machine; updating
// them from where they came; taking them out. Everything of GitHub and of the
// type-erasing host runs through this object's event loop and answers through a
// callback once; only file work is synchronous. All methods are for the thread
// this object lives on, and the installer is meant to outlive its work.
class SourceInstaller : public QObject
{
    Q_OBJECT
public:
    explicit SourceInstaller(SourceStore *store, QObject *parent = nullptr);

    // What runs --erase for a .ts entry: WanMusicPluginHost beside the app.
    static QString hostProgram();
    // For tests: another program to run for --erase, and how long it may take.
    void setHostProgram(const QString &path);
    void setEraseTimeoutMs(int ms);

    // What an input names: a repository, a zip, or a folder of a plugin.
    enum class Input { Repo, Zip, Folder, Invalid };
    static Input classify(const QString &input);
    // A repository as the listener may write it: owner/repo, its address on
    // GitHub as copied from any of its pages, or to clone it. BadInput with why
    // when it's nothing of GitHub's.
    static QString parseRepo(const QString &input, SourceError *error = nullptr);
    // Whether input is an install link of ours, and what it asks for:
    // mygo-music://install-plugin?repo=owner/repo, or the same under wanmusic://.
    static bool isInstallLink(const QString &input);
    static QString linkRepo(const QString &input);

    using FetchDone = std::function<void(const SourceError &, const SourcePending &)>;
    using Done = std::function<void(const SourceError &)>;
    using CheckDone = std::function<void(const SourceError &, const SourceRelease &)>;
    using ChecksDone = std::function<void(const SourceError &, const QVariantList &)>;

    // Downloads and checks what input names — a repository, an install link, a
    // zip, or a folder — to ask about it. Confirm or discard what it answers
    // with; nothing is in place yet. A bad archive leaves nothing behind.
    void fetch(const QString &input, FetchDone done);
    // The same of a release a check found already, without asking GitHub again.
    void fetchRelease(const SourceRelease &release, FetchDone done);
    // Puts what the listener allowed in place, in place of the same id from the
    // same place, keeping its data; a source of that name from elsewhere stays.
    void confirm(int handle, Done done);
    // Forgets a source on its way that the listener didn't want.
    void discard(int handle);

    // Takes an installed source out: its package, its data and its erased cache
    // go, nothing is left of it.
    void uninstall(const QString &id, Done done);

    // Where one GitHub-installed source stands now: a release with a version
    // when there's one to update to, an empty one when it's up to date. What
    // checking found stays, so update asks GitHub once.
    void checkUpdate(const QString &id, CheckDone done);
    // The same of every GitHub-installed source, one entry each: {id, name,
    // version, repo} and "new" when there's an update, {id, error, message}
    // when it can't be asked. The first failure comes as the error too.
    void checkUpdates(const ChecksDone &done);
    // Brings a source to what's there now: fetch from where it came, and a
    // pending marked permissionsGrown first when the new version asks for more
    // than the listener allowed — confirm installs it; otherwise it installs
    // right away and the answer is the result.
    void update(const QString &id, FetchDone done);

signals:
    // How a download is going; total is -1 until known.
    void downloadProgress(qint64 received, qint64 total);

private:
    struct CheckUpdatesState;
    struct PendingData
    {
        QString tmp;      // the folder that goes with it
        QString root;     // where plugin.json is, in tmp/unpacked
        SourcePending pending;
    };

    QString newTmpDir(SourceError *error);
    void cleanup(int handle);
    // A folder or zip from this machine, into a tmp of its own to ask about.
    void openLocal(const QString &path, FetchDone done);
    // Validate the unpacked manifest and run the host to erase types from a .ts entry.
    // The from argument records the origin of the package.
    void checked(int handle, const QString &from, FetchDone done);
    void checkedDone(int handle, FetchDone done);
    // Runs the host's --erase on a plugin's entry, answering the erased
    // JavaScript it wrote, or why it didn't.
    void erase(const QString &root, const QString &main, const QString &outPath,
               const std::function<void(const SourceError &, const QByteArray &)> &done);
    void startUpdateFetch(const QString &id, const SourceRelease &release,
                          const SourcePermissions &had, FetchDone done);
    void checkUpdatesNext(const std::shared_ptr<CheckUpdatesState> &state);

    SourceStore *m_store;
    QString m_hostProgram;
    int m_eraseTimeoutMs = 60 * 1000;
    QHash<int, std::shared_ptr<PendingData>> m_pending;   // handle → what waits
    QHash<QString, SourceRelease> m_found;                // what checking found, by id
    int m_nextHandle = 1;
};
