// SPDX-License-Identifier: Apache-2.0
#include "StorageList.h"
#include "SourceDownloads.h"
#include "Config.h"
#include <QApplication>
#include <QFileDialog>

#include "QWPage.h"
#include "QWDialogs.h"
#include "QWElidedLabel.h"
#include "QWIcon.h"
#include "QWWidgets.h"
#include "api/MusicApiService.h"
#include "daemon/ProcessMode.h"
#include "ipc/IpcClient.h"
#include "playback/Playback.h"
#include "webdav/WebDavModel.h"
#include "webdav/WebDavStore.h"

#include <QStackedWidget>
#include <QTimer>
#include <QStandardItemModel>

void Storage::downloadTrack(int source, const QString &path, const QString &title,
                            const QString &artist, const QString &serverId, bool saveAs)
{
    if (path.isEmpty() || source < 0) {
        QWTip::show(path.isEmpty() ? "没有正在播放的歌曲" : "歌曲已在本地");
        return;
    }
    auto *api = MusicApiService::instance();
    if (source > 0) {
        SourceDownloads::enqueue(nullptr, {QVariantMap{{"hash",path},{"title",title},
            {"artist",artist},{"source",source}}}, saveAs);
        return;
    }
    auto *store = WebDavStore::create(nullptr, nullptr);
    QString server = serverId;
    if (server.isEmpty()) {
        for (const auto &entry : store->servers()) {
            const auto id = entry.toMap().value("id").toString();
            if (!store->ownsUrl(id, QUrl(path)))
                continue;
            if (!server.isEmpty()) {
                QWTip::show("匹配多个服务器，请在对应的 WebDAV 目录下载", 1);
                return;
            }
            server = id;
        }
    }
    if (server.isEmpty() || !store->ownsUrl(server, QUrl(path))) {
        QWTip::show("未找到匹配的 WebDAV 服务器", 2);
        return;
    }
    QString picked;
    if (saveAs || Config::instance()->downloadAskPath()) {
        const QDir dir(api->downloader()->effectiveDownloadDir());
        picked = QFileDialog::getSaveFileName(QApplication::activeWindow(), "另存为",
                    dir.filePath(QUrl(path).fileName()), {}, nullptr, QFileDialog::DontConfirmOverwrite);
        if (picked.isEmpty()) return;
    }
    if (!isUiClient()) {
        const auto error = api->downloader()->addWebDav(server, path, title, artist, picked);
        QWTip::show(error.isEmpty() ? "已加入下载队列" : error, error.isEmpty() ? 0 : 2);
        return;
    }
    auto *client = IpcClient::instance();
    const auto id = client->beginCall(QString(IpcMethod::DownloadWebDav),
        {{"serverId", server}, {"url", path}, {"title", title}, {"artist", artist}, {"saveAs", picked}});
    if (!id) {
        QWTip::show("下载服务未连接", 2);
        return;
    }
    auto *request = new QTimer(client);
    request->setSingleShot(true);
    QObject::connect(client, &IpcClient::callFinished, request,
                     [request, id](qint64 reply, bool ok, const QCborMap &, const QString &error) {
        if (reply != id)
            return;
        request->stop();
        request->deleteLater();
        QWTip::show(ok ? "已加入下载队列" : error, ok ? 0 : 2);
    });
    QObject::connect(request, &QTimer::timeout, request, [request] {
        request->deleteLater();
        QWTip::show("下载服务未应答，请在下载页检查任务", 1);
    });
    request->start(10000);
}

namespace {
using namespace Storage;

QUrl rootUrl(QString text)
{
    text = text.trimmed();
    if (!text.contains("://"))
        text.prepend("https://");
    if (!text.endsWith('/'))
        text += '/';
    return QUrl(text);
}

QString address(const QVariantMap &server)
{
    const QUrl url(server.value("url").toString());
    return url.toDisplayString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment);
}

QString serverTitle(const QVariantMap &server)
{
    const QString name = server.value("name").toString();
    if (!name.isEmpty() && name != server.value("url").toString() && !name.contains("://"))
        return name;
    return QUrl(address(server)).host();
}

Row audioRow(const QModelIndex &index)
{
    if (index.data(WebDavModel::IsDirRole).toBool())
        return {index.data(WebDavModel::NameRole).toString(), "文件夹", "folder", {}, {Open}};
    const qint64 size = index.data(WebDavModel::SizeRole).toLongLong();
    QString artist = index.data(WebDavModel::ArtistRole).toString();
    if (artist.isEmpty() && size > 0)
        artist = QStringLiteral("%1 MB").arg(size / 1048576., 0, 'f', 1);
    return {index.data(WebDavModel::TitleRole).toString(), artist, "music",
            {Enqueue, Download, More}, {Play, Next, Enqueue, Download, SaveAs},
            index.data(WebDavModel::LocalCoverRole).toString(),
            index.data(WebDavModel::UrlRole).toUrl().toString()};
}

