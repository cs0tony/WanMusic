// SPDX-License-Identifier: Apache-2.0
#include "api/SourceCatalog.h"
#include "cpp/MediaIdentity.h"
#include "cpp/sources/SourceStream.h"
#include <QDataStream>
#include <QTcpServer>
#include <QTcpSocket>

// RIG_SOURCE=cache100, WANMUSIC_ST26_DRIVER=cache100:@OUT. No external access.
static void checkCache100(const QString &dir)
{
    const auto check = [](const QString &name, bool pass) {
        qInfo().noquote() << "[cache100] CHECK" << name << "=" << (pass ? "ok" : "FAIL");
        return pass;
    };
    const auto wait = [](const auto &condition) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && timer.elapsed() < 4000) {
            QEventLoop loop;
            QTimer::singleShot(20, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return condition();
    };
    QTemporaryDir temp(dir + "/cache100-XXXXXX");
    auto *catalog = SourceCatalog::instance();
    const QString source = SourceFixture::id;
    if (!check("fixture", temp.isValid() && wait([&] { return catalog->sourceName(source) == "CACHE100"; })))
        return;
    const auto calls = [&] {
        auto count = std::make_shared<int>(-1);
        catalog->request(source, "browse", {{"page", "calls"}}, 3000, [count](const auto &r) {
            *count = r.value.toMap().value("calls", -1).toInt();
        });
        wait([&] { return *count >= 0; });
        return *count;
    };

    // 12 seconds of 8 kHz mono silence.
    constexpr int bytes = 12 * 8000 * 2;
    QByteArray wav("RIFF");
    QDataStream out(&wav, QIODevice::Append);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint32(bytes + 36);
    out.writeRawData("WAVEfmt ", 8);
    out << quint32(16) << quint16(1) << quint16(1) << quint32(8000)
        << quint32(16000) << quint16(2) << quint16(16);
    out.writeRawData("data", 4);
    out << quint32(bytes);
    wav.append(bytes, '\0');
    int requests = 0;
    bool resume = false, withHeaders = false, pause = false;
    QTcpServer server;
    if (!check("loopback", server.listen(QHostAddress::LocalHost)))
        return;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *client = server.nextPendingConnection();
        QObject::connect(client, &QTcpSocket::readyRead, client, [&, client] {
            if (!client->peek(16384).contains("\r\n\r\n"))
                return;
            const auto request = client->readAll().toLower();
            ++requests;
            withHeaders |= request.contains("x-test: private");
            const bool probe = request.contains("range: bytes=0-65535");
            const bool tail = request.contains("range: bytes=4096-");
            resume |= tail;
            const int start = tail ? 4096 : 0;
            const QByteArray chunk = probe ? wav.left(65536) : wav.mid(start);
            QByteArray header = "HTTP/1.1 200 OK\r\n";
            if (tail || probe)
                header = "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes "
                    + QByteArray::number(start) + "-" + QByteArray::number(start + chunk.size() - 1)
                    + "/" + QByteArray::number(wav.size()) + "\r\n";
            client->write(header + "Content-Length: " + QByteArray::number(chunk.size())
                          + "\r\nConnection: close\r\n\r\n");
            if (pause && !probe) {
                client->write(chunk.left(4096));
                return;
            }
            client->write(chunk);
            client->disconnectFromHost();
        });
    });

    StreamCacheManager cache;
    cache.setCacheDir(temp.path());
    const int handle = MediaIdentity::handle(source);
    const auto track = QStringLiteral("cache100:%1:%2:").arg(server.serverPort()).arg(wav.size()) + "%1/测试";
    auto *cfg = Config::instance();
    cfg->set_streamCacheDir(temp.path());
    cfg->set_streamCacheEnabled(true);
    cfg->set_soundQuality(2);
    auto *pb = Playback::create(nullptr, nullptr);
    pb->playItem("CACHE100", track, "Fixture", handle);
    if (!check("plugin-stream", wait([&] { return withHeaders && pb->isLoaded(); }) && calls() == 1))
        return;
    cfg->set_streamCacheEnabled(false);
    pb->playIndex(0);
    if (!check("disabled-keeps-files", wait([&] { return !pb->inplay(); }) && calls() == 2))
        return;
    const auto hit = cache.findSong(handle, track, 1);
    if (!check("actual-quality", hit.quality == 1 && hit.type == "wav" && hit.size == wav.size()
        && hit.gain == -3 && hit.peak == .8 && hit.path.endsWith(".wav")
        && cache.findSong(handle, track, 2).path.isEmpty()))
        return;
    const auto index = hit.path.chopped(4) + ".json";
    QFile meta(index);
    const QByteArray json = meta.open(QIODevice::ReadOnly) ? meta.readAll() : QByteArray();
    meta.close();
    check("no-private-fields", json.contains("high") && !json.contains("secret")
          && !json.contains("private") && !json.contains("127.0.0.1"));
    check("identity", cache.findSong(handle, QString(track).replace("%1", "%2"), 1).path.isEmpty()
          && cache.findSong(MediaIdentity::handle("cache100-other"), track, 0).path.isEmpty());
    const int before = requests;
    cfg->set_streamCacheEnabled(true);
    cfg->set_soundQuality(0);
    pb->playIndex(0);
    check("offline-better", wait([&] { return pb->inplay() && pb->isLoaded(); })
          && calls() == 2 && requests == before);
    cfg->set_soundQuality(2);
    pb->playIndex(0);
    check("lower-not-lossless", wait([&] { return !pb->inplay(); }) && calls() == 3);
    // 即使走磁盘命中，当前音源停用后也必须释放流和播放器。
    cfg->set_soundQuality(0);
    pb->playIndex(0);
    if (!check("replay-before-disable", wait([&] { return pb->inplay() && pb->isLoaded(); })
               && calls() == 3))
        return;
    catalog->setEnabled(source, false);
    check("active-source-disabled", wait([&] {
        const auto info = catalog->sourceInfo(source);
        return !info.isEmpty() && !info.value("enabled").toBool() && !pb->inplay() && !pb->isLoaded();
    }));
    QFile audio(hit.path);
    check("truncated", audio.resize(12) && cache.findSong(handle, track, 0).path.isEmpty());
    cache.clearCache();

    SourceStream::Descriptor stream;
    stream.url = QStringLiteral("http://127.0.0.1:%1/signed").arg(server.serverPort());
    stream.type = "mp3";
    stream.bitRate = 320000;
    check("implicit-lossy", SourceStream::actualQuality(stream, 2) == 1);
    stream.type = "wav";
    auto song = CachedSong::fromStream(stream, 2);
    const auto key = SourceStream::cacheKey(handle, track, song.quality);
    const auto obtain = [&] { return cache.obtain(QUrl(stream.url), {}, key, &song); };
    pause = true;
    auto *session = obtain();
    if (!check("partial", session && wait([&] { return session->downloadedBytes() == 4096; })
               && cache.findSong(handle, track, 0).path.isEmpty()))
        return;
    cache.release(session);
    check("partial-on-disk", cache.cacheUsageBytes() == 4096 && cache.findSong(handle, track, 0).path.isEmpty());
    pause = false;
    session = obtain();
    if (!check("resume", session && wait([&] { return session->complete(); })
               && resume && cache.findSong(handle, track, 2).size == wav.size()))
        return;
    cache.setLimitBytes(1);
    check("active-protected", cache.clearCache() == wav.size() && QFileInfo::exists(session->localPath()));
    cache.release(session);
    check("clear-after-finalize", cache.cacheUsageBytes() == 0);
    session = obtain();
    if (!check("lru-active", session && wait([&] { return session->complete(); })))
        return;
    cache.release(session);
    check("lru-pair", cache.cacheUsageBytes() == 0 && cache.findSong(handle, track, 0).path.isEmpty());
}
