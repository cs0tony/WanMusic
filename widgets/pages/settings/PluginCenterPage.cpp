// SPDX-License-Identifier: Apache-2.0

#include "PluginCenterPage.h"
#include "QWPage.h"

#include "PluginCard.h"
#include "LyricPluginsPane.h"
#include "SettingsUi.h"
#include "../PageKit.h"
#include "../../controls/QWIcon.h"
#include "../../controls/QWTheme.h"
#include "../../controls/QWOverlayScrollBar.h"
#include "../../controls/QWWidgets.h"
#include "../../controls/QWDialogs.h"
#include "../../Config.h"
#include "../../../api/SourceCatalog.h"

#include <QCursor>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QTextLayout>
#include <QResizeEvent>
#include <QLineEdit>
#include <QMenu>
#include <QProgressBar>
#include <QScrollArea>
#include <QSet>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>
#include <memory>

namespace {
QString stageText(const QString &stage)
{
    if (stage == QLatin1String("fetch"))
        return QStringLiteral("获取清单中");
    if (stage == QLatin1String("download"))
        return QStringLiteral("下载中");
    if (stage == QLatin1String("start"))
        return QStringLiteral("启动校验");
    return stage;
}

QLabel *metaLabel(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(parent);
    l->setTextFormat(Qt::PlainText);
    l->setText(text);
    SettingsUi::bindThemeStyle(l, QWTheme::Role::Ink2, QStringLiteral("color: %1; font-size: 11px;"));
    l->setWordWrap(true);
    return l;
}

// 社区描述保留完整提示，只将实际可显示的两行交给 QLabel 绘制。
class CommunityDescription final : public QLabel
{
public:
    CommunityDescription(const QString &description, QWidget *parent)
        : QLabel(parent), m_source(description.simplified())
    {
        setObjectName("communityDescription");
        setTextFormat(Qt::PlainText);
        setToolTip(description);
        setAccessibleName(description);
        setAlignment(Qt::AlignLeft | Qt::AlignTop);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        SettingsUi::bindThemeStyle(this, QWTheme::Role::Ink2,
                                   QStringLiteral("color: %1; font-size: 11px;"));
        reflow();
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        if (event->size().width() != event->oldSize().width())
            reflow();
    }
    void changeEvent(QEvent *event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange)
            reflow();
    }

private:
    void reflow()
    {
        const auto fm = fontMetrics();

        const int width = contentsRect().width();
        if (width <= 0)
            return;
        QTextLayout layout(m_source, font());
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(option);
        layout.beginLayout();
        auto line = layout.createLine();
        if (line.isValid())
            line.setLineWidth(width);
        layout.endLayout();
        const int end = line.isValid() ? line.textLength() : 0;
        const QString rest = m_source.mid(end).trimmed();
        setText(rest.isEmpty() ? m_source : m_source.left(end).trimmed() + QLatin1Char('\n')
                + fm.elidedText(rest, Qt::ElideRight, width));
        // 中文回退字体可能高于默认拉丁字体，必须按实际两行字形度量。
        const int flags = Qt::AlignLeft | Qt::AlignTop | Qt::TextDontClip;
        const QRect area(0, 0, width, QWIDGETSIZE_MAX);
        const int twoLines = fm.boundingRect(area, flags, QStringLiteral("音源\n描述")).height();
        setFixedHeight(qMax(twoLines, fm.boundingRect(area, flags, text()).height()) + 2);
    }

    const QString m_source;
};

// 允许空值。标签为空、标签重复或值重复时，选项无法唯一对应。
bool validSettingOptions(const QVariantList &options)
{
    QSet<QString> values, labels;
    for (const auto &entry : options) {
        const auto option = entry.toMap();
        const QString value = option.value(QStringLiteral("value")).toString();
        const QString label = option.value(QStringLiteral("label")).toString();
        if (label.isEmpty() || labels.contains(label) || values.contains(value))
            return false;
        labels.insert(label);
        values.insert(value);
    }
    return !options.isEmpty();
}

// 状态 chip（远程/流式/已安装 徽标；QSS QLabel#statusChip 段）
QLabel *chipLabel(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("statusChip"));
    return l;
}
} // namespace