class WebDavPage final : public QWidget
{
public:
    explicit WebDavPage(QWidget *parent) : QWidget(parent)
    {
        setObjectName("webDavPage");
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *bar = new QHBoxLayout;
        bar->setContentsMargins(QWPage::kHeader);
        bar->setSpacing(8);
        QWPage::setTitleStyle(title);
        title->setElideMode(Qt::ElideMiddle);
        bar->addWidget(title, 1);
        auto *add = button(bar, "davAdd", "plus", "新建服务器");
        auto *back = button(bar, "davBack", "chevron-left", "返回");
        auto *up = button(bar, "davUp", "folder", "上一级");
        auto *refresh = button(bar, "davReload", "refresh-cw", "刷新");
        layout->addLayout(bar);

        auto *serversView = new List(this, &servers, [](const QModelIndex &index) {
            const auto server = index.data(Qt::UserRole).toMap();
            return Row{serverTitle(server), address(server), "server",
                       {Test, Edit, DeleteServer}, {Open, Test, Edit, DeleteServer}};
        }, [this](const QModelIndex &index, Action action) {
            serverAction(index.data(Qt::UserRole).toMap(), action);
        });
        serversView->setObjectName("davServers");
        serversView->setEmpty("server", "还没有 WebDAV 服务器", "点击右上角「新建服务器」接入网盘音乐目录");
        files = new List(this, &browser, audioRow, [this](const QModelIndex &index, Action action) {
            fileAction(index, action);
        });
        files->setObjectName("davFiles");
        stack->addWidget(serversView);
        stack->addWidget(files);
        layout->addWidget(stack, 1);

        connect(add, &QAbstractButton::clicked, this, [this] { openForm({}); });
        connect(back, &QAbstractButton::clicked, this, [this] { stack->setCurrentIndex(0); });
        connect(up, &QAbstractButton::clicked, &browser, &WebDavModel::goUp);
        connect(refresh, &QAbstractButton::clicked, &browser, &WebDavModel::refresh);
        connect(store, &WebDavStore::serversChanged, this, &WebDavPage::reload);
        connect(store, &WebDavStore::testFinished, this, [](const QString &, bool ok, const QString &text) {
            QWTip::show(text, ok ? 0 : 2);
        });
        auto update = [this, add, back, up, refresh] {
            const bool browsing = stack->currentWidget() == files;
            add->setVisible(!browsing);
            for (auto *chip : {back, up, refresh})
                chip->setVisible(browsing);
            if (!browsing) {
                title->setText("WebDAV");
                return;
            }
            const QUrl dir(browser.dirUrl());
            up->setEnabled(browser.canGoUp());
            refresh->setEnabled(!browser.busy());
            const QString path = dir.path().mid(serverRoot.size());
            title->setText(serverName + (path.isEmpty() ? QString() : " / " + path.chopped(1))
                           + (browser.busy() ? "  ·  正在读取…" : QString()));
            // 请求进行中 WebDavModel 保留上次结果，切换服务器时不要露出旧账号的行。
            files->setVisible(!browser.busy());
            if (browser.busy())
                return;
            if (!browser.error().isEmpty())
                files->setEmpty("circle-alert", "无法读取目录", browser.error().toHtmlEscaped());
            else {
                files->setEmpty("folder", "该目录下没有音频", {});
                if (store->ownsUrl(browser.serverId(), dir))
                    store->rememberDir(browser.serverId(), browser.dirUrl());
            }
        };
        connect(stack, &QStackedWidget::currentChanged, this, update);
        connect(&browser, &WebDavModel::stateChanged, this, update);
        connect(&browser, &WebDavModel::busyChanged, this, update);
        reload();
        update();
    }

private:
    void reload()
    {
        stack->setCurrentIndex(0);
        servers.clear();
        for (const auto &item : store->servers()) {
            auto *row = new QStandardItem;
            row->setData(item, Qt::UserRole);
            row->setText(serverTitle(item.toMap()));
            servers.appendRow(row);
        }
    }

    void serverAction(const QVariantMap &server, Action action)
    {
        const QString id = server.value("id").toString();
        if (action == Edit) {
            openForm(server);
        } else if (action == DeleteServer) {
            QWDialog::confirm("删除服务器", "仅移除该服务器的连接配置，网盘文件会保留。",
                [id] { WebDavStore::instance()->removeServer(id); }, "删除", true);
        } else if (action == Test) {
            QWTip::show("正在测试连接…");
            store->testServer(id);
        } else if (action == Open) {
            const QString root = server.value("url").toString();
            if (!store->ownsUrl(id, QUrl(root))) {
                QWTip::show("请编辑并检查服务器地址", 2);
                return;
            }
            serverName = serverTitle(server);
            serverRoot = QUrl(root).path();
            const QString last = store->lastDir(id);
            browser.openServer(id, store->authHeader(id), root,
                               store->ownsUrl(id, QUrl(last)) ? last : QString());
            stack->setCurrentWidget(files);
        }
    }

