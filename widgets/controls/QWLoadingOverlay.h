// SPDX-License-Identifier: Apache-2.0

// 加载层随宿主调整大小，不参与布局。加载期间以 30fps 绘制旋转弧线，空闲时透明。
#ifndef WANMUSIC_CONTROLS_QWLOADINGOVERLAY_H
#define WANMUSIC_CONTROLS_QWLOADINGOVERLAY_H

#include <QTimer>
#include <QWidget>

class QWLoadingOverlay final : public QWidget
{
    Q_OBJECT
public:
    // host = 覆盖的宿主（构造即铺满其 rect 并安装 resize 跟随）
    explicit QWLoadingOverlay(QWidget *host);

    void setLoading(bool on);
    bool isLoading() const { return m_loading; }
    void setInset(int px);        // 弧线盒相对宿主内缩（默认 7，40px 封面基准）
    void setStrokeWidth(qreal w); // 弧线笔宽（默认 2.4）

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    bool m_loading = false;
    qreal m_angle = 0;   // 每帧旋转 6°，每秒 180°。
    int m_inset = 7;
    qreal m_stroke = 2.4;
    QTimer m_tick;
};

#endif // WANMUSIC_CONTROLS_QWLOADINGOVERLAY_H
