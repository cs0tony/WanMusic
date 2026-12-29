// SPDX-License-Identifier: Apache-2.0
#include "SourceArchive.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QtEndian>

#include <zlib.h>

namespace {
constexpr qsizetype kEndSize = 22;          // the end of the central directory, without its comment
constexpr qsizetype kCentralHeader = 46;
constexpr qsizetype kLocalHeader = 30;
constexpr int kMaxName = 1024;
constexpr qint64 kMaxCentral = 64LL * 1024 * 1024;   // how much central directory may take
constexpr qsizetype kInBuffer = 64 * 1024;
constexpr qsizetype kOutBuffer = 256 * 1024;

// A file, and a program: one any of its users may run, as the zip says it is.
constexpr QFileDevice::Permissions kFilePermissions = QFileDevice::ReadOwner | QFileDevice::WriteOwner
    | QFileDevice::ReadGroup | QFileDevice::ReadOther;
constexpr QFileDevice::Permissions kProgramPermissions = kFilePermissions | QFileDevice::ExeOwner
    | QFileDevice::ExeGroup | QFileDevice::ExeOther;

quint16 u16(const QByteArray &data, qsizetype at)
{
    return at < 0 || at + 2 > data.size()
        ? 0 : qFromLittleEndian<quint16>(reinterpret_cast<const uchar *>(data.constData() + at));
}

quint32 u32(const QByteArray &data, qsizetype at)
{
    return at < 0 || at + 4 > data.size()
        ? 0 : qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(data.constData() + at));
}

bool fail(SourceError *error, SourceError::Kind kind, const QString &message, const QString &detail = {})
{
    if (error) {
        *error = SourceError(kind, message);
        error->detail = detail;
    }
    return false;
}

bool emptyDir(const QString &path)
{
    return QDir(path).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty();
}

struct Mode { bool dir = false, link = false, exec = false; };

// The mode of an entry as Go's zip reader reads it: Unix bits from a Unix-like
// maker, DOS bits from any other, and a name ending in a slash says dir besides.
Mode modeOf(quint16 madeBy, quint32 attributes)
{
    Mode mode;
    const quint32 unixMode = attributes >> 16;
    switch (madeBy >> 8) {
    case 3:   // Unix
    case 19:  // macOS
        mode.dir = (unixMode & 0170000) == 0040000;
        mode.exec = (unixMode & 0111) != 0;
        mode.link = (unixMode & 0170000) == 0120000;
        break;
    default:
        mode.dir = (attributes & 0x10) != 0;
        break;
    }
    return mode;
}

// Within the folder, and nothing that names another place on some system: a
// leading slash, a backslash, a drive or a stream, or a parent. Cleaned, as a
// path without dots or a trailing slash.
bool acceptedName(const QString &name, QString *cleaned)
{
    if (name.isEmpty() || name.size() > kMaxName || name.startsWith(QLatin1Char('/'))
        || name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char(':')) || name.contains(QChar::Null)) {
        return false;
    }
    const auto parts = name.split(QLatin1Char('/'));
    QStringList kept;
    for (int i = 0; i < parts.size(); ++i) {
        const auto &part = parts.at(i);
        // Only a folder's trailing slash is empty.
        if (part.isEmpty()) {
            if (i != parts.size() - 1 || i == 0) return false;
            continue;
        }
        if (part == QLatin1String(".")) continue;
        if (part == QLatin1String("..")) return false;
        kept.append(part);
    }
    if (kept.isEmpty()) return false;
    *cleaned = kept.join(QLatin1Char('/'));
    return true;
}

