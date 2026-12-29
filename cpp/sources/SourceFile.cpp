// SPDX-License-Identifier: Apache-2.0
#include "SourceFile.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#ifndef Q_OS_WIN
#include <sys/stat.h>
#endif

namespace SourceFile {
bool read(const QString &path, qint64 limit, QByteArray *out)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > limit) return false;
    *out = file.read(limit + 1);
    return out->size() <= limit;
}

bool readJson(const QString &path, qint64 limit, QJsonDocument *out)
{
    QByteArray bytes;
    if (!read(path, limit, &bytes)) return false;
    *out = QJsonDocument::fromJson(bytes);
    return out->isObject();
}

bool write(const QString &path, const QByteArray &data, bool privateOnly)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) return false;
    return !privateOnly || QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}

bool writeJson(const QString &path, const QJsonDocument &document, bool privateOnly)
{
    return write(path, document.toJson(QJsonDocument::Compact), privateOnly);
}

bool makePrivateDir(const QString &path)
{
    const QString absolute = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (QFileInfo(absolute).isSymLink()) return false;
    const auto parts = absolute.split('/', Qt::SkipEmptyParts);
    if (parts.isEmpty()) return false;
    QString current;
    for (int i = 0; i < parts.size(); ++i) {
        // A Windows drive, as C:, begins the path with no slash before it.
        current += (i == 0 && parts.at(i).size() == 2 && parts.at(i).at(1) == QLatin1Char(':'))
            ? parts.at(i) : '/' + parts.at(i);
        const QFileInfo info(current);
        if (info.isSymLink()) return false;
        if (info.exists()) {
            if (!info.isDir()) return false;
            continue;
        }
#ifdef Q_OS_WIN
        if (!QDir().mkdir(current)) return false;
#else
        // mkdir with the mode, rather than mkpath's 0755 and a window before chmod.
        if (::mkdir(QFile::encodeName(current).constData(), 0700) != 0 && !QFileInfo::exists(current)) return false;
#endif
    }
    return true;
}

bool remove(const QString &path)
{
    return !QFileInfo::exists(path) || QDir(path).removeRecursively();
}

QString sha256(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}
} // namespace SourceFile
