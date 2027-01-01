// SPDX-License-Identifier: Apache-2.0

#include "QWSliders.h"
#include "QWWheel.h"
#include "QWStageColors.h"

#include "AppFont.h"
#include "QWDialogs.h"
#include "QWIcon.h"
#include "QWTheme.h"
#include "QWWidgets.h"

#include <QApplication>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPropertyAnimation>
#include <QScreen>
#include <QToolTip>
#include <QHBoxLayout>
#include <QVBoxLayout>

namespace {
constexpr int kNormalBar = 2;
constexpr int kActiveBar = 6;   // 悬停/拖动加粗
constexpr int kBubbleH = 26;

constexpr qreal kHandleD = 12.0;
constexpr qreal kHandleStroke = 3.0;   // 手柄底色描边（挖空视觉）
constexpr qreal kPressScale = 1.25;
// 手柄两端预留 8px，使常态 15px 手柄完整可见。按压放大到 1.25 倍时极点可能略超出边缘。
constexpr int kTravelInset = 8;

// 进度、音量与参数滑杆共用轨道和手柄绘制。
void drawSliderChrome(QPainter *p, const QWTheme *theme, const QRectF &band,
                      const QRectF &fill, const QPointF &ballCenter,
                      bool active, qreal scale, bool enabled, bool showBall, bool stage = false)
{
    const QColor grooveC = stage ? QWStageColors::track : theme->color(QWTheme::Role::Line);
    const QColor accentC = enabled
        ? (stage ? QWStageColors::ink : theme->color(QWTheme::Role::Accent)) : grooveC;
    const QColor ringC = stage ? QWStageColors::surface : theme->color(QWTheme::Role::SideBg);
    p->setPen(Qt::NoPen);
    p->setBrush(grooveC);
    p->drawRoundedRect(band, band.height() / 2.0, band.height() / 2.0);
    if (fill.isValid() && fill.width() > 0 && fill.height() > 0) {
        p->setBrush(accentC);
        p->drawRoundedRect(fill, fill.height() / 2.0, fill.height() / 2.0);
    }
    if (!showBall)
        return;
    p->setBrush(accentC);
    p->setPen(QPen(ringC, kHandleStroke * scale));
    p->drawEllipse(ballCenter, kHandleD * scale / 2.0, kHandleD * scale / 2.0);
}
}

// ------------------------------------------------------- QWProgressSlider

QWProgressSlider::QWProgressSlider(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    m_fmt = [](qint64 ms) {
        const int s = int(ms / 1000);
        return QStringLiteral("%1:%2").arg(s / 60, 2, 10, QChar('0'))
            .arg(s % 60, 2, 10, QChar('0'));
    };
    setAttribute(Qt::WA_AlwaysShowToolTips, false);
    updateGeometryFlags();
}

void QWProgressSlider::setDurationMs(qint64 ms)
{
    if (m_duration == ms)
        return;
    m_duration = qMax<qint64>(0, ms);
    emit durationChanged(m_duration);
    update();
}

void QWProgressSlider::setPositionMs(qint64 ms)
{
    ms = qBound<qint64>(0, ms, m_duration);
    if (m_position == ms)
        return;
    // 播放器插值频率高，保留毫秒精度，仅在可见进度跨过物理像素时重绘。
    const qreal scale = width() * devicePixelRatioF() / qMax<qint64>(1, m_duration);
    if (!m_pressed && qRound(ms * scale) != qRound(m_position * scale))
        update();
    m_position = ms;
    emit positionChanged(m_position);
}

void QWProgressSlider::setEnabledOnMedia(bool on)
{
    setVisible(on);
}

void QWProgressSlider::updateGeometryFlags()
{
    setMinimumHeight(kActiveBar + 14);
}

qreal QWProgressSlider::ratioAt(const QPoint &pos) const
{
    // 点击与悬停位置按手柄实际行程换算。
    const qreal travel = width() - 2 * kTravelInset;
    return travel > 0 ? qBound<qreal>(0, (qreal(pos.x()) - kTravelInset) / travel, 1) : 0;
}

