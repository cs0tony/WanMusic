// SPDX-License-Identifier: Apache-2.0
#include "SourceInstaller.h"

#include "SourceArchive.h"
#include "SourceFile.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QRandomGenerator>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <utility>

namespace {
constexpr qint64 kMaxEntry = 16 * 1024 * 1024;   // what a .ts entry may weigh
constexpr qint64 kMaxErased = 8 * 1024 * 1024;

// owner/repo and nothing else: \A and \z so a longer owner or repo can't hide
// inside a match.
const QRegularExpression &repoNamePattern()
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+\\z"));
    return pattern;
}

QString cutPrefixFold(const QString &s, const QString &prefix)
{
    if (s.startsWith(prefix, Qt::CaseInsensitive))
        return s.mid(prefix.size());
    return s;
}

// A case-insensitive endsWith, cut off once when it's there.
QString trimSuffix(const QString &s, const QString &suffix)
{
    if (s.endsWith(suffix, Qt::CaseInsensitive))
        return s.left(s.size() - suffix.size());
    return s;
}

QVariantMap baseUpdate(const SourceInstalled &entry)
{
    return {{"id", entry.id}, {"name", entry.name}, {"version", entry.version}, {"repo", entry.repo}};
}
} // namespace

QVariantMap SourcePending::toVariant() const
{
    return {{"handle", handle}, {"id", id}, {"name", name}, {"version", version},
        {"repo", repo}, {"path", path}, {"permissionsGrown", permissionsGrown},
        {"permissions", manifest.permissions.toVariant()}};
}

SourceInstaller::SourceInstaller(SourceStore *store, QObject *parent)
    : QObject(parent)
    , m_store(store)
{
    connect(m_store->github(), &SourceGitHub::downloadProgress, this, &SourceInstaller::downloadProgress);
}

QString SourceInstaller::hostProgram()
{
    return QCoreApplication::applicationDirPath()
        + QStringLiteral("/WanMusicPluginHost")
#ifdef Q_OS_WIN
        + QStringLiteral(".exe")
#endif
        ;
}

void SourceInstaller::setHostProgram(const QString &path) { m_hostProgram = path; }

void SourceInstaller::setEraseTimeoutMs(int ms) { m_eraseTimeoutMs = ms; }

bool SourceInstaller::isInstallLink(const QString &input)
{
    return !linkRepo(input).isEmpty();
}

QString SourceInstaller::linkRepo(const QString &input)
{
    const auto url = QUrl(input.trimmed(), QUrl::StrictMode);
    // mygo-music://install-plugin?repo=owner/repo, and the same under
    // wanmusic://; mygo-music:install-plugin?repo=owner/repo without the
    // slashes counts too.
    if (!url.isValid()) return {};
    const auto scheme = url.scheme();
    if (scheme.compare(QLatin1String("mygo-music"), Qt::CaseInsensitive) != 0
        && scheme.compare(QLatin1String("wanmusic"), Qt::CaseInsensitive) != 0)
        return {};
    QString action = url.host();
    // mygo-music:install-plugin has no host: what it names is the path.
    if (action.isEmpty()) action = url.path();
    if (QString(action).trimmed() != QLatin1String("install-plugin")) return {};
    return QUrlQuery(url.query()).queryItemValue(QStringLiteral("repo")).trimmed();
}

// Reduces any way of writing a GitHub repository down to owner/repo, keeping
// the original spelling of both. An empty result means the text isn't one.
QString SourceInstaller::parseRepo(const QString &input, SourceError *error)
{
    QString s = input.trimmed();
    bool githubAddress = true;
    if (s.startsWith(QStringLiteral("git@github.com:"), Qt::CaseInsensitive)) {
        s = cutPrefixFold(s, QStringLiteral("git@github.com:"));
    } else {
        bool webAddress = false;
        if (s.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
            s = cutPrefixFold(s, QStringLiteral("https://"));
            webAddress = true;
        } else if (s.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)) {
            s = cutPrefixFold(s, QStringLiteral("http://"));
            webAddress = true;
        }
        if (s.startsWith(QStringLiteral("www."), Qt::CaseInsensitive)) {
            s = cutPrefixFold(s, QStringLiteral("www."));
            webAddress = true;
        }
        if (s.startsWith(QStringLiteral("github.com/"), Qt::CaseInsensitive)) {
            s = s.mid(11);
            const auto anchor = s.indexOf(QLatin1Char('#'));
            if (anchor >= 0) s.truncate(anchor);
            const auto query = s.indexOf(QLatin1Char('?'));
            if (query >= 0) s.truncate(query);
            const auto parts = s.split(QLatin1Char('/'), Qt::KeepEmptyParts);
            if (parts.size() >= 3)
                s = parts.front() + QLatin1Char('/') + parts[1];
        } else if (webAddress) {
            githubAddress = false;
        }
    }
    // One trailing slash may hide a .git before it, so both come off, in that
    // order, one each.
    s = trimSuffix(trimSuffix(s, QStringLiteral("/")), QStringLiteral(".git"));
    if (!githubAddress || !repoNamePattern().match(s).hasMatch()
        || s.contains(QStringLiteral(".."))) {
        if (error)
            *error = SourceError(SourceError::Kind::BadInput,
                QStringLiteral("不是 GitHub 的仓库：%1").arg(input.trimmed()));
        return {};
    }
    return s;
}

