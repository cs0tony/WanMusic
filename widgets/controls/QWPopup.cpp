// SPDX-License-Identifier: Apache-2.0

#include "QWPopup.h"

#include "QWDialogs.h"
#include "QWTheme.h"

#if defined(Q_OS_MAC)
#include "QWPopupMacWindow.h"
#endif

#include <QApplication>
#include <QCloseEvent>
#include <QEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QVariantAnimation>

#include <cmath>

namespace {
// 留白带下限（对称兜底；随阴影参数自适应扩展）
constexpr int kMinMargin = 16;
constexpr qreal kBubbleRadius = 10.0;
constexpr int kScreenMargin = 4;      // 屏幕边界钳制（QWMenuUtil 同值）
// 阴影色：Theme.shadowColor #31001020 语义（深色底上的冷黑投影）
constexpr int kShadowR = 0x00, kShadowG = 0x10, kShadowB = 0x20;
// 浮层共用浅阴影。每圈仅绘制一次，尾部 smoothstep 收零。
// 直边留出两级余量，圆角处相邻抗锯齿像素合成后仍不超过 16。
constexpr double kShadowEdgeAlpha = 14.0;
constexpr double kShadowTailStart = 0.55;   // extent 尾段起点（比例）
// extent ≈ 0.58×blur（blur 20→12、24→14）
inline int shadowExtent(qreal blur) { return qMax(1, qRound(blur * 0.58)); }

inline double smoothstep(double u)
{
    return u * u * (3.0 - 2.0 * u);
}

// NonActivating 模式的 Esc/外点关闭要走应用级过滤器（浮窗不激活收不到
// 键盘，Qt 只对 Qt::Popup 抓取窗做全局事件投递）——全实例共享一张开表，
// 事件按栈顶（最后打开者）分派，同 QWDialogHost 的 Esc 分层语义。
QList<QWPopup *> &openPopupRegistry()
{
    static QList<QWPopup *> s_open;
    return s_open;
}
} // namespace

QList<QWPopup *> &QWPopup::openPopups()
{
    return openPopupRegistry();
}

// ------------------------------------------------------------- QWPopup

QWPopup::QWPopup(ActivateMode mode, QWidget *parent)
    : QWidget(parent, mode == ActivateMode::InWindow ? Qt::WindowFlags(Qt::Widget)
                      : (mode == ActivateMode::Grabbing
                           ? Qt::Popup            // 抓取：外点自动关 + Esc 直达
                           : Qt::ToolTip)
                      | Qt::FramelessWindowHint
                      | Qt::NoDropShadowWindowHint)   // 关原生 NSWindow 阴影（自绘环防双重投影）
    , m_mode(mode)
{
    if (!parent)
        QWTheme::instance()->bindWindow(this);
    // 窗口和内容区均需透明，避免系统方形底色露出气泡圆角。
    if (mode != ActivateMode::InWindow)
        setAttribute(Qt::WA_TranslucentBackground);
    else
        hide();   // 不随宿主首次 show 自动弹出
    setAutoFillBackground(false);
    if (mode == ActivateMode::NonActivating)
        setAttribute(Qt::WA_ShowWithoutActivating);
    if (mode != ActivateMode::Grabbing) {
        // 外点/Esc 兜底：浮窗不激活，Qt 全局事件只给抓取窗——应用级过滤
        qApp->installEventFilter(this);
    }

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(m_margin, m_margin, m_margin, m_margin);
    setLayout(layout);

    // 主题切换实时重绘（气泡/阴影 token 全部经 QWTheme 取色）
    connect(QWTheme::instance(), &QWTheme::changed, this, QOverload<>::of(&QWidget::update));
}

QWPopup::~QWPopup()
{
    if (m_mode != ActivateMode::Grabbing)
        qApp->removeEventFilter(this);
    if (m_anim) {
        m_anim->stop();
        m_anim->deleteLater();
    }
    openPopups().removeAll(this);
}

void QWPopup::setShadowParams(const QPointF &offset, qreal blur)
{
    m_shadowOffset = offset;
    m_shadowBlur = qMax(0.0, blur);
    updateShadowGeometry();
    update();
}