QRectF QWProgressSlider::handleRect() const
{
    // 当前手柄绘制 bbox（含描边）；pendingSeek 优先（拖动中跟手，同 paintEvent）
    const qreal r = m_duration > 0
        ? (m_pressed && m_pendingSeekMs >= 0
               ? qreal(m_pendingSeekMs) : qreal(m_position)) / qreal(m_duration)
        : 0.0;
    const qreal travel = qMax<qreal>(1, width() - 2 * kTravelInset);
    const qreal cx = kTravelInset + qBound<qreal>(0, r, 1) * travel;
    const qreal d = (kHandleD + kHandleStroke) * m_handleScale;   // 外含描边
    return QRectF(cx - d / 2.0, height() / 2.0 - d / 2.0, d, d);
}

QString QWProgressSlider::timeTextAt(qint64 ms) const
{
    return m_fmt ? m_fmt(qMax<qint64>(0, ms)) : QString::number(ms);
}

void QWProgressSlider::emitSeek(qint64 ms)
{
    m_pendingSeekMs = -1;
    const auto target = qBound<qint64>(0, ms, m_duration);
    setPositionMs(target); // 远程会话异步回传前也保留松手位置
    emit seekRequested(target);
}

void QWProgressSlider::animateHandle(qreal target)
{
    auto *anim = new QPropertyAnimation(this, "handleScale", this);
    anim->setDuration(140);
    anim->setEndValue(target);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void QWProgressSlider::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QWTheme *theme = QWTheme::instance();
    const bool active = m_hovered || m_pressed;
    const int barH = active ? kActiveBar : kNormalBar;
    const int barY = (height() - barH) / 2;

    const QRectF band(0, barY, width(), barH);
    const qreal played = m_duration > 0
        ? (m_pendingSeekMs >= 0 ? qreal(m_pendingSeekMs) : qreal(m_position)) / qreal(m_duration)
        : 0.0;
    QRectF fill;
    if (played > 0)
        fill = QRectF(0, barY, width() * played, barH);
    const QPointF ball = QPointF(handleRect().center().x(), height() / 2.0);
    drawSliderChrome(&p, theme, band, fill, ball, active, m_handleScale, isEnabled(),
                     active && m_duration > 0, QWStageColors::active(this));

    // 悬停时跟随鼠标，拖动时跟随手柄并显示目标时间。
    if (active && m_duration > 0) {
        const qreal travel = qMax<qreal>(1, width() - 2 * kTravelInset);
        const qreal center = m_pressed
            ? kTravelInset + (qBound<qint64>(0, m_pendingSeekMs >= 0 ? m_pendingSeekMs : m_position,
                                              m_duration) / qreal(m_duration)) * travel
            : kTravelInset + m_hoverRatio * travel;
        const QString text = m_pressed
            ? timeTextAt(m_pendingSeekMs >= 0 ? m_pendingSeekMs : m_position)
            : timeTextAt(qint64(m_hoverRatio * m_duration));
        // 气泡是纯 "m:ss" 数字文本：AppFont 全局字体链里 lucide 图标族紧随主
        // 字体（globalFont=1 默认时居链首），自绘路径不经 QSS 合并、缺字回退
        // 序不稳，数字会被无数字字形的图标族吞掉（气泡只剩冒号的根因）。钉死
        // 到 apply 记录的文本主族，数字必有字形。
        QFont f = font();
        f.setFamily(AppFont::textFamily());
        f.setPixelSize(11);
        p.setFont(f);
        const int w = QFontMetrics(f).horizontalAdvance(text) + 16;
        const int x = int(qBound<qreal>(0, center - w / 2.0, qMax<qreal>(0, width() - w)));
        const QRect bubble(x, 0, w, kBubbleH);
        QWTheme::drawRoundedFrame(&p, QRectF(bubble), kBubbleH / 2.0,
                                  theme->color(QWTheme::Role::BubbleBg),
                                  theme->color(QWTheme::Role::BubbleBorder), 1.0);
        p.setPen(theme->color(QWTheme::Role::BubbleInk));
        p.drawText(bubble, Qt::AlignCenter, text);
    }
}

