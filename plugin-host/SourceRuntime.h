// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QByteArray>
#include <QObject>
#include <QStringList>
#include <QVariantMap>
#include <memory>

// Evaluate one ES module per source plugin. Each request invokes an export with
// one argument and returns a result frame. The plugin can use the JavaScript
// standard library, web APIs, console and host.
class SourceRuntime final : public QObject
{
    Q_OBJECT
public:
    struct Options {
        QString directory;       // the canonical plugin folder
        QString dataDir;         // the plugin's own data, made before start
        QString language = "en"; // what the listener speaks, en or zh-CN
        QString erasedFile;      // a TypeScript entry already erased, by Core
        QVariantMap settings;    // the listener's settings, by key
        bool granted = false;    // the listener let it start programs
    };

    // What prepare() read of a package.
    struct Package {
        QVariantMap manifest;
        QString id;
        QString playback;        // stream or remote
        QString entry;           // the entry's path in the folder, for stack traces
        QByteArray source;       // the entry as JavaScript
    };

    // Reads plugin.json and the entry, erasing a TypeScript entry. False, with
    // error, for a package that can't run. Nothing of the plugin executes.
    static bool prepare(const Options &options, Package *package, QString *error);

    explicit SourceRuntime(Options options, Package package, QObject *parent = nullptr);
    ~SourceRuntime() override;

    // Makes the engine and runs the module's top level. False when that failed
    // then and there; a top level that awaits finishes through started().
    bool start(QString *error);
    // True once the top level is done, and requests may come in.
    bool loaded() const { return m_loaded; }
    // True while the plugin's code is in a synchronous run, when no other may start.
    bool busy() const;
    QStringList exports() const;

    // request {id, method, args?, timeoutMs?}: answers with a result frame.
    void request(const QVariantMap &frame);
    // Ends a request in flight with a code of the host's; false if there's none.
    bool abort(const QString &id, const QString &code, const QString &message);
    // Core's answers to the host's service requests, and its spawn events.
    void serviceResult(const QVariantMap &frame);
    // configure {settings, language, granted}: each that's there replaces what was.
    void configure(const QVariantMap &frame);
    // Runs what the plugin queued: the web API's wake calls it, and the host
    // after anything it passed in.
    void wake();
    // Core is done with the host: ends a wait the plugin's code is in.
    void poke();

signals:
    // The top level finished, or failed for good: the plugin can't be asked.
    void started(bool ok, const QString &error);
    // Every frame the runtime has for Core.
    void frame(const QVariantMap &message);
    // Something the plugin's code waits on came in.
    void stirred();

private:
    struct Engine;
    std::unique_ptr<Engine> m_engine;
    bool m_loaded = false;
};
