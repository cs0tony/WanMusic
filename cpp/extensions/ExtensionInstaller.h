// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

class ExtensionStore;

// Validates and atomically replaces a QML lyrics package after user confirmation.
class ExtensionInstaller : public QObject
{
    Q_OBJECT
public:
    explicit ExtensionInstaller(ExtensionStore *store, QObject *parent = nullptr);

    // The bytes of a zip, as the market delivers them; idHint names the market
    // entry when there is one. repo notes where it came from in the registry.
    QString installArchive(const QByteArray &archive, const QString &idHint = {},
                           const QString &repo = QStringLiteral("local"),
                           QString *installedId = nullptr,
                           const QString &localPackage = {});
    // A path to a zip, or a file:// URL of one.
    QString installZip(const QString &path, QString *installedId = nullptr);
    // A folder containing info.json or its immediate parent.
    QString installFolder(const QString &path, QString *installedId = nullptr);

    QString uninstall(const QString &id);

private:
    QString installFromDisk(const QString &unpacked, const QString &idHint, const QString &repo,
                            QString *installedId);

    ExtensionStore *m_store;
};