PluginCenterPage::PluginCenterPage(QWidget *parent)
    : QWidget(parent)
{
    SourceCatalog *catalog = SourceCatalog::instance();

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(QWPage::kSettings);
    root->setSpacing(12);

    auto *lyrics = new LyricPluginsPane(this);
    lyrics->hide();
    auto *types = new QWTabBar(this);
    types->addTab_("音源");
    types->addTab_("歌词界面");
    types->setAccessibleName("插件类型");
    types->setFocusPolicy(Qt::StrongFocus);

    {
        auto *head = new QWidget(this);
        auto *h = new QHBoxLayout(head);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(8);
        auto *title = new QLabel(QStringLiteral("插件中心"), head);
        QWPage::setTitleStyle(title);
        h->addWidget(title);
        h->addSpacing(12);
        h->addWidget(types);
        h->addStretch(1);
        auto *plus = QWButton::icon(QStringLiteral("plus"), QStringLiteral("安装音乐源"), head);
        plus->setFixedSize(QWPage::kTitleActionHeight, QWPage::kTitleActionHeight);
        plus->setIconSize({16, 16});
        plus->setAccessibleName(plus->toolTip());
        plus->setFocusPolicy(Qt::StrongFocus);
        connect(types, &QTabBar::currentChanged, plus, [plus](int tab) {
            plus->setToolTip(tab ? "安装歌词插件" : "安装音乐源");
            plus->setAccessibleName(plus->toolTip());
        });
        connect(plus, &QWButton::clicked, this, [this, types, lyrics](bool) {
            if (types->currentIndex())
                return lyrics->openMenu();
            QMenu menu(this);
            menu.addAction(QStringLiteral("从 GitHub 安装…"), this, [this] {
                auto *dialog = new QWDialog(this);
                dialog->setTitle(tr("从 GitHub 安装"));
                auto *input = new QWLineEdit(dialog);
                input->setPlaceholderText(tr("owner/repo 或 release 链接"));
                input->setAccessibleName(input->placeholderText());
                dialog->contentLayout()->addWidget(input);
                dialog->setButtons(tr("继续"), tr("取消"));
                dialog->setConfirmEnabled(false);
                connect(input, &QLineEdit::textChanged, dialog, [dialog](const QString &text) {
                    dialog->setConfirmEnabled(!text.trimmed().isEmpty());
                });
                connect(input, &QLineEdit::returnPressed, dialog, [dialog, input] {
                    if (!input->text().trimmed().isEmpty()) {
                        emit dialog->accepted();
                        dialog->close();
                    }
                });
                connect(dialog, &QWDialog::accepted, this, [this, input] {
                    installInput(input->text().trimmed(), QString());
                });
                dialog->openInWindow();
                input->setFocus(Qt::OtherFocusReason);
            });
            menu.addAction(QStringLiteral("从 Zip 安装…"), this, [this] {
                const QString path = QFileDialog::getOpenFileName(
                    this, QStringLiteral("选择音乐源压缩包"), QString(),
                    QStringLiteral("音乐源压缩包 (*.zip)"));
                if (!path.isEmpty())
                    installInput(path, QString());
            });
            menu.addAction(QStringLiteral("从文件夹安装…"), this, [this] {
                const QString dir = QFileDialog::getExistingDirectory(
                    this, QStringLiteral("选择插件文件夹"));
                if (!dir.isEmpty())
                    installInput(dir, QString());
            });
            menu.addAction(QStringLiteral("社区配置…"), this, [this] {
                auto *d = new QWDialog(this);
                d->setTitle(QStringLiteral("社区配置"));
                auto *apiInput = new QWLineEdit(d);
                apiInput->setPlaceholderText(QStringLiteral("留空使用 api.github.com"));
                auto *dlInput = new QWLineEdit(d);
                dlInput->setPlaceholderText(QStringLiteral("留空使用默认下载地址"));
                auto *tokenInput = new QWLineEdit(d);
                tokenInput->setPlaceholderText(
                    QStringLiteral("GitHub token，缓解每小时 60 次匿名限额"));
                tokenInput->setEchoMode(QLineEdit::Password);
                d->contentLayout()->addWidget(new QLabel(QStringLiteral("API 镜像"), d));
                d->contentLayout()->addWidget(apiInput);
                d->contentLayout()->addWidget(new QLabel(QStringLiteral("下载镜像"), d));
                d->contentLayout()->addWidget(dlInput);
                d->contentLayout()->addWidget(new QLabel(QStringLiteral("访问令牌"), d));
                d->contentLayout()->addWidget(tokenInput);
                d->setButtons(QStringLiteral("保存"), QStringLiteral("取消"));
                connect(d, &QWDialog::accepted, this, [apiInput, dlInput, tokenInput] {
                    SourceCatalog::instance()->setCommunity(apiInput->text().trimmed(),
                                                            dlInput->text().trimmed(),
                                                            tokenInput->text().trimmed());
                    QWTip::show(QStringLiteral("社区配置已保存"), 1);
                });
                d->openInWindow();
            });
            QWMenuUtil::execClamped(&menu, QCursor::pos());
        });
        h->addWidget(plus);
        root->addWidget(head);
    }

    // 子标签（已安装 / 社区）
    auto *tabs = new QWTabBar(this);
    tabs->addTab_(QStringLiteral("已安装"));
    tabs->addTab_(QStringLiteral("社区"));
    tabs->setAccessibleName(QStringLiteral("插件列表"));
    tabs->setFocusPolicy(Qt::StrongFocus);
    m_tabs = tabs;
    auto *toolbar = new QHBoxLayout;
    toolbar->addWidget(tabs);
    toolbar->addStretch();
    auto *checkAll = QWButton::ghost(QStringLiteral("全部检查更新"), this);
    checkAll->setFocusPolicy(Qt::StrongFocus);
    connect(checkAll, &QWButton::clicked, this, [this] { checkUpdates(QString()); });
    connect(tabs, &QTabBar::currentChanged, checkAll, [checkAll, types](int index) {
        checkAll->setVisible(index == 0 && types->currentIndex() == 0);
    });
    toolbar->addWidget(checkAll);
    root->addLayout(toolbar);

    m_panes = new QStackedWidget(this);
    root->addWidget(m_panes, 1);
    root->addWidget(lyrics, 1);
    connect(types, &QTabBar::currentChanged, this, [this, tabs, checkAll, lyrics](int tab) {
        tabs->setVisible(!tab);
        checkAll->setVisible(!tab && tabs->currentIndex() == 0);
        m_panes->setVisible(!tab);
        lyrics->setVisible(tab);
    });
    connect(tabs, &QTabBar::currentChanged, m_panes, &QStackedWidget::setCurrentIndex);
    connect(tabs, &QTabBar::currentChanged, this, [this](int index) {
        // 首次切到社区自动默认搜索一次（空 query = 全部 topic 仓库按 star 排）
        if (index == 1 && !m_communityLoaded) {
            m_communityLoaded = true;
            searchCommunity(true);
        }
    });

    // ============ 已安装面板 ============
    m_installedPane = new QWidget(m_panes);
    {
        auto *outer = new QVBoxLayout(m_installedPane);
        outer->setContentsMargins(0, 0, 0, 0);
        auto *scroll = new QScrollArea(m_installedPane);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        QWOverlayScrollBar::attach(scroll);
        auto *col = new QVBoxLayout;
        col->setContentsMargins(0, 0, 8, 0);
        col->setSpacing(12);

        // 安装进度卡（状态机在 SourceCatalog，这里只展示 + 可取消）
        m_progCard = new SettingsUi::Card(m_installedPane);
        {
            QVBoxLayout *body = static_cast<SettingsUi::Card *>(m_progCard)->body();
            body->setContentsMargins(12, 10, 12, 12);
            body->setSpacing(8);
            auto *row = new QWidget(m_progCard);
            auto *h2 = new QHBoxLayout(row);
            h2->setContentsMargins(0, 0, 0, 0);
            m_progTitle = new QLabel(QStringLiteral("准备中…"), row);
            SettingsUi::bindThemeStyle(m_progTitle, QWTheme::Role::Ink,
                           QStringLiteral("color: %1; font-size: 12px;"));
            auto *cancel = new QWButton(QWButton::Variant::Ghost, QStringLiteral("取消"), row);
            connect(cancel, &QWButton::clicked, this, [] {
                SourceCatalog::instance()->discardInstall();
                QWTip::show(QStringLiteral("已放弃本次安装"), 0);
            });
            h2->addWidget(m_progTitle, 1);
            h2->addWidget(cancel);
            body->addWidget(row);
            m_progBar = new QProgressBar(m_progCard);
            m_progBar->setTextVisible(false);
            m_progBar->setFixedHeight(4);
            // 主题变化时同步更新进度条底色和已完成区域。
            auto applyBarStyle = [bar = m_progBar] {
                bar->setStyleSheet(QStringLiteral(
                    "QProgressBar { background: %1; border: none; border-radius: 2px; } "
                    "QProgressBar::chunk { background: %2; border-radius: 2px; }")
                    .arg(QWTheme::instance()->colorName(QWTheme::Role::Line),
                         QWTheme::instance()->colorName(QWTheme::Role::Accent)));
            };
            applyBarStyle();
            connect(QWTheme::instance(), &QWTheme::changed, m_progBar, applyBarStyle);
            body->addWidget(m_progBar);
            m_progCard->setVisible(false);
        }
        col->addWidget(m_progCard);

        m_emptyInstalled = new QLabel(
            QStringLiteral("尚未安装音乐源。点右上角加号：从 GitHub 仓库 / Zip / 文件夹安装，或切到「社区」搜索。"),
            m_installedPane);
        m_emptyInstalled->setWordWrap(true);
        SettingsUi::bindThemeStyle(m_emptyInstalled, QWTheme::Role::Ink2,
                       QStringLiteral("color: %1; font-size: 12px;"));
        col->addWidget(m_emptyInstalled);

        // 已装源卡片容器
        auto *cardsHost = new QWidget(m_installedPane);
        m_installedBody = new QVBoxLayout(cardsHost);
        m_installedBody->setContentsMargins(0, 0, 0, 0);
        m_installedBody->setSpacing(12);
        col->addWidget(cardsHost);
        col->addStretch(1);

        auto *content = new QWidget(scroll);
        content->setLayout(col);
        scroll->setWidget(content);
        outer->addWidget(scroll);
    }
    m_panes->addWidget(m_installedPane);

    // ============ 社区面板 ============
    m_communityPane = new QWidget(m_panes);
    {
        auto *outer = new QVBoxLayout(m_communityPane);
        outer->setContentsMargins(0, 0, 0, 0);
        auto *scroll = new QScrollArea(m_communityPane);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        QWOverlayScrollBar::attach(scroll);
        auto *col = new QVBoxLayout;
        // 换列、翻页和提示换行都影响内容高度。让滚动范围包含最后一个控件和底部留白。
        col->setSizeConstraints(QLayout::SetDefaultConstraint, QLayout::SetMinimumSize);
        col->setContentsMargins(0, 0, 8, 12);
        col->setSpacing(12);

        auto *tip = new QLabel(QStringLiteral(
            "社区源由其他开发者制作，能带来更多音源；只安装你信任的来源。匿名限额每小时 60 次，"
            "可在右上角加号菜单「社区配置」里填访问令牌。"), m_communityPane);
        tip->setWordWrap(true);
        SettingsUi::bindThemeStyle(tip, QWTheme::Role::Ink2,
                       QStringLiteral("color: %1; font-size: 11px;"));
        col->addWidget(tip);

        auto *searchRow = new QWidget(m_communityPane);
        {
            auto *h = new QHBoxLayout(searchRow);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(8);
            m_search = new QWLineEdit(searchRow);
            m_search->setAccessibleName(QStringLiteral("搜索社区音乐源"));
            m_search->setPlaceholderText(QStringLiteral("搜索 GitHub 上的音乐源，留空列出全部"));
            auto *btn = QWButton::primary(QStringLiteral("搜索"), searchRow);
            btn->setFocusPolicy(Qt::StrongFocus);
            connect(btn, &QWButton::clicked, this, [this] { searchCommunity(true); });
            connect(m_search, &QLineEdit::returnPressed, this,
                    [this] { searchCommunity(true); });
            h->addWidget(m_search, 1);
            h->addWidget(btn);
        }
        col->addWidget(searchRow);

        m_emptyListings = new QLabel(QString(), m_communityPane);
        m_emptyListings->setWordWrap(true);
        SettingsUi::bindThemeStyle(m_emptyListings, QWTheme::Role::Ink2,
                       QStringLiteral("color: %1; font-size: 12px;"));
        m_emptyListings->hide();
        col->addWidget(m_emptyListings);

        auto *listHost = new QWidget(m_communityPane);
        m_listBody = new QGridLayout(listHost);
        m_listBody->setContentsMargins(0, 0, 0, 0);
        m_listBody->setSpacing(16);
        listHost->installEventFilter(this);
        col->addWidget(listHost);

        m_searchingLabel = new QLabel(QStringLiteral("搜索中…"), m_communityPane);
        SettingsUi::bindThemeStyle(m_searchingLabel, QWTheme::Role::Ink2,
                       QStringLiteral("color: %1; font-size: 11px;"));
        m_searchingLabel->hide();
        col->addWidget(m_searchingLabel);

        m_moreBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("更多"), m_communityPane);
        // macOS 布局默认扣除原生按钮外缘，自绘胶囊需要完整的按钮矩形。
        m_moreBtn->setAttribute(Qt::WA_LayoutUsesWidgetRect);
        m_moreBtn->setFocusPolicy(Qt::StrongFocus);
        connect(m_moreBtn, &QWButton::clicked, this, [this] { searchCommunity(false); });
        m_moreBtn->hide();
        col->addWidget(m_moreBtn);
        col->addStretch(1);

        auto *content = new QWidget(scroll);
        content->setLayout(col);
        scroll->setWidget(content);
        outer->addWidget(scroll);
    }
    m_panes->addWidget(m_communityPane);

    connect(catalog, &SourceCatalog::changed, this, [this, catalog, previous = catalog->sources()]() mutable {
        // 社区请求结束也会触发目录刷新。内容未变时保留当前焦点和已加载的图标。
        if (previous == catalog->sources())
            return;
        previous = catalog->sources();
        rebuildInstalled();
        if (!m_listings.isEmpty())
            rebuildListings(); // 安装/卸载后同步社区卡的安装状态
    });
    connect(catalog, &SourceCatalog::installStateChanged, this, &PluginCenterPage::syncBusyUi);
    // 安装/更新下载进度（handle 为安装句柄或源 id；更新的进度不占安装进度条）
    connect(catalog, &SourceCatalog::progress, this,
            [this, catalog](const QString &, const QString &stage, int done, int total) {
                if (catalog->installState() == QLatin1String("idle"))
                    return;
                m_progDone = done;
                m_progTotal = total;
                m_progTitle->setText(stage.isEmpty()
                                         ? QStringLiteral("准备中…")
                                         : stageText(stage)
                                               + (total > 0
                                                      ? QStringLiteral(" %1/%2").arg(done).arg(total)
                                                      : QString()));
                m_progBar->setRange(0, qMax(1, total));
                m_progBar->setValue(qMax(0, done));
            });
    // 安装请求成功且处于待确认状态时显示权限说明。
    connect(catalog, &SourceCatalog::installFinished, this,
            [this, catalog](bool ok, const QString &sourceId, const QVariant &permissions,
                            const QString &error) {
                m_installingRepo.clear();   // 行内忙态收尾（失败/取消也回可点态）
                m_progDone = 0;
                m_progTotal = 0;
                if (ok && catalog->installPending()) {
                    showPermissionDialog(sourceId, permissions);
                    return;
                }
                if (ok)
                    QWTip::show(QStringLiteral("安装完成"), 1);
                else if (!error.isEmpty())
                    QWTip::show(error, 2);
            });
    // 告警通道（安装/社区/设置失败文案）
    connect(catalog, &SourceCatalog::prompt, this,
            [](const QString &text, int type) { QWTip::show(text, type); });
}

void PluginCenterPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_installedDirty)
        rebuildInstalled();
}

void PluginCenterPage::showPane(int index)
{
    if (index < 0 || index >= m_panes->count())
        return;
    if (index == 1 && !m_communityLoaded) {
        m_communityLoaded = true;
        searchCommunity(true);
    }
    if (m_tabs)
        m_tabs->setCurrentIndex(index);
    m_panes->setCurrentIndex(index);
}

// ---------------------------------------------------------------- 已装源

void PluginCenterPage::rebuildInstalled()
{
    SourceCatalog *catalog = SourceCatalog::instance();
    // 壳启动时已预建设置页，首次进入插件中心前不请求任何仓库头像。
    m_installedDirty = !isVisible();
    if (m_installedDirty)
        return;
    m_updButtons.clear();
    // 清旧卡
    while (m_installedBody->count() > 0) {
        QLayoutItem *item = m_installedBody->takeAt(0);
        if (auto *card = item->widget()) {
            card->hide();
            card->deleteLater();
        }
        delete item;
    }

    const QVariantList sources = catalog->sources();
    m_emptyInstalled->setVisible(sources.isEmpty());

    for (const QVariant &entry : sources) {
        const QVariantMap info = entry.toMap();
        const QString sourceId = info.value(QStringLiteral("id")).toString();
        const QString name = info.value(QStringLiteral("name")).toString();
        const bool broken = !info.value(QStringLiteral("error")).toString().isEmpty();
        const auto programs = info.value(QStringLiteral("permissions")).toMap()
                                  .value(QStringLiteral("process")).toStringList();

        auto *card = new PluginCard(PluginCard::Kind::Installed, info, m_installedPane);
        auto *body = card->body();
        auto *header = card->header();
        if (!broken) {
            const auto mode = info.value("playback") == "remote" ? QStringLiteral("远程") : QStringLiteral("流式");
            header->addWidget(chipLabel(mode, card), 0, Qt::AlignVCenter);
        }
        auto *sw = new QWSwitch(card);
        sw->setFocusPolicy(Qt::StrongFocus);
        sw->setAccessibleName(QStringLiteral("启用 %1").arg(card->accessibleName()));
        sw->setChecked(info.value("enabled").toBool());
        connect(sw, &QWSwitch::toggled, card, [catalog, sourceId](bool on) {
            catalog->setEnabled(sourceId, on);
        });
        header->addWidget(sw);
        if (sw->isChecked() && !broken)
            card->addPermissions(info);
        if (!sw->isChecked() && !broken && !programs.isEmpty()) {
            body->addWidget(metaLabel(
                QStringLiteral("程序权限：%1 · %2")
                    .arg(info.value(QStringLiteral("granted")).toBool()
                             ? QStringLiteral("已授权") : QStringLiteral("未授权"),
                         programs.contains(QStringLiteral("*"))
                             ? QStringLiteral("任意程序") : programs.join(QStringLiteral("、"))), card));
        }
        if (!broken && !programs.isEmpty() && !info.value(QStringLiteral("granted")).toBool()) {
            body->addWidget(metaLabel(QStringLiteral(
                "辅助程序可访问本机资源，请只授权你信任的音源。"), card));
        }

        if (broken) {
            auto *err = metaLabel(QStringLiteral("清单损坏：")
                                      + info.value(QStringLiteral("error")).toString(), card);
            SettingsUi::bindThemeStyle(err, QWTheme::Role::Danger,
                           QStringLiteral("color: %1; font-size: 11px;"));
            body->addWidget(err);
        }

        // 操作区窄屏换行，开关和图标留在标题行。
        auto *actions = new QWidget(card);
        auto *buttons = new FlowLayout(actions, 8, 6);
        buttons->setContentsMargins(0, 0, 0, 0);
        body->addWidget(actions);
        {
            auto *h = buttons;
            const QVariantList settings = info.value(QStringLiteral("settings")).toList();
            if (!settings.isEmpty()) {
                auto *btn = new QWButton(QWButton::Variant::Ghost,
                                         QStringLiteral("源设置"), actions);
                connect(btn, &QWButton::clicked, actions,
                        [this, sourceId, settings] { openSourceSettings(sourceId, settings); });
                h->addWidget(btn);
            }
            if (!broken && !programs.isEmpty()) {
                const bool granted = info.value(QStringLiteral("granted")).toBool();
                auto *btn = new QWButton(granted ? QWButton::Variant::Ghost
                                                 : QWButton::Variant::Primary,
                                         granted ? QStringLiteral("撤销程序授权")
                                                 : QStringLiteral("允许启动程序"), actions);
                btn->setObjectName(QStringLiteral("programPermissionButton"));
                btn->setPill();
                btn->setAccessibleName(QStringLiteral("%1：%2")
                                           .arg(name.isEmpty() ? sourceId : name, btn->text()));
                btn->setToolTip(granted
                                    ? QStringLiteral("撤销授权，并结束该音源已启动的辅助程序")
                                    : QStringLiteral("仅在信任此音源时授权。辅助程序可以访问本机资源"));
                connect(btn, &QWButton::clicked, actions,
                        [catalog, sourceId, granted] { catalog->setGranted(sourceId, !granted); });
                h->addWidget(btn);
            }
            const QVariantMap upd = m_updateMap.value(sourceId).toMap();
            if (upd.value(QStringLiteral("newVersion")).toString().isEmpty()) {
                auto *btn = new QWButton(QWButton::Variant::Ghost,
                                         QStringLiteral("检查更新"), actions);
                connect(btn, &QWButton::clicked, actions,
                        [this, sourceId] { checkUpdates(sourceId); });
                h->addWidget(btn);
            } else {
                auto *btn = new QWButton(QWButton::Variant::Primary, QString(), actions);
                connect(btn, &QWButton::clicked, actions, [this, catalog, sourceId] {
                    if (m_updatingId.isEmpty()) {
                        m_updatingId = sourceId;
                        catalog->update(sourceId);
                        syncBusyUi();
                    }
                });
                m_updButtons.append({ sourceId, btn, [this, btn, sourceId, upd] {
                                         if (!btn)
                                             return;
                                         btn->setEnabled(m_updatingId.isEmpty());
                                         btn->setText(m_updatingId == sourceId
                                                          ? QStringLiteral("更新中…")
                                                          : QStringLiteral("更新到 %1")
                                                                .arg(upd.value(
                                                                         QStringLiteral("newVersion"))
                                                                     .toString()));
                                     } });
                h->addWidget(btn);
            }
            auto *dirBtn = new QWButton(QWButton::Variant::Ghost,
                                        QStringLiteral("数据目录"), actions);
            connect(dirBtn, &QWButton::clicked, actions,
                    [catalog, sourceId] { catalog->openDataDir(sourceId); });
            h->addWidget(dirBtn);
            auto *rmBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("卸载"), actions);
            rmBtn->setPill();
            connect(rmBtn, &QWButton::clicked, actions, [catalog, sourceId, name] {
                QWDialog::confirm(QStringLiteral("卸载音乐源"),
                                  QStringLiteral("卸载「%1」？\n该源的数据目录会一并删除。")
                                      .arg(name.isEmpty() ? sourceId : name),
                                  [catalog, sourceId] { catalog->uninstall(sourceId); },
                                  QStringLiteral("卸载"), true);
            });
            h->addWidget(rmBtn);
        }

        // 行 4：账号（登录/退出登录；QR 登录弹层走 ShellWindow 全局链自动弹出）
        if (!broken) {
            auto *account = new QWidget(card);
            auto *h = new QHBoxLayout(account);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(8);
            const bool loggedIn = info.value(QStringLiteral("loggedIn")).toBool();
            auto *authBtn = new QWButton(QWButton::Variant::Ghost, QString(), account);
            auto syncAuthBtn = [authBtn, loggedIn, catalog, sourceId]() {
                const bool signing = catalog->signingIn()
                                     && catalog->signingInId() == sourceId;
                authBtn->setText(loggedIn ? QStringLiteral("退出登录")
                                          : (signing ? QStringLiteral("登录中…")
                                                     : QStringLiteral("登录")));
                authBtn->setEnabled(loggedIn || !signing);
            };
            connect(authBtn, &QWButton::clicked, account, [catalog, sourceId, loggedIn] {
                if (loggedIn)
                    catalog->signOut(sourceId);
                else
                    PageKit::promptSignIn(sourceId);
            });
            syncAuthBtn();
            connect(catalog, &SourceCatalog::signingInChanged, account, syncAuthBtn);
            connect(catalog, &SourceCatalog::changed, account, syncAuthBtn);
            h->addWidget(authBtn);
            buttons->addWidget(account);
        }
        for (auto *button : actions->findChildren<QWButton *>()) {
            button->setFocusPolicy(Qt::StrongFocus);
            button->setAccessibleDescription(card->accessibleName());
        }
        m_installedBody->addWidget(card);
    }
    syncBusyUi();
}

