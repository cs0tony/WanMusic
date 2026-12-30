// SPDX-License-Identifier: Apache-2.0

#include "TitleBarWidget.h"
#include "QWStageColors.h"

#include "../controls/QWElidedLabel.h"
#include "../controls/QWLoadingOverlay.h"
#include "../controls/QWTheme.h"
#include "../controls/QWWidgets.h"

#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QHoverEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QStyle>

namespace {
constexpr int kBarHeight = 48;
constexpr int kSidebarWidth = 210;
constexpr int kLeftOffset = kSidebarWidth + 16;
constexpr int kRightMargin = 16;

#ifndef Q_OS_MAC
class CaptionButton final : public QWButton
{
public:
    CaptionButton(QStyle::StandardPixmap role, const QString &label, QWidget *parent)
        : QWButton(Variant::Icon, {}, parent), m_role(role)
    {
        setToolTip(label);
        setAccessibleName(label);
        setCursor(Qt::ArrowCursor);
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_LayoutUsesWidgetRect);
#ifdef Q_OS_WIN
        setFixedSize(46, kBarHeight);
#else
        setFixedSize(qBound(32, style()->pixelMetric(QStyle::PM_TitleBarButtonSize),
                            kBarHeight), kBarHeight);
#endif
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const bool stage = QWStageColors::active(this);
        const bool hovered = underMouse() || isDown();
        const bool close = m_role == QStyle::SP_TitleBarCloseButton;
        const auto *theme = QWTheme::instance();
        if (hovered) {
            QColor fill = stage ? QWStageColors::hover : theme->color(QWTheme::Role::Hover);
            if (isDown())
                fill = stage ? QWStageColors::selected : theme->color(QWTheme::Role::Press);
            if (close)
                fill = isDown() ? QColor(196, 43, 28, 200) : QColor(196, 43, 28);
            p.fillRect(rect(), fill);
        }
        const bool restore = m_role == QStyle::SP_TitleBarMaxButton
            && (window()->isMaximized() || window()->isFullScreen());
        const auto role = restore ? QStyle::SP_TitleBarNormalButton : m_role;
        if (!window()->isActiveWindow() && !hovered)
            p.setOpacity(0.55);
#ifdef Q_OS_WIN
        // 使用系统标题栏字形，Windows 10 回退到同码位的 MDL2。
        const QChar glyph = close ? u'\ue8bb' : restore ? u'\ue923'
            : role == QStyle::SP_TitleBarMaxButton ? u'\ue922' : u'\ue921';
        QFont font;
        font.setFamilies({QStringLiteral("Segoe Fluent Icons"), QStringLiteral("Segoe MDL2 Assets")});
        font.setPixelSize(10);
        if (QFontMetrics(font).inFont(glyph)) {
            p.setFont(font);
            p.setPen(close && hovered ? QColor(Qt::white)
                                      : stage ? QWStageColors::ink : theme->color(QWTheme::Role::Ink));
            p.drawText(rect(), Qt::AlignCenter, QString(glyph));
            return;
        }
#endif
        const int side = qBound(12, style()->pixelMetric(QStyle::PM_TitleBarButtonIconSize), 20);
        const QRect iconRect((width() - side) / 2, (height() - side) / 2, side, side);
        style()->standardIcon(role, nullptr, this).paint(&p, iconRect);
    }

private:
    const QStyle::StandardPixmap m_role;
};
#endif

void fadeButton(QWidget *button, qreal opacity)
{
    if (opacity > 0.0 && opacity < 1.0) {
        auto *effect = qobject_cast<QGraphicsOpacityEffect *>(button->graphicsEffect());
        if (!effect) {
            effect = new QGraphicsOpacityEffect(button);
            button->setGraphicsEffect(effect);
        }
        effect->setOpacity(opacity);
    } else {
        button->setGraphicsEffect(nullptr);
    }
    // 完全隐去时退出 QWK 系统按钮命中和焦点链。
    button->setVisible(opacity > 0.0);
}
} // namespace