void QWPopup::updateShadowGeometry()
{
    const int extent = shadowExtent(m_shadowBlur);
    m_margin = qMax(kMinMargin, int(std::ceil(qMax(qAbs(m_shadowOffset.x()),
                                                   qAbs(m_shadowOffset.y())))) + extent + 2);
    if (QLayout *lay = layout())
        lay->setContentsMargins(m_margin, m_margin, m_margin, m_margin);
}

void QWPopup::setEnterAnimation(int duration, qreal fromOpacity, qreal fromScale,
                                const QEasingCurve &easing)
{
    m_enter.duration = duration;
    m_enter.fromOpacity = fromOpacity;
    m_enter.toOpacity = 1.0;
    m_enter.fromScale = fromScale;
    m_enter.toScale = 1.0;
    m_enter.easing = easing;
}

void QWPopup::setExitAnimation(int duration, qreal toOpacity, qreal toScale,
                               const QEasingCurve &easing)
{
    m_exit.duration = duration;
    m_exit.fromOpacity = 1.0;
    m_exit.toOpacity = toOpacity;
    m_exit.fromScale = 1.0;
    m_exit.toScale = toScale;
    m_exit.easing = easing;
}

QPixmap QWPopup::contentSnapshot()
{
    if (!m_content)
        return QPixmap();
    QPixmap pm = m_content->grab();
    pm.setDevicePixelRatio(m_content->devicePixelRatioF());
    return pm;
}

void QWPopup::startAnim(const AnimSpec &spec)
{
    if (m_anim) {
        m_anim->stop();
        m_anim->deleteLater();
        m_anim = nullptr;
    }
    m_phase = spec.toOpacity < spec.fromOpacity ? Phase::Exiting : Phase::Entering;
    m_snap = contentSnapshot();
    if (m_content) {
        // 快照替身绘制：真身藏起（窗口最小尺寸钉住防布局塌缩；重排跳过）
        setMinimumSize(size());
        m_content->setVisible(false);
    }
    auto *anim = new QVariantAnimation(this);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    anim->setDuration(spec.duration);
    const qreal s0 = spec.fromScale, s1 = spec.toScale;
    const qreal o0 = spec.fromOpacity, o1 = spec.toOpacity;
    connect(anim, &QVariantAnimation::valueChanged, this,
            [this, s0, s1, o0, o1, curve = spec.easing](const QVariant &v) {
                const qreal p = curve.valueForProgress(v.toDouble());
                m_scale = s0 + (s1 - s0) * p;
                setWindowOpacity(o0 + (o1 - o0) * p);
                update();
            });
    connect(anim, &QVariantAnimation::finished, this, &QWPopup::finishAnim);
    m_anim = anim;
    anim->start();
}

void QWPopup::finishAnim()
{
    if (m_anim) {
        m_anim->deleteLater();
        m_anim = nullptr;
    }
    const bool wasExiting = m_phase == Phase::Exiting;
    m_phase = Phase::Idle;
    m_scale = 1.0;
    m_snap = QPixmap();
    setWindowOpacity(1.0);
    setMinimumSize(QSize(0, 0));
    if (m_content)
        m_content->setVisible(true);
    if (!wasExiting) {
        // 快照动画期间暂停定位，结束时补偿宿主移动产生的偏移。
        reposition();
        return;
    }
    {
        // 强制关闭时跳过出场分支，避免 closeEvent 再次触发淡出。
        m_forceClose = true;
        close();
    }
}

void QWPopup::setContent(QWidget *content)
{
    if (m_content == content)
        return;
    delete m_content;
    m_content = content;
    if (!m_content)
        return;
    m_content->setAutoFillBackground(false);
    layout()->addWidget(m_content);
    // 内容尺寸变化 → 窗口贴合重排（气泡始终包住内容）
    m_content->installEventFilter(this);
}

void QWPopup::setAnchor(QWidget *anchor, const QRect &localRect)
{
    m_anchor = anchor;
    m_anchorRect = localRect;
    installCloseWatchers();
}

