// SPDX-License-Identifier: Apache-2.0

//
// 非 macOS 平台的 WebLoginView 桩：无内嵌实现，create() 返回 nullptr，
// 宿主弹窗退化为"系统浏览器 + 粘贴 Cookie 头"回退（见 WebLoginDialog）。
#include "WebLoginView.h"

#include <QDesktopServices>

bool WebLoginView::embeddedSupported()
{
    return false;
}

WebLoginView *WebLoginView::create(const Request &request, QWidget *parent)
{
    Q_UNUSED(request)
    Q_UNUSED(parent)
    return nullptr;
}

WebLoginView::WebLoginView(const Request &request, QWidget *parent)
    : QWidget(parent)
    , m_request(request)
{
}

void WebLoginView::openExternally()
{
    QDesktopServices::openUrl(m_request.url);
}
