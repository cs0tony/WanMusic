// SPDX-License-Identifier: Apache-2.0

// macOS 使用临时 WKWebView 会话，监视目标域，所需 Cookie 到齐后回调。
// 不支持内嵌浏览器的平台返回空指针，由宿主提供外部浏览器入口。
#ifndef WANMUSIC_SHELL_LOGIN_WEBLOGINVIEW_H
#define WANMUSIC_SHELL_LOGIN_WEBLOGINVIEW_H

#include <QList>
#include <QStringList>
#include <QUrl>
#include <QWidget>

class QNetworkCookie;

class WebLoginView : public QWidget
{
    Q_OBJECT
public:
    struct Request
    {
        QUrl url;                  // 登录页
        QString userAgent;         // 插件要求的 UA（可空）
        QStringList untilCookies;  // 等待出现的 cookie 名（空=手动"完成登录"）
        QString captureHost;       // 抓取 cookie 的域（cookiesOf URL 的 host）
    };

    // 平台是否支持内嵌（macOS = WebKit 可用）
    static bool embeddedSupported();
    // 不支持时返回 nullptr（宿主走粘贴回退）
    static WebLoginView *create(const Request &request, QWidget *parent);

    virtual void start() = 0;   // 装载登录页
    void openExternally();      // 系统浏览器兜底/辅助
    // 平台实现回调导航结果的统一入口（对 captureReady 同级）
    void emitViewLoadFinished(bool ok);
    // 手动捕获（until 为空时由"完成登录"触发）；无实现时为 no-op
    virtual void emitCapture() {}

signals:
    // 捕获到 cookie 头（"n=v; n2=v2"，与 api.sourceWebSignIn 的 cookie 域一致）
    void captureReady(const QString &cookieHeader);
    void loadFinished(bool ok);

protected:
    explicit WebLoginView(const Request &request, QWidget *parent = nullptr);
    Request m_request;
};

#endif // WANMUSIC_SHELL_LOGIN_WEBLOGINVIEW_H
