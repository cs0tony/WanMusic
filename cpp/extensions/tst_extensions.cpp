// SPDX-License-Identifier: Apache-2.0
//
// Local folders, archive installs, catalog selection and a file-backed lyric market.

#include "extensions/ExtensionInstaller.h"
#include "extensions/ExtensionMarket.h"
#include "extensions/LyricPluginManager.h"
#include "extensions/ExtensionStore.h"
#include "sources/SourceArchive.h"
#include "sources/SourceError.h"
#include "sources/SourceFile.h"

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QtTest>

#include <zlib.h>

namespace {

const char infoJson[] =
    "{\"apiVersion\":1,\"type\":\"%1\",\"name\":\"%2\",\"author\":\"t\",\"version\":\"%3\","
    "\"description\":\"fixture\",\"entry\":\"%4\"}";

// One entry of a zip the test builds itself: store method only, which the
// reader must take.
struct ZipEntry
{
    QString name;
    QByteArray data;
    quint16 madeBy = 3;
    quint32 attributes = 0100644 << 16;
};

ZipEntry zipped(const QString &name, const QByteArray &data, int mode = 0644)
{
    ZipEntry entry;
    entry.name = name;
    entry.data = data;
    entry.attributes = quint32(0100000 | mode) << 16;
    return entry;
}

void put16(QByteArray &out, quint16 value)
{
    char raw[2];
    qToLittleEndian<quint16>(value, raw);
    out.append(raw, 2);
}

void put32(QByteArray &out, quint32 value)
{
    char raw[4];
    qToLittleEndian<quint32>(value, raw);
    out.append(raw, 4);
}

QByteArray makeZip(const QList<ZipEntry> &entries)
{
    QByteArray out;
    struct Central
    {
        quint32 offset = 0, crc = 0, packed = 0, raw = 0, attributes = 0;
        quint16 madeBy = 0, nameLength = 0;
        QByteArray name;
    };
    QList<Central> centrals;
    for (const auto &entry : entries) {
        const auto name = entry.name.toUtf8();
        Central central;
        central.offset = quint32(out.size());
        central.crc = entry.data.isEmpty()
            ? 0 : quint32(crc32(0L, reinterpret_cast<const Bytef *>(entry.data.constData()),
                  uInt(entry.data.size())));
        central.packed = central.raw = quint32(entry.data.size());
        central.madeBy = entry.madeBy;
        central.nameLength = quint16(name.size());
        central.attributes = entry.attributes;
        central.name = name;
        put32(out, 0x04034b50u);
        put16(out, 20);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0); put16(out, 0);
        put32(out, central.crc);
        put32(out, central.packed);
        put32(out, central.raw);
        put16(out, central.nameLength);
        put16(out, 0);
        out.append(name);
        out.append(entry.data);
        centrals.append(central);
    }
    const auto directoryAt = quint32(out.size());
    for (const auto &central : centrals) {
        put32(out, 0x02014b50u);
        put16(out, quint16(central.madeBy << 8));
        put16(out, 20);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0); put16(out, 0);
        put32(out, central.crc);
        put32(out, central.packed);
        put32(out, central.raw);
        put16(out, central.nameLength);
        put16(out, 0); put16(out, 0); put16(out, 0); put16(out, 0);
        put32(out, central.attributes);
        put32(out, central.offset);
        out.append(central.name);
    }
    const auto directorySize = quint32(out.size()) - directoryAt;
    put32(out, 0x06054b50u);
    put16(out, 0); put16(out, 0);
    put16(out, quint16(centrals.size()));
    put16(out, quint16(centrals.size()));
    put32(out, directorySize);
    put32(out, directoryAt);
    put16(out, 0);
    return out;
}