void PluginCenterPage::checkUpdates(const QString &toastId)
{
    SourceCatalog *catalog = SourceCatalog::instance();
    catalog->checkUpdates([this, guard = QPointer(this), catalog, toastId](const SourceCatalog::Reply &reply) {
        if (!guard)
            return;
        if (!reply.ok) {
            QWTip::show(reply.message.isEmpty() ? QStringLiteral("检查更新失败")
                                                : reply.message, 2);
            return;
        }
        setUpdateMap(catalog->updateRows(reply.value));
        if (!toastId.isEmpty()) {
            const QVariantMap row = m_updateMap.value(toastId).toMap();
            if (row.isEmpty() || !row.contains(QStringLiteral("id")))
                QWTip::show(QStringLiteral("已是最新版本"), 1);
            else if (!row.value(QStringLiteral("error")).toString().isEmpty())
                QWTip::show(QStringLiteral("%1：%2")
                                .arg(row.value(QStringLiteral("name")).toString(),
                                     row.value(QStringLiteral("error")).toString()), 2);
            else if (!row.value(QStringLiteral("newVersion")).toString().isEmpty())
                QWTip::show(QStringLiteral("%1 可更新到 %2")
                                .arg(row.value(QStringLiteral("name")).toString(),
                                     row.value(QStringLiteral("newVersion")).toString()), 1);
            else
                QWTip::show(QStringLiteral("%1 已是最新版本")
                                .arg(row.value(QStringLiteral("name")).toString()), 1);
        } else {
            int fresh = 0;
            for (auto it = m_updateMap.begin(); it != m_updateMap.end(); ++it)
                if (!it.value().toMap().value(QStringLiteral("newVersion")).toString().isEmpty())
                    ++fresh;
            QWTip::show(fresh > 0 ? QStringLiteral("%1 个源有新版本").arg(fresh)
                                  : QStringLiteral("全部源已是最新版本"),
                        fresh > 0 ? 1 : 0);
        }
        rebuildInstalled();   // 有更新的行切换到「更新到 x」按钮
    });
}