SourceInstaller::Input SourceInstaller::classify(const QString &input)
{
    if (isInstallLink(input)) return Input::Repo;
    const QFileInfo info(input);
    if (info.isDir()) return Input::Folder;
    if (info.isFile()) return Input::Zip;   // a zip of one, whatever it's called
    if (!parseRepo(input).isEmpty()) return Input::Repo;
    return Input::Invalid;
}

QString SourceInstaller::newTmpDir(SourceError *error)
{
    // In the sources' own folder, so moving what it holds into place is one
    // step, and with a dot, so a half-made source stays out of what's installed.
    const QString dir = m_store->sourcesDir();
    if (!SourceFile::makePrivateDir(dir)) {
        if (error) *error = withDetail(SourceError(SourceError::Kind::Io, QStringLiteral("无法建立来源目录")), dir);
        return {};
    }
    for (int tries = 0; tries < 100; ++tries) {
        const auto name = QStringLiteral(".installing-%1").arg(
            QRandomGenerator::system()->generate(), 8, 16, QLatin1Char('0'));
        const QString path = dir + QLatin1Char('/') + name;
        if (!QFileInfo::exists(path) && QDir().mkpath(path)) return path;
    }
    if (error) *error = withDetail(SourceError(SourceError::Kind::Io, QStringLiteral("无法建立临时目录")), dir);
    return {};
}

void SourceInstaller::cleanup(int handle)
{
    if (const auto data = m_pending.take(handle)) SourceFile::remove(data->tmp);
}

void SourceInstaller::fetch(const QString &input, FetchDone done)
{
    // A link says which repository; then it goes as one written in the field.
    QString repoText = input;
    if (const auto linked = linkRepo(input); !linked.isEmpty()) repoText = linked;
    switch (classify(repoText)) {
    case Input::Repo: {
        SourceError error;
        const auto repo = parseRepo(repoText, &error);
        if (repo.isEmpty()) {
            done(error, {});
            return;
        }
        m_store->github()->latestRelease(repo, [this, done](const SourceError &error,
                                                               const SourceRelease &release) {
            if (error) {
                done(error, {});
                return;
            }
            fetchRelease(release, done);
        });
        return;
    }
    case Input::Zip:
    case Input::Folder:
        openLocal(repoText, done);
        return;
    case Input::Invalid:
        done(SourceError(SourceError::Kind::BadInput,
                QStringLiteral("写一个仓库，或选一个插件的文件夹或 zip")),
            {});
        return;
    }
}

void SourceInstaller::openLocal(const QString &path, FetchDone done)
{
    const auto handle = m_nextHandle++;
    auto data = std::make_shared<PendingData>();
    SourceError error;
    if ((data->tmp = newTmpDir(&error)).isEmpty()) {
        done(error, {});
        return;
    }
    data->pending.handle = handle;
    data->pending.path = path;
    m_pending.insert(handle, data);
    const QString into = data->tmp + QStringLiteral("/unpacked");
    const QFileInfo info(path);
    SourceError copy;
    if (info.isDir() ? !SourceArchive::copyFolder(path, into, &copy)
                     : !SourceArchive::unzip(path, into, &copy)) {
        cleanup(handle);
        done(copy, {});
        return;
    }
    checked(handle, info.fileName(), done);
}

