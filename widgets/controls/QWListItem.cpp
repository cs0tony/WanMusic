// SPDX-License-Identifier: Apache-2.0

#include "QWListItem.h"

#include "QWIcon.h"
#include "QWTheme.h"

#include <QEnterEvent>
#include "../AppFont.h"
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

namespace {
constexpr int kRowH = 28;          // 单行行高
constexpr int kRowHSub = 44;       // 双行（有副文本）行高
constexpr int kPadSide = 16;       // 文本左进
constexpr int kPadSideNoIcon = 12;
constexpr int kCheckSize = 14;
constexpr int kIconSize = 18;
constexpr int kIconTextGap = 8;
constexpr int kPadRight = 12;
constexpr int kMenuTextInset = 9;
// 序号列为当前播放标记预留空间。
constexpr int kLeadBadgeX = 6;
constexpr int kLeadBadgeW = 20;
constexpr int kLeadTextX = 38;
constexpr qreal kPillInset = 2.0;  // 胶囊与行盒的上下内缩
constexpr qreal kPillSide = 4.0;
constexpr qreal kPillRadius = 6.0;
constexpr int kCoverXNoLead = 6;   // 无序号列封面 x
constexpr int kCoverXWithLead = 32;// 有序号列封面 x（序号 6..26 + 6 间隙）
constexpr int kCoverSize = 44;     // 封面边长（收藏行同旧值）
constexpr int kCoverRadius = 10;
constexpr int kCoverTextGap = 12;  // 封面 ↔ 文本间隙
constexpr int kInfoGap = 12;       // 来源 ↔ 时长间隙
constexpr int kMediaTextPx = 12;

QFont rowFont(QFont font, int pixels)
{
    font.setPixelSize(pixels);
    font.setFamily(AppFont::textFamily());
    return font;
}
} // namespace

QWListItem::QWListItem(QWidget *parent)
    : QWidget(parent)
{
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_Hover, true);
    setAutoFillBackground(false);
    connect(QWTheme::instance(), &QWTheme::changed, this, QOverload<>::of(&QWidget::update));
    setMouseTracking(true);
}

void QWListItem::setTitle(const QString &title)
{
    if (m_title == title)
        return;
    m_title = title;
    setAccessibleName(title);
    update();
    updateGeometry();
}

void QWListItem::setSubtitle(const QString &subtitle)
{
    if (m_subtitle == subtitle)
        return;
    m_subtitle = subtitle;
    updateGeometry();
    update();
}

void QWListItem::setIconName(const QString &lucideName)
{
    if (m_iconName == lucideName)
        return;
    m_iconName = lucideName;
    updateGeometry();
    update();
}

void QWListItem::setLeadingText(const QString &text)
{
    if (m_leading == text)
        return;
    m_leading = text;
    update();
    updateGeometry();
}

void QWListItem::setCurrent(bool on)
{
    if (m_current == on)
        return;
    m_current = on;
    update();
}

void QWListItem::setTrailingText(const QString &text)
{
    if (m_trailing == text)
        return;
    m_trailing = text;
    update();
}

void QWListItem::setCoverPixmap(const QPixmap &cover)
{
    m_hasCover = !cover.isNull();
    setCoverProvider([cover] { return cover; });
}

void QWListItem::setCoverProvider(std::function<QPixmap()> provider, bool reserveSpace)
{
    m_reserveCover = reserveSpace;
    m_coverProvider = std::move(provider);
    update();
    updateGeometry();
}

void QWListItem::setInfoText(const QString &text)
{
    if (m_info == text)
        return;
    m_info = text;
    // 悬停交换态装配顺序无关：钮组在场时信息链变化即按交换态重摆
    if (m_action)
        m_action->setVisible(isTrailingSwapped());
    update();
    updateGeometry();
}

void QWListItem::setDurationText(const QString &text)
{
    if (m_duration == text)
        return;
    m_duration = text;
    if (m_action)
        m_action->setVisible(isTrailingSwapped());
    update();
    updateGeometry();
}

void QWListItem::setActionWidget(QWidget *widget)
{
    if (m_action == widget)
        return;
    delete m_action;
    m_action = widget;
    if (m_action) {
        m_action->setParent(this);
        // 静止光标下新建的行可能在挂载按钮前已收到 Enter。
        m_action->setVisible(!selectingRows() && (m_hovered || !trailingSwap()));
    }
    relayoutAction();
}

void QWListItem::setSelected(bool on)
{
    if (m_selected == on)
        return;
    m_selected = on;
    update();
}

