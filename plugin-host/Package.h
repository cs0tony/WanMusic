// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

namespace Package {
inline constexpr qsizetype MaxManifestBytes = 128 * 1024;
inline constexpr qsizetype MaxSourceBytes = 8 * 1024 * 1024;
inline constexpr qsizetype MaxLocaleBytes = 1024 * 1024;

// True when both name the same file: on a disk that tells names apart without
// regard to case, or to how Unicode spells them, either is the other.
inline bool samePath(const QString &a, const QString &b)
{
    const auto equal = [](const QString &x, const QString &y) {
        return QString::compare(x, y, Qt::CaseInsensitive) == 0;
    };
    return equal(a, b)
        || equal(a.normalized(QString::NormalizationForm_C), b.normalized(QString::NormalizationForm_C));
}

// A file of the package, by a path of its own: it may be nested and its names
// may have spaces or any script in them. There's no absolute path, no "..",
// no symlink or junction in any part of it, and nothing outside the canonical
// package folder. Empty when there's no such file.
inline QString file(const QString &root, const QString &relative)
{
#ifdef Q_OS_WIN
    static const QRegularExpression windowsReserved("[:<>\"|?*\\x00-\\x1f]");
#endif
    if (relative.isEmpty() || relative.size() > 512 || relative.startsWith(u'/') || relative.contains(u'\\')
        || relative.contains(QChar(u'\0')))
        return {};
    QString path = root;
    for (const QString &part : relative.split(u'/')) {
        // A dot at either end is another name of the file on Windows, and a
        // leading one something of the package's that isn't meant to run.
        if (part.isEmpty() || part.startsWith(u'.') || part.endsWith(u'.') || part.endsWith(u' '))
            return {};
#ifdef Q_OS_WIN
        if (windowsReserved.match(part).hasMatch())
            return {};
#endif
        path += u'/' + part;
        const QFileInfo component(path);
        if (component.isSymLink() || component.isJunction())
            return {};
    }
    const QFileInfo f(path);
    return f.isFile() && samePath(f.canonicalFilePath(), path) ? path : QString{};
}

inline QByteArray read(const QString &root, const QString &relative, qsizetype maxBytes)
{
    const auto path = file(root, relative);
    if (path.isEmpty())
        return {};
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return {};
    auto bytes = input.read(maxBytes + 1);
    return bytes.size() <= maxBytes && input.atEnd() ? bytes : QByteArray{};
}
} // namespace Package
