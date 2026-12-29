// SPDX-License-Identifier: Apache-2.0

//
// macOS 内嵌 WebView 实现：WKWebView（系统 WebKit，零包体代价，ARC）。
// ephemeral（nonPersistentDataStore）登录会话；WKHTTPCookieStore 观察目标域
// cookie，until 名单齐备即自动回传捕获头（QtWidgets 壳承载 NSView）。
#import <AppKit/AppKit.h>
#import <WebKit/WebKit.h>

#include "WebLoginView.h"

#include <QDesktopServices>
#include <QResizeEvent>
#include <QTimer>
#include <memory>

// ObjC 桥：cookie 变化 / 导航结束 → C++
@interface QWCookieWatcher : NSObject <WKHTTPCookieStoreObserver, WKNavigationDelegate>
@property (nonatomic, readonly) void *owner;
@property (nonatomic, readonly) std::shared_ptr<std::atomic_bool> alive;
- (instancetype)initWithOwner:(void *)owner
                        alive:(std::shared_ptr<std::atomic_bool>)alive;
@end

class WebLoginViewMac final : public WebLoginView
{
public:
    WebLoginViewMac(const Request &request, QWidget *parent);
    ~WebLoginViewMac() override;
    void start() override;
    void emitCapture();   // 手动"完成登录"（until 为空时用）
    void pumpCookies();   // ObjC 桥直呼（cookie 变化泵）

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void adoptFrame();
    void assemble(NSArray<NSHTTPCookie *> *cookies);

    WKWebView *m_web = nullptr;
    WKWebsiteDataStore *m_store = nullptr;
    QTimer *m_pump = nullptr;   // cookie store 轮询（观察器时序兜底）
    QWCookieWatcher *m_watcher = nullptr;
    QString m_lastHeader;   // 最近一次完整 cookie 头（手动捕获用）
    // 存活哨兵：getAllCookies 回调块可能晚于析构到达
    std::shared_ptr<std::atomic_bool> m_alive;
};

@implementation QWCookieWatcher
- (instancetype)initWithOwner:(void *)owner
                        alive:(std::shared_ptr<std::atomic_bool>)alive
{
    self = [super init];
    if (self) {
        _owner = owner;
        _alive = alive;
    }
    return self;
}

- (void)cookiesDidChangeInHTTPCookieStore:(WKHTTPCookieStore *)store
{
    Q_UNUSED(store)
    if (!_alive || _alive->load())
        return;
    static_cast<WebLoginViewMac *>(_owner)->pumpCookies();
}

- (void)webView:(WKWebView *)webView didFinishNavigation:(WKNavigation *)navigation
{
    Q_UNUSED(webView)
    Q_UNUSED(navigation)
    if (_alive && !_alive->load())
        static_cast<WebLoginView *>(_owner)->emitViewLoadFinished(true);
}

// 仅回环地址的本地登录页允许自签证书，其他站点使用系统信任链。
- (void)webView:(WKWebView *)webView
    didReceiveAuthenticationChallenge:(NSURLAuthenticationChallenge *)challenge
                  completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition,
                                              NSURLCredential *))completionHandler
{
    NSString *host = challenge.protectionSpace.host;
    BOOL loopback = [host isEqualToString:@"127.0.0.1"]
        || [host isEqualToString:@"localhost"];
    if (loopback
        && challenge.protectionSpace.authenticationMethod
            == NSURLAuthenticationMethodServerTrust) {
        SecTrustRef trust = challenge.protectionSpace.serverTrust;
        NSURLCredential *cred = [NSURLCredential credentialForTrust:trust];
        completionHandler(NSURLSessionAuthChallengeUseCredential, cred);
        return;
    }
    completionHandler(NSURLSessionAuthChallengePerformDefaultHandling, nil);
}

- (void)webView:(WKWebView *)webView
    didFailNavigation:(WKNavigation *)navigation
            withError:(NSError *)error
{
    Q_UNUSED(webView)
    Q_UNUSED(navigation)
    Q_UNUSED(error)
    if (_alive && !_alive->load())
        static_cast<WebLoginView *>(_owner)->emitViewLoadFinished(false);
}
@end

namespace {
// 域匹配：cookie 域对 captureHost 做后缀匹配（大小写不敏感；点前缀容错）
bool domainMatches(NSString *cookieDomain, const QString &host)
{
    if (!cookieDomain || host.isEmpty())
        return false;
    QString d = QString::fromNSString(cookieDomain).toLower();
    const QString h = host.toLower();
    if (d.startsWith(QLatin1Char('.')))
        d.remove(0, 1);
    return h == d || h.endsWith(QLatin1Char('.') + d) || d.endsWith(QLatin1Char('.') + h);
}
} // namespace