void writeFile(const QString &path, const QByteArray &body)
{
    QVERIFY(SourceFile::write(path, body, false));
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// One answer from a Done-style call, over a turn of the loop.
QVariantMap settle(const std::function<void(const std::function<void(const QVariantMap &)> &)> &call)
{
    QEventLoop loop;
    QVariantMap out;
    call([&loop, &out](const QVariantMap &result) {
        out = result;
        loop.quit();
    });
    if (out.isEmpty())
        loop.exec();
    return out;
}

} // namespace

class tst_extensions final : public QObject
{
    Q_OBJECT
    QTemporaryDir m_home;
    QString fixtureDir() const
    {
        return QCoreApplication::applicationDirPath() + QStringLiteral("/fixtures-source");
    }
    QString appData() const { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation); }

    // Drops a fixture folder of the repo into the store's directory.
    void dropFixture(const QString &name)
    {
        const QString from = fixtureDir() + QLatin1Char('/') + name;
        const QString to = ExtensionStore::extensionsDir() + QLatin1Char('/') + name;
        if (!QDir(from).exists())
            QFAIL(qPrintable(from));
        SourceError error;
        if (!SourceArchive::copyFolder(from, to, &error))
            QFAIL(qPrintable(error.message));
    }

    ExtensionInstalled one(const QString &id) const
    {
        ExtensionStore store;
        for (const auto &entry : store.installed())
            if (entry.id == id)
                return entry;
        return {};
    }

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void scanTypesAndBroken();
    void rejectUnsupportedInterfaces();
    void lyricsSelectionAndFallback();
    void installFolder();
    void installZipAndBytes();
    void installRefusesBadArchive();
    void lyricPackages();
    void updateKeepsSelection();
    void uninstallRemovesPackage();
    void serverConfigPersists();
    void marketListFromLocalFolder();
    void marketInstallChecksSha256();
    void catalogShapes();
};

void tst_extensions::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QVERIFY(m_home.isValid());
    qputenv("HOME", m_home.path().toUtf8());
    QDir(appData()).removeRecursively();
    // The fixtures are the repo's own; a copy of the folder goes beside the
    // binary so the paths a test links stay honest.
    const QString target = QCoreApplication::applicationDirPath() + QStringLiteral("/fixtures-source");
    QDir(target).removeRecursively();
    const QString source = WAN_EXTENSIONS_FIXTURES_DIR;
    QVERIFY2(QDir(source).exists(), qPrintable(source));
    QVERIFY(QDir().mkpath(target));
    for (const QFileInfo &entry : QDir(source).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        SourceError error;
        QVERIFY2(SourceArchive::copyFolder(entry.absoluteFilePath(),
                                           target + QLatin1Char('/') + entry.fileName(), &error),
                 qPrintable(error.message));
    }
}

void tst_extensions::init()
{
    QDir(appData()).removeRecursively();
}

void tst_extensions::cleanup()
{
    QDir(appData()).removeRecursively();
}

void tst_extensions::scanTypesAndBroken()
{
    dropFixture("pretty-lyrics");
    dropFixture("broken-extension");
    ExtensionStore store;
    const auto installed = store.installed();
    QCOMPARE(installed.size(), 1);
    QCOMPARE(installed.first().id, "pretty-lyrics");
    QCOMPARE(installed.first().repo, "drop");
    const auto info = ExtensionStore::readInfo("pretty-lyrics");
    QVERIFY(info.valid);
    QCOMPARE(info.entry, "pretty.qml");
    QCOMPARE(info.name, QStringLiteral("Pretty 歌词"));
    QVERIFY(!ExtensionStore::readInfo("broken-extension").valid);
}