// 每次打开都按锚点所在窗口设置从属关系，保证嵌套菜单在宿主弹层上方。
void QWPopup::applyTransientParentChain()
{
    if (m_mode == ActivateMode::InWindow) {
        raise();
        return;
    }
    if (!m_anchor)
        return;
    QWidget *host = m_anchor->window();
    if (!host || host == this)
        return;
    QWindow *wh = windowHandle();     // show() 后已创建
    QWindow *hostWh = host->windowHandle();
    if (wh && hostWh && wh->transientParent() != hostWh)
        wh->setTransientParent(hostWh);
#if defined(Q_OS_MAC)
    // Cocoa 下仅设置 transientParent 可能仍让下拉菜单被宿主遮挡。
    // 仅原生平台的 winId 可作为 NSView 指针传给 AppKit。
    if (wh && hostWh && QGuiApplication::platformName() == QLatin1String("cocoa"))
        qwMacGroupChildAbove(wh->winId(), hostWh->winId());
#endif
}

int QWPopup::contentMargin() const
{
    return m_margin;
}

QRect QWPopup::bubbleRect() const
{
    return rect().marginsRemoved(QMargins(m_margin, m_margin, m_margin, m_margin));
}

void QWPopup::popup()
{
    if (m_phase == Phase::Exiting) {
        // 出场动画中复开：终止淡出并按新开处理（finishAnim 会 setVisible
        // 真身/清快照；随后走下方常规显示路径）
        if (m_anim) {
            m_anim->stop();
            m_anim->deleteLater();
            m_anim = nullptr;
        }
        m_phase = Phase::Idle;
        m_scale = 1.0;
        m_snap = QPixmap();
        m_forceClose = false;
        setWindowOpacity(1.0);
        setMinimumSize(QSize(0, 0));
        if (m_content)
            m_content->setVisible(true);
        hide();   // 落回「未显示」状态，重走完整 popup
    }
    if (isVisible()) {
        reposition();
        return;
    }
    installCloseWatchers();
    reposition();
    if (m_enter.valid()) {
        setWindowOpacity(m_enter.fromOpacity);
        show();
        applyTransientParentChain();
        if (m_mode == ActivateMode::Grabbing)
            raise();
        if (!openPopups().contains(this))
            openPopups().append(this);
        startAnim(m_enter);
        return;
    }
    show();
    applyTransientParentChain();
    if (m_mode == ActivateMode::Grabbing)
        raise();
    if (!openPopups().contains(this))
        openPopups().append(this);
}

void QWPopup::reposition()
{
    if (m_phase != Phase::Idle)
        return;   // 动画期间窗口尺寸/位置冻结（快照绘制，重排会撕裂缩放帧）
    adjustSize();   // 窗口贴合内容（sizeHint = 内容 + 阴影留白带）
    if (m_anchor)
        move(anchoredPosition());
}

QPoint QWPopup::anchoredPosition() const
{
    const QPoint global = desiredBubbleRect().topLeft() - QPoint(m_margin, m_margin);
    return isWindow() ? global : parentWidget()->mapFromGlobal(global);
}

void QWPopup::installCloseWatchers()
{
    // 宿主隐藏、关闭或销毁时同步关闭浮窗。
    if (!m_anchor || m_watchersInstalled)
        return;
    m_watchersInstalled = true;
    connect(m_anchor.data(), &QObject::destroyed, this, &QWidget::close);
    if (QWidget *win = m_anchor->window(); win && m_mode == ActivateMode::Grabbing)
        win->installEventFilter(this);
}

QRect QWPopup::anchorAvailableGeometry() const
{
    if (!isWindow())
        return QRect(parentWidget()->mapToGlobal(QPoint()), parentWidget()->size());
    QScreen *screen = m_anchorRect.isValid()
        ? QGuiApplication::screenAt(m_anchor->mapToGlobal(m_anchorRect.center())) : m_anchor->screen();
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    return screen ? screen->availableGeometry() : QRect();
}

