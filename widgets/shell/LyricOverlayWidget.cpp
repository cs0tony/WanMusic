// SPDX-License-Identifier: Apache-2.0

#include "LyricOverlayWidget.h"
#include "QWStageColors.h"

#include "LyricPageHost.h"

#include "../controls/QWIcon.h"

#include <QApplication>
#include <QFocusEvent>
#include <QPainter>

namespace {
constexpr int kSlideMs = 420;
constexpr int kHideAnimMs = 500;
constexpr int kHideDelayMs = 3000;
constexpr int kHideOffsetPx = 76;
constexpr int kPlayBarHeight = 78;
constexpr int kWatchdogMs = 600;       // 滑动动画超时上限

constexpr int kCollapseX = 20;
constexpr int kButtonSide = 40;
constexpr int kButtonStep = kButtonSide + 2;
constexpr int kButtonRadius = 10;

QEasingCurve bezierSpline(qreal c1x, qreal c1y, qreal c2x, qreal c2y)
{
    // 最后一对坐标为贝塞尔曲线终点。
    QEasingCurve curve;
    curve.setType(QEasingCurve::BezierSpline);
    curve.addCubicBezierSegment(QPointF(c1x, c1y), QPointF(c2x, c2y), QPointF(1.0, 1.0));
    return curve;
}
} // namespace

// ─────────────────────────── LyricIconButton ───────────────────────────

LyricIconButton::LyricIconButton(const QString &lucideName, const QString &toolTip,
                                 QWidget *parent, int glyphPx)
    : QPushButton(parent), m_lucideName(lucideName), m_glyphPx(glyphPx)
{
    setCursor(Qt::PointingHandCursor);
    setFlat(true);
    setFixedSize(kButtonSide, kButtonSide);
    setToolTip(toolTip);
    setAccessibleName(toolTip);
    setFocusPolicy(Qt::StrongFocus);
    // macOS 原生焦点框独立于 paintEvent，弹层归还焦点时也会画。键盘焦点由本控件绘制。
    setAttribute(Qt::WA_MacShowFocusRect, false);
    setAttribute(Qt::WA_LayoutUsesWidgetRect);
}

void LyricIconButton::focusInEvent(QFocusEvent *event)
{
    m_keyboardFocus = event->reason() == Qt::TabFocusReason
        || event->reason() == Qt::BacktabFocusReason || event->reason() == Qt::ShortcutFocusReason;
    QPushButton::focusInEvent(event);
}

void LyricIconButton::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (isEnabled() && m_hovered) {
        p.setPen(Qt::NoPen);
        p.setBrush(QWStageColors::hover);
        p.drawRoundedRect(rect(), kButtonRadius, kButtonRadius);
    }
    if (hasFocus() && m_keyboardFocus) {
        p.setPen(QWStageColors::ink);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(rect().adjusted(2, 2, -2, -2), kButtonRadius, kButtonRadius);
    }
    p.setPen(isEnabled() ? QWStageColors::ink : QWStageColors::disabled);
    if (isEnabled() && isCheckable() && !isChecked())
        p.setOpacity(0.7);
    const QString glyph = QWIcon::glyph(m_lucideName);
    if (glyph.isEmpty() || QWIcon::fontFamily().isEmpty())
        return;
    QFont f;
    f.setFamily(QWIcon::fontFamily());
    f.setPixelSize(m_glyphPx);
    p.setFont(f);
    p.drawText(rect(), Qt::AlignCenter, glyph);
}

void LyricIconButton::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QPushButton::enterEvent(event);
}

void LyricIconButton::leaveEvent(QEvent *event)
{
    clearHover();
    QPushButton::leaveEvent(event);
}

void LyricIconButton::clearHover()
{
    if (m_hovered) {
        m_hovered = false;
        update();
    }
}

// ─────────────────────────── LyricOverlayWidget ───────────────────────────