void tst_extensions::rejectUnsupportedInterfaces()
{
    ExtensionStore store;
    ExtensionInstaller installer(&store);
    LyricPluginManager manager(&store, &installer);
    QSignalSpy changed(&manager, &LyricPluginManager::changed);
    const QString root = ExtensionStore::pluginDir("reject");
    QVERIFY(QDir().mkpath(root));
    writeFile(root + "/plugin.qml", "import QtQuick\nItem {}");
    for (const auto &manifest : {R"({"type":"function"})", R"({"type":"unknown"})", "{}",
                                 R"({"type":"lyrics","runtime":"js"})"}) {
        writeFile(root + "/info.json", manifest);
        QVERIFY(!installer.installFolder(root).isEmpty());
        QVERIFY(!manager.selectLyrics("reject"));
        QVERIFY(store.installed().isEmpty());
        QCOMPARE(manager.catalog().value("lyrics").toList().size(), 2);
    }
    QCOMPARE(changed.count(), 0);
    writeFile(root + "/info.json", R"({"type":"lyrics"})");
    QVERIFY(manager.selectLyrics("reject"));
    QCOMPARE(changed.count(), 1);
    QCOMPARE(ExtensionStore().lyricsId(), "reject");
    // Replacing a drop-in with a different kind must never load its QML.
    writeFile(root + "/info.json", R"({"type":"function"})");
    QCOMPARE(ExtensionStore().lyricsId(), ExtensionStore::defaultLyricsId());
    QCOMPARE(manager.catalog().value("lyrics").toList().size(), 2);
}

void tst_extensions::lyricsSelectionAndFallback()
{
    dropFixture(QStringLiteral("pretty-lyrics"));
    ExtensionStore store;
    QCOMPARE(store.lyricsId(), ExtensionStore::defaultLyricsId());
    QVERIFY(store.selectLyrics(QStringLiteral("pretty-lyrics")));
    QCOMPARE(store.lyricsId(), QStringLiteral("pretty-lyrics"));
    QCOMPARE(ExtensionStore().lyricsId(), QStringLiteral("pretty-lyrics"));
    QVERIFY(!store.selectLyrics(QStringLiteral("nope")));
    QVERIFY(store.selectLyrics(QStringLiteral("builtin.3d(Beta)")));
    QCOMPARE(ExtensionStore().lyricsId(), QStringLiteral("builtin.3d(Beta)"));
    QVERIFY(store.selectLyrics(ExtensionStore::defaultLyricsId()));
    QCOMPARE(ExtensionStore().lyricsId(), ExtensionStore::defaultLyricsId());
}

void tst_extensions::installFolder()
{
    ExtensionStore store;
    ExtensionInstaller installer(&store);
    const QString from = fixtureDir() + QStringLiteral("/pretty-lyrics");
    const QString error = installer.installFolder(from);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    const auto entry = one(QStringLiteral("pretty-lyrics"));
    QCOMPARE(entry.version, QLatin1String("2.0.0"));
    QCOMPARE(entry.repo, QLatin1String("local"));
    QVERIFY(store.isInstalled(QStringLiteral("pretty-lyrics")));
    QVERIFY(QFileInfo::exists(ExtensionStore::pluginDir(QStringLiteral("pretty-lyrics"))
                              + QStringLiteral("/pretty.qml")));
}

void tst_extensions::installZipAndBytes()
{
    ExtensionStore store;
    ExtensionInstaller installer(&store);

    // Accept info.json inside a single wrapper folder.
    const QByteArray info = QByteArray(infoJson)
        .replace("%1", "lyrics").replace("%2", "Zipped")
        .replace("%3", "1.2.3").replace("%4", "main.qml");
    const QByteArray archive = makeZip({zipped(QStringLiteral("zipped-ext/info.json"), info),
                                        zipped(QStringLiteral("zipped-ext/main.qml"),
                                               "import QtQuick\nItem { property int revision: 1 }\n")});
    const QString zipPath = QDir::temp().filePath(QStringLiteral("wan-ext-test-%1.zip")
                                                      .arg(QCoreApplication::applicationPid()));
    writeFile(zipPath, archive);
    QVERIFY(installer.installZip(zipPath).isEmpty());
    QFile::remove(zipPath);

    auto entry = one(QStringLiteral("zipped-ext"));
    QCOMPARE(entry.version, QLatin1String("1.2.3"));
    QCOMPARE(entry.repo, QLatin1String("local"));

    // The bytes, as the market delivers them, with the market's own repo note.
    const QByteArray again = makeZip({zipped(QStringLiteral("byte-ext/info.json"), info),
                                      zipped(QStringLiteral("byte-ext/main.qml"),
                                             "import QtQuick\nItem { property int revision: 2 }\n")});
    QVERIFY(installer.installArchive(again, QStringLiteral("byte-ext"),
                                     QStringLiteral("market")).isEmpty());
    entry = one(QStringLiteral("byte-ext"));
    QCOMPARE(entry.repo, QLatin1String("market"));
}

