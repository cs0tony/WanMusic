// SPDX-License-Identifier: Apache-2.0

// 通过 QJSEngine 调用 api/qrcode.js 生成模块矩阵，再由 QPainter 绘制登录二维码。
#ifndef WANMUSIC_CONTROLS_QWQRCODE_H
#define WANMUSIC_CONTROLS_QWQRCODE_H

#include <QWidget>

class QWQrCode final : public QWidget
{
    Q_OBJECT
public:
    explicit QWQrCode(QWidget *parent = nullptr);

    void setQrText(const QString &text);

    // 纯函数便捷入口：text → 黑块矩阵（生成失败返回空矩阵）。
    static QList<QList<bool>> generate(const QString &text);

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QString m_text;
    QList<QList<bool>> m_modules;
    bool m_valid = false;
};

#endif // WANMUSIC_CONTROLS_QWQRCODE_H