// Writes an entry to target from the zip at data, inflated when it's deflate,
// and checks it against the sizes and the CRC the zip says. written is what
// it holds, or -1 with why set.
qint64 unpackEntry(QFile &zip, qint64 data, qint64 packed, int method, qint64 raw, quint32 crc,
                   const QString &target, bool exec, QString *why)
{
    QFile out(target);
    if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        *why = QStringLiteral("无法写入 %1").arg(QFileInfo(target).fileName());
        return -1;
    }
    if (!zip.seek(data)) {
        *why = QStringLiteral("压缩包数据越界");
        return -1;
    }
    qint64 written = 0;
    quint32 actual = 0;
    if (method == 0) {
        while (written < packed) {
            const auto chunk = zip.read(qMin<qint64>(kOutBuffer, packed - written));
            if (chunk.isEmpty()) {
                *why = QStringLiteral("压缩包数据不完整");
                break;
            }
            out.write(chunk);
            actual = crc32(actual, reinterpret_cast<const Bytef *>(chunk.constData()), uInt(chunk.size()));
            written += chunk.size();
        }
    } else {
        z_stream stream{};
        QByteArray input(kInBuffer, Qt::Uninitialized), output(kOutBuffer, Qt::Uninitialized);
        qint64 remaining = packed;
        bool ended = false;
        if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
            *why = QStringLiteral("无法初始化解压");
        }
        while (why->isEmpty() && !ended) {
            if (stream.avail_in == 0) {
                if (remaining <= 0) {
                    // Nothing left to read and the stream isn't over.
                    *why = QStringLiteral("压缩包数据不完整");
                    break;
                }
                const qint64 got = zip.read(input.data(), qMin<qint64>(kInBuffer, remaining));
                if (got <= 0) {
                    *why = QStringLiteral("压缩包数据不完整");
                    break;
                }
                remaining -= got;
                stream.next_in = reinterpret_cast<Bytef *>(input.data());
                stream.avail_in = uInt(got);
            }
            stream.next_out = reinterpret_cast<Bytef *>(output.data());
            stream.avail_out = uInt(output.size());
            const int status = inflate(&stream, Z_NO_FLUSH);
            const qint64 got = output.size() - stream.avail_out;
            if (got > 0) {
                // More than the directory says isn't a file the zip knows about.
                if (written + got > raw) {
                    *why = QStringLiteral("解压后的大小与目录不符");
                    break;
                }
                out.write(output.constData(), got);
                actual = crc32(actual, reinterpret_cast<const Bytef *>(output.constData()), uInt(got));
                written += got;
            }
            if (status == Z_STREAM_END) ended = true;
            else if (status != Z_OK || (got == 0 && stream.avail_in == 0 && remaining <= 0)) {
                if (why->isEmpty()) *why = QStringLiteral("解压失败");
                break;
            }
        }
        inflateEnd(&stream);
    }
    out.close();
    if (why->isEmpty() && written != raw) *why = QStringLiteral("解压后的大小与目录不符");
    if (why->isEmpty() && actual != crc) *why = QStringLiteral("校验不符");
    if (!why->isEmpty()) {
        out.remove();
        return -1;
    }
    QFile::setPermissions(target, exec ? kProgramPermissions : kFilePermissions);
    return written;
}
} // namespace