void tst_extensions::lyricPackages()
{
    ExtensionStore store;
    ExtensionInstaller installer(&store);
    LyricPluginManager manager(&store, &installer);
    const QString id = "wanmusic.test.ink";
    const QByteArray manifest = R"({"id":"wanmusic.test.ink","name":"Ink","type":"lyrics",
        "version":"1.0.0","apiVersion":1,"publisher":"Test","runtime":"declarative",
        "entry":"style.json","capabilities":["lyrics.style"],"permissions":["lyrics.style"],"allowedHosts":[]})";
    const QByteArray style = R"({"color":"#9dcffa","fontSize":34,"alignment":"center",
        "lineSpacing":18,"bold":true,"showCover":true,"spectrum":false})";
    const QByteArray contents = QJsonDocument(QJsonObject{
        {"manifest.json", SourceFile::sha256(manifest)}, {"style.json", SourceFile::sha256(style)}
    }).toJson();
    const auto retired = makeZip({zipped("manifest.json", manifest), zipped("style.json", style),
                                  zipped("contents.json", contents)});
    QTemporaryDir temp;
    const QString path = temp.filePath("test.wmpkg");
    writeFile(path, retired);
    QString installed;
    QVERIFY(!installer.installZip(path, &installed).isEmpty());
    QVERIFY(installed.isEmpty());
    QVERIFY(!installer.installArchive(retired, id, "market").isEmpty());
    QVERIFY(store.installed().isEmpty());
    QCOMPARE(manager.catalog().value("lyrics").toList().size(), 2);
    QVERIFY(!store.selectLyrics(id));

    const QByteArray info = R"({"type":"lyrics","name":"Ink","entry":"Main.qml"})";
    const auto entry = zipped("Main.qml", "import QtQuick\nItem {}");
    const auto qml = makeZip({zipped("info.json", info), entry});
    const auto error = installer.installArchive(qml, id, "market", &installed);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(installed, id);
    QCOMPARE(store.lyricsId(), ExtensionStore::defaultLyricsId());
    QVERIFY(manager.selectLyrics(id));
    QCOMPARE(ExtensionStore().lyricsId(), id);
    const auto selected = manager.catalog().value("lyrics").toList().last().toMap();
    QCOMPARE(selected.value("runtime").toString(), "qml");
    QVERIFY(!selected.contains("style"));
    QVERIFY(selected.value("source").toString().contains("/Main.qml?"));

    // Never reinterpret a rejected package as executable QML or displace a working renderer.
    QVERIFY(!installer.installArchive(makeZip({zipped("manifest.json", manifest),
                 zipped("info.json", info), entry}), id).isEmpty());
    QVERIFY(!installer.installArchive(makeZip({zipped("info.json", R"({"type":"lyrics","entry":"style.json"})"),
                 zipped("style.json", style)}), id).isEmpty());
    QVERIFY(!installer.installArchive(makeZip({zipped("info.json",
                 R"({"type":"lyrics","runtime":"declarative","entry":"Main.qml"})"), entry}), id).isEmpty());
    QVERIFY(!installer.installArchive(makeZip({zipped("info.json", R"({"type":"lyrics","entry":"a.js"})"),
                                              zipped("a.js", "0")}), id).isEmpty());
    QVERIFY(!installer.installArchive(makeZip({zipped("info.json", R"({"type":"function","entry":"a.js"})"),
                                              zipped("a.js", "0")}), id, "market").isEmpty());
    QCOMPARE(store.installed().size(), 1);
    QCOMPARE(ExtensionStore::readInfo(id).entry, "Main.qml");
    QCOMPARE(store.lyricsId(), id);
    QVERIFY(manager.selectLyrics(ExtensionStore::defaultLyricsId()));
    QCOMPARE(ExtensionStore().lyricsId(), ExtensionStore::defaultLyricsId());
    QVERIFY(store.selectLyrics(id));
    QVERIFY(installer.uninstall(id).isEmpty());
    QCOMPARE(ExtensionStore().lyricsId(), ExtensionStore::defaultLyricsId());
}

