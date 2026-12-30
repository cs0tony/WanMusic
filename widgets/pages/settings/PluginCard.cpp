// SPDX-License-Identifier: Apache-2.0
#include "PluginCard.h"

#include "../PageKit.h"
#include "../../AppFont.h"
#include "../../controls/QWCoverBox.h"
#include "../../controls/QWIcon.h"
#include "../../controls/QWElidedLabel.h"

#include <QBoxLayout>
#include <QDesktopServices>
#include <QKeyEvent>
#include <QPainter>
#include <QPointer>
#include <QRegularExpression>
#include <QTextBoundaryFinder>
#include <QUrl>

namespace {
bool isRepository(const QString &repo)
{
    static const QRegularExpression pattern(
        QStringLiteral("\\A[A-Za-z0-9](?:[A-Za-z0-9-]{0,37}[A-Za-z0-9])?/[A-Za-z0-9_.-]{1,100}\\z"));
    return pattern.match(repo).hasMatch() && !repo.contains("..") && !repo.endsWith("/.");
}

// 清单图标和 GitHub 头像各有独立来源，不能把音乐源的登录头像当成插件图标。
QString iconUrl(bool community, const QVariantMap &info, const QString &repo)
{
    if (!community) {
        const QUrl local(info.value("iconUrl").toString());
        if (local.isLocalFile())
            return local.toString(QUrl::FullyEncoded);
        if (isRepository(repo))
            return QStringLiteral("https://github.com/%1.png?size=120").arg(repo.section('/', 0, 0));
        return {};
    }
    // 镜像的 avatar 只接受网络地址，不能指向客户端本地文件。
    const QUrl avatar(info.value("avatar").toString());
    if (avatar.isValid() && !avatar.host().isEmpty() && avatar.userInfo().isEmpty()
        && (avatar.scheme() == "https" || avatar.scheme() == "http"))
        return avatar.toString(QUrl::FullyEncoded);
    return {};
}

QWCoverBox *tile(QWidget *parent, bool community, const QString &name, const QString &key,
                 const QString &url)
{
    auto *box = new QWCoverBox(parent);
    const int side = community ? 36 : 40;
    box->setFixedSize(side, side);
    box->setCircle(community);
    box->setCornerRadius(10);
    box->setAccessibleName(name + QStringLiteral(" 图标"));

    // 缓存命中时 fetch 同步回调，先绘制首字占位。每张卡独占一个盒子，重建后旧回包
    // 只能写入旧盒。失败时保留首字，换主题时只重绘还在使用的占位。
    auto monogram = [box, name, key, side] {
        QPixmap pm(side * 3, side * 3);
        pm.setDevicePixelRatio(3);
        auto *theme = QWTheme::instance();
        const QWTheme::Role palette[] = { QWTheme::Role::DailyStart, QWTheme::Role::DailyEnd,
                                          QWTheme::Role::Accent, QWTheme::Role::Success };
        pm.fill(theme->color(palette[qHash(key, 0) % 4]).darker(120));
        QPainter painter(&pm);
        QFont font(AppFont::textFamily());
        font.setPixelSize(18);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(box->palette().color(QPalette::HighlightedText));
        QTextBoundaryFinder letters(QTextBoundaryFinder::Grapheme, name);
        painter.drawText(QRect(0, 0, side, side), Qt::AlignCenter, name.left(letters.toNextBoundary()).toUpper());
        painter.end();
        box->setCoverPixmap(pm);
    };
    monogram();
    auto repaint = QObject::connect(QWTheme::instance(), &QWTheme::changed, box, monogram);
    if (!url.isEmpty()) {
        CoverLoader::instance()->fetch(url, {side * 3, side}, box, [guard = QPointer(box), repaint](const QPixmap &pm) {
            if (guard && !pm.isNull()) {
                QObject::disconnect(repaint);
                guard->setCoverPixmap(pm);
            }
        });
    }
    return box;
}

// QLabel 的键盘激活要求文本光标落在锚点内。整行只有一个链接，Tab 聚焦即允许激活。
class RepositoryLink final : public QLabel
{
public:
    RepositoryLink(const QString &repo, const QString &text, QWTheme::Role role, QWidget *parent)
        : QLabel(parent), m_url(QStringLiteral("https://github.com/") + repo), m_role(role)
    {
        setAccessibleName(text);
        setTextFormat(Qt::RichText);
        setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
        setFocusPolicy(Qt::StrongFocus);
        setOpenExternalLinks(true);
        setAccessibleDescription(QStringLiteral("在 GitHub 打开 %1").arg(repo));
        updateLink();
        connect(QWTheme::instance(), &QWTheme::changed, this, &RepositoryLink::updateLink);
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        updateLink();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() != Qt::Key_Return && event->key() != Qt::Key_Enter
            && event->key() != Qt::Key_Space)
            return QLabel::keyPressEvent(event);
        if (event->isAutoRepeat())
            return;
        if (openExternalLinks())
            QDesktopServices::openUrl(QUrl(m_url));
        else
            emit linkActivated(m_url);
    }

private:
    void updateLink()
    {
        // 显示文字省略时仍用完整仓库地址，忽略镜像返回的 html_url。
        const QString name = fontMetrics().elidedText(accessibleName(), Qt::ElideRight, width());
        const auto target = accessibleDescription();
        setToolTip(name != accessibleName() && !target.contains(accessibleName())
                       ? accessibleName() + QLatin1Char('\n') + target : target);
        setText(QStringLiteral("<a href=\"%1\" style=\"color:%2\">%3</a>")
                    .arg(m_url, QWTheme::instance()->colorName(m_role), name.toHtmlEscaped()));
    }