void QWListItem::setPillShape(qreal radius)
{
    if (m_pillRadius == radius)
        return;
    m_pillRadius = radius;
    update();
}

void QWListItem::setCheckable(bool on)
{
    if (m_checkable == on)
        return;
    m_checkable = on;
    if (m_action && !m_leading.isEmpty())
        m_action->setVisible(!on && (m_hovered || !trailingSwap()));
    update();
    if (m_leading.isEmpty())
        updateGeometry();
}

void QWListItem::setChecked(bool on)
{
    if (m_checked == on)
        return;
    m_checked = on;
    update();
}

bool QWListItem::trailingSwap() const
{
    return m_action && !selectingRows() && (!m_info.isEmpty() || !m_duration.isEmpty());
}

int QWListItem::trailingReserve(bool includeAction) const
{
    // 交换态预留 = max(钮组宽, 信息链宽)——悬停切换前后主/副文本区零位移
    int chain = 0;
    QFont f = font();
    f.setPixelSize(kMediaTextPx);
    f.setFamily(AppFont::textFamily());
    const QFontMetrics fm(f);
    const int infoW = fm.horizontalAdvance(m_info);
    const int durW = fm.horizontalAdvance(m_duration);
    chain = durW + (durW > 0 && infoW > 0 ? kInfoGap : 0) + infoW;
    return qMax(m_action && includeAction ? m_action->width() : 0, chain);
}

void QWListItem::contentSpan(int *textX, int *rightLimit) const
{
    // 标题起点考虑序号、图标和封面列占用的宽度。
    const bool plainMenu = m_pillRadius >= 0 && !m_checkable && m_iconName.isEmpty();
    int x = m_leading.isEmpty() ? (plainMenu ? kMenuTextInset : kPadSideNoIcon) : kLeadTextX;
    if (!m_iconName.isEmpty() || m_checkable)
        x = qMax(x, kPadSideNoIcon + (m_iconName.isEmpty() ? kCheckSize : kIconSize) + kIconTextGap);
    if (m_hasCover)
        x = qMax(x, (m_leading.isEmpty() ? kCoverXNoLead : kCoverXWithLead)
                        + kCoverSize + kCoverTextGap);
    // 文本右缘：信息链/时长在画（含无钮组行——预览态）即按预留宽收（悬停
    // 切换零位移）；否则旧规则（钮组左缘 - 6 / 行宽 - kPadRight）
    int limit;
    if (!m_info.isEmpty() || !m_duration.isEmpty())
        limit = width() - kPadRight - trailingReserve(!selectingRows());
    else if (m_action)
        limit = m_action->geometry().left() - 6;
    else
        limit = width() - (plainMenu ? kMenuTextInset : kPadRight);
    if (textX)
        *textX = x;
    if (rightLimit)
        *rightLimit = qMax(x, limit);
}

QSize QWListItem::sizeHint() const
{
    const int h = m_subtitle.isEmpty() ? kRowH : kRowHSub;
    // 弹层决定最终宽度，超长标题在绘制时省略。
    int w = kPadSide * 2 + QFontMetrics(rowFont(font(), 13)).horizontalAdvance(m_title);
    if ((m_checkable && m_leading.isEmpty()) || !m_iconName.isEmpty())
        w += (m_iconName.isEmpty() ? kCheckSize : kIconSize) + kIconTextGap;
    if (!m_leading.isEmpty())
        w += kLeadTextX - kPadSideNoIcon;
    if (m_hasCover)
        w += kCoverSize + kCoverTextGap;
    if (!m_subtitle.isEmpty())
        w = qMax(w, kPadSide * 2 + QFontMetrics(rowFont(font(), 11)).horizontalAdvance(m_subtitle));
    if (!m_trailing.isEmpty())
        w += QFontMetrics(rowFont(font(), 11)).horizontalAdvance(m_trailing) + 12;
    if (!m_info.isEmpty() || !m_duration.isEmpty())
        w += trailingReserve() + kPadRight;
    if (m_action)
        w += m_action->width() + 8;
    return QSize(qMin(w, 360), h);
}

void QWListItem::relayoutAction()
{
    if (!m_action)
        return;
    // 右侧按钮与信息栏共用右边距，悬停时互换。
    const int x = width() - m_action->width() - kPadRight;
    const int y = (height() - m_action->height()) / 2;
    m_action->setGeometry(qMax(0, x), y, m_action->width(), m_action->height());
}

void QWListItem::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    relayoutAction();
}