void tst_extensions::installRefusesBadArchive()
{
    ExtensionStore store;
    ExtensionInstaller installer(&store);
    // Not a zip at all.
    QVERIFY(!installer.installArchive(QByteArrayLiteral("this is no zip")).isEmpty());
    // A zip with no info.json in it.
    const QByteArray archive = makeZip({zipped(QStringLiteral("loose.txt"), QByteArray("x"))});
    QVERIFY(!installer.installArchive(archive, QStringLiteral("loose")).isEmpty());
    // An info.json of the wrong apiVersion.
    const QByteArray bad = makeZip({zipped(QStringLiteral("bad-ext/info.json"),
                                           QByteArrayLiteral("{\"apiVersion\":7}"))});
    QVERIFY(!installer.installArchive(bad, QStringLiteral("bad-ext")).isEmpty());
    // A source package belongs to the sources track, not here.
    const QByteArray source = makeZip({zipped(QStringLiteral("src-ext/info.json"),
        QByteArrayLiteral("{\"apiVersion\":1,\"type\":\"source\",\"entry\":\"main.js\"}")),
        zipped(QStringLiteral("src-ext/main.js"), QByteArrayLiteral("export function x(){}\n"))});
    QVERIFY(!installer.installArchive(source, QStringLiteral("src-ext")).isEmpty());
    QVERIFY(store.installed().isEmpty());
}

void tst_extensions::updateKeepsSelection()
{
    ExtensionStore store;
    ExtensionInstaller installer(&store);
    QVERIFY(installer.installFolder(fixtureDir() + "/pretty-lyrics").isEmpty());
    QVERIFY(store.selectLyrics("pretty-lyrics"));
    const auto update = makeZip({
        zipped("info.json", R"({"type":"lyrics","name":"Pretty","version":"3.0.0"})"),
        zipped("plugin.qml", "import QtQuick\nItem {}")});
    QVERIFY(installer.installArchive(update, "pretty-lyrics").isEmpty());
    QCOMPARE(ExtensionStore().lyricsId(), "pretty-lyrics");
    QCOMPARE(one("pretty-lyrics").version, "3.0.0");
    QCOMPARE(readFile(ExtensionStore::pluginDir("pretty-lyrics") + "/plugin.qml"),
             QByteArray("import QtQuick\nItem {}"));
    QVERIFY(!QFileInfo::exists(ExtensionStore::pluginDir("pretty-lyrics") + "/pretty.qml"));
}

void tst_extensions::uninstallRemovesPackage()
{
    dropFixture("pretty-lyrics");
    ExtensionStore store;
    ExtensionInstaller installer(&store);
    QVERIFY(store.selectLyrics("pretty-lyrics"));
    QVERIFY(!installer.uninstall("../pretty-lyrics").isEmpty());
    QVERIFY(installer.uninstall("pretty-lyrics").isEmpty());
    QVERIFY(!QFileInfo::exists(ExtensionStore::pluginDir("pretty-lyrics")));
    QCOMPARE(store.lyricsId(), ExtensionStore::defaultLyricsId());
    // A broken install goes out all the same: the folders are the truth.
    dropFixture(QStringLiteral("broken-extension"));
    QVERIFY(installer.uninstall(QStringLiteral("broken-extension")).isEmpty());
    QVERIFY(!QFileInfo::exists(ExtensionStore::pluginDir(QStringLiteral("broken-extension"))));
}