bool SourceArchive::unzip(const QString &archive, const QString &dir, SourceError *error, const SourceLimits &limits)
{
    QFile zip(archive);
    if (!zip.open(QIODevice::ReadOnly)) return fail(error, SourceError::Kind::Io, QStringLiteral("无法读取压缩包"), archive);
    const qint64 size = zip.size();
    if (size > limits.archive) return fail(error, SourceError::Kind::TooLarge, QStringLiteral("压缩包过大"), archive);
    if (size < kEndSize) return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("不是有效的 zip"), archive);
    // The end record is found from the back, by its comment's length saying it ends the file.
    const qint64 tailStart = qMax<qint64>(0, size - 65557);
    zip.seek(tailStart);
    const QByteArray tail = zip.read(size - tailStart);
    qsizetype end = -1;
    for (qsizetype i = tail.size() - kEndSize; i >= 0; --i) {
        if (u32(tail, i) == 0x06054b50u && i + kEndSize + u16(tail, i + 20) == tail.size()) {
            end = i;
            break;
        }
    }
    if (end < 0) return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("不是有效的 zip"), archive);
    const int count = u16(tail, end + 10);
    const quint32 directorySize = u32(tail, end + 12);
    const quint32 directoryAt = u32(tail, end + 16);
    if (count == 0xffff || directorySize == 0xffffffffu || directoryAt == 0xffffffffu)
        return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("不支持 zip64"), archive);
    if (count > limits.files) return fail(error, SourceError::Kind::TooLarge, QStringLiteral("压缩包内文件过多"), archive);
    if (directorySize > kMaxCentral || qint64(directoryAt) + directorySize > tailStart + end)
        return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("zip 目录损坏"), archive);
    zip.seek(directoryAt);
    const QByteArray directory = zip.read(directorySize);
    if (directory.size() != qint64(directorySize))
        return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("zip 目录损坏"), archive);
    if (!QDir().mkpath(dir) || !emptyDir(dir))
        return fail(error, SourceError::Kind::Io, QStringLiteral("无法创建解压目录"), dir);

    QSet<QString> seen;
    qint64 total = 0;
    qsizetype pos = 0;
    for (int n = 0; n < count; ++n) {
        const auto corrupt = [&]() {
            return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("zip 目录损坏"), archive);
        };
        const qsizetype at = pos;
        if (pos + kCentralHeader > directory.size() || u32(directory, pos) != 0x02014b50u) return corrupt();
        const quint16 madeBy = u16(directory, pos + 4), flags = u16(directory, pos + 8), method = u16(directory, pos + 10);
        const quint32 crc = u32(directory, pos + 16), packed = u32(directory, pos + 20), raw = u32(directory, pos + 24);
        const int nameLength = u16(directory, pos + 28), extraLength = u16(directory, pos + 30);
        const int commentLength = u16(directory, pos + 32);
        const quint32 attributes = u32(directory, pos + 38), local = u32(directory, pos + 42);
        pos = at + kCentralHeader + nameLength + extraLength + commentLength;
        if (pos > directory.size()) return corrupt();
        if (packed == 0xffffffffu || raw == 0xffffffffu || crc == 0xffffffffu || local == 0xffffffffu)
            return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("不支持 zip64"), archive);
        if (flags & 1) return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("压缩包含加密条目"), archive);
        if (method != 0 && method != 8)
            return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("不支持的压缩方式 %1").arg(method), archive);
        // The data comes before the directory.
        if (qint64(packed) + local > directoryAt) return corrupt();
        const auto name = QString::fromUtf8(directory.constData() + at + kCentralHeader, nameLength);
        QString clean;
        if (name.contains(QChar::ReplacementCharacter) || !acceptedName(name, &clean))
            return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("压缩包含超出插件目录的路径"), name);
        const bool slash = name.endsWith(QLatin1Char('/'));
        const Mode mode = modeOf(madeBy, attributes);
        if (mode.link) return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("压缩包含符号链接"), clean);
        // Twice the same name is a file quietly replaced: on a system that doesn't
        // tell case apart, so is one that differs only in that.
        const QString key = clean.normalized(QString::NormalizationForm_C).toCaseFolded() + (mode.dir || slash ? "/" : "");
        if (seen.contains(key)) return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("压缩包含重复条目"), clean);
        seen.insert(key);
        if (mode.dir || slash) {
            if (!QDir().mkpath(dir + '/' + clean))
                return fail(error, SourceError::Kind::Io, QStringLiteral("无法创建目录"), clean);
            continue;
        }
        if (qint64(raw) > limits.unpacked - total)
            return fail(error, SourceError::Kind::TooLarge, QStringLiteral("插件过大"), clean);
        const QString target = dir + '/' + clean;
        if (!QDir().mkpath(QFileInfo(target).absolutePath()))
            return fail(error, SourceError::Kind::Io, QStringLiteral("无法创建目录"), clean);
        zip.seek(local);
        const QByteArray header = zip.read(kLocalHeader);
        if (header.size() != kLocalHeader || u32(header, 0) != 0x04034b50u || u16(header, 8) != method)
            return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("zip 本地头损坏"), clean);
        const qint64 data = qint64(local) + kLocalHeader + u16(header, 26) + u16(header, 28);
        if (data + qint64(packed) > directoryAt) return corrupt();
        // The name where the data is says the same as the directory's.
        if (zip.read(u16(header, 26)) != directory.mid(at + kCentralHeader, nameLength))
            return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("zip 条目名不一致"), clean);
        QString why;
        const qint64 written = unpackEntry(zip, data, packed, method, raw, crc, target, mode.exec, &why);
        if (written < 0) return fail(error, SourceError::Kind::UnsafeArchive, why, clean);
        total += written;
    }
    return true;
}