void PluginCenterPage::setUpdateMap(const QVariantList &rows)
{
    m_updateMap.clear();
    for (const QVariant &r : rows) {
        const QVariantMap row = r.toMap();
        m_updateMap.insert(row.value(QStringLiteral("id")).toString(), row);
    }
}

void PluginCenterPage::openSourceSettings(const QString &sourceId, const QVariantList &rows)
{
    auto *d = new QWDialog(this);
    d->setTitle(QStringLiteral("源设置"));
    // host.setting 和 settings.json 均以字符串为契约。只在用户保存时提交变化项。
    auto edits = std::make_shared<QMap<QString, QString>>();
    for (const QVariant &r : rows) {
        const QVariantMap row = r.toMap();
        const QString key = row.value(QStringLiteral("key")).toString();
        const QString label = row.value(QStringLiteral("label")).toString();
        const QString help = row.value(QStringLiteral("help")).toString();
        const QString type = row.value(QStringLiteral("type")).toString();
        const QString value = row.value(QStringLiteral("value")).toString();
        const auto options = row.value(QStringLiteral("options")).toList();
        auto *title = new QLabel(label.isEmpty() ? key : label, d);
        title->setTextFormat(Qt::PlainText);
        title->setWordWrap(true);
        d->contentLayout()->addWidget(title);
        if (!help.isEmpty()) {
            auto *hint = metaLabel(help, d);
            hint->setTextFormat(Qt::PlainText);
            d->contentLayout()->addWidget(hint);
        }

        QWidget *editor = nullptr;
        if (type == QLatin1String("select") && validSettingOptions(options)) {
            auto *combo = new QWComboBox(d);
            for (const auto &entry : options) {
                const auto option = entry.toMap();
                combo->addItem_(option.value(QStringLiteral("label")).toString(),
                                option.value(QStringLiteral("value")).toString());
            }
            if (!combo->selectData(value)) {
                // 未列出的旧值（含空值）原样显示，在明确改选前不迁移。
                combo->insertItem(0, QStringLiteral("当前值 [%1]").arg(value), value);
                combo->setCurrentIndex(0);
            }
            connect(combo, &QComboBox::currentIndexChanged, d, [edits, key, combo] {
                edits->insert(key, combo->currentData_());
            });
            editor = combo;
        } else if (type == QLatin1String("boolean")
                   && (value.isEmpty() || value == QLatin1String("true")
                       || value == QLatin1String("false"))) {
            auto *sw = new QWSwitch(d);
            sw->setChecked(value == QLatin1String("true"));
            connect(sw, &QWSwitch::toggled, d, [edits, key](bool on) {
                edits->insert(key, on ? QStringLiteral("true") : QStringLiteral("false"));
            });
            editor = sw;
        } else {
            // 未知类型、选项元数据不可用、历史非规范布尔值均保留可编辑原文。
            auto *input = new QWLineEdit(d);
            if (type == QLatin1String("password"))
                input->setEchoMode(QLineEdit::Password);
            input->setText(value);
            connect(input, &QLineEdit::textChanged, d, [edits, key](const QString &text) {
                edits->insert(key, text);
            });
            editor = input;
        }
        editor->setAccessibleName(title->text());
        title->setBuddy(editor);
        d->contentLayout()->addWidget(editor);
    }
    d->setButtons(QStringLiteral("保存"), QStringLiteral("取消"));
    connect(d, &QWDialog::accepted, this, [sourceId, rows, edits] {
        for (const QVariant &r : rows) {
            const auto row = r.toMap();
            const auto key = row.value(QStringLiteral("key")).toString();
            const auto it = edits->constFind(key);
            if (it != edits->cend() && *it != row.value(QStringLiteral("value")).toString())
                SourceCatalog::instance()->setSetting(sourceId, key, *it);
        }
    });
    d->openInWindow();
}

