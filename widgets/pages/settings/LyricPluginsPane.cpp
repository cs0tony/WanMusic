// SPDX-License-Identifier: Apache-2.0
#include "LyricPluginsPane.h"

#include "PluginCard.h"
#include "../../controls/QWDialogs.h"
#include "../../controls/QWOverlayScrollBar.h"
#include "../../controls/QWWidgets.h"
#include "api/ExtensionCatalog.h"

#include <QBoxLayout>
#include <QCursor>
#include <QFileDialog>
#include <QMenu>
#include <QScrollArea>

namespace {
QLabel *detail(QWidget *parent, const QString &text = {})
{
    auto *label = SettingsUi::themedLabel({}, QWTheme::Role::Ink2, "font-size: 12px;", parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setText(text);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}
}

LyricPluginsPane::LyricPluginsPane(QWidget *parent)
    : QWidget(parent)
{
    auto *catalog = ExtensionCatalog::instance();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    auto *bar = new QHBoxLayout;
    m_tabs = new QWTabBar(this);
    m_tabs->addTab_("已安装");
    m_tabs->addTab_("插件市场");
    m_tabs->setAccessibleName("歌词插件列表");
    m_tabs->setFocusPolicy(Qt::StrongFocus);
    bar->addWidget(m_tabs);
    bar->addStretch();
    m_refresh = QWButton::ghost("重新扫描", this);
    m_refresh->setPill();
    m_refresh->setFocusPolicy(Qt::StrongFocus);
    bar->addWidget(m_refresh);
    layout->addLayout(bar);
    m_status = detail(this);
    layout->addWidget(m_status);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(scroll);
    auto *body = new QWidget(scroll);
    m_cards = new QVBoxLayout(body);
    m_cards->setContentsMargins(0, 0, 8, 0);
    m_cards->setSpacing(12);
    m_cards->setAlignment(Qt::AlignTop);
    scroll->setWidget(body);
    layout->addWidget(scroll, 1);

    connect(m_tabs, &QTabBar::currentChanged, this, [this](int tab) {
        m_refresh->setText(tab ? "刷新" : "重新扫描");
        if (tab)
            refresh();
        rebuild();
    });
    connect(m_refresh, &QWButton::clicked, this, &LyricPluginsPane::refresh);
    connect(catalog, &ExtensionCatalog::changed, this,
            [this, catalog, server = catalog->server()]() mutable {
                if (server != catalog->server()) {
                    server = catalog->server();
                    if (isVisible() && m_tabs->currentIndex())
                        refresh();
                }
                rebuild();
            });
    connect(catalog, &ExtensionCatalog::marketChanged, this, &LyricPluginsPane::rebuild);
    connect(catalog, &ExtensionCatalog::marketBusyChanged, this, &LyricPluginsPane::rebuild);
    connect(catalog, &ExtensionCatalog::installStateChanged, this, &LyricPluginsPane::rebuild);
    connect(catalog, &ExtensionCatalog::progress, this,
            [this](const QString &, const QString &, int done, int total) {
                if (total > 0)
                    m_status->setText(QStringLiteral("正在下载歌词插件 %1%").arg(100LL * done / total));
            });
    connect(catalog, &ExtensionCatalog::installFinished, this, [this](bool ok) {
        if (ok) {
            m_tabs->setCurrentIndex(0);
            QWTip::show("歌词插件已安装", 1);
        }
    });
    connect(catalog, &ExtensionCatalog::prompt, this,
            [](const QString &text, int type) { QWTip::show(text, type); });
}

void LyricPluginsPane::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    rebuild();
}

void LyricPluginsPane::refresh()
{
    auto *catalog = ExtensionCatalog::instance();
    if (catalog->marketBusy() || catalog->installState() != "idle")
        return;
    if (m_tabs->currentIndex())
        catalog->marketList();
    else
        catalog->rescan();
}

void LyricPluginsPane::openMenu()
{
    QMenu menu(this);
    menu.addAction("从压缩包安装…", this, [this] {
        installLocal(QFileDialog::getOpenFileName(this, "选择歌词插件", {}, "歌词插件 (*.zip)"));
    });
    menu.addAction("从文件夹安装…", this, [this] {
        installLocal(QFileDialog::getExistingDirectory(this, "选择歌词插件文件夹"));
    });
    menu.addAction("市场配置…", this, &LyricPluginsPane::configureMarket);
    QWMenuUtil::execClamped(&menu, QCursor::pos());
}

void LyricPluginsPane::configureMarket()
{
    auto *catalog = ExtensionCatalog::instance();
    auto *dialog = new QWDialog(this);
    dialog->setTitle("歌词插件市场");
    auto *url = new QWLineEdit(dialog);
    url->setText(catalog->server());
    url->setAccessibleName("市场服务器");
    url->setPlaceholderText("留空恢复默认 " + catalog->defaultServer());
    dialog->contentLayout()->addWidget(url);
    dialog->setButtons("保存", "取消");
    connect(dialog, &QWDialog::accepted, this, [catalog, url] { catalog->setServer(url->text()); });
    dialog->openInWindow();
}