QRect QWPopup::desiredBubbleRect() const
{
    if (!m_anchor)
        return QRect();
    // 锚点全局矩形（设备无关坐标；多屏/DPI 安全——Qt6 mapToGlobal/screen()
    // 均为逻辑坐标，窗口落到不同 DPR 屏由窗口系统处理）
    const QRect local = m_anchorRect.isValid() ? m_anchorRect : m_anchor->rect();
    const QRect ag(m_anchor->mapToGlobal(local.topLeft()), local.size());
    const QRect av = anchorAvailableGeometry();
    const QSize bs = bubbleRect().size();   // 气泡尺寸 = 窗口 - 留白带
    // 右击点可能落在屏幕边缘，阴影也留在可用区域内。
    const int pad = isWindow() ? kScreenMargin + (m_anchorRect.isValid() ? m_margin : 0) : m_margin;
    const QSize span = isWindow() && !m_anchorRect.isValid() ? size() : bs;

    // 边缘翻转：偏好侧放不下（越过屏幕可用区），对侧放得下才翻
    Edge edge = m_edge;
    const bool fitsBelow = av.isNull() || ag.bottom() + m_gap + bs.height() <= av.bottom();
    const bool fitsAbove = av.isNull() || ag.top() - m_gap - bs.height() >= av.top();
    const bool fitsRight = av.isNull() || ag.right() + m_gap + bs.width() <= av.right();
    const bool fitsLeft = av.isNull() || ag.left() - m_gap - bs.width() >= av.left();
    if (edge == Edge::Below && !fitsBelow && fitsAbove)
        edge = Edge::Above;
    else if (edge == Edge::Above && !fitsAbove && fitsBelow)
        edge = Edge::Below;
    else if (edge == Edge::Left && !fitsLeft && fitsRight)
        edge = Edge::Right;
    else if (edge == Edge::Right && !fitsRight && fitsLeft)
        edge = Edge::Left;

    // 沿边对齐 + 越界钳制
    const auto alongX = [&](int x) {
        if (av.isNull())
            return x;
        const int left = av.left() + pad;
        const int right = av.right() + 1 - pad - span.width();
        return qBound(left, x, qMax(left, right));
    };
    const auto alongY = [&](int y) {
        if (av.isNull())
            return y;
        const int top = av.top() + pad;
        const int bottom = av.bottom() + 1 - pad - span.height();
        return qBound(top, y, qMax(top, bottom));
    };

    QRect bubble;
    if (edge == Edge::Below || edge == Edge::Above) {
        // 垂直边：沿 x 对齐锚点（Left/HCenter/Right），y 贴边 + gap
        int x = ag.left();
        if (m_align & Qt::AlignHCenter)
            x = ag.left() + (ag.width() - bs.width()) / 2;
        else if (m_align & Qt::AlignRight)
            x = ag.right() + 1 - bs.width();
        const int y = edge == Edge::Below ? ag.bottom() + 1 + m_gap
                                          : ag.top() - m_gap - bs.height();
        bubble = QRect(alongX(x), y, bs.width(), bs.height());
    } else {
        // 水平边：沿 y 对齐锚点（Top/VCenter/Bottom），x 贴边 + gap
        int y = ag.top();
        if (m_align & Qt::AlignVCenter)
            y = ag.top() + (ag.height() - bs.height()) / 2;
        else if (m_align & Qt::AlignBottom)
            y = ag.bottom() + 1 - bs.height();
        const int x = edge == Edge::Right ? ag.right() + 1 + m_gap
                                          : ag.left() - m_gap - bs.width();
        bubble = QRect(x, alongY(y), bs.width(), bs.height());
    }
    if (m_anchorRect.isValid() || !isWindow())
        bubble.moveTo(alongX(bubble.x()), alongY(bubble.y()));
    return bubble;
}