LyricOverlayWidget::LyricOverlayWidget(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_LayoutUsesWidgetRect);
    setVisible(false);

    m_collapseBtn = new LyricIconButton(QStringLiteral("chevron-down"), tr("收起歌词"), this, 22);
    m_themeBtn = new LyricIconButton(QStringLiteral("palette"), tr("歌词界面"), this);
    m_styleBtn = new LyricIconButton(QStringLiteral("sliders-horizontal"), tr("播放器样式"), this);
    m_translateBtn = new LyricIconButton(QStringLiteral("languages"), tr("翻译"), this);
    m_translateBtn->setCheckable(true);
    m_translateBtn->setChecked(true);

    connect(m_collapseBtn, &QPushButton::clicked, this,
            &LyricOverlayWidget::collapseRequested);
    connect(m_themeBtn, &QPushButton::clicked, this,
            &LyricOverlayWidget::themeDialogRequested);
    connect(m_styleBtn, &QPushButton::clicked, this,
            &LyricOverlayWidget::styleDialogRequested);
    connect(m_translateBtn, &QPushButton::toggled, this, &LyricOverlayWidget::translateToggled);

    m_slide.setParent(this);
    m_slide.setTargetObject(this);
    m_slide.setPropertyName("slideGeometry");
    m_slide.setDuration(kSlideMs);
    m_slide.setEasingCurve(bezierSpline(0.30, 0.08, 0.00, 1.00));
    connect(&m_slide, &QPropertyAnimation::finished, this,
            &LyricOverlayWidget::finishSlide);

    m_hide.setParent(this);
    m_hide.setDuration(kHideAnimMs);
    m_hide.setEasingCurve(QEasingCurve::OutExpo);
    connect(&m_hide, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_hideOffset = v.toInt();
        applyLayout();
        emit hideOffsetChanged(m_hideOffset);
    });

    // 歌词页停稳后开始计时，静止三秒后隐藏控件。
    m_hideDelay.setSingleShot(true);
    m_hideDelay.setInterval(kHideDelayMs);
    connect(&m_hideDelay, &QTimer::timeout, this, [this] {
        if (m_autoHideEnabled && m_phase == Phase::Open)
            animateHideTo(kHideOffsetPx);
    });

    // 动画定时器未按时触发时，超时后直接切换到目标状态。
    m_slideWatchdog.setSingleShot(true);
    m_slideWatchdog.setInterval(kWatchdogMs);
    connect(&m_slideWatchdog, &QTimer::timeout, this, [this] {
        if (m_slide.state() == QAbstractAnimation::Running) {
            m_slide.stop();
            finishSlide();
        }
    });
}

void LyricOverlayWidget::initialize(LyricPageHost *stage, QWidget *playBar,
                                    QWidget *titleBar)
{
    m_stage = stage;
    m_playBar = playBar;
    m_titleBar = titleBar;
    if (m_stage) {
        m_stage->setParent(this);
        m_stage->setGeometry(rect());
        m_stage->lower();   // 舞台垫底，播放条/按钮浮上
    }
    setGeometry(pageRect());
    applyLayout();
}

QRect LyricOverlayWidget::pageRect() const
{
    // 覆盖整个中央区域，包括标题栏。
    const QWidget *p = parentWidget();
    return p ? p->rect() : rect();
}

int LyricOverlayWidget::stageBtnY() const
{
#ifdef Q_OS_MAC
    return 40 - m_hideOffset * 2;
#else
    return 10 - m_hideOffset;
#endif
}

int LyricOverlayWidget::playBarY() const
{
    return height() - kPlayBarHeight + m_hideOffset;
}

void LyricOverlayWidget::applyLayout()
{
    const int w = width();
    const int h = height();
    if (m_stage) {
        m_stage->setGeometry(0, 0, w, h);
    }
    if (m_playBar && m_playBar->parentWidget() == this) {
        m_playBar->setGeometry(0, h - kPlayBarHeight + m_hideOffset, w, kPlayBarHeight);
        if (!m_styleActive)
            m_playBar->raise();
    }
    // 顶部按钮组（overlay 子项：滑入/滑出期间随页浮动；落定后 reparent 到
    // central 浮上 title 栏，坐标同为窗口坐标——overlay 落定在 (0,0)）
    const int by = stageBtnY();
    int x = kCollapseX;
    for (auto *button : {m_collapseBtn, m_themeBtn, m_styleBtn, m_translateBtn}) {
        button->move(x, by);
        x += kButtonStep;
    }
}

