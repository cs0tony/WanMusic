// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "ExtensionInstaller.h"
#include "ExtensionMarket.h"
#include "ExtensionStore.h"

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>

// The daemon manages installations and the market. Only the UI loads lyric QML.
class LyricPluginManager final : public QObject
{
    Q_OBJECT
public:
    using Done = std::function<void(const QVariantMap &result)>;

    LyricPluginManager(ExtensionStore *store, ExtensionInstaller *installer,
                       QObject *parent = nullptr);
    ExtensionStore *store() const { return m_store; }

    QString revision() const;
    QVariantMap catalog() const;
    bool selectLyrics(const QString &id);

    // Installing from this machine (a zip or a folder), taking out.
    void install(const QString &input, Done done);
    void uninstall(const QString &id, Done done);

    // The market. list answers {ok, items:[...], server, defaultServer};
    // marketInstall streams progress events and installs what came.
    void marketList(Done done);
    void marketInstall(const QString &id, Done done);
    QString server() const;
    void setServer(const QString &url);

signals:
    // The catalog changed; the UI re-pulls it.
    void changed();
    // {id?, handle?, stage, done, total} of a market download.
    void progress(const QVariantMap &payload);

private:
    QVariantMap entryVariant(const ExtensionInstalled &entry) const;

    ExtensionStore *m_store;
    ExtensionInstaller *m_installer;
    ExtensionMarket *m_market;
};