// ---------------------------------------------------------------- 社区

void PluginCenterPage::searchCommunity(bool reset)
{
    SourceCatalog *catalog = SourceCatalog::instance();
    if (!reset && (m_searching || !m_moreListings))
        return;
    m_searching = true;
    m_searchingLabel->show();
    m_moreBtn->hide();
    if (reset) {
        m_listingQuery = m_search->text().trimmed();
        m_listings.clear();
        rebuildListings();
    }
    const int page = reset ? 1 : m_listingPage + 1;
    const auto generation = ++m_searchGeneration;
    catalog->community(m_listingQuery, page,
        [this, guard = QPointer(this), page, generation](const SourceCatalog::Reply &reply) {
            if (!guard || generation != m_searchGeneration)
                return;
            m_searching = false;
            m_searchingLabel->hide();
            if (!reply.ok) {
                m_moreBtn->setVisible(page > 1);
                QWTip::show(reply.message.isEmpty() ? QStringLiteral("社区搜索失败") : reply.message, 2);
                return;
            }
            m_listingPage = page;
            const QVariantMap result = reply.value.toMap();
            const auto rows = result.value("listings").toList();
            // 翻页间 star 排序会变化，同一仓库只展示一次。
            QSet<QString> seen;
            for (const auto &row : std::as_const(m_listings))
                seen.insert(row.toMap().value("repo").toString().toLower());
            for (const auto &row : rows) {
                const auto key = row.toMap().value("repo").toString().toLower();
                if (!key.isEmpty() && !seen.contains(key)) {
                    m_listings.append(row);
                    seen.insert(key);
                }
            }
            m_moreListings = result.value("more").toBool() && !rows.isEmpty();
            rebuildListings();
        });
}

