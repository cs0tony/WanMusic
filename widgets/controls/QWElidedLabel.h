// SPDX-License-Identifier: Apache-2.0

#ifndef WANMUSIC_CONTROLS_QWELIDEDLABEL_H
#define WANMUSIC_CONTROLS_QWELIDEDLABEL_H

#include <QLabel>

// 单行纯文本。QLabel::text() 始终是全文，只有绘制时省略。
// 多行、富文本链接、需要选中复制的字段继续使用 QLabel。
class QWElidedLabel final : public QLabel
{
    Q_OBJECT
public:
    explicit QWElidedLabel(QWidget *parent = nullptr);
    QWElidedLabel(const QString &text, QWidget *parent = nullptr);

    void setCenterInk(bool enabled) { m_centerInk = enabled; update(); }
    void setElideMode(Qt::TextElideMode mode);
    QString displayText() const;
    bool isElided() const;
    QSize minimumSizeHint() const override;
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QRect textRect() const;
    bool m_centerInk = false;
    Qt::TextElideMode m_mode = Qt::ElideRight;
};

#endif // WANMUSIC_CONTROLS_QWELIDEDLABEL_H