void LyricOverlayWidget::startSlide(const QRect &to, bool opening)
{
    m_slide.stop();
    m_slide.setStartValue(geometry());
    m_slide.setEndValue(to);
    m_slide.setEasingCurve(opening ? bezierSpline(0.30, 0.08, 0.00, 1.00)
                                   : bezierSpline(0.50, 0.08, 0.00, 1.00));
    m_slide.start();
    m_slideWatchdog.start();
}

void LyricOverlayWidget::openPage()
{
    if (m_phase == Phase::Open || m_phase == Phase::Opening) {
        return;
    }
    if (!m_playBar)
        return;
    m_hide.stop();
    m_hideOffset = 0;
    emit hideOffsetChanged(0);
    if (m_phase == Phase::Closing) {
        // 滑出过程中反向打开时从当前位置继续，避免跳到窗口底部。
        m_phase = Phase::Opening;
        startSlide(pageRect(), true);
        return;
    }
    m_phase = Phase::Opening;
    // 播放条移入覆盖层，保持在歌词界面上方。
    m_playBar->setParent(this);
    setVisible(true);
    raise();
    if (m_titleBar)
        m_titleBar->raise();
    applyLayout();
    // 动画期间按钮随歌词页移动。
    for (QWidget *b : { m_collapseBtn, m_themeBtn, m_styleBtn, m_translateBtn }) {
        b->setParent(this);
        b->show();
    }
    applyLayout();
    setGeometry(QRect(0, pageRect().height(), pageRect().width(), pageRect().height()));
    startSlide(pageRect(), true);
    if (!m_mouseFilterInstalled) {
        QApplication::instance()->installEventFilter(this);
        m_mouseFilterInstalled = true;
    }
}

void LyricOverlayWidget::closePage()
{
    if (m_phase == Phase::Closed || m_phase == Phase::Closing)
        return;
    if (m_phase == Phase::Opening) {
        // 正在滑入时从当前位置反向滑出。
        m_phase = Phase::Closing;
        startSlide(QRect(0, pageRect().height(), pageRect().width(), pageRect().height()),
                   false);
        return;
    }
    // 已落定：按钮收回页内随滑出（撤销 QWK 标记先行）
    m_phase = Phase::Closing;
    emit chromeDisengaged();
    m_hideDelay.stop();
    for (QWidget *b : { m_collapseBtn, m_themeBtn, m_styleBtn, m_translateBtn }) {
        const QRect g = b->geometry();
        b->setParent(this);
        b->setGeometry(g);
        b->raise();
    }
    applyLayout();
    startSlide(QRect(0, pageRect().height(), pageRect().width(), pageRect().height()),
               false);
}

void LyricOverlayWidget::finishSlide()
{
    m_slideWatchdog.stop();
    const bool opening = m_phase == Phase::Opening;
    if (opening) {
        m_phase = Phase::Open;
        // 超时结束时动画可能未完成，显式设置最终位置。
        setGeometry(pageRect());
        // 动画结束后将按钮移到标题栏上方。
        for (QWidget *b : { m_collapseBtn, m_themeBtn, m_styleBtn, m_translateBtn }) {
            const QRect g = b->geometry();
            b->setParent(parentWidget());
            b->setGeometry(g);
            b->show();
            b->raise();
        }
        emit chromeEngaged();
        applyLayout();
        if (m_autoHideEnabled)
            m_hideDelay.start();
        emit slideInFinished();
    } else {
        m_phase = Phase::Closed;
        // 终态贴齐（滑出 = 底部全高，hide() 后不再可见，几何保持确定性）
        setGeometry(QRect(0, pageRect().height(), pageRect().width(),
                          pageRect().height()));
        m_hide.stop();
        m_hideOffset = 0;
        emit hideOffsetChanged(0);
        m_hideDelay.stop();
        if (m_playBar && m_playBar->parentWidget() == this)
            m_playBar->hide();
        setVisible(false);
        for (QWidget *b : { m_collapseBtn, m_themeBtn, m_styleBtn, m_translateBtn })
            b->hide();
        if (m_mouseFilterInstalled) {
            QApplication::instance()->removeEventFilter(this);
            m_mouseFilterInstalled = false;
        }
        emit slideOutFinished();
    }
}