void QWListItem::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    // 收藏行只在本次绘制期间持有共享缓存的位图。
    const QPixmap cover = m_coverProvider ? m_coverProvider() : QPixmap();
    m_hasCover = m_reserveCover || !cover.isNull();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QWTheme *theme = QWTheme::instance();

    // 选中和当前播放状态优先于悬停。
    const bool selected = m_selected || (selectingRows() && m_checked);
    if (selected || m_current || m_hovered) {
        QPainterPath pill;
        if (m_pillRadius >= 0) {
            pill.addRoundedRect(QRectF(rect()), m_pillRadius, m_pillRadius);
        } else {
            pill.addRoundedRect(QRectF(rect()).adjusted(kPillSide, kPillInset,
                                                        -kPillSide, -kPillInset),
                                kPillRadius, kPillRadius);
        }
        p.fillPath(pill, theme->color((selected || m_current)
                                          ? QWTheme::Role::AccentSoft
                                          : QWTheme::Role::Hover));
        if (m_current && !m_selected && m_hovered)
            p.fillPath(pill, theme->color(QWTheme::Role::Hover));
    }

    const auto tf = rowFont(font(), 13);
    const QFontMetrics tfm(tf);
    const auto sf = rowFont(font(), 11);
    const QFontMetrics sfm(sf);

    int textX, rightLimit;
    contentSpan(&textX, &rightLimit);
    // 菜单、封面占位和勾选列复用字体缓存，逐行绘制时不创建临时位图。
    const auto drawGlyph = [&](const QString &name, const QColor &color, int px,
                               const QRect &area, int align = Qt::AlignCenter) {
        if (name.isEmpty() || QWIcon::fontFamily().isEmpty())
            return;
        QFont gf = font();
        gf.setFamily(QWIcon::fontFamily());
        gf.setPixelSize(px);
        p.setFont(gf);
        p.setPen(color);
        p.drawText(area, align, QWIcon::glyph(name));
    };
    if (!selectingRows() && (!m_iconName.isEmpty() || m_checkable)) {
        const QString glyphName = m_checkable && m_checked ? QStringLiteral("check") : m_iconName;
        const int size = m_iconName.isEmpty() ? kCheckSize : kIconSize;
        const int ix = m_iconName.isEmpty() ? kPadSideNoIcon + 2 : kMenuTextInset;
        const int blockH = tfm.height() + 2 + sfm.height();
        const QRect area = m_subtitle.isEmpty() ? QRect(ix, 0, size, height())
            : QRect(ix, (height() - blockH) / 2, size, tfm.height());
        drawGlyph(glyphName, theme->color(isEnabled() && m_selected ? QWTheme::Role::Accent
                                                                    : QWTheme::Role::Ink2),
                  size, area, Qt::AlignVCenter | Qt::AlignLeft);
    }

    // 队列预留封面列，图片异步到达时文本不跳动。
    if (m_hasCover) {
        const int coverX = m_leading.isEmpty() ? kCoverXNoLead : kCoverXWithLead;
        const QRect coverRc(coverX, (height() - kCoverSize) / 2, kCoverSize, kCoverSize);
        QPainterPath cp;
        cp.addRoundedRect(coverRc, kCoverRadius, kCoverRadius);
        if (cover.isNull()) {
            p.fillPath(cp, theme->color(QWTheme::Role::Hover));
            drawGlyph("music", theme->color(QWTheme::Role::Ink2), 16, coverRc);
        } else {
            const int side = qMin(cover.width(), cover.height());
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.setClipPath(cp);
            p.drawPixmap(coverRc, cover, QRect((cover.width() - side) / 2,
                                               (cover.height() - side) / 2, side, side));
            p.restore();
        }
    }

    if (selectingRows()) {
        // 批量管理直接复用序号列，不增加子控件。当前曲不可移除。
        const QRect box(kLeadBadgeX, (height() - kLeadBadgeW) / 2, kLeadBadgeW, kLeadBadgeW);
        const auto accent = theme->color(QWTheme::Role::Accent);
        if (m_current) {
            drawGlyph("play", accent, 16, box);
        } else if (m_checked) {
            p.save();
            p.setBrush(accent);
            p.setPen(Qt::NoPen);
            p.drawRoundedRect(box.adjusted(1, 1, -1, -1), 5, 5);
            p.restore();
            drawGlyph("check", Qt::white, 14, box);
        } else {
            drawGlyph("square", theme->color(QWTheme::Role::Ink2), 20, box);
        }
    } else if (!m_leading.isEmpty()) {
        p.setFont(tf);
        p.setPen(theme->color(isEnabled() && m_current ? QWTheme::Role::Accent
                                                       : QWTheme::Role::Ink2));
        p.drawText(QRect(kLeadBadgeX, 0, kLeadBadgeW, height()),
                   Qt::AlignHCenter | Qt::AlignVCenter, m_leading);
    }

    // 时长靠右，来源在其左侧。悬停时操作组占用相同区域。
    m_paintInfoRect = QRect();
    m_paintDurationRect = QRect();
    const bool chainVisible = (!m_info.isEmpty() || !m_duration.isEmpty())
        && !(trailingSwap() && m_hovered);
    if (chainVisible) {
        QFont mf = font();
        mf.setPixelSize(kMediaTextPx);
        mf.setFamily(AppFont::textFamily());
        const QFontMetrics mfm(mf);
        p.setFont(mf);
        p.setPen(theme->color(QWTheme::Role::Ink2));
        int edge = width() - kPadRight;
        if (!m_duration.isEmpty()) {
            const int dw = mfm.horizontalAdvance(m_duration);
            m_paintDurationRect = QRect(edge - dw, 0, dw, height());
            p.drawText(m_paintDurationRect, Qt::AlignVCenter | Qt::AlignLeft,
                       m_duration);
            edge -= dw + kInfoGap;
        }
        if (!m_info.isEmpty()) {
            const int iw = mfm.horizontalAdvance(m_info);
            m_paintInfoRect = QRect(edge - iw, 0, iw, height());
            p.drawText(m_paintInfoRect, Qt::AlignVCenter | Qt::AlignLeft, m_info);
        }
    }

    const bool enabled = isEnabled();
    // 主文本（选中 → Accent；禁用 → Ink2）
    p.setFont(tf);
    p.setPen(theme->color(!enabled ? QWTheme::Role::Ink2
                                   : m_selected ? QWTheme::Role::Accent
                                                : QWTheme::Role::Ink));
    const int titleRight = m_trailing.isEmpty() ? rightLimit
        : rightLimit - sfm.horizontalAdvance(m_trailing) - kIconTextGap;
    const int titleH = tfm.height();
    const int top = (height() - titleH - 2 - sfm.height()) / 2;
    m_paintTitleRect = QRect(textX, m_subtitle.isEmpty() ? 0 : top,
                             qMax(0, titleRight - textX), m_subtitle.isEmpty() ? height() : titleH);
    m_tips.clear();
    m_tips.draw(p, m_paintTitleRect, m_title);
    if (!m_subtitle.isEmpty()) {
        p.setFont(sf);
        p.setPen(theme->color(QWTheme::Role::Ink2));
        m_tips.draw(p, QRect(textX, top + titleH + 2, m_paintTitleRect.width(), sfm.height()),
                    m_subtitle);
    }

    // 尾注（次级文本，右对齐）——媒体行信息链已接管右端，仅非媒体行走旧尾注
    if (!m_trailing.isEmpty() && !m_action && m_info.isEmpty() && m_duration.isEmpty()) {
        p.setFont(sf);
        p.setPen(theme->color(QWTheme::Role::Ink2));
        const int tw = sfm.horizontalAdvance(m_trailing);
        p.drawText(QRect(rightLimit - tw, 0, tw, height()),
                   Qt::AlignVCenter | Qt::AlignLeft, m_trailing);
    }
}

void QWListItem::enterEvent(QEnterEvent *event)
{
    QWidget::enterEvent(event);
    setHovered(true);
}

void QWListItem::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    setHovered(false);
}

void QWListItem::setHovered(bool on)
{
    if (m_hovered == on || (on && !isEnabled()))
        return;
    m_hovered = on;
    // 悬停交换态：信息链 → 操作钮组（swap 判定见 trailingSwap）。show 前
    // 重摆一次：重建期行宽可能是中间态（面板隐藏时 rebuild 的行几何滞后），
    // 以悬停当下宽度定位保证右缘贴 kPadRight
    if (trailingSwap() && m_action) {
        if (on)
            relayoutAction();
        m_action->setVisible(on);
    }
    update();
    emit hoveredChanged(on);
}

bool QWListItem::event(QEvent *event)
{
    return m_tips.handle(this, event) || QWidget::event(event);
}

void QWListItem::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && rect().contains(event->pos()))
        emit clicked();
    QWidget::mouseReleaseEvent(event);
}
