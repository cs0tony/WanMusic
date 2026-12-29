// SPDX-License-Identifier: Apache-2.0

#include "QWLoadingOverlay.h"

#include "QWTheme.h"

#include <QEvent>
#include <QPainter>

#include <cmath>

QWLoadingOverlay::QWLoadingOverlay(QWidget *host)
    : QWidget(host)
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setGeometry(host->rect());
    host->installEventFilter(this);
    m_tick.setInterval(33);   // 30fps 步进角度（33ms/帧，180°/s）
    connect(&m_tick, &QTimer::timeout, this, [this] {
        m_angle = std::fmod(m_angle + 6.0, 360.0);
        update();
    });
    // 主题切换 → 重取 Accent（自绘面不走 QSS，需显式重绘）
    connect(QWTheme::instance(), &QWTheme::changed, this,
            qOverload<>(&QWidget::update));
}

void QWLoadingOverlay::setLoading(bool on)
{
    if (m_loading == on)
        return;
    m_loading = on;
    if (on)
        m_tick.start();
    else
        m_tick.stop();
    // 保持子控件可见，空闲时跳过绘制，使加载切换不影响布局和命中。
    update();
}

void QWLoadingOverlay::setInset(int px)
{
    m_inset = qMax(1, px);
    update();
}

void QWLoadingOverlay::setStrokeWidth(qreal w)
{
    m_stroke = qMax<qreal>(0.8, w);
    update();
}

bool QWLoadingOverlay::eventFilter(QObject *watched, QEvent *event)
{
    // 宿主 resize → 铺满新 rect（加载全程几何零参与，仅视觉跟随）
    if (watched == parentWidget() && event->type() == QEvent::Resize) {
        setGeometry(parentWidget()->rect());
        return false;
    }
    return QWidget::eventFilter(watched, event);
}

void QWLoadingOverlay::paintEvent(QPaintEvent *)
{
    if (!m_loading)
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    // 旋转弧线：Accent 色、透明背景（不遮宿主内容），顶部起点顺时针扫 100°
    QPen pen(QWTheme::instance()->color(QWTheme::Role::Accent), m_stroke);
    pen.setCapStyle(Qt::RoundCap);
    p.setPen(pen);
    p.drawArc(QRectF(rect()).adjusted(m_inset, m_inset, -m_inset, -m_inset),
              int(90 * 16 - m_angle * 16), 100 * 16);
}