void LyricOverlayWidget::syncWindowResize()
{
    const QRect full = pageRect();
    setGeometry(full);
    if (m_slide.state() == QAbstractAnimation::Running) {
        m_slide.setEndValue(m_phase == Phase::Opening
                                ? full
                                : QRect(0, full.height(), full.width(), full.height()));
    }
    applyLayout();
}

void LyricOverlayWidget::animateHideTo(int target)
{
    if (m_hide.state() == QAbstractAnimation::Running) {
        // 连续鼠标移动只续静止计时，避免恢复动画每一帧都被重启。
        if (m_hide.endValue().toInt() == target)
            return;
        m_hide.stop();
    }
    if (m_hideOffset == target)
        return;
    m_hide.setStartValue(m_hideOffset);
    m_hide.setEndValue(target);
    m_hide.start();
}

void LyricOverlayWidget::setStyleActive(bool active)
{
    if (m_styleActive == active)
        return;
    m_styleActive = active;
    if (active) {
        // 舞台遮住触发按钮时可能收不到 leave，先撤掉悬停底，避免透过遮罩或关闭后残留。
        m_styleBtn->clearHover();
        // 顶栏和四颗按钮在 central，播放条在本层。两级一起置顶，遮罩才能截获全部输入。
        m_hideDelay.stop();
        m_hide.stop();
        raise();
        m_stage->raise();
    } else {
        m_titleBar->raise();
        m_playBar->raise();
        for (auto *button : chromeButtons())
            button->raise();
        if (isOpen()) {
            m_styleBtn->setFocus(Qt::OtherFocusReason);
            nudgeMouseActivity();
        }
    }
}

void LyricOverlayWidget::nudgeMouseActivity()
{
    if (m_phase != Phase::Open || m_styleActive)
        return;
    animateHideTo(0);
    if (m_autoHideEnabled) {
        m_hideDelay.stop();
        m_hideDelay.start();
    }
}

void LyricOverlayWidget::forceHideChrome()
{
    // 直接设置静止状态，避免真实鼠标移动中断动画而影响截图。
    if (m_phase != Phase::Open)
        return;
    m_hide.stop();
    m_hideOffset = kHideOffsetPx;
    applyLayout();
    emit hideOffsetChanged(m_hideOffset);
}

void LyricOverlayWidget::setAutoHideEnabled(bool enabled)
{
    m_autoHideEnabled = enabled;
    // 停止计时并恢复所有控件。
    if (!enabled) {
        m_hideDelay.stop();
        animateHideTo(0);
    } else if (m_phase == Phase::Open && !m_styleActive) {
        m_hideDelay.start();
    }
}

qreal LyricOverlayWidget::chromeOpacity() const
{
    return 1.0 - qreal(m_hideOffset) / kHideOffsetPx;
}

void LyricOverlayWidget::setTranslationAvailable(bool available)
{
    m_translateBtn->setEnabled(available);
    m_translateBtn->setCursor(available ? Qt::PointingHandCursor : Qt::ArrowCursor);
    m_translateBtn->setToolTip(available ? tr("翻译") : tr("当前歌曲暂无译文"));
}

QList<QWidget *> LyricOverlayWidget::chromeButtons() const
{
    return { m_collapseBtn, m_themeBtn, m_styleBtn, m_translateBtn };
}

bool LyricOverlayWidget::eventFilter(QObject *watched, QEvent *event)
{
    // 应用级过滤可同时捕捉标题栏和浮层中的鼠标活动。
    if (event->type() == QEvent::MouseMove) {
        if (auto *w = qobject_cast<QWidget *>(watched);
            w && w->window() == window()) {
            nudgeMouseActivity();
        }
    }
    return QWidget::eventFilter(watched, event);
}