WebLoginView::WebLoginView(const Request &request, QWidget *parent)
    : QWidget(parent)
    , m_request(request)
{
}

WebLoginView *WebLoginView::create(const Request &request, QWidget *parent)
{
    return new WebLoginViewMac(request, parent);
}

bool WebLoginView::embeddedSupported()
{
    return true;
}

void WebLoginView::openExternally()
{
    QDesktopServices::openUrl(m_request.url);
}

void WebLoginView::emitViewLoadFinished(bool ok)
{
    emit loadFinished(ok);
}

WebLoginViewMac::WebLoginViewMac(const Request &request, QWidget *parent)
    : WebLoginView(request, parent)
    , m_alive(std::make_shared<std::atomic_bool>(false))
{
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_DontCreateNativeAncestors);

    WKWebViewConfiguration *config = [[WKWebViewConfiguration alloc] init];
    // 临时会话的 Cookie 随登录窗口关闭释放。
    m_store = [WKWebsiteDataStore nonPersistentDataStore];
    config.websiteDataStore = m_store;
    m_web = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 640, 480)
                               configuration:config];
    if (!m_request.userAgent.isEmpty())
        m_web.customUserAgent = m_request.userAgent.toNSString();

    NSView *host = (__bridge NSView *)reinterpret_cast<void *>(winId());
    [host addSubview:m_web];
    [m_web setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];

    m_watcher = [[QWCookieWatcher alloc] initWithOwner:this alive:m_alive];
    [m_store.httpCookieStore addObserver:m_watcher];
    m_web.navigationDelegate = m_watcher;
    adoptFrame();

    // cookie 观察器时序兜底：导航响应 Set-Cookie 的变更通知可能早到/晚到，
    // 700ms 节流泵直读 cookie store，捕获到 until 名单即自停
    m_pump = new QTimer(this);
    m_pump->setInterval(700);
    connect(m_pump, &QTimer::timeout, this, [this] { pumpCookies(); });
}

WebLoginViewMac::~WebLoginViewMac()
{
    m_alive->store(true);
    if (m_pump) {
        m_pump->stop();
        m_pump = nullptr;
    }
    if (m_web) {
        [m_store.httpCookieStore removeObserver:m_watcher];
        m_web.navigationDelegate = nil;
        [m_web removeFromSuperview];
        m_web = nullptr;
    }
    m_watcher = nullptr;
}

void WebLoginViewMac::start()
{
    if (!m_web)
        return;
    if (m_pump)
        m_pump->start();
    NSURL *url = [NSURL URLWithString:m_request.url.toString().toNSString()];
    if (!url)
        return;
    [m_web loadRequest:[NSURLRequest requestWithURL:url]];
}

void WebLoginViewMac::emitCapture()
{
    if (m_pump)
        m_pump->stop();
    if (!m_lastHeader.isEmpty()) {
        if (m_pump)
            m_pump->stop();
        emit captureReady(m_lastHeader);
    }
}

void WebLoginViewMac::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    adoptFrame();
}

void WebLoginViewMac::adoptFrame()
{
    if (!m_web)
        return;
    const QSize s = size();
    [m_web setFrame:NSMakeRect(0, 0, s.width(), s.height())];
}

void WebLoginViewMac::pumpCookies()
{
    if (!m_web)
        return;
    WKHTTPCookieStore *store = m_store.httpCookieStore;
    const std::shared_ptr<std::atomic_bool> alive = m_alive;
    WebLoginViewMac *self_ = this;
    [store getAllCookies:^(NSArray<NSHTTPCookie *> *cookies) {
        if (alive->load())
            return;   // 已析构
        self_->assemble(cookies);
    }];
}

void WebLoginViewMac::assemble(NSArray<NSHTTPCookie *> *cookies)
{
    const QString host = m_request.captureHost.isEmpty()
        ? m_request.url.host() : m_request.captureHost;
    QStringList pairs;
    QSet<QString> names;
    for (NSHTTPCookie *cookie in cookies) {
        if (!domainMatches(cookie.domain, host))
            continue;
        const QString name = QString::fromNSString(cookie.name);
        pairs << name + QLatin1Char('=') + QString::fromNSString(cookie.value);
        names.insert(name);
    }
    m_lastHeader = pairs.join(QStringLiteral("; "));

    // until 名单齐备 → 自动回传（api.sourceWebSignIn 的 cookie 域）
    if (!m_request.untilCookies.isEmpty()) {
        for (const QString &need : m_request.untilCookies) {
            if (!names.contains(need))
                return;   // 还差
        }
    }
    if (!m_lastHeader.isEmpty()) {
        if (m_pump)
            m_pump->stop();
        emit captureReady(m_lastHeader);
    }
}