void SourceInstaller::fetchRelease(const SourceRelease &release, FetchDone done)
{
    const auto handle = m_nextHandle++;
    auto data = std::make_shared<PendingData>();
    SourceError error;
    if ((data->tmp = newTmpDir(&error)).isEmpty()) {
        done(error, {});
        return;
    }
    data->pending.handle = handle;
    data->pending.repo = release.repo;
    data->pending.version = release.version;
    m_pending.insert(handle, data);
    const auto archive = data->tmp + QStringLiteral("/archive.zip");
    m_store->github()->download(release.url, archive, [this, handle, archive, done]
                                                           (const SourceError &error) {
        const auto data = m_pending.value(handle);
        if (!data) return;   // discarded while it downloaded
        if (error) {
            cleanup(handle);
            done(error, {});
            return;
        }
        const QString unpacked = data->tmp + QStringLiteral("/unpacked");
        SourceError unpack;
        if (!SourceArchive::unzip(archive, unpacked, &unpack)) {
            cleanup(handle);
            done(unpack, {});
            return;
        }
        checked(handle, data->pending.repo, done);
    });
}

void SourceInstaller::checked(int handle, const QString &from, FetchDone done)
{
    const auto data = m_pending.value(handle);
    if (!data) return;
    SourceError error;
    const QString root = SourceArchive::pluginRoot(data->tmp + QStringLiteral("/unpacked"), &error);
    if (root.isEmpty()) {
        cleanup(handle);
        done(error, {});
        return;
    }
    data->root = root;
    if (!SourceManifest::load(root, &data->pending.manifest, &error, {})) {
        cleanup(handle);
        done(error, {});   // a newer app, a bad manifest: it says which
        return;
    }
    const auto &manifest = data->pending.manifest;
    if (data->pending.version.isEmpty()) data->pending.version = manifest.version;
    data->pending.id = manifest.id;
    data->pending.name = manifest.name;
    if (manifest.id == SourceManifest::reservedId() || !SourceManifest::isValidId(manifest.id)) {
        cleanup(handle);
        done(withDetail(SourceError(SourceError::Kind::BadManifest,
                QStringLiteral("%1：来源不能叫 %2").arg(from, manifest.id)), manifest.id),
            {});
        return;
    }
    if (!manifest.isTypeScript()) {
        checkedDone(handle, done);
        return;
    }
    // A TypeScript entry runs as the JavaScript the host erases it to; nothing
    // of the source does anything here.
    QByteArray entry;
    if (!SourceFile::read(manifest.entryPath(root), kMaxEntry, &entry)) {
        cleanup(handle);
        done(withDetail(SourceError(SourceError::Kind::BadManifest,
                QStringLiteral("%1：无法读取 %2").arg(from, manifest.main)), manifest.main),
            {});
        return;
    }
    const auto sha = SourceStore::erasedSha(entry);
    const auto out = data->tmp + QStringLiteral("/erased.js");
    erase(root, manifest.main, out, [this, handle, sha, done](const SourceError &error,
                                                                 const QByteArray &erased) {
        const auto data = m_pending.value(handle);
        if (!data) return;
        if (error) {
            cleanup(handle);
            done(error, {});
            return;
        }
        if (!m_store->writeErased(data->pending.id, sha, erased)) {
            cleanup(handle);
            done(SourceError(SourceError::Kind::Io, QStringLiteral("无法缓存擦除后的代码")), {});
            return;
        }
        checkedDone(handle, done);
    });
}

void SourceInstaller::checkedDone(int handle, FetchDone done)
{
    const auto data = m_pending.value(handle);
    if (!data) return;
    done(SourceError(), data->pending);
}

void SourceInstaller::erase(const QString &root, const QString &main, const QString &outPath,
    const std::function<void(const SourceError &, const QByteArray &)> &done)
{
    const auto program = m_hostProgram.isEmpty() ? hostProgram() : m_hostProgram;
    auto *process = new QProcess(this);
    const auto stillWaiting = std::make_shared<bool>(true);
    connect(process, &QProcess::finished, this,
        [this, process, outPath, done, stillWaiting](int code, QProcess::ExitStatus status) {
            if (!*stillWaiting) return;
            *stillWaiting = false;
            process->deleteLater();
            if (status != QProcess::NormalExit || code != 0) {
                // Its first line of stderr says why it couldn't.
                const auto lines = QString::fromUtf8(process->readAllStandardError())
                    .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                QString why = QStringLiteral("插件主机无法擦除 TypeScript");
                for (const auto &line : lines)
                    if (!line.trimmed().isEmpty()) {
                        why = line.trimmed();
                        break;
                    }
                done(SourceError(SourceError::Kind::Host, why), {});
                return;
            }
            QByteArray js;
            if (!SourceFile::read(outPath, kMaxErased, &js) || js.isEmpty())
                done(SourceError(SourceError::Kind::Host,
                        QStringLiteral("插件主机没有写出擦除后的代码")), {});
            else
                done(SourceError(), js);
        });
    connect(process, &QProcess::errorOccurred, this,
        [this, process, done, stillWaiting](QProcess::ProcessError error) {
            // Only a failure to start says nothing will run; the rest ends in
            // finished, which is where the answer comes from.
            if (error != QProcess::FailedToStart || !*stillWaiting) return;
            *stillWaiting = false;
            process->deleteLater();
            done(SourceError(SourceError::Kind::Host,
                    QStringLiteral("无法启动插件主机 %1").arg(process->program())), {});
        });
    auto *timeout = new QTimer(process);
    timeout->setSingleShot(true);
    connect(timeout, &QTimer::timeout, this, [this, process, done, stillWaiting]() {
        if (!*stillWaiting) return;
        *stillWaiting = false;
        process->kill();
        process->deleteLater();
        done(SourceError(SourceError::Kind::Host,
                QStringLiteral("插件主机擦除 TypeScript 太久")), {});
    });
    timeout->start(m_eraseTimeoutMs);
    process->start(program, {QStringLiteral("--erase"), root + QLatin1Char('/') + main,
        QStringLiteral("--erase-out"), outPath});
}