void tst_extensions::serverConfigPersists()
{
    {
        ExtensionStore store;
        QCOMPARE(store.server(), ExtensionStore::defaultServer());
        store.setServer(QStringLiteral("http://example.invalid/market/"));
        QCOMPARE(store.server(), QStringLiteral("http://example.invalid/market/"));
    }
    ExtensionStore store;
    QCOMPARE(store.server(), QStringLiteral("http://example.invalid/market/"));
    // Back to the default: nothing noted, so nothing to keep.
    store.setServer(ExtensionStore::defaultServer());
    QCOMPARE(store.server(), ExtensionStore::defaultServer());
}

void tst_extensions::marketListFromLocalFolder()
{
    // A market kept in a folder: index at market/index.json, packages beside
    // it. The client resolves against the index, as it does against a server.
    QTemporaryDir server;
    QVERIFY(server.isValid());
    const QString root = server.path();
    QVERIFY(QDir().mkpath(root + QStringLiteral("/market")));
    QVERIFY(QDir().mkpath(root + QStringLiteral("/market/packages")));

    const QByteArray info = QByteArray(infoJson)
        .replace("%1", "lyrics").replace("%2", "Marketed")
        .replace("%3", "9.9.9").replace("%4", "main.qml");
    const QByteArray package = makeZip({zipped(QStringLiteral("marked-ext/info.json"), info),
                                        zipped(QStringLiteral("marked-ext/main.qml"),
                                               "import QtQuick\nItem { property int revision: 3 }\n")});
    writeFile(root + QStringLiteral("/market/packages/marked.zip"), package);
    const QString sha = QString::fromLatin1(
        QCryptographicHash::hash(package, QCryptographicHash::Sha256).toHex());
    const QByteArray index = QStringLiteral(
        R"({"version":1,"plugins":[)"
        R"({"id":"marked-ext","name":"Marketed","type":"lyrics","author":"m",)"
        R"("version":"9.9.9","description":"d","updated":"2026-01-01",)"
        R"("preview":"preview/m.png","download":"packages/marked.zip",)"
        R"("sha256":"%1","size":%2},)"
        R"({"id":"lyric-one","name":"Lyric","type":"lyrics","version":"1.0.0",)"
        R"("download":"packages/lyric.zip"},)"
        R"({"id":"retired","type":"function","entry":"plugin.qml"},)"
        R"({"id":"incomplete"},)"
        R"({"id":"wrong-entry","type":"lyrics","entry":"main.js"},)"
        R"({"id":"a-source","name":"Src","type":"source","version":"1.0.0",)"
        R"("download":"packages/src.zip"}]})")
        .arg(sha).arg(package.size()).toUtf8();
    writeFile(root + QStringLiteral("/market/index.json"), index);

    ExtensionStore store;
    ExtensionMarket market;
    market.setServer(root + QStringLiteral("/"));

    const auto result = settle([&](const std::function<void(const QVariantMap &)> &done) {
        market.list(store.installed(), [&](const QString &error, const QVariantList &items) {
            done({{"ok", error.isEmpty()}, {"error", error}, {"items", items}});
        });
    });
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));
    const auto items = result.value(QStringLiteral("items")).toList();
    QCOMPARE(items.size(), 2);
    QCOMPARE(items.first().toMap().value("id").toString(), "marked-ext");
    QCOMPARE(items.last().toMap().value("id").toString(), "lyric-one");
    for (const auto &value : items) {
        const auto item = value.toMap();
        if (item.value(QStringLiteral("id")).toString() != QLatin1String("marked-ext"))
            continue;
        QCOMPARE(item.value(QStringLiteral("type")).toString(), QLatin1String("lyrics"));
        QVERIFY(item.value(QStringLiteral("download")).toString().startsWith(QStringLiteral("file://")));
        QCOMPARE(item.value(QStringLiteral("size")).toLongLong(), qint64(package.size()));
        QVERIFY(!item.value(QStringLiteral("installed")).toBool());
    }
    // An installed extension of the same id shows beside its market entry.
    {
        // The market's id here, at an older version, installed from a zip.
        ExtensionInstaller installer(&store);
        QVERIFY(installer.installArchive(
            makeZip({zipped(QStringLiteral("marked-ext/info.json"),
                            QByteArray(infoJson).replace("%1", "lyrics")
                                .replace("%2", "Marketed")
                                .replace("%3", "0.1.0").replace("%4", "main.qml")),
                     zipped(QStringLiteral("marked-ext/main.qml"),
                            "import QtQuick\nItem { property int revision: 0 }\n")}),
            QStringLiteral("marked-ext")).isEmpty());
    }
    const auto again = settle([&](const std::function<void(const QVariantMap &)> &done) {
        market.list(store.installed(), [&](const QString &error, const QVariantList &items) {
            done({{"ok", error.isEmpty()}, {"items", items}});
        });
    });
    for (const auto &value : again.value(QStringLiteral("items")).toList()) {
        const auto item = value.toMap();
        if (item.value(QStringLiteral("id")).toString() != QLatin1String("marked-ext"))
            continue;
        QVERIFY(item.value(QStringLiteral("installed")).toBool());
        QCOMPARE(item.value(QStringLiteral("localVersion")).toString(), QLatin1String("0.1.0"));
        QVERIFY(item.value(QStringLiteral("updatable")).toBool());   // 0.1.0 against 9.9.9
    }
}

