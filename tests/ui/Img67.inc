// SPDX-License-Identifier: Apache-2.0
// WANMUSIC_RW16_DRIVER=img67:DIR. Only synthetic metadata and loopback HTTP.
#include "api/MygoConvert.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/pages/PageKit.h"
#include "widgets/pages/AccountPage.h"
#include "widgets/pages/StorageList.h"
#include "widgets/local/TrackViews.h"
#include <QTcpServer>
#include <QTcpSocket>

namespace {
void runImg67(QWidget *shell, const QString &dir)
{
    const auto check = [](const QString &label, bool ok) {
        qInfo().noquote() << "CHECK img67-" + label << "=" << (ok ? "ok" : "FAIL");
    };
    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto until = [&](auto ready) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < 3000)
            wait(3);
        return ready();
    };
    QHash<QString, int> hits;
    bool hold = true;
    QList<std::function<void()>> replies;
    QTcpServer server;
    if (!qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") || !server.listen(QHostAddress::LocalHost)) {
        check("isolated", false);
        return;
    }
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto *socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                if (!socket->peek(4096).contains("\r\n\r\n"))
                    return;
                const QString route = QString::fromLatin1(socket->readAll().split(' ').value(1));
                ++hits[route];
                QByteArray body("broken");
                if (route != "/404" && route != "/bad") {
                    QImage img(128, 128, QImage::Format_RGB32);
                    img.fill(QColor::fromHsv(route.mid(1).toInt() % 360, 196, 228));
                    img.setPixel(0, 0, qRgb(0, route.mid(1).toInt() >> 8, route.mid(1).toInt() & 255));
                    QBuffer out(&body);
                    out.open(QIODevice::WriteOnly);
                    img.save(&out, "PNG");
                }
                const QByteArray code = route == "/404" ? "404 Not Found" : "200 OK";
                const auto send = [socket = QPointer(socket), code, body] {
                    if (!socket)
                        return;
                    socket->write("HTTP/1.1 " + code + "\r\nConnection: close\r\nContent-Length: "
                                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                };
                if (hold)
                    replies.append(send);
                else
                    send();
            });
        }
    });
    const QString base = QString("http://127.0.0.1:%1/").arg(server.serverPort());
    auto *loader = CoverLoader::instance();
    QWidget host(shell);
    host.setGeometry(12, 64, 746, 492);
    host.setAutoFillBackground(true);
    host.show();
    host.raise();
    {
        OnlineListModel model;
        for (const auto *id : {"404", "bad", "ok", "ok", "clipped"})
            model.append(QVariantMap{{"title", "歌曲 123"}, {"cover", base + id}});
        QScrollArea outer(&host);
        outer.setFrameShape(QFrame::NoFrame);
        outer.resize(730, 216);
        auto *view = new SongListView;
        view->setStackedLayout(true);
        view->resize(680, 5 * 54);
        view->setModel(&model);
        outer.setWidget(view);
        outer.show();
        auto *vp = view->viewport();
        vp->repaint();
        auto done = std::make_shared<int>(0);
        for (int side : {38, 38, 44})
            loader->fetch(base + "ok", {CoverSize::Row, side}, view,
                          [done](const QPixmap &pm) { *done += !pm.isNull(); });
        struct Paints : QObject {
            QRegion rows;
            bool eventFilter(QObject *, QEvent *event) override {
                if (event->type() == QEvent::Paint)
                    rows += static_cast<QPaintEvent *>(event)->region();
                return false;
            }
        } paints;
        // Keep responses pending until the initial show/layout paint has drained.
        check("requests", until([&] { return hits["/bad"] && hits["/404"] && hits["/ok"]; }));
        wait(60);
        vp->installEventFilter(&paints);
        hold = false;
        for (const auto &send : std::as_const(replies))
            send();
        check("first-load", until([&]{ return *done == 3 && hits["/bad"] && hits["/404"]; }));
        wait(120);
        qInfo() << "[img67] updated" << paints.rows;
        check("repaint", paints.rows.contains(QPoint(50, 135)) && paints.rows.contains(QPoint(50, 189))
              && !paints.rows.contains(QPoint(50, 27)) && !paints.rows.contains(QPoint(50, 81)));
        check("merged", hits["/ok"] == 1 && !hits["/clipped"] &&
              loader->cached(base + "ok", {CoverSize::Row, 44}, view).height()
                  == qMin(128, qCeil(44 * view->devicePixelRatioF())));
        const auto snapshot = hits;
        wait(750);
        check("idle", hits == snapshot && hits["/404"] == 1 && hits["/bad"] == 1);
        for (int i = 0; i < 30; ++i)
            vp->repaint();
        wait(150);
        qInfo() << "[img67] idle/30 repaints" << hits;
        check("cooldown", hits == snapshot);
        if (qEnvironmentVariableIntValue("WANMUSIC_IMG67_EXPIRY")) {
            wait(31000);
            const auto beforeRetry = hits;
            vp->repaint();
            check("expired-on-demand", beforeRetry == snapshot
                && until([&] { return hits["/404"] == 2 && hits["/bad"] == 2; }));
        }
        outer.verticalScrollBar()->setValue(54);
        check("reveal", until([&] { return !loader->cached(base + "clipped", {CoverSize::Row, 38}, view).isNull(); }));
        model.clear();
        QLabel hidden(&host);
        loader->forPaint(base + "hidden", {CoverSize::Row, 38}, &hidden);
        wait(50);
        check("hidden", !hits.value("/hidden"));
    }
    {
        const QString file = dir + "/图 67.png";
        QImage portrait(256, 512, QImage::Format_RGB32);
        portrait.fill(QColor(12, 192, 123));
        check("local-png", portrait.save(file));
        const QString missing = dir + "/missing.png";
        auto failures = std::make_shared<int>(0);
        const auto failed = [failures](const QPixmap &pm) { *failures += pm.isNull(); };
        loader->fetch(missing, {CoverSize::Row, 44}, &host, failed);
        check("missing", until([&] { return *failures == 1; }));
        loader->fetch(missing, {CoverSize::Row, 44}, &host, failed);
        check("missing-cooldown", *failures == 2);
        LocalLibraryModel library;
        TrackRow row;
        row.title = "远山 2026";
        row.artist = "青林 56";
        row.album = "七月 37";
        row.duration = 192;
        TrackRow other = row;
        other.cover = file;
        library.setRows({row, other});
        TrackTableView table(&host);
        table.setModel(&library);
        table.resize(730, 112);
        table.show();
        GroupListModel groups("album");
        groups.setGroups({{row.title, row.artist, {}, 27}, {row.title, row.artist, file, 27}});
        CardGridView grid(&host);
        grid.setGeometry(0, 122, 690, 250);
        grid.setModel(&groups);
        grid.setItemDelegate(makeGroupCardDelegate(false));
        grid.show();
        wait(100);
        const auto cell = [&](QListView &view, int n) { return view.visualRect(view.model()->index(n, 0)); };
        const int side = cell(grid, 0).width() - 8;
        const CoverSize card{CoverSize::Card, side, true};
        const int tablePx = qMin(256, qCeil(44 * table.devicePixelRatioF()));
        const int cardPx = qMin(256, 16 * qCeil(side * grid.devicePixelRatioF() / 16));
        check("local-size", until([&] {
            return loader->cached(file, {CoverSize::Row, 44}, &table).size() == QSize(tablePx, tablePx)
                && loader->cached(file, card, &grid).size() == QSize(cardPx, cardPx);
        }));
        qInfo() << "[img67] DPR" << grid.devicePixelRatioF() << "card px" << loader->cached(file, card, &grid).size();
        check("local-shot", host.grab().save(dir + "/local.png"));
        const auto equalText = [&](QListView &view, QRect area) {
            const auto a = view.viewport()->grab(cell(view, 0)).toImage();
            const auto b = view.viewport()->grab(cell(view, 1)).toImage();
            area = QRect(area.topLeft() * a.devicePixelRatio(), area.size() * a.devicePixelRatio());
            if (a.isNull() || b.isNull() || a == b || !a.rect().contains(area) || a.copy(area) != b.copy(area))
                return false;
            int ink = 0;
            for (int y = area.top(); y <= area.bottom(); ++y)
                for (int x = area.left(); x <= area.right(); ++x)
                    ink += a.pixel(x, y) != a.pixel(area.topLeft());
            return ink > 50;
        };
        check("row-text", equalText(table, {60, 0, 100, 55}) && equalText(table, {648, 0, 64, 55}));
        check("card-text", equalText(grid, {6, side + 10, side - 4, 34}));
    }
    {
        // Reuse the production account delegate without signing in.
        AccountPage account;
        OnlineListModel model;
        model.append(QVariantMap{{"title", "歌单 13"}, {"cover", base + "account"}});
        model.append(QVariantMap{{"title", "歌单 13"}, {"cover", base + "bad"}});
        QListView lists(&host);
        for (auto *list : account.findChildren<QWListView *>())
            if (list->inherits("SimpleRowList"))
                lists.setItemDelegate(list->itemDelegate());
        lists.setModel(&model);
        lists.resize(720, 136);
        lists.show();
        Storage::List storage(&host, &model, [&](const QModelIndex &index) {
            Storage::Row item;
            item.title = "云盘";
            item.icon = "music";
            item.cover = index.row() ? base + "bad" : base + "storage";
            return item;
        }, {});
        storage.setGeometry(0, 144, 720, 132);
        storage.show();
        check("account-storage", until([&] { return !loader->cached(base + "account", {CoverSize::Row, 48}, &lists).isNull()
            && !loader->cached(base + "storage", {CoverSize::Row, 44}, &storage).isNull(); }));
        wait(80);
        const auto n = hits["/bad"];
        for (int i = 0; i < 10; ++i) {
            lists.viewport()->repaint();
            storage.viewport()->repaint();
        }
        wait(80);
        check("other-cooldown", hits["/bad"] == n);
        auto *removed = new CoverCard(&host);
        removed->show();
        removed->setData(base + "removed", "测试", "");
        removed->repaint();
        const CoverSize removedSize{CoverSize::Card, removed->contentWidth(), true};
        delete removed;
        check("destroyed", until([&] { return !loader->cached(base + "removed", removedSize, &host).isNull(); }));
    }

    {
        // 尺寸模板只决定下载版本。跨档调整网格宽度复用响应，固定 URL 不追加参数。
        CoverCard card(&host);
        const auto album = MygoConvert::album({{"imageUrl", base + "grid-%7Bsize%7D"}});
        const QString url = album.value("cover").toString();
        card.setData(url, "测试", "");
        card.show();
        const auto ready = [&] {
            return !loader->cached(url, {CoverSize::Card, card.contentWidth(), true}, &card).isNull();
        };
        check("grid-template", until(ready) && hits["/grid-400"] == 1);
        card.setCardSize(183, 0);
        check("grid-resize-preview", !loader->forPaint(
            url, {CoverSize::Card, card.contentWidth(), true}, &card).isNull());
        check("grid-resize", until(ready) && hits["/grid-400"] == 1);
        const auto track = MygoConvert::song({{"album", QVariantMap{{"imageUrl", base + "song-{size}"}}}});
        QWCoverBox player(&host);
        player.setFixedSize(40, 40);
        player.setCoverSource(track.value("cover").toString(), CoverSize::Player);
        check("player-template", until([&] { return !player.coverPixmap().isNull(); })
              && hits["/song-120"] == 1 && !player.isLoading());
        const auto ppm = QStringLiteral("data:image/x-portable-pixmap,P3%0A1%201%0A255%0A")
            + QStringLiteral("%20").repeated(200);
        const QString red = ppm + "255%200%200%0A", blue = ppm + "0%200%20255%0A";
        player.setCoverSource(red, CoverSize::Player);
        player.setCoverSource(blue, CoverSize::Player);
        check("inline-key", until([&] {
            auto first = loader->cached(red, {CoverSize::Player, 40}, &player).toImage();
            auto second = player.coverPixmap().toImage();
            return !first.isNull() && !second.isNull() &&
                first.pixelColor(0, 0) == Qt::red && second.pixelColor(0, 0) == Qt::blue;
        }));
        // 缩小棋盘格应得到灰色。上下两条红边验证纵向照片取中心方形。
        const int px = qCeil(44 * card.devicePixelRatioF());
        QImage pattern(2 * px, 4 * px, QImage::Format_RGB32);
        pattern.fill(Qt::red);
        for (int y = px; y < 3 * px; ++y)
            for (int x = 0; x < 2 * px; ++x)
                pattern.setPixel(x, y, (x + y) % 2 ? qRgb(255, 255, 255) : qRgb(0, 0, 0));
        const QString file = dir + "/pattern.png";
        check("pattern-png", pattern.save(file));
        const CoverSize row{CoverSize::Row, 44};
        loader->fetch(file, row, &card, [](const QPixmap &) {});
        check("downsample", until([&] {
            auto image = loader->cached(file, row, &card).toImage();
            if (image.size() != QSize(px, px))
                return false;
            for (int y : {0, px / 2, px - 1}) {
                const auto color = image.pixelColor(px / 2, y);
                if (qAbs(color.red() - 128) > 1 || color.red() != color.green())
                    return false;
            }
            return true;
        }));
    }

    constexpr int perPage = 8, count = 480;
    const auto id = [](int i) { return QString::number(1000 + i); };
    OnlineListModel rows;
    for (int i = 0; i < count; ++i)
        rows.append(QVariantMap{{"title", "歌曲 " + id(i)}, {"cover", base + id(i)}});
    SongListView songs(&host);
    songs.setModel(&rows);
    songs.resize(728, 60 * perPage);
    songs.show();
    const auto total = [&] {
        int n = 0;
        for (int i = 0; i < count; ++i)
            n += hits.value("/" + id(i));
        return n;
    };
    QList<qint64> times;
    qsizetype peak = 0;
    for (bool back : {false, true}) {
        for (int i = 0; i < count; i += perPage) {
            const int start = back ? count - perPage - i : i;
            QElapsedTimer frame;
            frame.start();
            songs.verticalScrollBar()->setValue(60 * start);
            songs.viewport()->repaint();
            times.append(frame.nsecsElapsed() / 1000);
            if (!until([&] {
                for (int r = start; r < start + perPage; ++r)
                    if (loader->cached(base + id(r), {CoverSize::Row, 44}, &songs).isNull())
                        return false;
                return true;
            })) {
                qInfo() << "[img67] stopped" << start << songs.viewport()->rect() << total();
                check("scroll", false);
                return;
            }
            peak = qMax(peak, loader->cacheBytes());
        }
        qInfo() << "[img67] back" << back << "bytes" << loader->cacheBytes()
                << "requests" << total() << "peak" << peak;
        const int px = qMin(128, qCeil(44 * songs.devicePixelRatioF()));
        const int bytes = px * px * 4;
        const int resident = qMin(count, int(loader->cacheLimit() / bytes));
        check(back ? "reverse" : "forward", total() == (back ? 2 * count - resident : count)
            && loader->cacheBytes() >= resident * bytes && peak <= loader->cacheLimit());
    }
    std::sort(times.begin(), times.end());
    qInfo() << "[img67] scroll+repaint us n/p50/p95/max" << times.size()
            << times[times.size()/2] << times[times.size()*95/100] << times.last();
}
}
