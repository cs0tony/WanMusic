// SPDX-License-Identifier: Apache-2.0

#include "QWOverlayScrollBar.h"
#include "QWWheel.h"

#include "QWTheme.h"

#include <QAbstractItemView>
#include <QCoreApplication>
#include <QEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>

QList<QPointer<QWOverlayScrollBar>> QWOverlayScrollBar::s_instances;

namespace {
// viewport 上的挂载标记（防重复 attach + attachedBar 探针）
constexpr char kPropV[] = "_qw_overlay_vbar";
constexpr char kPropH[] = "_qw_overlay_hbar";

// Touchpads may send both angle and pixel deltas, or only pixels during
// momentum. Consume the exact distance once, and only on pixel-based surfaces.
bool scrollByPixels(QWidget *host, QScrollBar *bar, QWheelEvent *wheel)
{
    const QPoint delta = wheel->pixelDelta();
    if (!delta.y() || qAbs(delta.x()) > qAbs(delta.y()) || wheel->modifiers())
        return false;
    const auto *view = qobject_cast<QAbstractItemView *>(host);
    if (view ? view->verticalScrollMode() != QAbstractItemView::ScrollPerPixel
             : !qobject_cast<QScrollArea *>(host))
        return false;
    const auto target = qint64(bar->value()) - delta.y();
    const int next = int(qBound(qint64(bar->minimum()), target, qint64(bar->maximum())));
    wheel->setAccepted(next != bar->value());
    bar->setValue(next);
    return true;
}
} // namespace

QWOverlayScrollBar::QWOverlayScrollBar(QScrollBar *bar, QWidget *parent)
    : QWidget(parent)
    , m_viewport(parent)
    , m_bar(bar)
    , m_orient(bar ? bar->orientation() : Qt::Vertical)
{
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true);   // strip 悬停不按下也收 move（悬停保活语义）
    s_instances.append(this);

    connect(m_bar, &QScrollBar::valueChanged, this, [this](int) {
        wake();   // 连续滚动时重新开始计算静止时间。
        update();
    });
    connect(m_bar, &QScrollBar::rangeChanged, this, [this](int, int) {
        // 指针停在内容上时也可能异步新增或清空条目。
        if (!scrollable())
            dismiss();
        else if (m_viewportHovered)
            wake();
        update();
    });
    connect(QWTheme::instance(), &QWTheme::changed, this, [this] { update(); });

    m_fadeDelay.setSingleShot(true);
    m_fadeDelay.setInterval(kFadeDelayMs);
    connect(&m_fadeDelay, &QTimer::timeout, this, [this] {
        m_fade->stop();
        m_fade->setStartValue(m_opacity);
        m_fade->setEndValue(0.0);
        m_fade->start();
    });
    m_fade = new QPropertyAnimation(this, "overlayOpacity", this);
    m_fade->setDuration(kFadeMs);
    m_fade->setEasingCurve(QEasingCurve::Linear);

    reposition();
    syncVisible();
    hide();   // 出生即显式入隐藏态（WA_WState_Hidden）：Qt 子控件从未显式
              // 父控件显示时可能同步显示子控件。完全透明的滚动条也会拦截右缘点击。
}

// ------------------------------------------------------------------ attach

void QWOverlayScrollBar::attach(QAbstractScrollArea *area, Qt::Orientation orientation)
{
    if (!area)
        return;
    QScrollBar *bar = orientation == Qt::Vertical ? area->verticalScrollBar()
                                                  : area->horizontalScrollBar();
    if (!bar)
        return;
    QWidget *vp = area->viewport();
    const char *prop = orientation == Qt::Vertical ? kPropV : kPropH;
    if (vp->property(prop).value<QWOverlayScrollBar *>())
        return;   // 幂等
    // 原生条退场：policy AlwaysOff = 零布局宽度（viewport 恒满宽，内容零位移）
    if (orientation == Qt::Vertical)
        area->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    else
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *ov = new QWOverlayScrollBar(bar, vp);
    vp->setProperty(prop, QVariant::fromValue(ov));
    vp->installEventFilter(ov);
    // QListView::scrollContentsBy 会连同 viewport 子控件一起平移（QScrollArea
    // 只移动内容 widget）。在宿主处理完 valueChanged 后同步锚回，任一轴滚动
    // 都可能平移两根条，不能只在本轴或下一帧修正。
    for (auto *axis : {area->verticalScrollBar(), area->horizontalScrollBar()})
        connect(axis, &QScrollBar::valueChanged, ov, &QWOverlayScrollBar::reposition);
    ov->raise();                  // 浮在内容（含 widgetResizable 的内容 widget）之上
}