bool PluginCenterPage::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Resize && watched == m_listBody->parentWidget())
        layoutListings();
    return QWidget::eventFilter(watched, event);
}

void PluginCenterPage::layoutListings()
{
    // 按视口宽度分栏，最小列宽 260px。缩放时复用已有卡片和正在下载的图像。
    const int gap = m_listBody->spacing();
    const int columns = qMax(1, (m_listBody->parentWidget()->width() + gap) / (260 + gap));
    if (columns == m_columns)
        return;
    for (int col = 0; col < qMax(columns, m_columns); ++col)
        m_listBody->setColumnStretch(col, col < columns ? 1 : 0);
    m_columns = columns;
    const int count = m_listBody->count();
    for (int i = 0; i < count; ++i)
        m_listBody->addItem(m_listBody->takeAt(0), i / columns, i % columns);
}

void PluginCenterPage::rebuildListings()
{
    SourceCatalog *catalog = SourceCatalog::instance();
    QHash<QString, QVariantMap> installed;
    const auto sources = catalog->sources();
    for (const auto &entry : sources) {
        const auto source = entry.toMap();
        const QString repo = source.value("repo").toString();
        if (!repo.isEmpty())
            installed.insert(repo.toLower(), source);
    }

    while (auto *item = m_listBody->takeAt(0)) {
        item->widget()->hide();
        item->widget()->deleteLater();
        delete item;
    }
    m_emptyListings->setText(m_listingQuery.isEmpty() ? QStringLiteral("社区列表为空，可能已达限额，稍后再试。")
                                                       : QStringLiteral("没有找到匹配的音乐源。"));
    m_emptyListings->setVisible(m_listings.isEmpty() && !m_searching);
    m_moreBtn->setVisible(m_moreListings && !m_searching);

    for (const QVariant &entry : std::as_const(m_listings)) {
        const auto info = entry.toMap();
        const QString repo = info.value("repo").toString();
        const auto source = installed.value(repo.toLower());
        auto *card = new PluginCard(PluginCard::Kind::Community, info, m_listBody->parentWidget());
        const QString description = info.value("description").toString().trimmed();
        card->body()->addWidget(new CommunityDescription(
            description.isEmpty() ? repo : description, card));
        auto *footer = new QHBoxLayout;
        footer->setSpacing(6);
        auto *star = new QWIconWidget("star", card);
        star->setIconSize(13);
        star->setAccessibleName(QStringLiteral("星标"));
        footer->addWidget(star);
        QString stars = PageKit::fmtCount(info.value("stars").toInt());
        const QString pushed = info.value("pushedAt").toString();
        if (!pushed.isEmpty())
            stars += QStringLiteral(" · 更新于 %1").arg(pushed.left(10));
        auto *updated = metaLabel(stars, card);
        updated->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        footer->addWidget(updated, 1);

        constexpr int actionHeight = 32;
        if (!source.isEmpty()) {
            auto *badge = chipLabel(QStringLiteral("已安装"), card);
            badge->setAlignment(Qt::AlignCenter);
            badge->setFixedHeight(actionHeight);
            badge->setStyleSheet(QStringLiteral(
                "font-size: 13px; font-weight: 600; border-radius: 16px; padding: 0 12px;"));
            footer->addWidget(badge);
        } else {
            auto *btn = QWButton::primary(QStringLiteral("安装"), card);
            btn->setFixedHeight(actionHeight);
            btn->setPill();
            btn->setFocusPolicy(Qt::StrongFocus);
            btn->setAccessibleName(QStringLiteral("安装 %1").arg(card->accessibleName()));
            connect(btn, &QWButton::clicked, card, [this, repo] { installInput(repo, repo); });
            connect(this, &PluginCenterPage::installBusyChanged, btn,
                    [btn](bool busy) { btn->setEnabled(!busy); });
            btn->setEnabled(catalog->installState() == QLatin1String("idle"));
            footer->addWidget(btn);
        }
        card->body()->addStretch();
        card->body()->addLayout(footer);
        const int i = m_listBody->count();
        m_listBody->addWidget(card, i / m_columns, i % m_columns);
    }
}

