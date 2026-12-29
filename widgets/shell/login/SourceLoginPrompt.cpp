// SPDX-License-Identifier: Apache-2.0
#include "SourceLoginPrompt.h"

#include "api/SourceCatalog.h"
#include "widgets/controls/QWQrCode.h"
#include "widgets/controls/QWTheme.h"

SourceLoginPrompt::SourceLoginPrompt(const QString &sourceId, QWidget *parent)
    : QWDialog(parent), m_sourceId(sourceId), m_hint(new QLabel(this))
{
    setTitle(QStringLiteral("登录 · %1").arg(SourceCatalog::instance()->sourceName(sourceId)));
    m_hint->setTextFormat(Qt::PlainText);
    m_hint->setWordWrap(true);
    contentLayout()->addWidget(m_hint);
    setConfirmOnly(QStringLiteral("知道了"));
}

void SourceLoginPrompt::updatePrompt(const QString &qr, const QString &text)
{
    if (!qr.isEmpty()) {
        if (!m_qr) {
            m_qr = new QWQrCode(this);
            contentLayout()->insertWidget(0, m_qr, 0, Qt::AlignCenter);
            m_hint->setAlignment(Qt::AlignCenter);
            setCancelOnly(QStringLiteral("取消"));
        }
        m_qr->setQrText(qr);
    }
    const auto role = m_qr ? QWTheme::Role::Ink2 : QWTheme::Role::Ink;
    m_hint->setStyleSheet(QStringLiteral("color: %1;").arg(QWTheme::instance()->colorName(role)));
    if (!text.isEmpty())
        m_hint->setText(text);
    else if (m_qr)
        m_hint->setText(QStringLiteral("用 %1 App 扫码登录")
                            .arg(SourceCatalog::instance()->sourceName(m_sourceId)));
    else
        m_hint->setText(QStringLiteral("音源请求登录。"));
    adjustSize();
}

void SourceLoginPrompt::finish()
{
    if (!m_finished) {
        m_finished = true;
        close();
    }
}

void SourceLoginPrompt::closeEvent(QCloseEvent *event)
{
    // 取消、Esc 和系统关窗同义。纯消息确认和登录自然结束均不反向取消。
    const bool cancel = m_qr && !m_finished;
    m_finished = true;
    QWDialog::closeEvent(event);
    if (cancel)
        SourceCatalog::instance()->abortSignIn(m_sourceId);
}