void tst_extensions::marketInstallChecksSha256()
{
    QTemporaryDir server;
    QVERIFY(server.isValid());
    const QString root = server.path();
    QVERIFY(QDir().mkpath(root + QStringLiteral("/market/packages")));
    const QByteArray info = QByteArray(infoJson)
        .replace("%1", "lyrics").replace("%2", "Marketed")
        .replace("%3", "9.9.9").replace("%4", "main.qml");
    const QByteArray package = makeZip({zipped(QStringLiteral("marked-ext/info.json"), info),
                                        zipped(QStringLiteral("marked-ext/main.qml"),
                                               "import QtQuick\nItem { property int revision: 4 }\n")});
    writeFile(root + QStringLiteral("/market/packages/marked.zip"), package);
    const QString sha = QString::fromLatin1(
        QCryptographicHash::hash(package, QCryptographicHash::Sha256).toHex());
    const QByteArray goodIndex = QStringLiteral(
        R"({"version":1,"plugins":[{"id":"marked-ext","name":"Marketed","type":"lyrics",)"
        R"("version":"9.9.9","download":"packages/marked.zip","sha256":"%1"}]})").arg(sha).toUtf8();
    writeFile(root + QStringLiteral("/market/index.json"), goodIndex);

    ExtensionStore store;
    ExtensionInstaller installer(&store);
    LyricPluginManager manager(&store, &installer);
    manager.setServer(root + QStringLiteral("/"));
    int progressEvents = 0;
    connect(&manager, &LyricPluginManager::progress,
            [&progressEvents](const QVariantMap &) { ++progressEvents; });

    // The good index installs what came, noting the market as its origin.
    auto result = settle([&](const std::function<void(const QVariantMap &)> &done) {
        manager.marketInstall(QStringLiteral("marked-ext"), done);
    });
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));
    QCOMPARE(one(QStringLiteral("marked-ext")).repo, QLatin1String("market"));
    QCOMPARE(one(QStringLiteral("marked-ext")).version, QLatin1String("9.9.9"));

    // A wrong hash in the index refuses the package (a newer version, so the
    // install isn't waved through as already done).
    writeFile(root + QStringLiteral("/market/index.json"), QStringLiteral(
        R"({"version":1,"plugins":[{"id":"marked-ext","name":"Marketed","type":"lyrics",)"
        R"("version":"9.9.10","download":"packages/marked.zip","sha256":"%1"}]})")
        .arg(QString(64, QLatin1Char('0'))).toUtf8());
    result = settle([&](const std::function<void(const QVariantMap &)> &done) {
        manager.marketInstall(QStringLiteral("marked-ext"), done);
    });
    QVERIFY(!result.value(QStringLiteral("ok")).toBool());
    QVERIFY(result.value(QStringLiteral("error")).toString().contains(QStringLiteral("校验失败")));

    // Something the index doesn't name isn't installed.
    writeFile(root + QStringLiteral("/market/index.json"), goodIndex);
    result = settle([&](const std::function<void(const QVariantMap &)> &done) {
        manager.marketInstall(QStringLiteral("nope"), done);
    });
    QVERIFY(!result.value(QStringLiteral("ok")).toBool());
    QVERIFY(result.value(QStringLiteral("error")).toString().contains(QStringLiteral("不在列表里")));

    // The server the manager carries answers for the list RPC too.
    result = settle([&](const std::function<void(const QVariantMap &)> &done) {
        manager.marketList(done);
    });
    QVERIFY(result.value(QStringLiteral("ok")).toBool());
    QCOMPARE(result.value(QStringLiteral("server")).toString(),
             root + QStringLiteral("/"));
    QCOMPARE(result.value(QStringLiteral("defaultServer")).toString(),
             ExtensionStore::defaultServer());
}

