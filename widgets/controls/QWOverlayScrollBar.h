// SPDX-License-Identifier: Apache-2.0

// 滚动条覆盖视口，不占布局宽度。仅在内容溢出时显示。
// 滑块宽 6px，两侧各留 2px 命中区。滚动、悬停或拖动时显示，
// 静止 450ms 后用 200ms 线性淡出。
// 在 viewport 或滚动区边缘绘制滑块，保留原生 QScrollBar 的范围、数值和信号。
// 提供透明度、滑块位置和挂接状态，便于检查时序与拖动映射。
#ifndef WANMUSIC_CONTROLS_QWOVERLAYSCROLLBAR_H
#define WANMUSIC_CONTROLS_QWOVERLAYSCROLLBAR_H

#include <QEasingCurve>
#include <QPointer>
#include <QPropertyAnimation>
#include <QTimer>
#include <QWidget>

class QAbstractScrollArea;
class QScrollBar;

class QWOverlayScrollBar final : public QWidget
{
    Q_OBJECT
    // 显影系数（0=全隐 1=满显）：浮现/淡出时序断言与绘制共用
    Q_PROPERTY(qreal overlayOpacity READ overlayOpacity
               WRITE setOverlayOpacity NOTIFY overlayOpacityChanged)
public:
    // bar = 被替代的原生滚动条（逻辑对象保留，policy 由 attach 置 AlwaysOff）
    QWOverlayScrollBar(QScrollBar *bar, QWidget *parent);

    // —— 统一附着 API ——
    // 隐藏原生条（policy=AlwaysOff，零布局宽度）并在 viewport 上挂 overlay。
    // 幂等：同 host 同向重复 attach 为 no-op。orientation 缺省只接管纵向
    static void attach(QAbstractScrollArea *area,
                       Qt::Orientation orientation = Qt::Vertical);
    // 当列表通过 setViewportMargins 留出左右空白，命中条与滚轮仍应贴外框。
    static void attachToFrame(QAbstractScrollArea *area);
    static bool isAttached(const QAbstractScrollArea *area,
                           Qt::Orientation orientation = Qt::Vertical);
    // 驱动/探针取用（未挂返回 nullptr）
    static QWOverlayScrollBar *attachedBar(const QAbstractScrollArea *area,
                                           Qt::Orientation orientation = Qt::Vertical);
    // 全实例枚举（驱动恒定间距断言的面上采样用）
    static QList<QWOverlayScrollBar *> instances();

    Qt::Orientation orientation() const { return m_orient; }
    qreal overlayOpacity() const { return m_opacity; }
    void setOverlayOpacity(qreal o);
    // thumb 矩形（本 widget 局部逻辑坐标；驱动拖拽换算断言基准）
    QRect thumbRect() const;

    static constexpr int kFadeDelayMs = 450;   // PauseAnimation 450
    static constexpr int kFadeMs = 200;        // NumberAnimation 200
    static constexpr int kThickness = 10;      // thumb 6 + padding 2×2
    static constexpr int kThumb = 6;
    static constexpr int kPad = 2;
    static constexpr int kMinThumb = 30;       // 现行 QSS min-height 30 观感下限

signals:
    void overlayOpacityChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    void reposition();
    void wake();
    void scheduleFade();    // 指针在外且松手后：450ms 延迟 + 200ms 淡出
    void dismiss();         // 视口隐藏或不再溢出：立即撤销命中及交互状态
    void syncVisible();     // opacity 0 ↔ hide（不可见时不拦内容命中）
    bool scrollable() const;
    int trackLen() const;
    int thumbLenValue() const;
    int thumbPosValue() const;      // thumb 顶点（本 widget 坐标）
    int maxThumbPos() const;
    int valueFromThumbPos(int pos) const;
    QColor thumbColor() const;

    QPointer<QWidget> m_viewport;
    QScrollBar *m_bar;
    Qt::Orientation m_orient;
    qreal m_opacity = 0.0;
    bool m_pressed = false;
    bool m_viewportHovered = false;
    bool m_hovered = false;   // 仅条本身，控制加深色
    int m_dragOffset = 0;
    QTimer m_fadeDelay;
    QPropertyAnimation *m_fade = nullptr;
    static QList<QPointer<QWOverlayScrollBar>> s_instances;
};

#endif // WANMUSIC_CONTROLS_QWOVERLAYSCROLLBAR_H