    QString m_url;
    QWTheme::Role m_role;
};

QLabel *identityLine(QWidget *parent, const QString &text, bool title, const QString &repo)
{
    const auto role = title ? QWTheme::Role::Ink : QWTheme::Role::Ink2;
    QLabel *label = nullptr;
    if (isRepository(repo)) {
        label = new RepositoryLink(repo, text, role, parent);
    } else {
        label = new QWElidedLabel(text, parent);
        label->setAccessibleName(text);
    }
    SettingsUi::bindThemeStyle(label, role,
        title ? QStringLiteral("color: %1; font-size: 14px; font-weight: 600;")
              : QStringLiteral("color: %1; font-size: 12px;"));
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}
} // namespace

PluginCard::PluginCard(Kind kind, const QVariantMap &info, QWidget *parent)
    : SettingsUi::Card(parent)
{
    const bool community = kind == Kind::Community;
    const QString repo = kind == Kind::Lyrics ? QString() : info.value("repo").toString().trimmed();
    const QString id = community ? repo : info.value("id").toString();
    QString name = info.value("name").toString().trimmed();
    if (name.isEmpty())
        name = id;
    const QString owner = info.value("owner").toString().trimmed();
    const QString subtitle = kind == Kind::Lyrics ? info.value("subtitle").toString()
                             : community ? (owner.isEmpty() ? repo.section('/', 0, 0) : owner)
                                       : (repo.isEmpty() ? QStringLiteral("来自本机") : repo);
    setAccessibleName(name);
    setAccessibleDescription(subtitle);
    layout()->setContentsMargins(16, 14, 16, 14);
    body()->setSpacing(10);
    m_header = new QHBoxLayout;
    m_header->setSpacing(community ? 10 : 12);
    body()->addLayout(m_header);
    const bool remote = community || (kind == Kind::Lyrics && info.contains("avatar"));
    m_header->addWidget(tile(this, community, name, id, iconUrl(remote, info, repo)));
    auto *identity = new QVBoxLayout;
    identity->setSpacing(2);
    m_header->addLayout(identity, 1);
    auto *title = new QHBoxLayout;
    title->setSpacing(6);
    identity->addLayout(title);
    auto *label = identityLine(this, name, true, community ? repo : QString());
    title->addWidget(label, 1);
    const QString version = info.value("version").toString();
    if (!community && !version.isEmpty()) {
        // 名称与版本相邻，长名优先让出位置。
        label->setMaximumWidth(label->sizeHint().width());
        auto *v = identityLine(this, version.startsWith('v') ? version : "v" + version, false, {});
        v->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        v->setMinimumWidth(0);
        v->setMaximumWidth(90);
        title->addWidget(v);
        title->addStretch();
    }
    auto *sub = new QHBoxLayout;
    identity->addLayout(sub);
    auto *origin = identityLine(this, subtitle, false, community ? QString() : repo);
    sub->setSpacing(6);
    sub->addWidget(origin, 1);
    if (!community && info.value("loggedIn").toBool()) {
        const QString user = info.value("nickname").toString();
        const QString account = user.isEmpty() ? QStringLiteral("已登录") : QStringLiteral("已登录 %1").arg(user);
        origin->setMaximumWidth(origin->fontMetrics().horizontalAdvance(subtitle) + 2);
        sub->addWidget(identityLine(this, "· " + account, false, {}), 1);
        setAccessibleDescription(subtitle + " · " + account);
    }
}

void PluginCard::addPermissions(const QVariantMap &source)
{
    const auto permissions = source.value("permissions").toMap();
    const auto network = permissions.value("network").toStringList();
    const auto process = permissions.value("process").toStringList();
    auto row = [this](const QString &icon, const QString &text) {
        auto *line = new QHBoxLayout;
        line->setSpacing(8);
        auto *glyph = new QWIconWidget(icon, this);
        glyph->setIconSize(14);
        auto *label = SettingsUi::themedLabel({}, QWTheme::Role::Ink2, " font-size: 12px;", this);
        label->setTextFormat(Qt::PlainText);
        label->setText(text);
        label->setWordWrap(true);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        line->addWidget(glyph, 0, Qt::AlignTop);
        line->addWidget(label, 1);
        body()->addLayout(line);
        setAccessibleDescription(accessibleDescription() + " · " + text);
    };
    if (!network.isEmpty())
        row("globe", network.contains("*") ? QStringLiteral("可访问所有网站")
                                           : QStringLiteral("可访问 ") + network.join("、"));
    if (!process.isEmpty())
        row("app-window", (source.value("granted").toBool() ? QStringLiteral("可启动 ")
                                                             : QStringLiteral("申请启动 "))
                          + (process.contains("*") ? QStringLiteral("任意程序") : process.join("、")));
}