bool SourceArchive::copyFolder(const QString &from, const QString &dir, SourceError *error, const SourceLimits &limits)
{
    const QFileInfo source(from);
    if (!source.isDir() || source.isSymLink())
        return fail(error, SourceError::Kind::BadInput, QStringLiteral("不是插件文件夹"), from);
    if (!QDir().mkpath(dir) || !emptyDir(dir))
        return fail(error, SourceError::Kind::Io, QStringLiteral("无法创建解压目录"), dir);
    const QString root = source.absoluteFilePath();
    // Without following links, so a linked folder shows as the link it is.
    QDirIterator it(root, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    int files = 0;
    qint64 total = 0;
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        const QString rel = QDir(root).relativeFilePath(info.absoluteFilePath());
        bool hidden = false;
        for (const auto &part : rel.split(QLatin1Char('/')))
            if (part.startsWith(QLatin1Char('.'))) hidden = true;
        if (hidden) continue;
        if (info.isSymLink())
            return fail(error, SourceError::Kind::UnsafeArchive, QStringLiteral("插件文件夹包含符号链接"), rel);
        const QString target = dir + '/' + rel;
        if (info.isDir()) {
            if (!QDir().mkpath(target))
                return fail(error, SourceError::Kind::Io, QStringLiteral("无法创建目录"), rel);
            continue;
        }
        // A socket or a device is nothing to bring.
        if (!info.isFile()) continue;
        if (++files > limits.files) return fail(error, SourceError::Kind::TooLarge, QStringLiteral("文件过多"), rel);
        QFile in(info.absoluteFilePath());
        QFile out(target);
        if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return fail(error, SourceError::Kind::Io, QStringLiteral("无法复制 %1").arg(rel), rel);
        // One byte over says it's too large, rather than cutting it short.
        const qint64 room = qMax<qint64>(0, limits.unpacked - total);
        qint64 copied = 0;
        while (true) {
            const auto chunk = in.read(qMin<qint64>(kOutBuffer, room + 1 - copied));
            if (chunk.isEmpty()) break;
            if (out.write(chunk) != chunk.size())
                return fail(error, SourceError::Kind::Io, QStringLiteral("无法复制 %1").arg(rel), rel);
            copied += chunk.size();
            total += chunk.size();
        }
        if (in.error() != QFileDevice::NoError)
            return fail(error, SourceError::Kind::Io, QStringLiteral("无法复制 %1").arg(rel), rel);
        if (copied > room) return fail(error, SourceError::Kind::TooLarge, QStringLiteral("插件过大"), rel);
        out.close();
        const bool exec = info.permission(QFileDevice::ExeOwner) || info.permission(QFileDevice::ExeGroup)
            || info.permission(QFileDevice::ExeOther);
        QFile::setPermissions(target, exec ? kProgramPermissions : kFilePermissions);
    }
    return true;
}

QString SourceArchive::pluginRoot(const QString &unpacked, SourceError *error)
{
    const auto noPlugin = [&]() {
        return fail(error, SourceError::Kind::BadManifest,
                    QStringLiteral("压缩包顶层没有 plugin.json，不是插件"), unpacked);
    };
    const QString top = unpacked + QStringLiteral("/plugin.json");
    if (QFileInfo(top).isFile()) return unpacked;
    QStringList folders;
    const auto entries = QDir(unpacked).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const auto &info : entries)
        // A link isn't a folder to go into.
        if (info.isDir() && !info.isSymLink() && !info.fileName().startsWith(QLatin1Char('.')))
            folders.append(info.absoluteFilePath());
    if (folders.size() == 1 && QFileInfo(folders.first() + QStringLiteral("/plugin.json")).isFile())
        return folders.first();
    noPlugin();
    return {};
}
