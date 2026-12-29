// SPDX-License-Identifier: Apache-2.0
#include "MediaIdentity.h"
#include <QCoreApplication>
#include <QDir>
#include <QMutex>
#include <QSettings>
#include <QLockFile>
#include <QStandardPaths>

namespace {
QMutex mutex;
QStringList providers;

// The same data dir DbService keeps its store in: the app data, or beside the
// program when that can't be made. The ledger must stay one file for all.
QString dataDir()
{
    QStringList candidates;
    const QString preferred = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    candidates << preferred;
    candidates << QCoreApplication::applicationDirPath() + QStringLiteral("/WanMusicData");
    for (const auto &candidate : std::as_const(candidates)) {
        if (candidate.isEmpty() || !QDir().mkpath(candidate))
            continue;
        return candidate;
    }
    return QString();
}

QString ledger()
{
    return dataDir() + QStringLiteral("/providers.ini");
}

void refresh()
{
    QSettings settings(ledger(), QSettings::IniFormat);
    providers = settings.value(QStringLiteral("providers")).toStringList();
}
}

int MediaIdentity::handle(const QString &id)
{
    if (id == "local") return Local;
    if (id == "webdav") return WebDav;
    if (id.isEmpty()) return -2;
    QMutexLocker guard(&mutex);
    // Append-only. A temporarily missing platform must keep its own handle.
    int index = providers.indexOf(id);
    if (index >= 0) return index + 1;
    QLockFile lock(ledger() + QStringLiteral(".allocation"));
    if (!lock.tryLock(3000)) return -2;
    refresh();
    index = providers.indexOf(id);
    if (index >= 0) return index + 1;
    QSettings settings(ledger(), QSettings::IniFormat);
    auto next = providers;
    next.append(id);
    settings.setValue(QStringLiteral("providers"), next);
    settings.sync();
    if (settings.status() != QSettings::NoError) return -2;
    providers.swap(next);
    return providers.size();
}

QString MediaIdentity::providerId(int handle)
{
    if (handle == Local) return QStringLiteral("local");
    if (handle == WebDav) return QStringLiteral("webdav");
    if (handle < 1) return {};
    QMutexLocker guard(&mutex);
    if (handle > providers.size()) refresh();
    return providers.value(handle - 1);
}
