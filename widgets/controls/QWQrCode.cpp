// SPDX-License-Identifier: Apache-2.0

#include "QWQrCode.h"

#include "QWTheme.h"

#include <QFile>
#include <QJSEngine>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>

namespace {

// qrcode.js 在 qrc 里的两处可能落点（qml 模块 URI 前缀 WanMusic）。
QString loadQrcodeJsSource()
{
    for (const QString &path : { QStringLiteral(":/WanMusic/api/qrcode.js"),
                                 QStringLiteral(":/api/qrcode.js") }) {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly))
            return QString::fromUtf8(f.readAll());
    }
    qWarning() << "[qrcode] qrcode.js resource not found";
    return QString();
}

// QRCode.qrcode(text, ecl) 返回二维数组 modules[row][col]（true=暗）。
QList<QList<bool>> evalQrcode(const QString &jsSource, const QString &text)
{
    QList<QList<bool>> out;
    QJSEngine engine;
    const QJSValue result = engine.evaluate(jsSource, QStringLiteral("qrcode.js"));
    if (result.isError()) {
        qWarning() << "[qrcode] script eval failed:" << result.toString();
        return out;
    }
    QJSValue global = engine.globalObject();
    const QJSValue fn = global.property(QStringLiteral("qrcode"));
    if (!fn.isCallable()) {
        qWarning() << "[qrcode] qrcode() entry not found";
        return out;
    }
    const QJSValue matrix = fn.call(QJSValueList{ engine.toScriptValue(text),
                                                  engine.toScriptValue(QStringLiteral("M")) });
    if (!matrix.isArray()) {
        qWarning() << "[qrcode] non-array result";
        return out;
    }
    const int len = matrix.property(QStringLiteral("length")).toInt();
    out.reserve(len);
    for (int r = 0; r < len; ++r) {
        const QJSValue rowVal = matrix.property(r);
        QList<bool> row;
        const int cols = rowVal.property(QStringLiteral("length")).toInt();
        row.reserve(cols);
        for (int c = 0; c < cols; ++c)
            row.append(rowVal.property(c).toBool());
        out.append(row);
    }
    return out;
}

} // namespace

QWQrCode::QWQrCode(QWidget *parent)
    : QWidget(parent)
{
    setFixedSize(200, 200);
}

QList<QList<bool>> QWQrCode::generate(const QString &text)
{
    const QString js = loadQrcodeJsSource();
    if (js.isEmpty())
        return {};
    return evalQrcode(js, text);
}

void QWQrCode::setQrText(const QString &text)
{
    if (text == m_text)
        return;
    m_text = text;
    m_modules = generate(text);
    m_valid = !m_modules.isEmpty();
    update();
}

void QWQrCode::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QWTheme *t = QWTheme::instance();
    // 扫码需要稳定对比度，始终使用白底黑码。
    QPainterPath path;
    path.addRoundedRect(rect(), 8, 8);
    p.fillPath(path, QColor(0xff, 0xff, 0xff));
    if (!m_valid) {
        p.setPen(t->color(QWTheme::Role::Ink2));
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("二维码生成失败"));
        return;
    }
    const int n = m_modules.size();
    const int quiet = 8;   // 静区像素
    const int cellW = (width() - quiet * 2) / n;
    const int cellH = (height() - quiet * 2) / n;
    const int cell = qMin(cellW, cellH);
    if (cell <= 0)
        return;
    const int offsetX = (width() - cell * n) / 2;
    const int offsetY = (height() - cell * n) / 2;
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x1a, 0x1a, 0x1a));
    for (int r = 0; r < n; ++r) {
        for (int c = 0; c < n; ++c) {
            if (m_modules[r][c])
                p.drawRect(offsetX + c * cell, offsetY + r * cell, cell - 1, cell - 1);
        }
    }
}