void QWProgressSlider::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || m_duration <= 0)
        return;
    m_pressed = true;
    m_pendingSeekMs = qint64(ratioAt(event->pos()) * m_duration);   // 拖动中只更新视觉
    animateHandle(1.25);
    update();
}

void QWProgressSlider::mouseMoveEvent(QMouseEvent *event)
{
    m_hovered = true;
    m_hoverRatio = ratioAt(event->pos());
    if (m_pressed && m_duration > 0)
        m_pendingSeekMs = qint64(m_hoverRatio * m_duration);
    update();
}

void QWProgressSlider::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_pressed)
        return;
    m_pressed = false;
    animateHandle(1.0);
    // 松手一次 seek（pendingSeekMs 语义；点击=按点直接 seek）
    emitSeek(m_pendingSeekMs >= 0 ? m_pendingSeekMs : qint64(ratioAt(event->pos()) * m_duration));
    update();
}

void QWProgressSlider::wheelEvent(QWheelEvent *event)
{
    QWWheel::scrollParent(this, event);
}

void QWProgressSlider::keyPressEvent(QKeyEvent *event)
{
    // 键盘步进即时生效。
    const qint64 step = qMax<qint64>(5000, m_duration / 40);
    switch (event->key()) {
    case Qt::Key_Left:  emitSeek(m_position - step); return;
    case Qt::Key_Right: emitSeek(m_position + step); return;
    default: break;
    }
    QWidget::keyPressEvent(event);
}

void QWProgressSlider::leaveEvent(QEvent *)
{
    m_hovered = false;
    update();
}

void QWProgressSlider::enterEvent(QEnterEvent *)
{
    m_hovered = true;
    update();
}

bool QWProgressSlider::event(QEvent *e)
{
    // 自带气泡：屏蔽系统 tooltip 干扰
    if (e->type() == QEvent::ToolTip)
        return true;
    return QWidget::event(e);
}

QWSlider::QWSlider(Qt::Orientation orientation, QWidget *parent)
    : QSlider(orientation, parent)
{
    setCursor(Qt::PointingHandCursor);
}

qreal QWSlider::valueFraction() const
{
    // 计算从最小值开始的视觉比例。竖向均衡器按上正下负的方向显示。
    const qreal span = maximum() - minimum();
    const qreal f = span > 0 ? qreal(value() - minimum()) / span : 0.0;
    if (orientation() == Qt::Vertical && !invertedAppearance())
        return 1.0 - f;
    return f;
}

QPointF QWSlider::ballCenter() const
{
    // 手柄圆心与点击映射共用 kTravelInset。
    const bool horiz = orientation() == Qt::Horizontal;
    const qreal travel = qMax<qreal>(1, (horiz ? width() : height()) - 2 * kTravelInset);
    const qreal d = valueFraction() * travel;
    if (horiz)
        return invertedAppearance()
            ? QPointF(width() - kTravelInset - d, height() / 2.0)
            : QPointF(kTravelInset + d, height() / 2.0);
    return invertedAppearance()
        ? QPointF(width() / 2.0, height() - kTravelInset - d)
        : QPointF(width() / 2.0, kTravelInset + d);
}

QRectF QWSlider::handleRect() const
{
    // 返回包含描边的手柄边界。
    const qreal d = (kHandleD + kHandleStroke) * m_handleScale;
    const QPointF c = ballCenter();
    return QRectF(c.x() - d / 2.0, c.y() - d / 2.0, d, d);
}

