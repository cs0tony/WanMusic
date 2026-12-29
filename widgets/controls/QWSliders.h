// SPDX-License-Identifier: Apache-2.0

// 进度条点击或拖动只在松手时跳转一次，键盘步进即时生效。
// 音量浮窗悬停 320ms 后打开，离开按钮和浮窗后延迟 200ms 关闭。点击可保持打开。
#ifndef WANMUSIC_CONTROLS_QWSLIDERS_H
#define WANMUSIC_CONTROLS_QWSLIDERS_H

#include "QWPopup.h"

#include <QSlider>
#include <QWidget>
#include <QTimer>

class QWButton;
class QWVolumePopup;

// 播放进度条：自绘 + 松手才 seek
class QWProgressSlider : public QWidget
{
    Q_OBJECT
    Q_PROPERTY(qint64 durationMs READ durationMs WRITE setDurationMs NOTIFY durationChanged)
    Q_PROPERTY(qint64 positionMs READ positionMs WRITE setPositionMs NOTIFY positionChanged)
    Q_PROPERTY(qreal handleScale READ handleScale WRITE setHandleScale NOTIFY handleScaleChanged FINAL)

public:
    explicit QWProgressSlider(QWidget *parent = nullptr);

    qint64 durationMs() const { return m_duration; }
    qint64 positionMs() const { return m_position; }
    void setDurationMs(qint64 ms);
    void setPositionMs(qint64 ms);
    void setEnabledOnMedia(bool on);
    qreal handleScale() const { return m_handleScale; }
    void setHandleScale(qreal v) { m_handleScale = v; emit handleScaleChanged(); update(); }

    // 时间格式化回调（由宿主注入 Playback::fmt，控件不依赖单例）
    using Formatter = std::function<QString(qint64)>;
    void setFormatter(Formatter fmt) { m_fmt = std::move(fmt); }

signals:
    void seekRequested(qint64 ms);   // 松手一次（含点击）；键盘步进也即时走这里
    void positionChanged(qint64);
    void durationChanged(qint64);
    void handleScaleChanged();

protected:
    void paintEvent(QPaintEvent *event) override;
    QSize minimumSizeHint() const override { return { 60, 24 }; }
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    bool event(QEvent *event) override;   // tooltip 关闭（气泡替代）

private:
    qreal ratioAt(const QPoint &pos) const;
    QString timeTextAt(qint64 ms) const;
    void emitSeek(qint64 ms);
    void updateGeometryFlags();
    void animateHandle(qreal target);   // 140ms OutCubic 缩放过渡

    qint64 m_duration = 0;
    qint64 m_position = 0;
    qint64 m_pendingSeekMs = -1;   // 拖动中的目标（松手一次 seek）
    bool m_hovered = false;
    bool m_pressed = false;
    qreal m_hoverRatio = 0;
    qreal m_handleScale = 1.0;     // 手柄按压缩放（动画驱动）
    Formatter m_fmt;

public:
    // 返回手柄的逻辑像素边界，包含描边。
    QRectF handleRect() const;
};

// 水平和竖直滑杆共用绘制逻辑，保留 QSlider 的值和拖动信号。
class QWSlider : public QSlider
{
    Q_OBJECT
    Q_PROPERTY(qreal handleScale READ handleScale WRITE setHandleScale)
public:
    explicit QWSlider(Qt::Orientation orientation, QWidget *parent = nullptr);
    qreal handleScale() const { return m_handleScale; }
    void setHandleScale(qreal v) { m_handleScale = v; update(); }

    // 返回手柄的逻辑像素边界，包含描边。
    QRectF handleRect() const;

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    qreal valueFraction() const;              // 值→0..1（min 端起算）
    QPointF ballCenter() const;               // 手柄圆心（行程让位映射）
    void setValueFromPos(const QPoint &pos);  // 点击/拖动跳位（映射与绘制同源）

    bool m_hovered = false;
    qreal m_handleScale = 1.0;
};

// 音量滑杆：0..1 值域（Playback::volume 同域），与普通滑条一样不接管滚轮。
class QWVolumeSlider : public QWSlider
{
    Q_OBJECT
public:
    explicit QWVolumeSlider(QWidget *parent = nullptr);
};

// 音量浮窗在宿主内绘制，拖动窗口或点击外部时关闭，锚点按钮可再次切换。
class QWVolumePopup : public QWPopup
{
    Q_OBJECT
public:
    // anchor：播放条上的音量钮；popup 由宿主侧直接使用
    QWVolumePopup(QWidget *anchor, QWidget *parent = nullptr);

    void setSlider(QWVolumeSlider *slider);   // 宿主注入其滑杆（内容自定义）

    // 内置静音按钮，状态由播放条同步。
    void setMuteHandlers(std::function<bool()> mutedProvider, std::function<void()> onToggle);
    void refreshMuteIcon();

    // 悬停打开节奏：enter 320ms 自动开；点击立即开并切换常开态
    void anchorHovered();
    void anchorLeft();
    void anchorClicked();

    bool pinned() const { return m_pinned; }

signals:
    void visibleChanged2(bool visible);

protected:
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    // 拖出后松手仍属于滑杆的同一轮操作，不算新的外部点击。
    bool shouldDismissOnOutsidePress() const override;

private:
    void open();
    void close_();
    void scheduleGraceClose();
    bool pointerOverEither() const;
    void onClosed();   // QWPopup::closed（含外点/Esc/宿主关闭）统一状态复位

    QWidget *m_content = nullptr;
    QWVolumeSlider *m_slider = nullptr;
    class QLabel *m_volumeValue = nullptr;
    QWButton *m_muteBtn = nullptr;
    std::function<bool()> m_mutedProvider;     // 宿主注入：当前是否静音
    std::function<void()> m_onMuteToggle;      // 宿主注入：切换静音
    QTimer m_hoverOpen;      // 320ms 悬停自动开
    QTimer m_graceClose;     // 200ms 宽限关
    bool m_pinned = false;   // 点击常开
    bool m_visible = false;
};

#endif // WANMUSIC_CONTROLS_QWSLIDERS_H
