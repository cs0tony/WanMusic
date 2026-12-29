// SPDX-License-Identifier: Apache-2.0
#include "SourceSessionManager.h"

#include "MediaIdentity.h"
#include "SourceFile.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QTimer>
#include <QUrl>

SourceSessionManager::SourceSessionManager(SourceStore *store, SourceInstaller *installer,
                                           QObject *parent)
    : QObject(parent), m_store(store), m_installer(installer)
{
    m_hostProgram = SourceInstaller::hostProgram();
    // Plugins receive either zh-CN or en.
    m_language = SourceManifest::listenerLanguage();
    syncSessions();
    connect(store, &SourceStore::changed, this, [this] { emitChanged(); });
    connect(installer, &SourceInstaller::downloadProgress, this,
            [this](qint64 received, qint64 total) {
                emit progress(QVariantMap{{"id", m_progressId}, {"stage", QStringLiteral("download")},
                                          {"done", received}, {"total", total}});
            });
}

SourceSessionManager::~SourceSessionManager()
{
    shutdown();
}

void SourceSessionManager::setLanguage(const QString &code)
{
    if (code == m_language || code.isEmpty())
        return;
    m_language = code;
    for (auto *session : std::as_const(m_sessions))
        session->setLanguage(code);
    emitChanged();
}

// The store's touch and the manager's own word about one logical change (an
// install, an update, an uninstall) land in the same turn of the loop; the
// listener needs one api.sourceChanged for it, not two with one revision.
void SourceSessionManager::emitChanged()
{
    if (m_changedQueued)
        return;
    m_changedQueued = true;
    QTimer::singleShot(0, this, [this] {
        m_changedQueued = false;
        emit changed();
    });
}

// The digest takes in the registry (sources.json, where enable/disable and
// install/update live), every installed source's settings.json, and the
// language the catalog's words are served in, so a setSetting moves the
// revision and the listener may re-pull only for real changes. What runs
// (sessions, sign-ins, granted) is shown by no word of the catalog and so
// stays out.
QString SourceSessionManager::revision() const
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray bytes;
    if (!SourceFile::read(m_store->registryPath(), 1 << 20, &bytes))
        bytes = QByteArrayLiteral("{}");
    hash.addData(bytes);
    hash.addData(m_language.toUtf8());
    auto ids = m_store->installedIds();
    ids.sort();
    for (const auto &id : std::as_const(ids)) {
        QByteArray settings;
        if (!SourceFile::read(m_store->dataDir(id) + QStringLiteral("/settings.json"),
                              1 << 20, &settings))
            continue;
        hash.addData(id.toUtf8());
        hash.addData(settings);
    }
    return QString::fromLatin1(hash.result().toHex().left(16));
}

void SourceSessionManager::syncSessions(bool dropExisting)
{
    const auto installed = m_store->installed();
    QSet<QString> present;
    for (const auto &entry : installed) {
        present.insert(entry.id);
        const bool kept = m_sessions.contains(entry.id) && !dropExisting;
        if (!entry.enabled || kept)
            continue;
        if (auto *old = m_sessions.take(entry.id)) {
            old->stop();
            old->deleteLater();
        }
        auto *session = new SourceSession(m_store, entry.id, m_hostProgram, m_language, this);
        wireSession(session);
        m_sessions.insert(entry.id, session);
    }
    for (auto it = m_sessions.begin(); it != m_sessions.end();) {
        if (present.contains(it.key())) {
            ++it;
            continue;
        }
        auto *session = it.value();
        it = m_sessions.erase(it);
        session->stop();
        session->deleteLater();
    }
}

void SourceSessionManager::wireSession(SourceSession *session)
{
    const auto id = session->id();
    connect(session, &SourceSession::runningChanged, this, [this, id] {
        auto *session = sessionFor(id);
        if (session && session->running()) {
            emitChanged();  // 握手后推送实际能力，含空导出集合。
            emit progress(QVariantMap{{"id", id}, {"stage", QStringLiteral("start")},
                                      {"done", qint64(1)}, {"total", qint64(1)}});
        }
    });
    connect(session, &SourceSession::signInPrompt, this, [this, id](const QVariantMap &prompt) {
        emit signInPrompt(id, prompt);
    });
    connect(session, &SourceSession::accountChanged, this, [this, id] {
        auto *session = sessionFor(id);
        if (session)
            emit stateChanged(id, session->loggedIn(), session->nickname(), session->avatar());
    });
    connect(session, &SourceSession::pausedChanged, this, [this, id] {
        emit failure(id, QStringLiteral("the source stopped responding; it is paused"));
    });
    connect(session, &SourceSession::logLine, this, [this, id](int level, const QString &source) {
        Q_UNUSED(source);
        const QString line = QStringLiteral("[source:%1]").arg(id);
        if (level >= 2)
            qWarning().noquote() << line;
        else
            qInfo().noquote() << line;
    });
    session->setWebSignInSink([this](const QVariantMap &ask) { emit webSignInNeeded(ask); });
}