void tst_extensions::catalogShapes()
{
    dropFixture(QStringLiteral("pretty-lyrics"));
    ExtensionStore store;
    ExtensionInstaller installer(&store);
    QVERIFY(store.selectLyrics(QStringLiteral("pretty-lyrics")));

    LyricPluginManager manager(&store, &installer);
    // No host runs from here: catalog() only sorts what's installed.
    const auto catalog = manager.catalog();
    QVERIFY(!catalog.contains("functions"));
    QVERIFY(!catalog.contains("activeFunctions"));
    const auto lyrics = catalog.value(QStringLiteral("lyrics")).toList();
    QCOMPARE(lyrics.size(), 3);
    const auto threeD = lyrics[1].toMap();
    QCOMPARE(threeD.value("id").toString(), QStringLiteral("builtin.3d(Beta)"));
    QCOMPARE(threeD.value("name").toString(), QStringLiteral("3D(Beta)"));
    QVERIFY(threeD.value("builtin").toBool());
    QCOMPARE(threeD.value("source").toString(), QStringLiteral("qrc:/WanMusic/lyricsui/Lyrics3D.qml"));
    const auto builtin = lyrics.first().toMap();
    QCOMPARE(builtin.value(QStringLiteral("id")).toString(), ExtensionStore::defaultLyricsId());
    QCOMPARE(builtin.value("name").toString(), QStringLiteral("默认"));
    QCOMPARE(builtin.value("source").toString(), QStringLiteral("qrc:/WanMusic/layout/MainLyric.qml"));
    QVERIFY(builtin.value(QStringLiteral("builtin")).toBool());
    QVERIFY(!builtin.value(QStringLiteral("enabled")).toBool());
    const auto pretty = lyrics.last().toMap();
    QCOMPARE(pretty.value(QStringLiteral("runtime")).toString(), QLatin1String("qml"));
    QVERIFY(pretty.value(QStringLiteral("enabled")).toBool());   // it is the selected one
    QCOMPARE(catalog.value(QStringLiteral("lyricsId")).toString(), QLatin1String("pretty-lyrics"));
    QVERIFY(pretty.value("installed").toBool());
    QVERIFY(!pretty.value("path").toString().isEmpty());
    QVERIFY(!pretty.contains("running"));
    QVERIFY(!pretty.contains("dataDir"));
}

QTEST_MAIN(tst_extensions)
#include "tst_extensions.moc"