void QWOverlayScrollBar::attachToFrame(QAbstractScrollArea *area)
{
    attach(area);
    auto *ov = attachedBar(area);
    if (!ov || ov->parentWidget() == area)
        return;
    // 外框与视口一样跟随列表显示/隐藏。监听外框可让指针跨过留白抵达滚动条。
    // 保留视口的滚轮过滤。悬停与几何事件只监听新的父控件。
    ov->setParent(area);
    area->installEventFilter(ov);
    ov->reposition();
    ov->syncVisible();
}

bool QWOverlayScrollBar::isAttached(const QAbstractScrollArea *area, Qt::Orientation orientation)
{
    return attachedBar(area, orientation) != nullptr;
}

QWOverlayScrollBar *QWOverlayScrollBar::attachedBar(const QAbstractScrollArea *area,
                                                    Qt::Orientation orientation)
{
    if (!area || !area->viewport())
        return nullptr;
    return area->viewport()->property(orientation == Qt::Vertical ? kPropV : kPropH)
        .value<QWOverlayScrollBar *>();
}

QList<QWOverlayScrollBar *> QWOverlayScrollBar::instances()
{
    QList<QWOverlayScrollBar *> out;
    for (const auto &p : s_instances)
        if (p)
            out << p.data();
    return out;
}

// ---------------------------------------------------------------- geometry

void QWOverlayScrollBar::reposition()
{
    QWidget *vp = parentWidget();
    if (!vp)
        return;
    const QRect target = m_orient == Qt::Vertical
        ? QRect(vp->width() - kThickness, 0, kThickness, vp->height())
        : QRect(0, vp->height() - kThickness, vp->width(), kThickness);
    if (geometry() != target)
        setGeometry(target);
}

bool QWOverlayScrollBar::scrollable() const
{
    return m_bar && m_bar->maximum() > m_bar->minimum() && m_bar->pageStep() > 0;
}

int QWOverlayScrollBar::trackLen() const
{
    const int full = m_orient == Qt::Vertical ? height() : width();
    return qMax(1, full - 2 * kPad);
}

int QWOverlayScrollBar::thumbLenValue() const
{
    if (!m_bar || !scrollable())
        return 0;
    const int total = m_bar->maximum() - m_bar->minimum() + m_bar->pageStep();
    const int len = int(qint64(trackLen()) * m_bar->pageStep() / total);
    return qMin(trackLen(), qMax(kMinThumb, len));
}

int QWOverlayScrollBar::maxThumbPos() const
{
    return qMax(0, trackLen() - thumbLenValue());
}

int QWOverlayScrollBar::thumbPosValue() const
{
    if (!m_bar || !scrollable())
        return 0;
    const int span = m_bar->maximum() - m_bar->minimum();
    if (span <= 0)
        return 0;
    return qBound(0, int(qint64(maxThumbPos()) * (m_bar->value() - m_bar->minimum()) / span),
                  maxThumbPos());
}

int QWOverlayScrollBar::valueFromThumbPos(int pos) const
{
    if (!m_bar || maxThumbPos() <= 0)
        return m_bar ? m_bar->value() : 0;
    const int clamped = qBound(0, pos, maxThumbPos());
    return m_bar->minimum()
        + qRound(qreal(m_bar->maximum() - m_bar->minimum()) * clamped / maxThumbPos());
}

QRect QWOverlayScrollBar::thumbRect() const
{
    if (m_orient == Qt::Vertical)
        return QRect(kPad, kPad + thumbPosValue(), kThumb, thumbLenValue());
    return QRect(kPad + thumbPosValue(), kPad, thumbLenValue(), kThumb);
}

// ------------------------------------------------------------------- timing

void QWOverlayScrollBar::setOverlayOpacity(qreal o)
{
    o = qBound(0.0, o, 1.0);
    if (qFuzzyCompare(o, m_opacity))
        return;
    m_opacity = o;
    emit overlayOpacityChanged();
    syncVisible();
    update();
}

void QWOverlayScrollBar::syncVisible()
{
    const bool want = m_opacity > 0.001;
    if (want && isHidden()) {
        show();
        raise();
    } else if (!want && !isHidden()) {
        // 淡出结束后隐藏控件，使内容右缘重新接收鼠标事件。
        hide();
    }
}

void QWOverlayScrollBar::dismiss()
{
    m_fadeDelay.stop();
    m_fade->stop();
    m_pressed = false;
    m_hovered = false;
    setOverlayOpacity(0.0);
}

void QWOverlayScrollBar::wake()
{
    if (!scrollable()) {
        dismiss();
        return;
    }
    m_fade->stop();
    setOverlayOpacity(1.0);
    scheduleFade();
}

void QWOverlayScrollBar::scheduleFade()
{
    if (m_viewportHovered || m_hovered || m_pressed)
        m_fadeDelay.stop();
    else if (m_opacity > 0.0)
        m_fadeDelay.start();
}