TitleBarWidget::TitleBarWidget(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("titleBar"));
    // 标题栏标记为拖拽区域，避免按下时触发浮窗的外部点击处理。
    setProperty("qwDragChrome", true);
    setFixedHeight(kBarHeight);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(kLeftOffset, 0, kRightMargin, 0);
    layout->setSpacing(8);

    m_back = QWButton::icon(QStringLiteral("chevron-left"), QStringLiteral("后退"), this);
    m_back->setObjectName(QStringLiteral("modeToggle"));
    m_back->setFixedSize(28, 28);
    layout->addWidget(m_back);
    m_forward = QWButton::icon(QStringLiteral("chevron-right"), QStringLiteral("前进"), this);
    m_forward->setObjectName(QStringLiteral("modeToggle"));
    m_forward->setFixedSize(28, 28);
    m_forward->hide();
    layout->addWidget(m_forward);

    auto *title = new QWElidedLabel(QStringLiteral("首页"), this);
    title->setCenterInk(true);
    m_breadcrumb = title;
    m_breadcrumb->setObjectName(QStringLiteral("breadcrumb"));
    layout->addWidget(m_breadcrumb, 0, Qt::AlignVCenter);

    // 标题右侧固定槽，不挤动标题或右行，仍属于窗口拖拽区。
    auto *slot = new QWidget(this);
    slot->setFixedSize(20, 20);
    slot->setAttribute(Qt::WA_TransparentForMouseEvents);
    layout->addWidget(slot);
    m_spinner = new QWLoadingOverlay(slot);
    m_spinner->setInset(3);
    m_spinner->setStrokeWidth(2);
    m_showDelay.setSingleShot(true);
    m_showDelay.setInterval(160);   // 快速回包不闪，结束或离开页面立即停
    connect(&m_showDelay, &QTimer::timeout, this, &TitleBarWidget::applyLeftRow);
    layout->addStretch(1);

    // 右行顺序为全屏、设置以及非 macOS 的窗口控制按钮。
    m_fullScreen = QWButton::icon(QStringLiteral("maximize-2"),
                                  QStringLiteral("全屏"), this);
    m_fullScreen->setObjectName(QStringLiteral("modeToggle"));
    m_fullScreen->setFixedSize(28, 28);
    m_fullScreen->setCheckable(true);
    connect(m_fullScreen, &QWButton::clicked, this,
            &TitleBarWidget::toggleFullScreen);
    layout->addWidget(m_fullScreen);

    m_settings = QWButton::icon(QStringLiteral("settings"), QStringLiteral("设置"), this);
    m_settings->setObjectName(QStringLiteral("modeToggle"));
    m_settings->setFixedSize(28, 28);
    m_settings->setCheckable(true);
    layout->addWidget(m_settings);

#ifndef Q_OS_MAC
    // 三键共用零间隙布局，仍是标题栏的直接子项，供 QWK 注册原生命中。
    auto *caption = new QHBoxLayout;
    caption->setSpacing(0);
    caption->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(caption);
    m_minimize = new CaptionButton(QStyle::SP_TitleBarMinButton, tr("最小化"), this);
    m_maximize = new CaptionButton(QStyle::SP_TitleBarMaxButton, tr("最大化"), this);
    m_close = new CaptionButton(QStyle::SP_TitleBarCloseButton, tr("关闭"), this);
    for (auto *button : {m_minimize, m_maximize, m_close}) {
        caption->addWidget(button);
        button->hide();
    }
    connect(m_minimize, &QWButton::clicked, this, [this] { window()->showMinimized(); });
    connect(m_maximize, &QWButton::clicked, this, [this] {
        if (window()->isFullScreen())
            toggleFullScreen();
        else
            toggleMaximizeRestore();
    });
    connect(m_close, &QWButton::clicked, this, [this] { window()->close(); });
#endif

    // 主题切换 → 双色底重绘（QSS 管不到自绘 paintEvent，走 QWTheme token）
    connect(QWTheme::instance(), &QWTheme::changed, this, qOverload<>(&QWidget::update));
}

QList<QWidget *> TitleBarWidget::interactiveChildren() const
{
    QList<QWidget *> items{m_back, m_forward, m_fullScreen, m_settings};
#ifndef Q_OS_MAC
    items << m_minimize << m_maximize << m_close;
#endif
    return items;
}

void TitleBarWidget::setImmersive(bool immersive, bool stageMode)
{
    if (m_immersive == immersive && m_stageMode == stageMode)
        return;
    m_immersive = immersive;
    m_stageMode = stageMode;
    if (!stageMode)
        setStageButtonsOpacity(1.0);
    for (auto *button : findChildren<QWButton *>(Qt::FindDirectChildrenOnly))
        QWStageColors::apply(button, stageMode);
    // 歌词页和设置页都隐藏左侧导航与分隔线，保留右侧窗口操作。仅歌词页使用透明背景。
    applyLeftRow();
    update();
}

void TitleBarWidget::setNativeFrame(bool native)
{
    if (!m_minimize || m_nativeFrame == native)
        return;
    m_nativeFrame = native;
    layout()->setContentsMargins(kLeftOffset, 0, native ? kRightMargin : 0, 0);
    setStageButtonsOpacity(m_stageButtonsOpacity);
}

void TitleBarWidget::setStageButtonsOpacity(qreal opacity)
{
    m_stageButtonsOpacity = m_stageMode ? opacity : 1.0;
    for (auto *button : {m_fullScreen, m_settings})
        fadeButton(button, m_stageButtonsOpacity);
#ifndef Q_OS_MAC
    const qreal captionOpacity = m_nativeFrame ? 0.0
        : window()->isFullScreen() ? m_stageButtonsOpacity : 1.0;
    for (auto *button : {m_minimize, m_maximize, m_close})
        fadeButton(button, captionOpacity);
#endif
}

