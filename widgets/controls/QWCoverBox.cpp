// SPDX-License-Identifier: Apache-2.0

#include "QWCoverBox.h"

#include "CoverLoader.h"
#include "QWIcon.h"
#include "QWStageColors.h"
#include "QWLoadingOverlay.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVariantAnimation>

// 悬停层在淡出完成前保持可见，快速进出时从当前透明度继续动画。
// 隐藏时由封面直接处理点击，显示时由覆盖层转发。
class CoverHoverOverlay final : public QWidget
{
public:
    explicit CoverHoverOverlay(QWidget *host)
        : QWidget(host)
    {
        setCursor(Qt::PointingHandCursor);   // 与封面本体点击语义同光标
        setGeometry(host->rect());
        hide();
        host->installEventFilter(this);
        m_anim.setDuration(140);
        m_anim.setEasingCurve(QEasingCurve::OutCubic);
        connect(&m_anim, &QVariantAnimation::valueChanged, this,
                [this](const QVariant &v) {
                    m_opacity = qBound(0.0, v.toDouble(), 1.0);
                    update();
                });
        connect(&m_anim, &QVariantAnimation::finished, this, [this] {
            if (!m_targetShown)
                hide();
        });
        // 主题切换 → scrim/图标 重取（自绘面不走 QSS，需显式重绘）
        connect(QWTheme::instance(), &QWTheme::changed, this,
                qOverload<>(&QWidget::update));
    }

    // 圆角半径供给（宿主当前形态：圆角盒=钳制半径 / 正圆=半边）
    void setRadiusProvider(std::function<qreal(const QRectF &)> provider)
    {
        m_radiusOf = std::move(provider);
    }
    void setIconName(const QString &lucideName)
    {
        m_iconName = lucideName;
        update();
    }

    std::function<void()> onClick;   // 覆盖层点击 → 宿主转发（clicked 同链）

    bool targetShown() const { return m_targetShown; }
    qreal opacity() const { return m_opacity; }

    // 图标墨迹边界与绘制共用计算路径，字体未加载时返回空矩形。
    QRectF glyphRect() const
    {
        const QFont f = iconFont();
        const QString glyph = QWIcon::glyph(m_iconName);
        if (f.family().isEmpty() || glyph.isEmpty())
            return QRectF();
        const QRectF tight(QFontMetrics(f).boundingRect(glyph));
        const QPointF c(QRectF(rect()).center());
        return tight.translated(c - tight.center());
    }

    // in=true 浮现（show + 0→1），false 退场（→0，finished 隐藏）。
    // 已在向目标过渡途中 / 已达目标终态 → no-op；中途反向自当前透明度续变
    //（不回跳起点，快速进出不打闪）。
    void fadeTo(bool in)
    {
        if (m_targetShown == in && m_anim.state() == QAbstractAnimation::Running)
            return;   // 过渡途中同向 → 已在正轨
        if (m_targetShown == in
            && ((in && m_opacity >= 1.0) || (!in && m_opacity <= 0.0)))
            return;   // 已达目标终态
        m_targetShown = in;
        m_anim.stop();
        if (!in && m_opacity <= 0.0 && !isVisible())
            return;   // 退场真无操作（已隐藏且全透明，不起无谓动画拍）
        if (in)
            show();
        m_anim.setStartValue(m_opacity);
        m_anim.setEndValue(in ? 1.0 : 0.0);
        m_anim.start();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == parentWidget() && event->type() == QEvent::Resize) {
            setGeometry(parentWidget()->rect());
            return false;
        }
        return QWidget::eventFilter(watched, event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && onClick)
            onClick();
        // 接受按压以阻止事件传给父控件，否则同一次点击会切换两次歌词页。
        event->accept();
    }

    void paintEvent(QPaintEvent *) override
    {
        if (m_opacity <= 0.0)
            return;   // 淡出已尽（与隐藏等价的透明拍）不落墨
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setOpacity(m_opacity);
        // 显式传透明边框。默认构造的 QColor 无效，可能绘制成黑色。
        const QRectF box(rect());
        QWTheme::drawRoundedFrame(&p, box,
                                  m_radiusOf ? m_radiusOf(box) : 0.0,
                                  QWTheme::instance()->color(
                                      QWTheme::Role::LyricBarOverlay),
                                  Qt::transparent, 0);
        // 居中图标：lucide 显式设族（QWIcon 契约第 3 层——自绘 paint 路径）
        const QFont f = iconFont();
        const QString glyph = QWIcon::glyph(m_iconName);
        if (f.family().isEmpty() || glyph.isEmpty())
            return;
        p.setFont(f);
        p.setPen(QWStageColors::ink);
        // drawText(QPointF)=基线原点：墨迹紧盒中心钉在覆盖层几何中心
        const QRectF tight(QFontMetrics(f).boundingRect(glyph));
        const QPointF c(box.center());
        p.drawText(c - QPointF(tight.center().x(), tight.center().y()), glyph);
    }