void SourceInstaller::discard(int handle)
{
    cleanup(handle);
}

void SourceInstaller::confirm(int handle, Done done)
{
    const auto data = m_pending.value(handle);
    if (!data) {
        done(SourceError(SourceError::Kind::BadInput, QStringLiteral("没有在等待安装的来源")));
        return;
    }
    m_pending.remove(handle);
    const QString id = data->pending.manifest.id;
    const QString origin = data->pending.repo.isEmpty() ? QStringLiteral("local") : data->pending.repo;
    // A source of that name from elsewhere keeps its place, with what it signed
    // in to; the one there is replaced only by its own kind.
    auto existing = m_store->installed(id);
    if (existing.repo.isEmpty()) existing.repo = QStringLiteral("local");
    if (!existing.id.isEmpty() && existing.repo != origin) {
        SourceFile::remove(data->tmp);
        done(withDetail(SourceError(SourceError::Kind::BadInput,
                QStringLiteral("已安装了叫 %1 的来源").arg(id)), id));
        return;
    }
    const QString target = m_store->pluginDir(id);
    const QString old = data->tmp + QStringLiteral("/replaced");
    bool hadOne = false;
    if (QFileInfo::exists(target)) {
        if (!QDir().rename(target, old)) {
            SourceFile::remove(data->tmp);
            done(withDetail(SourceError(SourceError::Kind::Io, QStringLiteral("无法换下旧版本")), id));
            return;
        }
        hadOne = true;
    }
    if (!QDir().rename(data->root, target)) {
        if (hadOne) QDir().rename(old, target);
        SourceFile::remove(data->tmp);
        done(withDetail(SourceError(SourceError::Kind::Io, QStringLiteral("无法装上这一版")), id));
        return;
    }
    SourceFile::remove(data->tmp);   // what it replaced goes with it
    SourceInstalled entry;
    entry.id = id;
    entry.name = data->pending.manifest.name;
    entry.version = data->pending.version;
    entry.repo = origin;
    entry.installedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    // A new version of one the listener had: what they chose and what the host
    // saw it export stay.
    entry.exports = existing.exports;
    entry.enabled = existing.id.isEmpty() ? true : existing.enabled;
    m_store->registerInstalled(entry);
    m_found.remove(id);
    done(SourceError());
}

void SourceInstaller::uninstall(const QString &id, Done done)
{
    bool gone = SourceFile::remove(m_store->pluginDir(id));
    // Its data goes too, so nothing is left of it.
    gone = SourceFile::remove(m_store->dataDir(id)) && gone;
    gone = SourceFile::remove(m_store->erasedDir(id)) && gone;
    m_store->removeInstalled(id);
    m_found.remove(id);
    done(gone ? SourceError()
              : withDetail(SourceError(SourceError::Kind::Io, QStringLiteral("未能移除来源 %1").arg(id)), id));
}

void SourceInstaller::checkUpdate(const QString &id, CheckDone done)
{
    const auto entry = m_store->installed(id);
    if (entry.id != id) {
        done(withDetail(SourceError(SourceError::Kind::BadInput, QStringLiteral("没有安装这个来源")), id), {});
        return;
    }
    if (entry.repo.isEmpty() || entry.repo == QLatin1String("local")) {
        done(SourceError(SourceError::Kind::BadInput,
                QStringLiteral("从本机安装的来源没有仓库可查")), {});
        return;
    }
    m_store->github()->latestRelease(entry.repo,
        [self = QPointer<SourceInstaller>(this), id, entry, done]
        (const SourceError &error, const SourceRelease &release) {
            if (!self) return;
            if (error) {
                done(error, {});
                return;
            }
            if (SourceManifest::isNewer(release.version, entry.version)) {
                self->m_found.insert(id, release);
                done(SourceError(), release);
            } else {
                self->m_found.remove(id);
                done(SourceError(), {});   // up to date: no release to say
            }
        });
}