void QWOverlayScrollBar::enterEvent(QEnterEvent *event)
{
    QWidget::enterEvent(event);
    m_hovered = true;
    wake();          // 悬停浮现/保活（Qt Quick ScrollBar hovered→active 同义）
    update();
}

void QWOverlayScrollBar::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    m_hovered = false;
    if (!m_pressed)
        scheduleFade();
    update();
}

// ------------------------------------------------------------- interaction

void QWOverlayScrollBar::wheelEvent(QWheelEvent *event)
{
    // 进入视口后条常驻，右缘 10px 也应走宿主滚轮策略（包括触控板的像素位移）。
    if (!m_viewport)
        return;
    QWWheel::sendToViewport(m_viewport, event);
}

void QWOverlayScrollBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_pressed = true;
    wake();
    const QPoint local = event->position().toPoint();
    const int pos = m_orient == Qt::Vertical ? local.y() : local.x();
    const int tPos = kPad + thumbPosValue();
    if (pos < tPos || pos > tPos + thumbLenValue()) {
        // 点轨道（thumb 外）：thumb 中心跳到点击处（Qt Quick ScrollBar
        // 鼠标按下轨道即定位的缺省语义），随后拖拽继续跟手
        m_dragOffset = thumbLenValue() / 2;
        m_bar->setValue(valueFromThumbPos(pos - kPad - m_dragOffset));
    } else {
        m_dragOffset = pos - tPos;
    }
    update();
}

void QWOverlayScrollBar::mouseMoveEvent(QMouseEvent *event)
{
    QWidget::mouseMoveEvent(event);
    if (!m_pressed)
        return;
    const QPoint local = event->position().toPoint();
    const int pos = m_orient == Qt::Vertical ? local.y() : local.x();
    m_bar->setValue(valueFromThumbPos(pos - kPad - m_dragOffset));
    update();
}

void QWOverlayScrollBar::mouseReleaseEvent(QMouseEvent *event)
{
    QWidget::mouseReleaseEvent(event);
    if (event->button() != Qt::LeftButton || !m_pressed)
        return;
    m_pressed = false;
    scheduleFade();   // 拖完静止 → 450+200 淡出
    update();
}

bool QWOverlayScrollBar::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Wheel && watched == m_viewport && m_orient == Qt::Vertical
        && scrollable() && scrollByPixels(m_viewport->parentWidget(), m_bar,
                                         static_cast<QWheelEvent *>(event)))
        return true;

    QWidget *vp = parentWidget();
    if (watched == vp) {
        // Qt 在指针进入子控件时同样向祖先视口发 Enter，子控件之间移动不会
        // 触发视口 Leave。只监听各自视口即可覆盖内容、嵌套滚动面与两轴。
        if (event->type() == QEvent::Enter) {
            m_viewportHovered = true;
            wake();
        } else if (event->type() == QEvent::Leave) {
            m_viewportHovered = false;
            scheduleFade();
        } else if (event->type() == QEvent::Hide) {
            m_viewportHovered = false;
            dismiss();
        } else if (event->type() == QEvent::Resize) {
            reposition();
            raise();
        } else if (event->type() == QEvent::ChildAdded) {
            // attach 先于 setWidget 的宿主（makeScroll 等）：内容 widget 后加入
            // viewport 会排到 overlay 之上——子项落定后（下一轮事件）重新置顶，
            // 保证条恒浮在内容上层
            QTimer::singleShot(0, this, [this] {
                if (parentWidget())
                    raise();
            });
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ---------------------------------------------------------------- paint

QColor QWOverlayScrollBar::thumbColor() const
{
    QColor c = (m_hovered || m_pressed)
        ? QWTheme::instance()->color(QWTheme::Role::ScrollBarHover)
        : QWTheme::instance()->color(QWTheme::Role::ScrollBar);
    c.setAlpha(int(c.alpha() * m_opacity));   // 显影系数只作用于 alpha
    return c;
}

void QWOverlayScrollBar::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    if (m_opacity <= 0.01 || !scrollable())
        return;
    QRectF tr(thumbRect());
    // 滑块边缘对齐设备像素，避免分数缩放产生模糊。
    const qreal dpr = devicePixelRatioF();
    const qreal l = qRound(tr.left() * dpr) / dpr;
    const qreal t = qRound(tr.top() * dpr) / dpr;
    const qreal r = qRound(tr.right() * dpr) / dpr;
    const qreal b = qRound(tr.bottom() * dpr) / dpr;
    const QRectF snapped(l, t, r - l, b - t);
    QPainter p(this);
    // 横纵向都按短边的一半画圆头。
    const qreal radius = qMin(snapped.width(), snapped.height()) / 2;
    QWTheme::drawRoundedFrame(&p, snapped, radius, thumbColor(), Qt::transparent, 0);
}