SourceSession *SourceSessionManager::sessionFor(const QString &id) const
{
    return m_sessions.value(id);
}

QVariantMap SourceSessionManager::result(const QString &id, const QString &method,
                                         const QString &code, const QString &message,
                                         const QVariant &value) const
{
    QVariantMap out{{"ok", code.isEmpty()}, {"source", id}, {"method", method}};
    if (code.isEmpty())
        out.insert(QStringLiteral("value"), value);
    else
        out.insert(QStringLiteral("error"), QVariantMap{{"code", code.isEmpty()
            ? QStringLiteral("engine") : code}, {"message", message}});
    return out;
}

QVariantMap SourceSessionManager::catalog()
{
    syncSessions();
    QVariantList sources;
    const auto installed = m_store->installed();
    sources.reserve(installed.size());
    for (const auto &entry : installed) {
        SourceManifest manifest;
        SourceError error;
        if (!SourceManifest::load(m_store->pluginDir(entry.id), &manifest, &error,
                                  m_language == QStringLiteral("en") ? QStringList()
                                                                     : QStringList{m_language})) {
            QVariantMap broken{{"id", entry.id}, {"name", entry.name}, {"enabled", entry.enabled},
                               {"error", error.message}};
            sources.append(broken);
            continue;
        }
        QVariantMap out{{"id", manifest.id}, {"name", manifest.text(m_language, manifest.name)},
                        {"playback", manifest.playback}, {"enabled", entry.enabled}};
        // 超出契约的附加字段（同 "version" 先例，读者可忽略）：队列行的来源句柄，
        // Playback 起新会话播放路径、enqueue/playItem 都按它寻址
        out.insert(QStringLiteral("handle"), handleFor(entry.id));
        if (!entry.repo.isEmpty() && entry.repo != QLatin1String("local"))
            out.insert(QStringLiteral("repo"), entry.repo);
        out.insert(QStringLiteral("permissions"), manifest.permissions.toVariant());
        if (!manifest.permissions.process.isEmpty())
            out.insert(QStringLiteral("granted"), m_store->granted(entry.id));

        // 只发布插件目录内的真实文件。清单中的路径经过词法检查后，父目录仍可能是链接。
        const QString dir = m_store->pluginDir(entry.id);
        if (const QString path = manifest.iconPath(dir); !path.isEmpty()) {
            const QFileInfo icon(path);
            const QString base = QFileInfo(dir).canonicalFilePath();
            const QString file = icon.canonicalFilePath();
            if (!base.isEmpty() && file.startsWith(base + '/') && icon.isFile() && !icon.isSymLink()) {
                auto url = QUrl::fromLocalFile(file);
                // 同名图标更新时绕开旧位图和仍在途的旧请求。
                url.setFragment(QString::number(icon.lastModified().toMSecsSinceEpoch())
                                + '-' + QString::number(icon.size()));
                out.insert(QStringLiteral("iconUrl"), url.toString(QUrl::FullyEncoded));
            }
        }
        QVariantList navigation;
        for (const auto &item : manifest.navigation) {
            QVariantMap nav{{"title", manifest.text(m_language, item.title)}};
            if (!item.page.isEmpty()) nav.insert(QStringLiteral("page"), item.page);
            if (!item.builtin.isEmpty()) nav.insert(QStringLiteral("builtin"), item.builtin);
            if (!item.icon.isEmpty()) nav.insert(QStringLiteral("icon"), item.icon);
            navigation.append(nav);
        }
        out.insert(QStringLiteral("navigation"), navigation);
        const auto values = m_store->settings(entry.id);
        QVariantList settings;
        for (const auto &setting : manifest.settings) {
            QVariantMap item{{"key", setting.key},
                             {"label", manifest.text(m_language, setting.label)},
                             {"help", manifest.text(m_language, setting.help)},
                             {"type", setting.type}, {"value", values.value(setting.key).toString()}};
            if (!setting.link.isEmpty()) item.insert(QStringLiteral("link"), setting.link);
            if (!setting.options.isEmpty()) {
                QVariantList options;
                for (const auto &option : setting.options)
                    options.append(QVariantMap{{"value", option.value},
                                               {"label", manifest.text(m_language, option.label)}});
                item.insert(QStringLiteral("options"), options);
            }
            settings.append(item);
        }
        out.insert(QStringLiteral("settings"), settings);
        const auto *session = sessionFor(entry.id);
        out.insert(QStringLiteral("exportsPending"), session && !session->exportsKnown());
        out.insert(QStringLiteral("exports"), session ? session->exports() : QStringList{});
        out.insert(QStringLiteral("loggedIn"), session ? session->loggedIn() : false);
        out.insert(QStringLiteral("nickname"), session ? session->nickname() : QString());
        out.insert(QStringLiteral("avatar"), session ? session->avatar() : QString());
        if (!manifest.minAppVersion.isEmpty())
            out.insert(QStringLiteral("minAppVersion"), manifest.minAppVersion);
        // Beyond the contract, of use to a details view; readers ignore it.
        if (!manifest.version.isEmpty())
            out.insert(QStringLiteral("version"), manifest.version);
        sources.append(out);
    }
    return {{QStringLiteral("sources"), sources}, {QStringLiteral("revision"), revision()}};
}