void QWSlider::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QWTheme *theme = QWTheme::instance();
    const bool active = m_hovered || isSliderDown();
    const bool horiz = orientation() == Qt::Horizontal;
    const int barH = active ? kActiveBar : kNormalBar;
    // 轨道带：行程内缩（横=行中线、竖=列中线；竖排线宽=barH 同一常量）
    const QRectF band = horiz
        ? QRectF(kTravelInset, (height() - barH) / 2.0,
                 qMax<qreal>(1, width() - 2 * kTravelInset), barH)
        : QRectF((width() - barH) / 2.0, kTravelInset, barH,
                 qMax<qreal>(1, height() - 2 * kTravelInset));
    const QPointF c = ballCenter();
    QRectF fill;
    if (horiz) {
        if (!invertedAppearance())
            fill = QRectF(band.left(), band.top(), qMax<qreal>(0, c.x() - band.left()), band.height());
        else
            fill = QRectF(c.x(), band.top(), qMax<qreal>(0, band.right() - c.x()), band.height());
    } else if (invertedAppearance()) {   // min 在下：自下而上填充
        fill = QRectF(band.left(), c.y(), band.width(), qMax<qreal>(0, band.bottom() - c.y()));
    } else {                             // min 在上：自上而下填充
        fill = QRectF(band.left(), band.top(), band.width(), qMax<qreal>(0, c.y() - band.top()));
    }
    drawSliderChrome(&p, theme, band, fill, c, active, m_handleScale, isEnabled(), true);
}

void QWSlider::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QSlider::enterEvent(event);
}

void QWSlider::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QSlider::leaveEvent(event);
}

void QWSlider::setValueFromPos(const QPoint &pos)
{
    // 点击按行程线性映射，超出时取端点值。
    const bool horiz = orientation() == Qt::Horizontal;
    const qreal travel = qMax<qreal>(1, (horiz ? width() : height()) - 2 * kTravelInset);
    qreal d;
    if (horiz)
        d = invertedAppearance() ? qreal(width() - kTravelInset - pos.x())
                                 : qreal(pos.x() - kTravelInset);
    else
        d = invertedAppearance() ? qreal(height() - kTravelInset - pos.y())
                                 : qreal(pos.y() - kTravelInset);
    const qreal vf = qBound<qreal>(0, d / travel, 1);
    const int v = minimum() + qRound(vf * (maximum() - minimum()));
    if (v == value())
        return;
    setValue(v);            // tracking → valueChanged 实时（宿主回读链不感知）
    emit sliderMoved(v);    // 裸 QSlider 拖动同信号（音量链 sliderMoved 兼容）
}

void QWSlider::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QSlider::mousePressEvent(event);
        return;
    }
    setSliderDown(true);    // QSlider 语义：isSliderDown 宿主抑制回写（refreshVolumeUi）
    setValueFromPos(event->pos());
    auto *anim = new QPropertyAnimation(this, "handleScale", this);
    anim->setDuration(140);
    anim->setEndValue(kPressScale);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
    event->accept();
}

void QWSlider::mouseMoveEvent(QMouseEvent *event)
{
    if (!isSliderDown()) {
        QSlider::mouseMoveEvent(event);
        return;
    }
    setValueFromPos(event->pos());
    event->accept();
}

void QWSlider::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !isSliderDown()) {
        QSlider::mouseReleaseEvent(event);
        return;
    }
    // setSliderDown 会发送 sliderPressed 或 sliderReleased，不要重复发送。
    setSliderDown(false);
    auto *anim = new QPropertyAnimation(this, "handleScale", this);
    anim->setDuration(140);
    anim->setEndValue(1.0);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
    event->accept();
}

// ------------------------------------------------------- QWVolumeSlider

QWVolumeSlider::QWVolumeSlider(QWidget *parent)
    : QWSlider(Qt::Horizontal, parent)
{
    setRange(0, 100);
    setPageStep(5);
}

void QWSlider::wheelEvent(QWheelEvent *event)
{
    QWWheel::scrollParent(this, event);
}

// ------------------------------------------------------- QWVolumePopup

