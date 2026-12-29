// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QJsonDocument>
#include <QString>
#include <QJsonObject>

// A QueMusic-compatible QML lyrics interface. Its folder name identifies it locally.
struct ExtensionInfo
{
    QString id;            // the folder's name
    QString name;          // info.json's name, the id when it names none
    QString entry;         // the entry's path in the folder, "plugin.qml" by default
    QString preview;       // "info.png" by default; may not exist
    QString author;
    QString version;
    QString description;
    QString path;          // the folder, absolute
    bool valid = false;    // info.json present, apiVersion 1, entry exists
    QString error;         // why not valid
    QString rawId;         // info.json's own id field, when it names one

    static bool isLyricInterface(const QJsonObject &object);
    // Validate info.json and the entry without executing extension code.
    static ExtensionInfo load(const QString &path, QString *error = nullptr);
};