bool QWPopup::eventFilter(QObject *watched, QEvent *event)
{
    if (m_mode == ActivateMode::InWindow && watched == m_anchor
        && event->type() == QEvent::Hide && isVisible()) {
        close();   // 切至无播放条的设置页时，浮层不能留在主窗口上。
        return false;
    }
    // 宿主窗 hide/close → 关（宿主最小化/关闭场景）
    if (m_anchor && m_watchersInstalled && watched == m_anchor->window()
        && (event->type() == QEvent::Hide || event->type() == QEvent::Close)) {
        close();
        return false;
    }
    // 子控件随窗口平移，窗口拉伸或播放条重新布局时则须按新锚点定位。
    if ((event->type() == QEvent::Move || event->type() == QEvent::Resize)
        && m_anchor && isVisible() && m_mode != ActivateMode::Grabbing) {
        auto *w = qobject_cast<QWidget *>(watched);
        if (w && (w == m_anchor || w->isAncestorOf(m_anchor))
            && (event->type() == QEvent::Resize || w != m_anchor->window())) {
            reposition();
            return false;
        }
    }
    // 宿主移动时按策略重新定位或关闭。
    if (m_anchor && m_watchersInstalled && watched == m_anchor->window()
        && event->type() == QEvent::Move && isVisible()) {
        if (m_movePolicy == MovePolicy::Follow)
            reposition();
        else
            close();
        return false;
    }
    // 内容 resize → 窗口贴合重排
    if (watched == m_content && event->type() == QEvent::Resize) {
        reposition();
        return false;
    }

    // NonActivating：全局 Esc / 外点关闭（Grabbing 由 Qt 抓取原生处理）
    if (m_mode != ActivateMode::Grabbing && isVisible() && !openPopups().isEmpty()) {
        if (m_mode == ActivateMode::InWindow
            && (event->type() == QEvent::KeyPress || event->type() == QEvent::MouseButtonPress
                || event->type() == QEvent::MouseButtonRelease)
            && (QWDialogHost::instance()->top()
                || (QApplication::activePopupWidget() && isAncestorOf(QApplication::activePopupWidget()))))
            return false;   // 保存/确认框在上层，Esc 与外点只交给它
        if (event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Escape && openPopups().last() == this) {
                close();
                return true;   // Esc 本层消费（同 QWDialogHost 分层）
            }
        } else if (event->type() == QEvent::MouseButtonPress
                   || event->type() == QEvent::MouseButtonRelease) {
            auto *me = static_cast<QMouseEvent *>(event);
            const QPoint g = me->globalPosition().toPoint();
            // 仅栈顶浮窗响应外部点击，事件继续传递。锚点自己切换开关，
            // 标题栏按压交给拖拽策略，避免起拖时关闭浮窗。
            if (openPopups().last() == this && shouldDismissOnOutsidePress()
                && !rect().contains(mapFromGlobal(g))
                && !(m_anchor && m_anchor->rect()
                                        .contains(m_anchor->mapFromGlobal(g)))
                && !landsOnHostDragChrome(g)) {
                close();
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

// 从命中控件向上查找宿主标题栏的 qwDragChrome 标记。
bool QWPopup::landsOnHostDragChrome(const QPoint &global) const
{
    QWidget *host = m_anchor ? m_anchor->window() : nullptr;
    if (!host)
        return false;
    for (QWidget *w = QApplication::widgetAt(global); w; w = w->parentWidget()) {
        if (w == host)
            break;
        if (w->property("qwDragChrome").toBool())
            return true;
    }
    return false;
}

// 所有模式均登记打开的窗口，以便轻关闭对话框排除弹层内点击。
bool QWPopup::landsOnAnyOpenPopup(const QPoint &global)
{
    for (QWPopup *popup : openPopups()) {
        if (popup && popup->isVisible()
            && popup->rect().contains(popup->mapFromGlobal(global)))
            return true;
    }
    return false;
}

void QWPopup::keyPressEvent(QKeyEvent *event)
{
    // Grabbing 模式：弹层持焦点，Esc 直达这里
    if (event->key() == Qt::Key_Escape) {
        close();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void QWPopup::closeEvent(QCloseEvent *event)
{
    if (m_forceClose) {
        m_forceClose = false;
        openPopups().removeAll(this);
        event->accept();
        emit closed();
        return;
    }
    if (m_exit.valid() && isVisible() && m_phase != Phase::Exiting) {
        event->ignore();
        startAnim(m_exit);
        return;
    }
    if (m_phase == Phase::Exiting) {
        event->ignore();   // 正在淡出，等 finishAnim 收尾
        return;
    }
    openPopups().removeAll(this);
    event->accept();
    emit closed();
}

void QWPopup::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QWTheme *theme = QWTheme::instance();
    const QRectF bubble = bubbleRect();

    if (m_phase != Phase::Idle && m_scale != 1.0) {
        // 快照绕气泡顶部中心缩放，窗口尺寸保持不变以免触发布局。
        const QPointF origin(bubble.center().x(), bubble.top());
        p.save();
        p.translate(origin);
        p.scale(m_scale, m_scale);
        p.translate(-origin);
    }

    paintShadowAndBubble(&p, theme, bubble);

    // 动画期间内容以快照绘制（真身隐藏；快照目标矩形 = 气泡体）
    if (!m_snap.isNull() && m_content) {
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawPixmap(bubbleRect().topLeft(), m_snap);
    }

    if (m_phase != Phase::Idle && m_scale != 1.0)
        p.restore();
}

void QWPopup::paintShadowAndBubble(QPainter *p, const QWTheme *theme, const QRectF &bubble)
{
    // 非叠涂 1px 高斯环带。内圈挖去气泡本体，填满平移带，防止描边和
    // 阴影之间露出透明缝隙。四边留白覆盖整个衰减区。
    if (m_shadow && m_shadowBlur > 0) {
        // 下拉菜单与描边对齐到同一物理像素网格，避免分数缩放时相邻环带叠色。
        const qreal scale = m_menuFrame ? p->device()->devicePixelRatioF() : 1.0;
        const auto snap = [scale](qreal v) { return qRound(v * scale) / scale; };
        QRectF sh = bubble.translated(m_shadowOffset);
        if (m_menuFrame) {
            sh = QRectF(QPointF(snap(sh.left()), snap(sh.top())),
                        QPointF(snap(sh.right()), snap(sh.bottom())));
        }
        const auto addRing = [&](QPainterPath &path, int distance) {
            const qreal pad = snap(distance);
            path.addRoundedRect(sh.adjusted(-pad, -pad, pad, pad),
                                kBubbleRadius + pad, kBubbleRadius + pad);
        };
        const int extent = shadowExtent(m_shadowBlur);
        const double sigma = qMax(1.0, m_shadowBlur * 0.5);
        const double tailStart = extent * kShadowTailStart;
        for (int d = extent; d >= 0; --d) {
            double t = qMax(0.5, d - 0.5);   // d=0 条带（offset 内墨）取边缘基准
            double a = kShadowEdgeAlpha
                       * std::exp(-0.5 * (t / sigma) * (t / sigma));
            if (d > 0 && t > tailStart) {
                const double u = (t - tailStart) / qMax(1.0, double(extent) - tailStart);
                a *= 1.0 - smoothstep(u);
            }
            const int alpha = int(std::lround(a));
            if (alpha <= 0)
                continue;
            QPainterPath outer, inner, band;
            addRing(outer, d);
            if (d == 0) {
                inner.addRoundedRect(bubble, kBubbleRadius, kBubbleRadius);
            } else {
                addRing(inner, d - 1);
            }
            band = outer.subtracted(inner);
            p->fillPath(band, QColor(kShadowR, kShadowG, kShadowB, alpha));
        }
    }

    // 透明菜单窗的描边覆盖后方阴影，避免顶部因投影偏移而加深。
    p->save();
    if (m_menuFrame)
        p->setCompositionMode(QPainter::CompositionMode_Source);
    const auto border = m_menuFrame ? QWTheme::Role::MenuBorder : QWTheme::Role::BubbleBorder;
    const auto bg = m_menuFrame ? QWTheme::Role::MenuBg : QWTheme::Role::BubbleBg;
    QWTheme::drawRoundedFrame(p, bubble, kBubbleRadius,
                              theme->color(bg), theme->color(border), 1.0);
    p->restore();
}