QWVolumePopup::QWVolumePopup(QWidget *anchor, QWidget *parent)
    : QWPopup(ActivateMode::InWindow, anchor ? anchor->window() : parent)
{
    // 播放条在歌词页会换父控件，音量气泡始终留在主窗，不受播放条裁剪。
    setAnchor(anchor);
    setPreferredEdge(QWPopup::Edge::Above);
    setAnchorAlign(Qt::AlignHCenter);
    setAnchorGap(contentMargin());   // 阴影留白带不拦截锚点上缘的点击
    // 开始拖动宿主时关闭音量浮窗。
    setMovePolicy(QWPopup::MovePolicy::CloseOnMove);

    m_hoverOpen.setSingleShot(true);
    m_hoverOpen.setInterval(320);
    connect(&m_hoverOpen, &QTimer::timeout, this, [this] {
        // 经过音量钮后打开列表、菜单或对话框时，迟到的悬停不能盖住它。
        if (!hasOpenPopup() && !QApplication::activePopupWidget())
            open();
    });

    m_graceClose.setSingleShot(true);
    m_graceClose.setInterval(200);
    connect(&m_graceClose, &QTimer::timeout, this, [this] {
        if (!m_pinned && shouldDismissOnOutsidePress() && !pointerOverEither())
            close_();
    });

    // 基座任何途径关闭（外点穿透/Esc 兜底/宿主 hide/程序化）→ 状态统一复位
    connect(this, &QWPopup::closed, this, &QWVolumePopup::onClosed);

    m_content = new QWidget;
    auto *layout = new QHBoxLayout(m_content);
    layout->setContentsMargins(14, 10, 14, 10);
    layout->setSpacing(8);

    m_muteBtn = QWButton::icon(QStringLiteral("volume-2"), QStringLiteral("静音"), m_content);
    m_muteBtn->setObjectName(QStringLiteral("muteToggle"));
    // id 规则重读（applyVariant 同契约：objectName/动态属性变更后
    // unpolish/polish 让 QSS 规则缓存重算）
    m_muteBtn->style()->unpolish(m_muteBtn);
    m_muteBtn->style()->polish(m_muteBtn);
    m_muteBtn->setFixedSize(28, 28);
    m_muteBtn->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(m_muteBtn);
    connect(m_muteBtn, &QWButton::clicked, this, [this] {
        if (m_onMuteToggle) {
            m_onMuteToggle();
            refreshMuteIcon();
        }
    });

    // 为三位百分比预留固定宽度，以免调节时滑杆移动。
    m_volumeValue = new QLabel(m_content);
    m_volumeValue->setObjectName(QStringLiteral("volumePercent"));
    m_volumeValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    QFont vf = m_volumeValue->font();
    vf.setFamily(AppFont::textFamily());   // 数字钉文本主族（lucide 链首吞字形坑同避）
    vf.setPixelSize(11);
    m_volumeValue->setFont(vf);
    const int valueW = QFontMetrics(vf).horizontalAdvance(QStringLiteral("100")) + 2;
    m_volumeValue->setFixedWidth(valueW);
    const auto applyInk = [this] {
        m_volumeValue->setStyleSheet(QStringLiteral("color: %1;")
            .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
    };
    applyInk();
    connect(QWTheme::instance(), &QWTheme::changed, m_volumeValue, applyInk);
    layout->addWidget(m_volumeValue);
    m_content->setFixedSize(28 + 28 + 8 + 136 + 8 + valueW, 48);   // margins28+钮+gap+滑杆+gap+数字

    setContent(m_content);
}

void QWVolumePopup::setSlider(QWVolumeSlider *slider)
{
    if (!m_content)
        return;
    delete m_slider;   // 重复注入即换（所有权原归内容区）
    m_slider = slider;
    if (!slider)
        return;
    slider->setParent(m_content);
    connect(slider, &QSlider::sliderPressed, &m_graceClose, &QTimer::stop);
    connect(slider, &QSlider::sliderReleased, this, &QWVolumePopup::scheduleGraceClose);
    slider->setMinimumWidth(136);   // 钮 28 - gap - 滑杆 136 - gap - 数字列（ctor 同式）
    static_cast<QHBoxLayout *>(m_content->layout())->insertWidget(1, slider, 1);
    // 音量数值与滑杆同步更新。
    connect(slider, &QSlider::valueChanged, this, [this](int v) {
        if (m_volumeValue)
            m_volumeValue->setText(QString::number(v));
    });
    m_volumeValue->setText(QString::number(slider->value()));
    refreshMuteIcon();
}

void QWVolumePopup::onClosed()
{
    // 状态复位集中在 closed 链（close_()/外点/Esc/宿主关闭同一路径）
    m_visible = false;
    m_pinned = false;
    // 拖动中 Esc 或主窗移动强制收起时，滑杆收不到 release。
    if (m_slider && m_slider->isSliderDown()) {
        m_slider->setSliderDown(false);
        for (auto *animation : m_slider->findChildren<QPropertyAnimation *>())
            if (animation->propertyName() == "handleScale")
                animation->stop();
        m_slider->setHandleScale(1.0);
    }
    m_hoverOpen.stop();
    m_graceClose.stop();
    emit visibleChanged2(false);
}

void QWVolumePopup::setMuteHandlers(std::function<bool()> mutedProvider,
                                    std::function<void()> onToggle)
{
    m_mutedProvider = std::move(mutedProvider);
    m_onMuteToggle = std::move(onToggle);
    refreshMuteIcon();
}

void QWVolumePopup::refreshMuteIcon()
{
    if (!m_muteBtn)
        return;
    const bool muted = m_mutedProvider && m_mutedProvider();
    m_muteBtn->setIconName(muted ? QStringLiteral("volume-x")
                                 : QStringLiteral("volume-2"));
    m_muteBtn->setToolTip(muted ? tr("取消静音") : tr("静音"));
}

bool QWVolumePopup::shouldDismissOnOutsidePress() const
{
    return !m_slider || !m_slider->isSliderDown();
}

bool QWVolumePopup::pointerOverEither() const
{
    // 弹窗可能截获悬停事件。根据全局指针位置判断是否仍在按钮或浮窗内。
    const QWidget *under = QApplication::widgetAt(QCursor::pos());
    return under && (under == anchor()
                     || under == this
                     || (anchor() && anchor()->isAncestorOf(under))
                     || isAncestorOf(under));
}

void QWVolumePopup::anchorHovered()
{
    if (!m_visible && !m_pinned)
        m_hoverOpen.start();
    else
        m_graceClose.stop();
}

void QWVolumePopup::anchorLeft()
{
    m_hoverOpen.stop();
    scheduleGraceClose();
}

void QWVolumePopup::anchorClicked()
{
    if (m_visible && !m_pinned) {
        // 已悬停弹出 → 点击转常开
        m_pinned = true;
        m_graceClose.stop();
    } else if (m_visible && m_pinned) {
        m_pinned = false;
        close_();
    } else {
        open();
        m_pinned = m_visible;
    }
}

void QWVolumePopup::open()
{
    if (m_visible || !anchor() || !anchor()->isVisible() || QWDialogHost::instance()->top())
        return;
    m_hoverOpen.stop();
    popup();   // 基座定位 + 显示
    m_visible = isVisible();
    if (m_visible)
        emit visibleChanged2(true);
}

void QWVolumePopup::scheduleGraceClose()
{
    if (m_visible && !m_pinned && shouldDismissOnOutsidePress())
        m_graceClose.start();
}

void QWVolumePopup::close_()
{
    m_hoverOpen.stop();
    m_graceClose.stop();
    if (isVisible())
        close();       // → closeEvent → closed() → onClosed()（状态复位/信号统一）
    else
        onClosed();    // 不可见时 close() 不发事件，直接复位
}

void QWVolumePopup::enterEvent(QEnterEvent *)
{
    m_graceClose.stop();
}

void QWVolumePopup::leaveEvent(QEvent *)
{
    scheduleGraceClose();
}