struct SourceInstaller::CheckUpdatesState
{
    QList<SourceInstalled> repos;
    int at = 0;
    QVariantList updates;
    SourceError error;
    ChecksDone done;
};

void SourceInstaller::checkUpdates(const ChecksDone &done)
{
    auto state = std::make_shared<CheckUpdatesState>();
    state->done = done;
    for (const auto &entry : m_store->installed())
        if (!entry.repo.isEmpty() && entry.repo != QLatin1String("local")) state->repos.append(entry);
    if (state->repos.isEmpty()) {
        done(SourceError(), {});
        return;
    }
    checkUpdatesNext(state);
}

void SourceInstaller::checkUpdatesNext(const std::shared_ptr<CheckUpdatesState> &state)
{
    const auto entry = state->repos.at(state->at);
    m_store->github()->latestRelease(entry.repo,
        [self = QPointer<SourceInstaller>(this), state, entry]
        (const SourceError &error, const SourceRelease &release) {
            if (!self) return;
            if (error) {
                if (!state->error) state->error = error;
                auto failed = baseUpdate(entry);
                failed.insert(QStringLiteral("error"), SourceError::kindName(error.kind));
                failed.insert(QStringLiteral("message"), error.message);
                state->updates.append(failed);
            } else if (SourceManifest::isNewer(release.version, entry.version)) {
                self->m_found.insert(entry.id, release);
                auto found = baseUpdate(entry);
                found.insert(QStringLiteral("new"), release.version);
                state->updates.append(found);
            } else {
                self->m_found.remove(entry.id);
                state->updates.append(baseUpdate(entry));
            }
            if (error.kind == SourceError::Kind::Cancelled) {
                while (++state->at < state->repos.size()) {
                    auto skipped = baseUpdate(state->repos.at(state->at));
                    skipped.insert(QStringLiteral("error"), SourceError::kindName(error.kind));
                    skipped.insert(QStringLiteral("message"), error.message);
                    state->updates.append(skipped);
                }
                state->done(state->error, state->updates);
                return;
            }
            if (++state->at == state->repos.size())
                state->done(state->error, state->updates);
            else
                self->checkUpdatesNext(state);
        });
}

void SourceInstaller::update(const QString &id, FetchDone done)
{
    const auto entry = m_store->installed(id);
    if (entry.id != id) {
        done(withDetail(SourceError(SourceError::Kind::BadInput, QStringLiteral("没有安装这个来源")), id), {});
        return;
    }
    if (entry.repo.isEmpty() || entry.repo == QLatin1String("local")) {
        done(SourceError(SourceError::Kind::BadInput,
                QStringLiteral("从本机安装的来源不从这里更新")), {});
        return;
    }
    // What the listener allowed, to see whether the new one asks for more.
    SourcePermissions had;
    SourceManifest installed;
    if (SourceManifest::load(m_store->pluginDir(id), &installed, nullptr, {}))
        had = installed.permissions;
    const auto found = m_found.value(id);
    if (!found.version.isEmpty()) {
        startUpdateFetch(id, found, had, done);
        return;
    }
    m_store->github()->latestRelease(entry.repo,
        [this, id, had, done](const SourceError &error, const SourceRelease &release) {
            if (error) {
                done(error, {});
                return;
            }
            startUpdateFetch(id, release, had, done);
        });
}

void SourceInstaller::startUpdateFetch(const QString &id, const SourceRelease &release,
    const SourcePermissions &had, FetchDone done)
{
    fetchRelease(release, [this, id, had, done](const SourceError &error, const SourcePending &pending) {
        if (error) {
            done(error, {});
            return;
        }
        if (!SourceManifest::permissionsGrown(had, pending.manifest.permissions)) {
            // Nothing it asks for is new: it goes in without asking again.
            confirm(pending.handle, [this, pending, done](const SourceError &error) {
                if (error) {
                    done(error, {});
                    return;
                }
                // In place already; permissionsGrown is what says nothing is asked.
                done(SourceError(), pending);
            });
            return;
        }
        auto shown = pending;
        shown.permissionsGrown = true;
        done(SourceError(), shown);
    });
}