bool SourceSessionManager::request(const QString &id, const QString &method, const QVariant &args,
                                   int timeoutMs, Done done)
{
    auto *session = sessionFor(id);
    if (!session) {
        if (done)
            done(result(id, method, QStringLiteral("unavailable"),
                        QStringLiteral("no such source"), {}));
        return false;
    }
    session->request(method, args, timeoutMs,
                     [this, id, method, done](const QString &code, const QString &message,
                                              const QVariant &value) {
        if (done)
            done(result(id, method, code, message, value));
    });
    return true;
}

bool SourceSessionManager::signIn(const QString &id, Done done, const QString &call)
{
    auto *session = sessionFor(id);
    if (!session) {
        if (done)
            done(result(id, QStringLiteral("signIn"), QStringLiteral("unavailable"),
                        QStringLiteral("no such source"), {}));
        return false;
    }
    session->signIn([this, id, done](const QString &code, const QString &message,
                                     const QVariant &value) {
        if (done)
            done(result(id, QStringLiteral("signIn"), code, message, value));
    }, call);
    return true;
}

bool SourceSessionManager::signOut(const QString &id, Done done)
{
    auto *session = sessionFor(id);
    if (!session) {
        if (done)
            done(result(id, QStringLiteral("signOut"), QStringLiteral("unavailable"),
                        QStringLiteral("no such source"), {}));
        return false;
    }
    session->signOut([this, id, done](const QString &code, const QString &message,
                                      const QVariant &value) {
        if (done)
            done(result(id, QStringLiteral("signOut"), code, message, value));
    });
    return true;
}

bool SourceSessionManager::abortSignIn(const QString &id, const QString &call)
{
    auto *session = sessionFor(id);
    return session && session->abortSignIn(call);
}

bool SourceSessionManager::setSetting(const QString &id, const QString &key, const QString &value)
{
    auto *session = sessionFor(id);
    if (!session)
        return false;
    session->setSetting(key, value);
    return true;
}

bool SourceSessionManager::setEnabled(const QString &id, bool on)
{
    auto *session = sessionFor(id);
    // A session that was never started stands for a disabled source; stopping
    // it is the same as not having one.
    if (!on && session)
        session->stop();
    m_store->setEnabled(id, on);
    syncSessions();
    return true;
}

bool SourceSessionManager::setGranted(const QString &id, bool on)
{
    const auto entry = m_store->installed(id);
    if (entry.id != id)
        return false;
    // A disabled source has no running host to restart. Keep its consent
    // available to revoke now or to use if the listener enables it later.
    if (!entry.enabled)
        return m_store->setGranted(id, on);
    auto *session = sessionFor(id);
    if (!session) {
        syncSessions();
        session = sessionFor(id);
    }
    if (!session)
        return false;
    return session->setGranted(on);
}

bool SourceSessionManager::resolveWebSignIn(const QString &id, const QString &requestId,
                                            const QString &cookie, const QString &error)
{
    auto *session = sessionFor(id);
    return session && session->resolveWebSignIn(requestId, cookie, error);
}

void SourceSessionManager::install(const QString &input, Done done)
{
    m_progressId = SourceInstaller::classify(input) == SourceInstaller::Input::Repo
        ? SourceInstaller::parseRepo(input) : input;
    emit progress(QVariantMap{{"id", m_progressId}, {"stage", QStringLiteral("fetch")},
                              {"done", qint64(0)}, {"total", qint64(-1)}});
    m_installer->fetch(input, [this, done](const SourceError &error, const SourcePending &pending) {
        QVariantMap out{{"ok", !error}};
        if (error) {
            out.insert(QStringLiteral("error"), error.toVariant());
        } else {
            out.insert(QStringLiteral("id"), pending.id);
            out.insert(QStringLiteral("handle"), pending.handle);
            QVariantMap permissions;
            permissions.insert(QStringLiteral("network"), pending.manifest.permissions.network);
            permissions.insert(QStringLiteral("process"), pending.manifest.permissions.process);
            out.insert(QStringLiteral("permissions"), permissions);
        }
        if (done)
            done(out);
    });
}

