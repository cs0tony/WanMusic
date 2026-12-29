// SPDX-License-Identifier: Apache-2.0

// 网页登录优先使用内嵌浏览器。不可用时支持系统浏览器与手动粘贴 Cookie。
// 取消时通过 SourceCatalog.dismissWebSignIn 通知音源。
#ifndef WANMUSIC_SHELL_LOGIN_WEBLOGINDIALOG_H
#define WANMUSIC_SHELL_LOGIN_WEBLOGINDIALOG_H

#include "QWDialogs.h"

#include <QVariantMap>

// ask = api.sourceWebSignInAsk 载荷 {id, requestId, url, cookies, userAgent, until}
class WebLoginDialog final : public QWDialog
{
    Q_OBJECT
public:
    explicit WebLoginDialog(const QVariantMap &ask, QWidget *parent = nullptr);

private:
    bool matchesRequest() const;
    void reply(const QString &cookieHeader = {});
    void closeEvent(QCloseEvent *event) override;

    QVariantMap m_ask;
    class QWLineEdit *m_pasteBox = nullptr;
    class QLabel *m_status = nullptr;
    bool m_finished = false;
};

#endif // WANMUSIC_SHELL_LOGIN_WEBLOGINDIALOG_H
