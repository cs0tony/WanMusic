// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "widgets/controls/QWDialogs.h"

class QWQrCode;

// A source may send a message, then a QR, then more scan status messages.
class SourceLoginPrompt final : public QWDialog
{
public:
    explicit SourceLoginPrompt(const QString &sourceId, QWidget *parent);
    QString sourceId() const { return m_sourceId; }
    void updatePrompt(const QString &qr, const QString &text);
    void finish();

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    const QString m_sourceId;
    QLabel *m_hint;
    QWQrCode *m_qr = nullptr;
    bool m_finished = false;
};