void LyricPluginsPane::installLocal(const QString &path)
{
    if (!path.isEmpty())
        confirmInstall(path);
}

void LyricPluginsPane::confirmInstall(const QString &input, const QString &marketName)
{
    // A full QML interface can execute in the UI process. The warning also
    // applies to updates of the current selection, which take effect directly.
    auto *dialog = new QWDialog(this);
    dialog->setTitle("安装歌词插件");
    dialog->contentLayout()->addWidget(detail(dialog, marketName.isEmpty() ? input : marketName));
    dialog->contentLayout()->addWidget(detail(dialog,
        "QML 界面会在播放器中运行代码，请仅安装信任的插件。"));
    dialog->setButtons("安装", "取消");
    connect(dialog, &QWDialog::accepted, this, [input, marketName] {
        auto *catalog = ExtensionCatalog::instance();
        if (catalog->installState() != "idle")
            return;
        if (marketName.isEmpty())
            catalog->install(input);
        else if (!catalog->marketBusy())
            catalog->marketInstall(input);
    });
    dialog->openInWindow();
}

void LyricPluginsPane::rebuild()
{
    if (!isVisible())
        return;
    while (auto *item = m_cards->takeAt(0)) {
        item->widget()->hide();
        item->widget()->deleteLater();
        delete item;
    }
    auto *catalog = ExtensionCatalog::instance();
    const bool market = m_tabs->currentIndex() == 1;
    const bool installing = catalog->installState() != "idle";
    const bool loading = catalog->marketBusy();
    m_refresh->setEnabled(!installing && !loading);
    const auto entries = market ? catalog->marketItems() : catalog->lyrics();
    for (const auto &entry : entries) {
        auto info = entry.toMap();
        if (info.value("type") != "lyrics" || (market && (loading || !catalog->marketError().isEmpty())))
            continue;
        const QString id = info.value("id").toString();
        const QString name = info.value("name").toString().isEmpty() ? id : info.value("name").toString();
        const bool builtin = info.value("builtin").toBool();
        const bool active = id == catalog->lyricsId();
        const QString kind = market ? QStringLiteral("插件市场") : builtin ? QStringLiteral("内置")
            : QStringLiteral("QML 界面");
        const QString author = info.value("author").toString();
        info.insert("subtitle", author.isEmpty() ? kind : author + " · " + kind);
        info.insert(market ? "avatar" : "iconUrl", info.value("preview"));
        auto *card = new PluginCard(PluginCard::Kind::Lyrics, info, this);
        m_cards->addWidget(card);
        const QString description = info.value("description").toString();
        if (!description.isEmpty())
            card->body()->addWidget(detail(card, description));
        auto action = [card, &name](const QString &text, bool primary = false) {
            auto *button = primary ? QWButton::primary(text, card) : QWButton::ghost(text, card);
            button->setPill();
            button->setAccessibleName(text + " " + name);
            button->setFocusPolicy(Qt::StrongFocus);
            card->header()->addWidget(button);
            return button;
        };
        if (market) {
            const auto installed = catalog->lyricInfo(id);
            const bool update = !installed.isEmpty() && installed.value("version") != info.value("version");
            auto *button = action(installed.isEmpty() ? "安装" : update ? "更新" : "已安装", true);
            button->setEnabled(!installing && (installed.isEmpty() || update));
            connect(button, &QWButton::clicked, this, [this, id, name] { confirmInstall(id, name); });
        } else {
            if (!builtin) {
                auto *remove = action("卸载");
                remove->setEnabled(!installing);
                connect(remove, &QWButton::clicked, this, [this, catalog, id, name] {
                    auto *dialog = new QWDialog(this);
                    dialog->setTitle("卸载歌词插件");
                    dialog->contentLayout()->addWidget(detail(dialog,
                        QStringLiteral("卸载「%1」并删除其数据？使用中的界面将恢复默认。").arg(name)));
                    dialog->setButtons("卸载", "取消", true);
                    connect(dialog, &QWDialog::accepted, this, [catalog, id] { catalog->uninstall(id); });
                    dialog->openInWindow();
                });
            }
            auto *button = action(active ? (builtin ? "使用中" : "停用") : "使用", !active);
            button->setEnabled(!installing && (!builtin || !active));
            connect(button, &QWButton::clicked, this, [catalog, id, active] {
                catalog->selectLyrics(active ? QStringLiteral("builtin.default") : id);
            });
        }
    }
    QString status;
    if (installing)
        status = "正在安装歌词插件…";
    else if (market && loading)
        status = "正在加载插件市场…";
    else if (market && !catalog->marketError().isEmpty())
        status = catalog->marketError();
    else if (market && !m_cards->count())
        status = "市场暂无歌词插件";
    else if (!market && m_cards->count() <= 1)
        status = "点右上角加号导入本地歌词插件，或前往插件市场。";
    m_status->setText(status);
    m_status->setVisible(!status.isEmpty());
}