private:
    QFont iconFont() const
    {
        QFont f;
        f.setFamily(QWIcon::fontFamily());
        f.setPixelSize(m_glyphPx);
        return f;
    }

    QVariantAnimation m_anim;
    std::function<qreal(const QRectF &)> m_radiusOf;
    QString m_iconName;
    int m_glyphPx = 20;
    bool m_targetShown = false;
    qreal m_opacity = 0.0;
};

QWCoverBox::QWCoverBox(QWidget *parent)
    : QWidget(parent)
{
    // 加载弧线为子件覆盖层：显隐/计时全部内聚，宿主布局零参与
    m_loadingOverlay = new QWLoadingOverlay(this);
    m_loadingOverlay->hide();
    connect(QWTheme::instance(), &QWTheme::changed, this,
            qOverload<>(&QWidget::update));
}

void QWCoverBox::setCornerRadius(qreal r)
{
    m_radius = qMax<qreal>(0, r);
    update();
}

void QWCoverBox::setCircle(bool on)
{
    m_circle = on;
    update();
}

void QWCoverBox::setPlaceholder(const QString &lucideName)
{
    m_placeholder = lucideName;
    update();
}

void QWCoverBox::setGlyphPixelSize(int px)
{
    m_glyphPx = qMax(8, px);
    update();
}

void QWCoverBox::setSurfaceRole(QWTheme::Role role)
{
    m_surface = role;
    update();
}

void QWCoverBox::setCoverPixmap(const QPixmap &pm)
{
    ++m_coverRequest;
    m_coverUrl.clear();
    m_requestPixels = 0;
    if (m_manageLoading)
        setLoading(false);
    m_manageLoading = false;
    m_pixmap = pm;
    update();
}

void QWCoverBox::setCoverSource(const QString &url, int requestPixels, bool showLoading)
{
    if (m_coverUrl != url || m_requestPixels != requestPixels) {
        m_pixmap = {};
        update();
    } else if (!m_pixmap.isNull()) {
        return;
    }
    m_coverUrl = url;
    m_requestPixels = requestPixels;
    m_manageLoading = showLoading;
    if (m_manageLoading)
        setLoading(!url.isEmpty() && m_pixmap.isNull());
    loadCover();
}

void QWCoverBox::loadCover()
{
    const auto request = ++m_coverRequest;
    if (m_coverUrl.isEmpty())
        return;
    CoverLoader::instance()->fetch(m_coverUrl, {m_requestPixels, qMin(width(), height())}, this,
        [self = QPointer(this), request](const QPixmap &pm) {
            if (!self || request != self->m_coverRequest)
                return;
            if (self->m_manageLoading)
                self->setLoading(false);
            if (!pm.isNull()) {
                self->m_pixmap = pm;
                self->update();
            }
        });
}

bool QWCoverBox::event(QEvent *e)
{
    if (e->type() == QEvent::DevicePixelRatioChange)
        loadCover();
    return QWidget::event(e);
}

void QWCoverBox::setLoading(bool on)
{
    m_loadingOverlay->setLoading(on);
    // 加载优先。加载结束时若指针仍在封面上，则显示悬停层。
    refreshHoverOverlay();
}

bool QWCoverBox::isLoading() const
{
    return m_loadingOverlay->isLoading();
}