void TitleBarWidget::setForwardAvailable(bool available)
{
    if (m_forwardAvailable == available)
        return;
    m_forwardAvailable = available;
    m_forward->setEnabled(available);
    applyLeftRow();
}

void TitleBarWidget::setPageLoading(bool loading)
{
    if (m_pageLoading == loading)
        return;
    m_pageLoading = loading;
    if (loading)
        m_showDelay.start();
    else
        m_showDelay.stop();
    applyLeftRow();
}

void TitleBarWidget::applyLeftRow()
{
    // 仅更新左侧行，前进按钮还需检查导航历史是否可用。
    m_back->setVisible(!m_immersive);
    m_breadcrumb->setVisible(!m_immersive);
    m_spinner->parentWidget()->setVisible(!m_immersive);
    m_spinner->setLoading(!m_immersive && m_pageLoading && !m_showDelay.isActive());
    m_forward->setVisible(!m_immersive && m_forwardAvailable);
}

void TitleBarWidget::syncWindowState()
{
    const auto *w = window();
    m_fullScreen->setChecked(w->isFullScreen());
    m_fullScreen->setToolTip(w->isFullScreen() ? QStringLiteral("退出全屏")
                                               : QStringLiteral("全屏"));
#ifndef Q_OS_MAC
    const auto label = w->isFullScreen() ? tr("退出全屏")
        : w->isMaximized() ? tr("还原") : tr("最大化");
    m_maximize->setToolTip(label);
    m_maximize->setAccessibleName(label);
    m_maximize->update();
    setStageButtonsOpacity(m_stageButtonsOpacity);
#endif
}

void TitleBarWidget::toggleFullScreen()
{
    auto *w = window();
    // 退出全屏时恢复进入前的普通或最大化状态。
    if (w->isFullScreen()) {
        if (m_prevStates & Qt::WindowMaximized)
            w->showMaximized();
        else
            w->showNormal();
    } else {
        m_prevStates = w->windowState();
        w->showFullScreen();
    }
}

void TitleBarWidget::toggleMaximizeRestore()
{
    auto *w = window();
    if (w->isFullScreen())
        return;
    if (w->isMaximized())
        w->showNormal();
    else
        w->showMaximized();
}

bool TitleBarWidget::event(QEvent *event)
{
    // HoverMove 也从按钮等子项向上传递。仅在跨过侧栏边界或离场时重绘线条。
    const auto type = event->type();
    if (type == QEvent::HoverMove || type == QEvent::HoverEnter || type == QEvent::HoverLeave) {
        const bool hovered = type != QEvent::HoverLeave
            && static_cast<QHoverEvent *>(event)->position().x() >= kSidebarWidth;
        if (hovered != m_contentHovered) {
            m_contentHovered = hovered;
            if (!m_stageMode && !m_scrolled)
                update(kSidebarWidth, height() - 1, width() - kSidebarWidth, 1);
        }
    }
    return QWidget::event(event);
}

void TitleBarWidget::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter p(this);
    // 舞台模式下由歌词页提供背景。
    if (!m_stageMode) {
        // 左侧背景与侧栏对齐，右侧使用内容区底色。
        const int sw = kSidebarWidth;
        if (!window()->property("nativeSidebar").toBool())
            p.fillRect(0, 0, sw, height(), QWTheme::instance()->color(QWTheme::Role::SideBg));
        const QRect content(sw, 0, width() - sw, height());
        if (m_scrollEdge.isNull()) {
            p.fillRect(content, QWTheme::instance()->color(QWTheme::Role::WindowBg));
        } else {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(content, m_scrollEdge);
        }
        p.fillRect(sw - 1, 0, 1, height(), QWTheme::instance()->color(QWTheme::Role::Line));
#ifndef Q_OS_MAC
        QFont heading = font();
        heading.setPixelSize(20);
        heading.setWeight(QFont::Bold);
        p.setFont(heading);
        p.setPen(QWTheme::instance()->color(QWTheme::Role::Ink));
        p.drawText(QRect(16, 0, sw - 32, height()), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("WanMusic"));
#endif
        if (m_scrolled || m_contentHovered)
            p.fillRect(sw, height() - 1, content.width(), 1, QWTheme::instance()->color(QWTheme::Role::Line));
    }
}

void TitleBarWidget::mouseDoubleClickEvent(QMouseEvent *event)
{
    // macOS 已处理标题栏双击缩放，重复处理会抵消。其他平台由控件切换最大化状态。
    if (event->button() == Qt::LeftButton) {
#ifndef Q_OS_MAC
        toggleMaximizeRestore();
#endif
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}
