// SPDX-License-Identifier: Apache-2.0

// 气泡提示，可按文字截断情况决定是否显示。
#ifndef WANMUSIC_CONTROLS_QWTOOLTIP_H
#define WANMUSIC_CONTROLS_QWTOOLTIP_H

#include <QFrame>
#include <QPointer>
#include <QTimer>

class QLabel;

class QWToolTip final : public QFrame
{
    Q_OBJECT
public:
    // 全局单点气泡：show(text, globalPos) 展示（默认 300ms 延迟），hide() 撤下
    static void show(const QString &text, const QPoint &globalPos, int delayMs = 300);
    // 自绘字段按实际文字矩形（owner 局部坐标）展示全文，移出字段即撤销。
    static void showForRect(QWidget *owner, const QRect &localRect, const QString &text,
                            const QPoint &globalPos, int delayMs = 0);
    static void hide();
    // app 级 ToolTip 事件拦截自举（QWButton 构造时调用）：原生 QToolTip 窗口
    // 底为方角（无法对其施加 WA_TranslucentBackground），装上后全 app 的
    // setToolTip 统一改走本自绘气泡
    static void ensureInstalled();

    // TipElidedText 等价物：给 QLabel 挂"截断才弹"悬停提示（550ms 后判定）
    static void attachElidedTip(QLabel *label);

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    explicit QWToolTip();

    static QWToolTip *instance();
    void place(const QPoint &globalPos);
    void setText_(const QString &text);
    void reveal();
    void refreshElidedTip();
    void forgetRegion();

    QTimer m_delay;
    QTimer m_hoverDelay;
    QPointer<QLabel> m_hovered;
    QPointer<QWidget> m_owner;
    QRect m_region;
    QMetaObject::Connection m_destroyed;
    QMetaObject::Connection m_scrolled;
    QString m_text;
};

#endif // WANMUSIC_CONTROLS_QWTOOLTIP_H
