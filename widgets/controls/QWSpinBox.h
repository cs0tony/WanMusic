// SPDX-License-Identifier: Apache-2.0

// 数值输入框供设置页编辑离散数值，支持步进和直接输入。
#ifndef WANMUSIC_CONTROLS_QWSPINBOX_H
#define WANMUSIC_CONTROLS_QWSPINBOX_H

#include <QLineEdit>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QWidget>

class QWSpinBox final : public QWidget
{
    Q_OBJECT
public:
    explicit QWSpinBox(QWidget *parent = nullptr);

    int value() const { return m_value; }
    void setValue(int v);   // clamp 后提交（不触发时值相同不重发）
    void setRange(int minimum, int maximum);
    void setStep(int step) { m_step = qMax(1, step); }
    void setSuffix(const QString &suffix) { m_suffix = suffix; update(); }

    QSize sizeHint() const override { return { 120, 30 }; }

signals:
    void valueChanged(int v);

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void stepBy(int delta);
    QRect minusRect() const;
    QRect plusRect() const;
    void layoutEdit();

    QLineEdit *m_edit = nullptr;
    QTimer m_repeat;          // 长按连发（首拍 400ms，其后 70ms）
    int m_minimum = 0;
    int m_maximum = 100;
    int m_step = 1;
    int m_value = 0;
    QString m_suffix;
    int m_hoverBtn = 0;       // 0 无 / -1 减钮 / +1 加钮
    int m_pressedBtn = 0;
};

#endif // WANMUSIC_CONTROLS_QWSPINBOX_H