void QWCoverBox::setHoverToggleEnabled(bool on)
{
    if (m_hoverEnabled == on)
        return;
    m_hoverEnabled = on;
    if (on && !m_hoverOverlay) {
        m_hoverOverlay = new CoverHoverOverlay(this);
        // scrim 半径跟随宿主当前形态（圆角盒=钳制半径 / 正圆=半边），与
        // 位图圆角裁片同形
        m_hoverOverlay->setRadiusProvider([this](const QRectF &box) {
            return m_circle ? qMin(box.width(), box.height()) / 2.0
                            : qMin(m_radius, qMin(box.width(), box.height()) / 2.0);
        });
        // 覆盖层可见期拦下封面本体的点击：转发同一信号（宿主既有 toggle 链
        // 不动）；覆盖层隐藏期点击仍走 mousePressEvent 原路径
        m_hoverOverlay->onClick = [this] { emit clicked(); };
        m_hoverOverlay->setIconName(m_hoverIconName);
    }
    refreshHoverOverlay();
}

void QWCoverBox::setHoverIconName(const QString &lucideName)
{
    m_hoverIconName = lucideName;
    if (m_hoverOverlay)
        m_hoverOverlay->setIconName(lucideName);
}

#ifdef WANMUSIC_ENABLE_UI_TESTS
bool QWCoverBox::isHoverOverlayShown() const
{
    return m_hoverOverlay && m_hoverOverlay->isVisible()
        && m_hoverOverlay->targetShown();
}

qreal QWCoverBox::hoverOpacity() const
{
    return m_hoverOverlay ? m_hoverOverlay->opacity() : 0.0;
}

QRectF QWCoverBox::hoverGlyphRect() const
{
    return m_hoverOverlay ? m_hoverOverlay->glyphRect() : QRectF();
}

QWidget *QWCoverBox::hoverOverlayProbe() const
{
    return m_hoverOverlay;
}
#endif

void QWCoverBox::refreshHoverOverlay()
{
    if (!m_hoverOverlay)
        return;
    // 三真值与：显式开启 && 光标在封面内 && 非加载态（loading 在播不抢）
    m_hoverOverlay->fadeTo(m_hoverEnabled && m_cursorInside && !isLoading());
}

void QWCoverBox::enterEvent(QEnterEvent *event)
{
    m_cursorInside = true;
    refreshHoverOverlay();
    QWidget::enterEvent(event);
}

void QWCoverBox::leaveEvent(QEvent *event)
{
    m_cursorInside = false;
    refreshHoverOverlay();
    QWidget::leaveEvent(event);
}

QPainterPath QWCoverBox::clipPath() const
{
    QPainterPath path;
    const QRectF box(rect());
    const qreal r = m_circle ? qMin(box.width(), box.height()) / 2.0
                             : qMin(m_radius, qMin(box.width(), box.height()) / 2.0);
    path.addRoundedRect(box, r, r);
    return path;
}

void QWCoverBox::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        emit clicked();
    QWidget::mousePressEvent(event);
}

void QWCoverBox::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    // 透明边框须显式指定，默认构造的 QColor 无效。
    QWTheme::drawRoundedFrame(&p, QRectF(rect()),
                              m_circle ? qMin(width(), height()) / 2.0 : m_radius,
                              QWTheme::instance()->color(m_surface),
                              Qt::transparent, 0);
    if (m_pixmap.isNull()) {
        // 占位：lucide 字形（显式图标字体族，Ink2）
        if (!m_placeholder.isEmpty() && !QWIcon::fontFamily().isEmpty()) {
            const QString glyph = QWIcon::glyph(m_placeholder);
            if (!glyph.isEmpty()) {
                QFont f;
                f.setFamily(QWIcon::fontFamily());
                f.setPixelSize(m_glyphPx);
                p.setFont(f);
                p.setPen(QWTheme::instance()->color(QWTheme::Role::Ink2));
                p.drawText(rect(), Qt::AlignCenter, glyph);
            }
        }
        return;
    }
    // 位图：居中裁切 + 同形状圆角裁片（QLabel 方角位图混排伪影的根治点）
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setClipPath(clipPath());
    const QSizeF box(rect().size());
    const QSizeF src(m_pixmap.size().isEmpty() ? box : QSizeF(m_pixmap.size()));
    const qreal scale = qMax(box.width() / qMax<qreal>(1, src.width()),
                             box.height() / qMax<qreal>(1, src.height()));
    const QSizeF fitted(src.width() * scale, src.height() * scale);
    const QRectF dst((box.width() - fitted.width()) / 2.0,
                     (box.height() - fitted.height()) / 2.0,
                     fitted.width(), fitted.height());
    p.drawPixmap(dst, m_pixmap, QRectF(QPointF(0, 0), src));
}
