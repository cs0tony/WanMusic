// SPDX-License-Identifier: Apache-2.0
// RIG_SOURCE=dl102. The only audio is the local synthetic test tone.
void runDownloadChecks(ShellWindow *shell, const QString &out)
{
    qInfo() << "[dl102] driver start";
    auto check = [](const QString &name, bool pass) {
        qInfo().noquote() << "[dl102] CHECK" << name << "=" << (pass ? "ok" : "FAIL");
        return pass;
    };
    auto *api = MusicApiService::instance();
    auto *cfg = Config::instance();
    auto *tasks = api->downloader();
    const int handle = MediaIdentity::handle(SourceFixture::id);
    QTcpServer server;
    QFile tone(qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE"));
    const QString root = qEnvironmentVariable("WANMUSIC_DATA_DIR") + "/downloads";
    if (!check("isolated", qEnvironmentVariable("WANMUSIC_TEST_HOME") == "1"
        && !qEnvironmentVariable("WANMUSIC_DATA_DIR").isEmpty()
        && server.listen(QHostAddress::LocalHost) && tone.open(QIODevice::ReadOnly)
        && waitForUi([&] { return SourceCatalog::instance()->sourceName(SourceFixture::id) == "DL102"
                              && api->canDownload(handle); }))) return;
    const QByteArray audio = tone.readAll();
    QByteArray image;
    QBuffer buffer(&image);
    buffer.open(QIODevice::WriteOnly);
    QImage cover(32, 32, QImage::Format_RGB32);
    cover.fill(Qt::blue);
    cover.save(&buffer, "PNG");
    const QString port = QString::number(server.serverPort());
    const QString origin = "http://127.0.0.1:" + port;
    QList<QByteArray> requests;
    int holds = 0;
    bool passHeaders = false, leaked = false;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *client = server.nextPendingConnection();
        QObject::connect(client, &QTcpSocket::readyRead, &server, [&, client] {
            if (!client->peek(8192).contains("\r\n\r\n")) return;
            const auto req = client->readAll().toLower();
            const auto path = req.split(' ').value(1).split('?').first();
            requests.append(path);
            const bool art = path == "/art";
            const bool headers = req.contains("x-fixture: private");
            if (art) leaked |= headers;
            else passHeaders |= headers;
            if (path.startsWith("/hold")) {
                ++holds;
                return;
            }
            const auto data = art ? image : path.startsWith("/invalid") ? QByteArray("<html/>")
                : path == "/mislabeled/lossless" ? QByteArray("OggS") + audio : audio;
            const bool partial = path.startsWith("/short");
            client->write("HTTP/1.1 200 OK\r\nContent-Type: " + QByteArray(art ? "image/png" : "audio/wav")
                + "\r\nContent-Length: " + QByteArray::number(data.size() + int(partial))
                + "\r\nConnection: close\r\n\r\n" + data);
            client->disconnectFromHost();
        });
    });
    cfg->set_downloadFolder(root);
    cfg->set_downloadConcurrency(2);
    cfg->set_soundQuality(0);
    cfg->set_streamCacheDir(root + "/cache");
    auto song = [&](const QString &key) {
        return QVariantMap{{"source",handle}, {"hash",port + ":" + key}, {"title","Title/" + key},
                           {"album","Fixture"}, {"artist","Maker"}, {"duration",60000}, {"cover",origin + "/art"}};
    };
    auto role = [tasks](int n, int r) { return tasks->index(n).data(r); };
    auto status = [&](int n) { return role(n, DownloadManager::StatusRole).toInt(); };
    auto path = [&](int n) { return role(n, DownloadManager::FilePathRole).toString(); };
    auto awaitTask = [&](int n, DownloadTask::Status expected) {
        const bool ok = waitForUi([&] { return tasks->rowCount() > n && status(n) >= DownloadTask::Completed; });
        if (!ok || status(n) != expected)
            qWarning() << "[dl102]" << n << tasks->rowCount() << status(n) << role(n, DownloadManager::ErrorStringRole);
        return ok && status(n) == expected;
    };
    LibraryAggregator library;
    FolderModel folders;
    folders.setFilterType("local");
    library.bindFolders(&folders);
    check("defaults", cfg->downloadQuality() == 2 && cfg->downloadEmbed() && !cfg->downloadAskPath()
          && cfg->downloadAutoImport() && cfg->streamCacheEnabled() && !api->canDownload(-1));
    check("bind-source", !SourceDownloads::available({{"hash","x"}})
          && !SourceDownloads::available({{"source",handle},{"hash","x"},{"unavailable",true}}));
    if (!check("destination", waitForUi([&] { return tasks->effectiveDownloadDir() == root; }))) return;
    SourceDownloads::enqueue(shell, {song("first")});
    if (!check("direct", awaitTask(0, DownloadTask::Completed))) return;
    check("name", path(0) == root + "/Maker - Title_first.wav" && QFileInfo::exists(path(0)));
    check("lossless", requests.contains("/first/lossless") && role(0, DownloadManager::QualityRole) == 2
          && role(0, DownloadManager::TypeRole) == "wav");
    check("headers", passHeaders && !leaked && role(0, DownloadManager::UrlRole).toString().isEmpty());
    check("tags", LocalMedia::readMetadata(path(0)).value("title") == "Title/first");
    check("no-json", QDir(root).entryList({"*.json"}).isEmpty());
    check("import", waitForUi([&] { return library.allModel()->rowCount() == 1; }));
    const auto selected = song("first");
    SourceDownloads::remember(handle, selected);
    const auto queued = SourceDownloads::enrich({{"source",handle},{"hash",selected.value("hash")}});
    check("queue-info", queued.value("album") == "Fixture" && queued.value("duration").toInt() == 60000);
    const auto callback = std::make_shared<bool>(false);
    LocalDialogs::editMetadata(QUrl::fromLocalFile(path(0)).toString(), 1,
        [callback](const QString &, int) { *callback = true; });
    auto *dialog = QWDialogHost::instance()->top();
    if (dialog) {
        for (auto *field : dialog->findChildren<QWLineEdit *>())
            if (field->text() == "Title/first") field->setText("Edited");
        for (auto *button : dialog->findChildren<QWButton *>())
            if (button->text() == "保存") {
                button->click();
                break;
            }
    }
    check("edit-tags", waitForUi([&] { return *callback; })
          && LocalMedia::readMetadata(path(0)).value("title") == "Edited");
    library.rescanAll();
    check("edit-import", waitForUi([&] { return library.allModel()->trackAt(0).title == "Edited"; }));
    cfg->set_downloadEmbed(false);
    cfg->set_downloadAutoImport(false);
    cfg->set_downloadQuality(-1);
    if (!check("save-as", api->downloadSongTo(song("second"), handle, root + "/picked", "Renamed.flac")
        && awaitTask(1, DownloadTask::Completed) && path(1) == root + "/picked/Renamed.wav")) return;
    check("follow", requests.contains("/second/standard") && role(1, DownloadManager::QualityRole) == 0);
    check("sidecars", QFileInfo::exists(root + "/picked/Renamed.lrc")
          && QFileInfo::exists(root + "/picked/Renamed.jpg") && !QFileInfo::exists(root + "/picked/Renamed.json"));
    cfg->set_downloadQuality(2);
    cfg->set_downloadCover(false);
    cfg->set_downloadLyrics(false);
    cfg->set_downloadMetadata(false);
    api->downloadSong(song("fallback"), handle);
    check("fallback", awaitTask(2, DownloadTask::Completed) && requests.contains("/fallback/high")
        && role(2, DownloadManager::QualityRole) == 1 && !role(2, DownloadManager::WarningRole).toString().isEmpty());
    cfg->set_downloadAllowFallback(false);
    api->downloadSong(song("lower"), handle);
    check("strict", awaitTask(3, DownloadTask::Error) && !requests.contains("/lower/lossless"));
    cfg->set_downloadAllowFallback(true);
    tasks->retryTask(role(3, DownloadManager::IdRole).toInt());
    int transitions = 0;
    QObject::connect(tasks, &QAbstractItemModel::dataChanged, &server, [&](const QModelIndex &first) {
        if (first.row() == 3) ++transitions;
    });
    check("retry-snapshot", waitForUi([&] { return transitions >= 2 && !tasks->hasActiveTasks(); })
          && status(3) == DownloadTask::Error && !requests.contains("/lower/lossless"));
    api->downloadSongTo(song("third"), handle, root + "/picked", "Renamed");
    check("rename", awaitTask(4, DownloadTask::Completed) && path(4).endsWith("Renamed (1).wav"));
    QFile file(path(4));
    check("unmodified", file.open(QIODevice::ReadOnly) && file.readAll() == audio);
    cfg->set_downloadConflict(1);
    api->downloadSongTo(song("fourth"), handle, root + "/picked", "Renamed");
    check("skip", awaitTask(5, DownloadTask::Error) && QFileInfo::exists(path(1)));
    SourceDownloads::enqueue(shell, {song("short"),song("invalid")});
    check("partial", awaitTask(6, DownloadTask::Error) && !QFileInfo::exists(root + "/Maker - Title_short.wav"));
    check("invalid", awaitTask(7, DownloadTask::Error) && !QFileInfo::exists(root + "/Maker - Title_invalid.wav"));
    SourceDownloads::enqueue(shell, {song("holdone"),song("holdtwo"),song("holdthree")});
    if (!check("limit", waitForUi([&] { return tasks->rowCount() == 11 && holds == 2; })
        && status(10) == DownloadTask::Queued)) return;
    tasks->removeTask(role(8, DownloadManager::IdRole).toInt());
    check("next", waitForUi([&] { return tasks->rowCount() == 10 && holds == 3; }));
    for (int i : {9,8}) tasks->removeTask(role(i, DownloadManager::IdRole).toInt());
    check("cancel", waitForUi([&] {
        return tasks->rowCount() == 8 && !tasks->hasActiveTasks()
            && QDir(root).entryList({".wanmusic-*"}, QDir::Files | QDir::Hidden).isEmpty();
    }));
    check("opt-out", library.allModel()->rowCount() == 1);
    StreamCacheManager cache;
    cache.setCacheDir(cfg->streamCacheDir());
    SourceStream::Descriptor desc;
    desc.url = origin + "/warm";
    desc.type = "wav";
    desc.size = audio.size();
    const auto prime = [&](const QString &key, int level) {
        auto item = CachedSong::fromStream(desc, level);
        const auto id = port + ":" + key;
        auto *session = cache.obtain(QUrl(desc.url), {}, SourceStream::cacheKey(handle, id, level), &item);
        if (!session) return false;
        const bool complete = waitForUi([&] { return session->complete(); });
        cache.release(session);
        return complete && cache.findExactSong(handle, id, level).size == audio.size();
    };
    if (!check("warm", prime("cached", 2))) return;
    const auto count = requests.size();
    api->downloadSong(song("cached"), handle);
    check("cache-only", awaitTask(8, DownloadTask::Completed) && requests.size() == count
          && cache.findSong(handle, port + ":cached", 2).size == audio.size());
    auto *page = makeDownloadsPage(shell);
    page->setGeometry(0, 0, 800, 560);
    page->show();
    page->raise();
    auto *tabs = page->findChild<QTabBar *>("downloadTabs");
    auto *view = page->findChild<QListView *>("downloadFiles");
    check("downloaded", view && waitForUi([&] { return view->model()->rowCount() == 5; }));
    if (view) {
        bool edited = false;
        for (int i = 0; i < view->model()->rowCount(); ++i)
            edited |= view->model()->index(i, 0).data(DownloadedMusicModel::TitleRole) == "Edited";
        check("edited-index", edited);
    }
    if (tabs) tabs->setCurrentIndex(1);
    check("tasks-view", tabs && page->grab().save(out + "/tasks.png"));
    delete page;

    // Playback may reuse better audio. Downloads must probe exactly one tier at a time.
    cfg->set_downloadQuality(0);
    if (!check("seed-high", prime("standard", 2))) return;
    check("playback-unchanged", cache.findSong(handle, port + ":standard", 0).quality == 2
        && cache.findExactSong(handle, port + ":standard", 0).path.isEmpty());
    auto verify = [&](const QString &key, int level, QList<QByteArray> expected) {
        requests.clear();
        const int row = tasks->rowCount();
        api->downloadSong(song(key), handle);
        return awaitTask(row, DownloadTask::Completed)
            && role(row, DownloadManager::QualityRole).toInt() == level && requests == expected
            && (level >= cfg->downloadQuality() || !role(row, DownloadManager::WarningRole).toString().isEmpty());
    };
    check("standard-no-upgrade", verify("standard", 0, {"/standard/standard"}));
    cfg->set_downloadQuality(2);
    check("lossless-no-shortcut", prime("exact", 0) && verify("exact", 2, {"/exact/lossless"}));
    check("fallback-high-cache", prime("fallbackhigh", 1) && verify("fallbackhigh", 1, {}));
    check("fallback-standard-cache", prime("fallbacklow", 0) && verify("fallbacklow", 0, {}));
    check("lower-offer-intermediate", prime("jump", 1) && verify("jump", 1, {}));
    check("lower-offer-cache", prime("lowoffer", 0) && verify("lowoffer", 0, {}));
    check("verified-fallback", prime("mislabeled", 1)
          && verify("mislabeled", 1, {"/mislabeled/lossless"}));
    check("intermediate-before-standard", prime("mid", 0) && verify("mid", 1, {"/mid/high"}));

    auto *bar = shell->findChild<PlayBarWidget *>();
    auto *pb = Playback::create(nullptr, nullptr);
    pb->applyRemoteState({{"musicSource", handle}, {"musicHash", port + ":bar"},
                          {"musicTitle", "Menu"}, {"musicArtist", "Maker"}});
    if (!check("bar-track", bar && waitForUi([&] { return pb->musicHash() == port + ":bar"; }))) return;
    const auto menu = TrackMenuProbe::open(bar, {}, out + "/more.png");
    const auto right = TrackMenuProbe::open(bar, {}, {}, bar->coverProbe());
    check("same-menu", menu.labels.contains("下载到本地") && menu.labels.contains("另存为…")
          && menu.labels.contains("收藏到收藏夹") && menu.labels == right.labels);
    const int row = tasks->rowCount();
    TrackMenuProbe::open(bar, "下载到本地");
    check("menu-download", awaitTask(row, DownloadTask::Completed) && requests.contains("/bar/lossless"));
    QWButton *comments = nullptr;
    for (auto *btn : bar->findChildren<QWButton *>())
        if (btn->toolTip() == "评论") comments = btn;
    if (comments) comments->click();
    auto *info = QWDialogHost::instance()->top();
    auto *tab = info ? info->findChild<QTabBar *>() : nullptr;
    const bool expanded = info && waitForUi([&] {
        for (auto *label : info->findChildren<QLabel *>())
            if (label->isVisible() && label->text() == "该音源不支持此曲目的评论")
                return info->height() >= 550;
        return false;
    }, 2000);
    const bool grabbed = shell->grab().save(out + "/direct-comments.png");
    qInfo() << "[dl102] comments" << (info ? info->geometry() : QRect()) << shell->geometry()
            << shell->screen()->availableGeometry();
    check("direct-comments", comments && comments->isEnabled() && tab && tab->currentIndex() == 1
          && tab->tabText(1).contains("评论") && expanded && grabbed);
}
