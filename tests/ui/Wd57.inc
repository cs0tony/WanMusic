// SPDX-License-Identifier: Apache-2.0
// Run only in an isolated test home with hf30.js. All media comes from the local test tone.
void runWd57Checks(ShellWindow *shell, const QString &out)
{
    qInfo() << "[wd57] driver start";
    auto check = [](const char *name, bool pass) {
        qInfo().noquote() << "[wd57] CHECK" << name << "=" << (pass ? "ok" : "FAIL");
        return pass;
    };
    auto *store = WebDavStore::instance();
    auto *api = MusicApiService::instance();
    auto *tasks = api->downloader();
    auto *pb = Playback::create(nullptr, nullptr);
    QFile tone(qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE"));
    const auto home = qEnvironmentVariable("WANMUSIC_DATA_DIR");
    QTcpServer server;
    if (!check("isolated", qEnvironmentVariable("WANMUSIC_TEST_HOME") == "1"
               && !home.isEmpty() && store && store->servers().isEmpty() && tasks->taskCount() == 0
               && tone.open(QIODevice::ReadOnly) && server.listen(QHostAddress::LocalHost)))
        return;
    const QString origin = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
    const QString root = origin + "/dav/";
    const auto bytes = tone.readAll();
    api->setDownloadPath(home);
    pb->setMuted(true);

    int lists = 0, gets = 0;
    bool failNext = false, hold = false, deny = false, malformed = false;
    auto respond = [](QTcpSocket *socket, QByteArray status, QByteArray body, QByteArray type) {
        socket->write("HTTP/1.1 " + status + "\r\nContent-Type: " + type
                      + "\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size())
                      + "\r\n\r\n" + body);
        socket->disconnectFromHost();
    };
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, &server, [&, socket] {
            if (!socket->peek(8192).contains("\r\n\r\n"))
                return;
            const auto req = socket->readAll();
            if (!req.toLower().contains("authorization: " + WebDavClient::basicAuth("demo", "demo")
                                                               .toLatin1().toLower()))
                return respond(socket, "403 Forbidden", {}, "text/plain");
            if (req.startsWith("PROPFIND ")) {
                ++lists;
                if (malformed)
                    return respond(socket, "200 OK", "<html/>", "text/html");
                if (deny)
                    return respond(socket, "403 Forbidden", {}, "text/plain");
                auto entry = [](const QByteArray &url, bool folder = false) {
                    return "<D:response><D:href>" + url + "</D:href>"
                        + (folder ? "<D:collection/>" : "") + "</D:response>";
                };
                QByteArray rows;
                if (req.startsWith("PROPFIND /dav/ ")) {
                    rows = entry("/dav/", true) + entry("/dav/Samples/", true)
                         + entry("/outside/a.wav") + entry("http://127.0.0.1:1/dav/a.wav");
                } else {
                    rows = entry("/dav/Samples/Test%20-%20Studio.wav")
                         + entry("/dav/Samples/Test%20-%20Studio.lrc")
                         + entry("/dav/Samples/Tone.wav") + entry("/dav/Samples/hidden.pdf");
                }
                return respond(socket, "207 Multi-Status",
                    "<D:multistatus xmlns:D=\"DAV:\">" + rows + "</D:multistatus>", "application/xml");
            }
            if (req.startsWith("GET /dav/Samples/") && req.contains(".wav ")) {
                ++gets;
                if (hold)
                    return;
                if (failNext) {
                    failNext = false;
                    return respond(socket, "503 Error", {}, "text/plain");
                }
                return respond(socket, "200 OK", bytes, "audio/wav");
            }
            respond(socket, "200 OK", {}, "text/plain");
        });
    });

    QWNavList *nav = nullptr;
    for (auto *list : shell->findChildren<QWNavList *>())
        if (list->count() == 4 && list->item(1)->text() == "WebDAV")
            nav = list;
    auto *servers = shell->findChild<QWListView *>("davServers");
    auto *files = shell->findChild<QWListView *>("davFiles");
    auto *songs = shell->findChild<QWListView *>("downloadFiles");
    auto *queue = shell->findChild<QWListView *>("downloadQueue");
    auto *tabs = shell->findChild<QWTabBar *>("downloadTabs");
    auto *browser = files ? qobject_cast<WebDavModel *>(files->model()) : nullptr;
    auto *downloads = songs ? qobject_cast<DownloadedMusicModel *>(songs->model()) : nullptr;
    if (!check("wired", nav && servers && browser && downloads && tabs && queue && queue->model() == tasks))
        return;
    auto click = [](QWListView *view, int row = 0, int slot = 0) {
        const auto rect = view->visualRect(view->model()->index(row, 0));
        sendMouseClick(view->viewport(), QPoint(slot ? rect.right() - 13 - slot * 36 : 72,
                                                rect.center().y()));
    };
    auto button = [shell](const QString &key) { return shell->findChild<QWChipButton *>(key); };
    auto action = [](const QString &text) -> QWButton * {
        if (auto *dialog = QWDialogHost::instance()->top())
            for (auto *b : dialog->findChildren<QWButton *>())
                if (b->text() == text)
                    return b;
        return nullptr;
    };
    auto shot = [&](const QString &key) {
        QApplication::processEvents();
        return shell->grab().save(out + "/" + key + ".png");
    };
    nav->setCurrentRow(1);
    if (!check("route-webdav", waitForUi([&] { return servers->isVisible()
            && tasks->effectiveDownloadDir() == home; })))
        return;
    check("webdav-heading-size", button("davAdd") && button("davAdd")->height() == 26
          && button("davReload") && button("davReload")->height() == 26);
    button("davAdd")->click();
    auto *dialog = QWDialogHost::instance()->top();
    if (!check("inline-form", dialog && dialog->window() == shell && action("取消") && action("保存")))
        return;
    auto *url = dialog->findChild<QWLineEdit *>("davAddress");
    auto *password = dialog->findChild<QWLineEdit *>("davPassword");
    url->setText("https://demo:demo@example.invalid/dav");
    check("blocked-userinfo", !action("保存")->isEnabled());
    url->setText(root);
    dialog->findChild<QWLineEdit *>("davUser")->setText("demo");
    password->setText("demo");
    check("masked", password->echoMode() == QLineEdit::Password && shot("form"));
    action("保存")->click();
    if (!check("add", waitForUi([&] { return servers->model()->rowCount() == 1; })))
        return;
    const auto serverData = store->servers().first().toMap();
    const QString id = serverData.value("id").toString();
    check("redaction", !id.isEmpty() && !serverData.contains("password"));
    click(servers, 0, 2);
    dialog = QWDialogHost::instance()->top();
    if (!check("edit", dialog && dialog->findChild<QWLineEdit *>("davPassword")->text().isEmpty()))
        return;
    dialog->findChild<QWLineEdit *>("davName")->setText("本地测试服务器");
    action("保存")->click();
    check("retain-secret", store->authHeader(id) == WebDavClient::basicAuth("demo", "demo")
                           && store->servers().first().toMap().value("name") == "本地测试服务器");
    click(servers, 0, 3);
    check("test-connection", waitForUi([&] { return lists > 0; }));
    click(servers);
    auto rootReady = [&] { return files->isVisible() && !browser->busy() && browser->rowCount() == 1
                                     && !browser->canGoUp(); };
    if (!check("propfind-filter-origin", waitForUi(rootReady)))
        return;
    const auto invalid = IpcClient::instance()->call(IpcMethod::DownloadWebDav,
        {{"serverId", id}, {"url", origin + "/outside/file.wav"}});
    check("daemon-check", !invalid.ok && tasks->rowCount() == 0);
    click(files);
    auto childReady = [&] { return !browser->busy() && browser->canGoUp() && browser->rowCount() == 2; };
    if (!check("directory", waitForUi(childReady) && browser->at(0).value("title") == "Test"
               && browser->at(0).value("artist") == "Studio" && shot("directory")))
        return;
    button("davUp")->click();
    check("up", waitForUi(rootReady));
    click(files);
    check("cached", waitForUi(childReady));
    button("davBack")->click();
    click(servers);
    check("restore-dir", waitForUi(childReady));
    deny = true;
    button("davReload")->click();
    check("denied-no-stale-rows", waitForUi([&] {
        return !browser->busy() && browser->rowCount() == 0 && !browser->error().isEmpty();
    }));
    deny = false;
    malformed = true;
    button("davReload")->click();
    check("invalid-response", waitForUi([&] {
        return !browser->busy() && browser->error().contains("WebDAV");
    }));
    malformed = false;
    button("davReload")->click();
    if (!check("refresh", waitForUi(childReady)))
        return;
    const auto first = browser->at(0).value("url").toString();
    click(files, 0, 3);
    check("enqueue-sidecar", waitForUi([&] { return pb->count() == 1; })
          && store->sidecarsOf(first).value("lyricsUrl").toString().endsWith(".lrc"));
    failNext = true;
    click(files, 0, 2);
    auto state = [tasks](int row = 0) { return tasks->index(row).data(DownloadManager::StatusRole).toInt(); };
    if (!check("server-failure", waitForUi([&] { return state() == DownloadTask::Error; })))
        return;
    nav->setCurrentRow(2);
    tabs->setCurrentIndex(1);
    if (!check("route-downloads", waitForUi([&] { return queue->isVisible(); })))
        return;
    click(queue, 0, 2);
    if (!check("retry-and-auto-scan", waitForUi([&] {
        return tasks->completedCount() == 1 && downloads->rowCount() == 1;
    })))
        return;
    const auto saved = tasks->index(0).data(DownloadManager::FilePathRole).toString();
    QFile audio(saved);
    check("bytes-meta", saved.startsWith(home + "/") && audio.open(QIODevice::ReadOnly)
          && audio.readAll() == bytes && downloads->get(0).value("artist") == "Studio");
    audio.close();
    click(queue, 0, 1);
    check("forget-keeps-file", waitForUi([&] { return tasks->rowCount() == 0; }) && QFileInfo::exists(saved));
    tabs->setCurrentIndex(0);
    check("downloads-heading-size", button("downloadsOpen") && button("downloadsOpen")->height() == 26
          && button("downloadsChoose") && button("downloadsChoose")->height() == 26
          && button("downloadsReload") && button("downloadsReload")->height() == 26);
    check("both-tabs-fit", waitForUi([&] {
        return !tabs->usesScrollButtons() && tabs->rect().contains(tabs->tabRect(0))
            && tabs->rect().contains(tabs->tabRect(1)) && tabs->tabText(1) == "下载任务 0";
    }));
    qInfo() << "[wd57] tabs" << tabs->rect() << tabs->tabRect(0) << tabs->tabRect(1);
    click(songs);
    check("local-play", waitForUi([&] { return pb->musicHash() == saved && pb->musicSource() == -1 && pb->isLoaded(); })
          && shot("downloaded"));
    click(songs, 0, 1);
    auto *popup = TrackMenuProbe::active();
    if (!check("local-menu", popup && popup->menu()->count() == 4
               && popup->menu()->item(3)->title() == "删除文件"))
        return;
    if (!check("file-confirm", TrackMenuProbe::select(popup, "删除文件")
               && action("取消") && action("删除")))
        return;
    action("取消")->click();
    check("cancel-file-delete", QFileInfo::exists(saved));
    nav->setCurrentRow(1);
    hold = true;
    const int before = gets;
    click(files, 1, 2);
    click(files, 0, 2);
    if (!check("queue", waitForUi([&] { return gets > before && tasks->taskCount() == 2
           && state() == DownloadTask::Downloading && state(1) == DownloadTask::Queued; })))
        return;
    nav->setCurrentRow(2);
    check("auto-tasks", queue->isVisible() && shot("tasks"));
    click(queue, 1, 1);
    check("cancel-queued", waitForUi([&] { return tasks->taskCount() == 1; }));
    click(queue, 0, 1);
    check("cancel-active", waitForUi([&] { return !tasks->taskCount() && !tasks->hasActiveTasks(); })
          && !QFileInfo::exists(home + "/Tone.wav"));
    hold = false;
    const auto custom = IpcClient::instance()->call(IpcMethod::DownloadWebDav,
        {{"serverId",id}, {"url",first}, {"title","Custom"}, {"artist","Studio"},
         {"saveAs",home + "/chosen.mp3"}});
    check("save-as", custom.ok && waitForUi([&] { return tasks->completedCount() == 1; })
          && QFileInfo::exists(home + "/chosen.wav") && !QFileInfo::exists(home + "/chosen.mp3"));
    if (tasks->taskCount()) tasks->removeTask(tasks->index(0).data(DownloadManager::IdRole).toInt());
    nav->setCurrentRow(1);
    const int audioGets = gets;
    click(files);
    check("dav-play", waitForUi([&] {
        return pb->musicHash() == first && pb->musicSource() == 0 && gets > audioGets;
    }));
    button("davBack")->click();
    click(servers, 0, 1);
    if (!check("delete-confirm", action("取消") && action("删除")))
        return;
    action("取消")->click();
    check("cancel-keeps", store->servers().size() == 1);
    click(servers, 0, 1);
    if (auto *remove = action("删除"))
        remove->click();
    check("remove-server", waitForUi([&] { return store->servers().isEmpty(); }));
}
