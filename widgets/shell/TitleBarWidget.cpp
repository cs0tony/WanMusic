// SPDX-License-Identifier: Apache-2.0

#include "TitleBarWidget.h"
#include "QWStageColors.h"

#include "../controls/QWElidedLabel.h"
#include "../controls/QWLoadingOverlay.h"
#include "../controls/QWTheme.h"
#include "../controls/QWWidgets.h"

#include <QGraphicsOpacityEffect>
#include <QHoverEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QVBoxLayout>

namespace {
// 左行锚 sidebar.width+16（widgets
// 侧栏定宽 210 → 226）；右行右边距 16；交互钮沿用 widgets 壳 28x28 字形钮
constexpr int kBarHeight = 48;
constexpr int kSidebarWidth = 210;
constexpr int kLeftOffset = kSidebarWidth + 16;
constexpr int kRightMargin = 16;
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
    // macOS 使用系统窗口按钮。
    m_minimize = QWButton::icon(QStringLiteral("minimize"),
                                QStringLiteral("最小化"), this);
    m_minimize->setObjectName(QStringLiteral("modeToggle"));
    m_minimize->setFixedSize(28, 28);
    connect(m_minimize, &QWButton::clicked, this, [this] { window()->showMinimized(); });
    layout->addWidget(m_minimize);

    m_maximize = QWButton::icon(QStringLiteral("square"),
                                QStringLiteral("最大化"), this);
    m_maximize->setObjectName(QStringLiteral("modeToggle"));
    m_maximize->setFixedSize(28, 28);
    connect(m_maximize, &QWButton::clicked, this,
            &TitleBarWidget::toggleMaximizeRestore);
    layout->addWidget(m_maximize);

    m_close = QWButton::icon(QStringLiteral("x"), QStringLiteral("关闭"), this);
    m_close->setObjectName(QStringLiteral("modeToggle"));
    m_close->setFixedSize(28, 28);
    connect(m_close, &QWButton::clicked, this, [this] { window()->close(); });
    layout->addWidget(m_close);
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

void TitleBarWidget::setStageButtonsOpacity(qreal opacity)
{
    // 只同步歌词工具钮，不动系统窗口按钮。终态解绑效果，完全隐去时退出命中和焦点链。
    if (!m_stageMode)
        opacity = 1.0;
    for (auto *button : {m_fullScreen, m_settings}) {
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
        button->setVisible(opacity > 0.0);
    }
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
    if (m_maximize)
        m_maximize->setToolTip(w->isMaximized() ? QStringLiteral("还原")
                                                : QStringLiteral("最大化"));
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
        return;   // 全屏优先走全屏钮退出，不掺合最大化切换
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