// ---------------------------------------------------------------- 安装链

void PluginCenterPage::installInput(const QString &input, const QString &repo)
{
    m_installingRepo = repo;
    SourceCatalog::instance()->install(input);
    syncBusyUi();
}

void PluginCenterPage::syncBusyUi()
{
    SourceCatalog *catalog = SourceCatalog::instance();
    const QString state = catalog->installState();
    const bool busy = state != QLatin1String("idle");
    emit installBusyChanged(busy);
    // 等待确认时由权限弹窗接管进度提示。
    m_progCard->setVisible(busy && state != QLatin1String("awaitingConfirm"));
    if (state == QLatin1String("fetching"))
        m_progTitle->setText(m_progTotal > 0 ? QStringLiteral("获取清单中")
                                             : QStringLiteral("获取清单中…"));
    else if (state == QLatin1String("installing"))
        m_progTitle->setText(QStringLiteral("安装中…"));
    // 更新中的源被放弃（discardInstall 只回 idle，不发 installFinished）→ 收忙态
    if (state == QLatin1String("idle")) {
        m_updatingId.clear();
        if (!m_installingRepo.isEmpty())
            m_installingRepo.clear();
    }
    // 更新按钮忙态同步（行按钮 disabled + 文案）
    for (const UpdBtn &entry : m_updButtons)
        if (entry.sync)
            entry.sync();
}

QString PluginCenterPage::permissionText(const QVariant &perms) const
{
    if (!perms.isValid() || perms.isNull())
        return QString();
    const QVariantMap map = perms.toMap();
    const auto join = [](const QVariantList &list) {
        QStringList parts;
        for (const QVariant &v : list)
            parts << v.toString();
        return parts.join(QStringLiteral("、"));
    };
    QStringList parts;
    const QVariantList net = map.value(QStringLiteral("network")).toList();
    if (!net.isEmpty())
        parts << QStringLiteral("网络访问：") + join(net);
    const QVariantList proc = map.value(QStringLiteral("process")).toList();
    if (!proc.isEmpty())
        parts << QStringLiteral("程序启动：") + join(proc);
    return parts.join(QStringLiteral("\n"));
}

void PluginCenterPage::showPermissionDialog(const QString &sourceId, const QVariant &perms)
{
    SourceCatalog *catalog = SourceCatalog::instance();
    if (!m_permDialog) {
        auto *d = new QWDialog(this);
        m_permDialog = d;
        d->setTitle(QStringLiteral("安装确认"));
        auto *intro = new QLabel(d);
        intro->setTextFormat(Qt::PlainText);
        intro->setWordWrap(true);
        SettingsUi::bindThemeStyle(intro, QWTheme::Role::Ink,
                       QStringLiteral("color: %1; font-size: 13px;"));
        auto *detail = new QLabel(d);
        detail->setTextFormat(Qt::PlainText);
        detail->setWordWrap(true);
        detail->setStyleSheet(QStringLiteral(
            "background: %1; border-radius: 8px; padding: 8px; color: %2; font-size: 12px;")
                                  .arg(QWTheme::instance()->colorName(QWTheme::Role::Raised),
                                       QWTheme::instance()->colorName(QWTheme::Role::Ink)));
        auto *note = metaLabel(QStringLiteral("安装不会自动允许音源启动程序。安装后可在插件卡片上单独授权或撤销。"), d);
        m_permDialog->contentLayout()->addWidget(intro);
        m_permDialog->contentLayout()->addWidget(detail);
        m_permDialog->contentLayout()->addWidget(note);
        m_permName = intro;
        m_permDetail = detail;
        m_permDialog->setButtons(QStringLiteral("确认安装"), QStringLiteral("放弃"));
        connect(d, &QWDialog::accepted, this, [catalog] {
            catalog->confirmInstall();
        });
        connect(d, &QWDialog::rejected, this, [catalog] {
            catalog->discardInstall();
            QWTip::show(QStringLiteral("已放弃安装"), 0);
        });
    }
    const QString resolved = sourceId.isEmpty() ? QStringLiteral("新音乐源")
                                                : catalog->sourceName(sourceId);
    m_permName->setText(QStringLiteral("%1 请求以下权限，确认后才会在本机安装：")
                            .arg(resolved.isEmpty() ? sourceId : resolved));
    m_permDetail->setText(permissionText(perms));
    m_permDialog->openInWindow();
}