    void fileAction(const QModelIndex &index, Action action)
    {
        if (browser.busy())
            return;
        const Row row = audioRow(index);
        if (action == Open) {
            browser.enter(index.row());
            return;
        }
        if (!store->ownsUrl(browser.serverId(), QUrl(row.path)))
            return;
        const QString artist = index.data(WebDavModel::ArtistRole).toString();
        if (action == Download || action == SaveAs) {
            downloadTrack(0, row.path, row.title, artist, browser.serverId(), action == SaveAs);
            return;
        }
        const auto entry = browser.at(index.row());
        store->rememberSidecars(row.path, entry.value("lyricsUrl").toString(),
                                entry.value("coverUrl").toString());
        play(action, row, artist, Playback::create(nullptr, nullptr)->kSourceWebDav());
    }

    void openForm(const QVariantMap &server)
    {
        const auto id = server.value("id").toString();
        auto *dialog = new QWDialog(this);
        dialog->setTitle(id.isEmpty() ? "新建服务器" : "编辑服务器");
        dialog->setButtons("保存", "取消");
        auto field = [dialog](const QString &label, const QString &value, const QString &key) {
            auto *caption = new QLabel(label, dialog);
            auto *input = new QWLineEdit(dialog);
            caption->setBuddy(input);
            input->setObjectName(key);
            input->setAccessibleName(label);
            input->setText(value);
            dialog->contentLayout()->addWidget(caption);
            dialog->contentLayout()->addWidget(input);
            return input;
        };
        auto *name = field("名称（可留空）", server.value("name").toString(), "davName");
        auto *url = field("服务器地址", address(server), "davAddress");
        url->setPlaceholderText("https://dav.example.com/music/");
        auto *user = field("账号", store->userOf(id), "davUser");
        auto *password = field(id.isEmpty() ? "密码" : "密码（留空表示不改）", {}, "davPassword");
        password->setEchoMode(QLineEdit::Password);
        password->setClearButtonEnabled(false);
        auto *eye = password->addAction(QIcon(), QLineEdit::TrailingPosition);
        auto toggle = [eye, password] {
            const bool hidden = password->echoMode() == QLineEdit::Password;
            eye->setIcon(QWIcon::glyphIcon(hidden ? "eye" : "eye-off",
                                          QWTheme::instance()->color(QWTheme::Role::Ink2), 18));
            eye->setToolTip(hidden ? "显示密码" : "隐藏密码");
        };
        toggle();
        connect(eye, &QAction::triggered, dialog, [password, toggle] {
            password->setEchoMode(password->echoMode() == QLineEdit::Password
                                      ? QLineEdit::Normal : QLineEdit::Password);
            toggle();
        });
        connect(QWTheme::instance(), &QWTheme::changed, dialog, toggle);

        auto *hint = new QWElidedLabel(dialog);
        hint->setObjectName("pageHint");
        dialog->contentLayout()->addWidget(hint);
        auto validate = [=, this] {
            const auto root = rootUrl(url->text());
            QString error;
            if (!WebDavClient::isSafeUrl(root))
                error = "请填写 HTTP(S) 目录地址，账号和密码请分开填写";
            else if (user->text().isEmpty() && !password->text().isEmpty())
                error = "请填写账号";
            else if (!id.isEmpty() && !store->userOf(id).isEmpty() && password->text().isEmpty()
                     && (QUrl(address(server)).adjusted(QUrl::RemovePath) != root.adjusted(QUrl::RemovePath)
                         || user->text() != store->userOf(id)))
                error = "更换服务器或账号后，请重新输入密码";
            for (const auto &item : store->servers()) {
                const auto other = item.toMap();
                if (other.value("id") != id && QUrl(other.value("url").toString()) == root)
                    error = "该地址已存在，请编辑原服务器";
            }
            dialog->setConfirmEnabled(error.isEmpty());
            if (error.isEmpty() && root.scheme() == "http")
                error = "HTTP 连接未加密，建议使用 HTTPS";
            hint->setText(error);
        };
        for (auto *input : {url, user, password})
            connect(input, &QLineEdit::textChanged, dialog, validate);
        connect(store, &WebDavStore::serversChanged, dialog, validate);
        validate();
        connect(dialog, &QWDialog::accepted, this, [=, this] {
            const QString root = rootUrl(url->text()).toString();
            if (id.isEmpty())
                store->addServer(name->text(), root, user->text(), password->text());
            else
                store->updateServer(id, name->text(), root, user->text(), password->text());
            password->clear();
        });
        dialog->openInWindow();
        url->setFocus();
    }

    WebDavStore *store = WebDavStore::create(nullptr, nullptr);
    QStandardItemModel servers;
    WebDavModel browser;
    QWElidedLabel *title = new QWElidedLabel(this);
    QStackedWidget *stack = new QStackedWidget(this);
    List *files;
    QString serverName, serverRoot;
};
}

QWidget *makeWebDavPage(QWidget *parent)
{
    return new WebDavPage(parent);
}
