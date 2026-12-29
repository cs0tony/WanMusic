// SPDX-License-Identifier: Apache-2.0

#include "WebLoginDialog.h"

#include "WebLoginView.h"
#include "QWSliders.h"
#include "QWTheme.h"
#include "QWWidgets.h"
#include "api/SourceCatalog.h"

#include <QDesktopServices>
#include <QLabel>
#include <QUrl>
#include <QVBoxLayout>

namespace {
// until 名单：ask.until = 插件等待的 cookie 名数组（可缺省）
QStringList untilList(const QVariantMap &ask)
{
    QStringList names;
    for (const QVariant &v : ask.value(QStringLiteral("until")).toList())
        names << v.toString();
    return names;
}

// cookiesOf：抓取域（缺省=登录页 host）
QString captureHost(const QVariantMap &ask)
{
    const QUrl of(ask.value(QStringLiteral("cookiesOf")).toString());
    return of.isValid() ? of.host() : QString();
}
} // namespace

WebLoginDialog::WebLoginDialog(const QVariantMap &ask, QWidget *parent)
    : QWDialog(parent)
{
    m_ask = ask;
    // 新询问先替换全局载荷，再通知开窗。旧窗须在延迟析构前立即作废。
    connect(SourceCatalog::instance(), &SourceCatalog::webSignInAskChanged, this, [this] {
        if (!m_finished && !matchesRequest()) {
            m_finished = true;
            close();
        }
    });
    connect(this, &QWDialog::rejected, this, [this] { reply(); });
    const QString id = ask.value(QStringLiteral("id")).toString();
    const QString name = SourceCatalog::instance()->sourceName(id);
    setTitle(QStringLiteral("网页登录 · %1").arg(name.isEmpty() ? id : name));

    auto *hint = new QLabel(QStringLiteral("请在内嵌浏览器完成登录；"
                                           "登录态 cookie 只在本次会话有效（ephemeral）。"), this);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: %1;")
                            .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
    contentLayout()->addWidget(hint);

    // —— 内嵌浏览器（mac：WKWebView；不支持时退化为粘贴回退）——
    WebLoginView::Request request;
    request.url = QUrl(ask.value(QStringLiteral("url")).toString());
    request.userAgent = ask.value(QStringLiteral("userAgent")).toString();
    request.untilCookies = untilList(ask);
    request.captureHost = captureHost(ask);

    if (WebLoginView::embeddedSupported()) {
        auto *view = WebLoginView::create(request, this);
        setFixedWidth(740);
        view->setMinimumSize(320, 400);
        contentLayout()->addWidget(view);
        m_status = new QLabel(this);
        m_status->setStyleSheet(QStringLiteral("color: %1;")
                                    .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
        contentLayout()->addWidget(m_status);
        connect(view, &WebLoginView::loadFinished, this, [this](bool ok) {
            qInfo() << "[weblogin] view loadFinished" << ok;
            if (m_status)
                m_status->setText(ok ? QStringLiteral("登录页已装载，等待 cookie…")
                                     : QStringLiteral("登录页装载失败，可用下方按钮换系统浏览器。"));
        });
        qInfo() << "[weblogin] embedded view created, url" << request.url.toString();
        // cookie 齐备（或手动捕获）→ 回填守护进程
        connect(view, &WebLoginView::captureReady, this, &WebLoginDialog::reply);
        view->start();   // 装载登录页（WKWebView loadRequest）
        setButtons(QStringLiteral("完成登录"), QStringLiteral("取消登录"));
        // until 为空时由用户点"完成登录"手动捕获；非空时按钮等效手动兜底
        connect(this, &QWDialog::accepted, view, [view] { view->emitCapture(); });
    } else {
        // —— 回退：系统浏览器打开 + 手动粘贴 Cookie 头 ——
        auto *fallback = new QLabel(QStringLiteral("本平台无内嵌浏览器：点击「打开登录页」"
                                                   "用系统浏览器完成登录后，从浏览器开发工具"
                                                   "复制 Cookie 头粘贴到下方。"), this);
        fallback->setWordWrap(true);
        fallback->setStyleSheet(QStringLiteral("color: %1;")
                                    .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
        contentLayout()->addWidget(fallback);
        auto *openBtn = QWButton::primary(QStringLiteral("打开登录页"), this);
        connect(openBtn, &QPushButton::clicked, this, [this] {
            QDesktopServices::openUrl(QUrl(m_ask.value(QStringLiteral("url")).toString()));
        });
        contentLayout()->addWidget(openBtn, 0, Qt::AlignLeft);
        m_pasteBox = new QWLineEdit(this);
        m_pasteBox->setPlaceholderText(QStringLiteral("Cookie 头：name=value; name2=value2"));
        contentLayout()->addWidget(m_pasteBox);
        setButtons(QStringLiteral("提交 Cookie"), QStringLiteral("取消登录"));
        connect(this, &QWDialog::accepted, this, [this] {
            reply(m_pasteBox->text().trimmed());
        });
    }
}

bool WebLoginDialog::matchesRequest() const
{
    const QVariantMap current = SourceCatalog::instance()->webSignInAsk();
    const QString id = m_ask.value(QStringLiteral("id")).toString();
    const QString request = m_ask.value(QStringLiteral("requestId")).toString();
    return !id.isEmpty() && !request.isEmpty()
        && id == current.value(QStringLiteral("id")).toString()
        && request == current.value(QStringLiteral("requestId")).toString();
}

void WebLoginDialog::reply(const QString &cookieHeader)
{
    if (m_finished)
        return;
    m_finished = true; // 应答会同步触发 webSignInAskChanged
    if (!matchesRequest())
        return;
    if (cookieHeader.isEmpty()) {
        SourceCatalog::instance()->dismissWebSignIn();
        return;
    }
    qInfo() << "[weblogin] cookie captured, submitting" << m_ask.value("id")
            << "header-len" << cookieHeader.size();
    SourceCatalog::instance()->resolveWebSignInCookie(cookieHeader);
    QWTip::show(QStringLiteral("登录 Cookie 已回填，等待音源确认…"), 0);
    close();
}

void WebLoginDialog::closeEvent(QCloseEvent *event)
{
    // 直接关窗或“完成登录”同步捕获为空时，仍需结束插件等待。
    reply();
    QWDialog::closeEvent(event);
}
