// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QByteArray>
#include <QJsonDocument>
#include <QString>

// The files of the music sources' store. Everything written is replaced whole,
// so that a crash leaves the last good copy; what is the listener's is 0600.
namespace SourceFile {
// At most limit bytes; false when the file is larger or can't be read.
bool read(const QString &path, qint64 limit, QByteArray *out);
bool readJson(const QString &path, qint64 limit, QJsonDocument *out);
// QSaveFile, then owner-only permissions when privateOnly.
bool write(const QString &path, const QByteArray &data, bool privateOnly = true);
bool writeJson(const QString &path, const QJsonDocument &document, bool privateOnly = true);
// Makes path and what's above it, each new folder 0700.
bool makePrivateDir(const QString &path);
// Removes path when there, and false when something of it stays.
bool remove(const QString &path);
QString sha256(const QByteArray &data);
}