bool SourceSessionManager::confirmInstall(int handle, Done done)
{
    m_installer->confirm(handle, [this, done](const SourceError &error) {
        QVariantMap out{{"ok", !error}};
        if (error)
            out.insert(QStringLiteral("error"), error.toVariant());
        syncSessions();
        emitChanged();
        if (done)
            done(out);
    });
    return true;
}

void SourceSessionManager::checkUpdates(Done done)
{
    m_installer->checkUpdates([this, done](const SourceError &error, const QVariantList &list) {
        Q_UNUSED(error);
        if (done)
            done(QVariantMap{{"ok", true}, {"updates", list}});
    });
}

void SourceSessionManager::update(const QString &id, Done done)
{
    m_progressId = id;
    m_installer->update(id, [this, id, done](const SourceError &error, const SourcePending &pending) {
        QVariantMap out{{"ok", !error}, {"id", id}};
        if (error) {
            out.insert(QStringLiteral("error"), error.toVariant());
        } else if (pending.handle > 0) {
            // The new version asks for more than the listener allowed: their
            // word is needed, as with a first install.
            QVariantMap permissions;
            permissions.insert(QStringLiteral("network"), pending.manifest.permissions.network);
            permissions.insert(QStringLiteral("process"), pending.manifest.permissions.process);
            out.insert(QStringLiteral("permissions"), permissions);
            out.insert(QStringLiteral("handle"), pending.handle);
            out.insert(QStringLiteral("needsConfirm"), true);
        }
        syncSessions();
        emitChanged();
        if (done)
            done(out);
    });
}

void SourceSessionManager::uninstall(const QString &id, Done done)
{
    if (auto *session = sessionFor(id)) {
        session->stop();
        session->deleteLater();
        m_sessions.remove(id);
    }
    m_installer->uninstall(id, [this, id, done](const SourceError &error) {
        QVariantMap out{{"ok", !error}};
        if (error)
            out.insert(QStringLiteral("error"), error.toVariant());
        syncSessions();
        emitChanged();
        if (done)
            done(out);
    });
}

bool SourceSessionManager::openDataDir(const QString &id)
{
    const QString dir = m_store->dataDir(id);
    if (!QDir(dir).exists())
        return false;
    return QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void SourceSessionManager::setCommunity(const QString &apiBase, const QString &downloadBase,
                                        const QString &token)
{
    SourceGitHub::Config config;
    config.apiBase = apiBase;
    config.downloadBase = downloadBase;
    config.token = token;
    m_store->setCommunityConfig(config);
}

void SourceSessionManager::community(const QString &query, int page, Done done)
{
    m_store->community(query, page, [this, done](const SourceError &error,
                                                 const SourceCommunityPage &page) {
        QVariantMap out{{"ok", !error}, {"listings", page.toVariant().value(QStringLiteral("listings"))},
                        {"more", page.more}};
        if (error)
            out.insert(QStringLiteral("error"), error.toVariant());
        if (done)
            done(out);
    });
}

int SourceSessionManager::handleFor(const QString &id) const
{
    return MediaIdentity::handle(id);
}

QString SourceSessionManager::idFor(int handle) const
{
    return MediaIdentity::providerId(handle);
}

SourceSession *SourceSessionManager::session(int handle) const
{
    return sessionForId(idFor(handle));
}

SourceSession *SourceSessionManager::sessionForId(const QString &id) const
{
    return m_sessions.value(id);
}

bool SourceSessionManager::isEnabled(int handle) const
{
    // setEnabled(false) stops an existing host but retains the session.
    const auto *source = session(handle);
    return source && m_store->isEnabled(source->id());
}

bool SourceSessionManager::isRemote(int handle) const
{
    auto *byHandle = session(handle);
    // Even before hello the manifest can already rule out local streaming.
    return byHandle && (byHandle->playback() == QLatin1String("remote") || byHandle->manifest().isRemote());
}

QStringList SourceSessionManager::remoteIds() const
{
    QStringList ids;
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it)
        if (it.value()->playback() == QLatin1String("remote"))
            ids.append(it.key());
    return ids;
}

void SourceSessionManager::ensureStarted()
{
    syncSessions();
    for (auto *session : std::as_const(m_sessions))
        session->wake();
}

void SourceSessionManager::shutdown()
{
    for (auto it = m_sessions.begin(); it != m_sessions.end();) {
        auto *session = it.value();
        it = m_sessions.erase(it);
        session->stop();
        session->deleteLater();
    }
}
