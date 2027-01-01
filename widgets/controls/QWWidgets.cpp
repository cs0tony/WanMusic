// SPDX-License-Identifier: Apache-2.0

#include "QWWidgets.h"
#include "QWWheel.h"
#include <QWheelEvent>
#include "QWStageColors.h"

#include "QWIcon.h"
#include "QWMenu.h"
#include "QWContextMenu.h"
#include "QWPopup.h"
#include "AppFont.h"
#include "QWTheme.h"
#include "QWToolTip.h"

#include <QFontMetrics>

#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QProxyStyle>
#include <QToolButton>
#include <QtMath>

namespace {
// 搜索框文字从图标墨迹右侧 6px 处开始。
constexpr qreal kSearchIconInkLeft = 11.0;
constexpr qreal kSearchTextGap = 6.0;
constexpr int kSearchClearMargin = 28;

// 下拉使用自绘弹层，关闭系统弹层样式提示以保留方向键选择行为。
class QWComboStyle final : public QProxyStyle
{
public:
    using QProxyStyle::QProxyStyle;
    int styleHint(StyleHint hint, const QStyleOption *opt = nullptr,
                  const QWidget *widget = nullptr,
                  QStyleHintReturn *returnData = nullptr) const override
    {
        if (hint == QStyle::SH_ComboBox_UseNativePopup
            || hint == QStyle::SH_ComboBox_Popup)
            return 0;
        return QProxyStyle::styleHint(hint, opt, widget, returnData);
    }
};
} // namespace

// ---------------------------------------------------------------- QWButton

QWButton::QWButton(Variant variant, const QString &text, QWidget *parent)
    : QPushButton(text, parent)
    , m_variant(variant)
    , m_pill(variant != Variant::Icon)
{
    // 首个按钮创建即装上 app 级 tooltip 拦截（原生 QToolTip 方角底 → QWToolTip 自绘）
    QWToolTip::ensureInstalled();
    applyVariant();
}

void QWButton::setVariant(Variant variant)
{
    if (m_variant == variant)
        return;
    m_variant = variant;
    m_pill = variant != Variant::Icon;
    applyVariant();
}

void QWButton::setPill(bool on)
{
    if (m_pill == on)
        return;
    m_pill = on;
    update();
}

void QWButton::setDanger(bool on)
{
    if (m_danger == on)
        return;
    m_danger = on;
    update();
}

void QWButton::applyVariant()
{
    const char *names[] = { "primary", "ghost", "icon" };
    setProperty("variant", QVariant(names[int(m_variant)]));
    if (m_variant == Variant::Icon) {
        setFixedSize(32, 32);
        setIconSize(QSize(18, 18));
        setCursor(Qt::PointingHandCursor);
    }
    // 初次显示前 Qt 会自动应用变体。只在已应用样式后手动刷新。
    if (testAttribute(Qt::WA_WState_Polished)) {
        style()->unpolish(this);
        style()->polish(this);
    }
    update();
}

QWButton *QWButton::icon(const QString &lucideName, const QString &toolTip, QWidget *parent)
{
    // 图标钮：字形由 paintEvent 自绘（显式 lucide 字体族 + 主题 token 上色，
    // QSS 只画底色/描边），悬停/选中即换色
    auto *b = new QWButton(Variant::Icon, QString(), parent);
    b->setIconName(lucideName);
    b->setToolTip(toolTip);
    return b;
}

void QWButton::setIconName(const QString &lucideName)
{
    m_iconName = lucideName;
    setText(QString());
    update();
}

void QWButton::setSolidPlaybackGlyph(bool solid)
{
    if (m_solidPlaybackGlyph == solid)
        return;
    m_solidPlaybackGlyph = solid;
    update();
}

void QWButton::drawGlyph(QPainter &p)
{
    const int available = qMax(1, qMin(width(), height()) - 4);
    const int px = qMin(iconSize().height(), available);
    if (m_solidPlaybackGlyph) {
        const auto path = QWIcon::solidPlaybackGlyph(m_iconName);
        if (!path.isEmpty()) {
            p.save();
            p.setRenderHint(QPainter::Antialiasing);
            p.translate(QRectF(rect()).center());
            p.scale(px, px);
            p.fillPath(path, glyphInk());
            p.restore();
            return;
        }
    }
    const QString glyph = QWIcon::glyph(m_iconName);
    if (glyph.isEmpty() || QWIcon::fontFamily().isEmpty())
        return;
    QFont f;
    f.setFamily(QWIcon::fontFamily());
    f.setPixelSize(px);
    p.setFont(f);
    p.setPen(glyphInk());
    p.drawText(rect(), Qt::AlignCenter, glyph);
}

void QWButton::paintEvent(QPaintEvent *event)
{
    if (!m_iconName.isEmpty() && QWStageColors::active(this)) {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool filled = m_variant == Variant::Primary || isChecked();
        const bool hover = isEnabled() && (underMouse() || isDown());
        const qreal radius = property("iconCircle").toBool() || filled ? height() / 2.0 : 10.0;
        p.setPen(Qt::NoPen);
        if (filled) {
            p.setBrush(QWStageColors::selected);
            p.drawRoundedRect(rect(), radius, radius);
        }
        if (hover) {
            p.setBrush(QWStageColors::hover);
            p.drawRoundedRect(rect(), radius, radius);
        }
        drawGlyph(p);
        return;
    }
    const auto name = objectName();
    const bool modeToggle = name == QLatin1String("modeToggle");
    // 封面上的白底与透白动作有独立的按压配色，固定高 38/56，QSS 半径恰为 19/28。
    const bool coverAction = m_variant == Variant::Primary
        && (name == QLatin1String("dailyPlay") || name == QLatin1String("dailyLogin")
            || name == QLatin1String("radioStart") || name == QLatin1String("radioToggle"));
    if (coverAction || (!m_pill && m_variant != Variant::Ghost && !modeToggle)) {
        if (m_iconName.isEmpty()) {
            QPushButton::paintEvent(event);
            return;
        }
        // QSS 绘制底色/按压态（文本与图标槽位清空后不画字形）；
        // 字形显式 lucide 字体自绘——QSS 样式化文本会丢图标字体族（乱字根因）
        QPainter p(this);
        QStyleOptionButton opt;
        initStyleOption(&opt);
        opt.text.clear();
        opt.icon = QIcon();
        style()->drawControl(QStyle::CE_PushButton, &opt, &p, this);
        drawGlyph(p);
        return;
    }

    // QSS 的固定半径无法跟随实际按钮高度，主次动作共用抗锯齿边框和内容排布。
    QPainter p(this);
    const QWTheme *theme = QWTheme::instance();
    // 默认底色需显式透明，默认构造的 QColor 无效。
    const bool sidebar = property("sidebarControl").toBool();
    QColor bg = sidebar ? theme->color(QWTheme::Role::Hover) : QColor(Qt::transparent);
    QColor border = theme->color(m_danger ? QWTheme::Role::Danger
                                          : QWTheme::Role::Line);
    if (isEnabled()) {
        if (isDown()) {
            bg = theme->color(sidebar ? QWTheme::Role::Press : QWTheme::Role::ChipBg);
        } else if (underMouse()) {
            if (sidebar)
                border = theme->color(QWTheme::Role::BubbleBorder);
            else
                bg = theme->color(QWTheme::Role::Hover);
        }
    }
    const bool primary = m_variant == Variant::Primary;
    if (primary)
        bg = theme->color(isEnabled() ? QWTheme::Role::Accent : QWTheme::Role::ChipBg);
    const qreal radius = m_pill ? qMin(width(), height()) / 2.0 : 9.0;
    QWTheme::drawRoundedFrame(&p, QRectF(rect()), radius, bg, border, primary ? 0 : 1);

    if (!m_iconName.isEmpty()) {
        drawGlyph(p);
        return;
    }
    QFont f = font();
    f.setPixelSize(13);
    f.setFamily(AppFont::textFamily());   // 同 QWComboBox：自绘文本面钉文本主族防链吞数字
    p.setFont(f);
    p.setPen(glyphInk());
    QRect label = rect();
    if (!QPushButton::icon().isNull()) {
        const int gap = text().isEmpty() ? 0 : 6;
        const int span = iconSize().width() + gap;
        const int x = (width() - span - p.fontMetrics().horizontalAdvance(text())) / 2;
        const QRect image(QPoint(x, (height() - iconSize().height()) / 2), iconSize());
        QPushButton::icon().paint(&p, image, Qt::AlignCenter,
                                  isEnabled() ? QIcon::Normal : QIcon::Disabled);
        label.adjust(span, 0, 0, 0);
    }
    p.drawText(label, Qt::AlignCenter, text());
}

QColor QWButton::glyphInk() const
{
    if (QWStageColors::active(this))
        return isEnabled() ? QWStageColors::ink : QWStageColors::disabled;
    const QWTheme *theme = QWTheme::instance();
    if (!isEnabled())
        return theme->color(QWTheme::Role::Ink2);   // QSS :disabled color %4
    if (m_variant == Variant::Primary)
        return Qt::white;                           // QSS primary color #ffffff
    // danger ghost 字形（如有）随 Danger
    if (m_danger)
        return theme->color(QWTheme::Role::Danger);
    // icon 变体：hover/:checked 变强调色（%7）；modeToggle 的 id 规则只换底色，
    // 专属字形色保持 Ink
    if (m_variant == Variant::Icon
        && (isChecked() || (underMouse() && objectName() != QLatin1String("modeToggle"))))
        return theme->color(QWTheme::Role::Accent);
    return theme->color(QWTheme::Role::Ink);        // QSS color %3
}

QWButton *QWButton::primary(const QString &text, QWidget *parent)
{
    auto *b = new QWButton(Variant::Primary, text, parent);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QWButton *QWButton::ghost(const QString &text, QWidget *parent)
{
    auto *b = new QWButton(Variant::Ghost, text, parent);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

void QWButton::enterEvent(QEnterEvent *event)
{
    QPushButton::enterEvent(event);
    if (m_variant == Variant::Icon)
        update();
}

void QWButton::leaveEvent(QEvent *event)
{
    QPushButton::leaveEvent(event);
    if (m_variant == Variant::Icon)
        update();
}

// ---------------------------------------------------------------- QWLineEdit

QWLineEdit::QWLineEdit(QWidget *parent)
    : QLineEdit(parent)
{
    QWContextMenu::installOn(this);
    setClearButtonEnabled(true);
    if (auto *clear = findChild<QToolButton *>(Qt::FindDirectChildrenOnly))
        clear->setToolTip(tr("清空输入"));
    setPlaceholderText(QStringLiteral("请输入…"));
}

// ---------------------------------------------------------------- QWSearchInput

namespace {
class SearchClearButton final : public QAbstractButton
{
public:
    explicit SearchClearButton(QWidget *parent) : QAbstractButton(parent)
    {
        setObjectName(QStringLiteral("searchClear"));
        setAccessibleName(tr("清除搜索"));
        setToolTip(accessibleName());
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_Hover);
        setFixedSize(22, 22);
    }

private:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        auto *theme = QWTheme::instance();
        QColor ink = theme->color(QWTheme::Role::Ink2);
        if (!underMouse())
            ink.setAlphaF(ink.alphaF() * 0.58);
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawEllipse(QPointF(11, 11), 7, 7);
        p.setPen(QPen(theme->color(QWTheme::Role::WindowBg), 1.4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(8, 8, 14, 14);
        p.drawLine(8, 14, 14, 8);
    }
};
} // namespace

QWSearchInput::QWSearchInput(QWidget *parent)
    : QLineEdit(parent)
{
    QWContextMenu::installOn(this);
    setProperty("variant", "search");
    setAttribute(Qt::WA_MacShowFocusRect, false);   // 原生方形聚焦圈与 AA 圆角框冲突
    m_clear = new SearchClearButton(this);
    m_clear->hide();
    connect(m_clear, &QAbstractButton::clicked, this, &QWSearchInput::clear);
    connect(this, &QLineEdit::textChanged, this, [this] { setHasResults(m_hasResults); });
    setPlaceholderText(QStringLiteral("搜索"));
    setFixedHeight(30);
    connect(this, &QLineEdit::returnPressed, this, [this] {
        if (!m_composing)
            emit submitted(text());
    });
}

void QWSearchInput::setHasResults(bool hasResults)
{
    m_hasResults = hasResults;
    m_clear->setVisible(m_hasResults || !text().isEmpty());
}

void QWSearchInput::clear()
{
    QLineEdit::clear();
    emit clearRequested();
}

void QWSearchInput::inputMethodEvent(QInputMethodEvent *event)
{
    m_composing = !event->preeditString().isEmpty();
    QLineEdit::inputMethodEvent(event);
}

qreal QWSearchInput::iconInkWidth() const
{
    // 优先使用搜索图标实际墨迹宽度，字体未就绪时按字号估算。
    const QString glyph = QWIcon::glyph(QStringLiteral("search"));
    if (glyph.isEmpty() || QWIcon::fontFamily().isEmpty())
        return 13.0;
    QFont f;
    f.setFamily(QWIcon::fontFamily());
    f.setPixelSize(13);
    const qreal w = QFontMetricsF(f).tightBoundingRect(glyph).width();
    return (w > 0 && w < 20) ? w : 13.0;
}

void QWSearchInput::paintEvent(QPaintEvent *event)
{
    {
        QPainter p(this);
        const QWTheme *theme = QWTheme::instance();
        const bool focused = hasFocus();
        const auto surface = property("sidebarControl").toBool()
            ? (focused ? QWTheme::Role::WindowBg : QWTheme::Role::Hover)
            : QWTheme::Role::Raised;
        QWTheme::drawRoundedFrame(&p, QRectF(rect()), 9,
                                  theme->color(surface),
                                  theme->color(focused ? QWTheme::Role::Accent
                                                       : QWTheme::Role::Line),
                                  focused ? 1.5 : 1.0);
    }
    QLineEdit::paintEvent(event);
    // Lucide search 字形叠绘（icon 字体，惰性光栅化）：ink 左距边框
    // kSearchIconInkLeft，水平按 ink 几何中心定位（PUA 字形 advance 两侧
    // 边距不对称，不能按 advance 居中）
    const QString glyph = QWIcon::glyph(QStringLiteral("search"));
    if (glyph.isEmpty() || QWIcon::fontFamily().isEmpty())
        return;
    QPainter p(this);
    p.setPen(QWTheme::instance()->color(QWTheme::Role::Ink2));
    QFont f = font();
    f.setFamily(QWIcon::fontFamily());
    f.setPixelSize(13);
    p.setFont(f);
    const QRectF ink = QFontMetricsF(f).tightBoundingRect(glyph);
    if (ink.width() > 0 && ink.width() < 20) {
        const QPointF origin(kSearchIconInkLeft + ink.width() / 2.0 - ink.center().x(),
                             height() / 2.0 - ink.center().y());
        p.drawText(origin, glyph);
    } else {
        p.drawText(QRect(0, 0, 22, height()), Qt::AlignCenter, glyph);
    }
}

void QWSearchInput::keyPressEvent(QKeyEvent *event)
{
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        && (m_composing || event->isAutoRepeat())) {
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && !m_composing && (!text().isEmpty() || m_hasResults)) {
        clear();
        event->accept();
        return;
    }
    QLineEdit::keyPressEvent(event);
}

void QWSearchInput::resizeEvent(QResizeEvent *event)
{
    QLineEdit::resizeEvent(event);
    // 文字边距取图标实际右缘加间距。
    const int left = qCeil(kSearchIconInkLeft + iconInkWidth() + kSearchTextGap);
    setTextMargins(left, 0, kSearchClearMargin, 0);
    m_clear->move(width() - m_clear->width() - 4, (height() - m_clear->height()) / 2);
}

// ---------------------------------------------------------------- QWComboBox

QWComboBox::QWComboBox(QWidget *parent)
    : QComboBox(parent)
{
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_MacShowFocusRect, false);
    auto *comboStyle = new QWComboStyle;
    comboStyle->setParent(this);
    setStyle(comboStyle);
    setFixedHeight(30);

    // Qt::Popup 仍为独立抓取窗口，组合框负责释放弹窗及菜单子树。
    m_popup = new QWPopup(QWPopup::ActivateMode::Grabbing, this);
    m_menu = QWMenu::createDropDown(m_popup);
    // 为锚点和菜单保留间距。
    m_popup->setAnchorGap(6);
    connect(m_menu, &QWMenu::rowSelected, this, [this](int row) {
        if (row < 0 || row >= count())
            return;
        // QComboBox 契约：activated 先于 current 切换（私有容器同序）
        emit activated(row);
        setCurrentIndex(row);
        hidePopup();
    });
}

QWComboBox::~QWComboBox()
{
    // 刚用键盘选中项就关闭表单时，菜单行销毁仍会分发 FocusOut。
    // 必须先释放弹层，不能让 QObject 按创建顺序先删除代理样式。
    delete m_popup;
}

void QWComboBox::paintEvent(QPaintEvent *event)
{
    // 自绘闭合态边框。弹层打开后可能夺走焦点，强调色需同时判断弹层可见性。
    Q_UNUSED(event)
    QPainter p(this);
    const QWTheme *theme = QWTheme::instance();
    const bool accent = hasFocus() || isPopupOpen();
    const auto surface = property("sidebarControl").toBool()
        ? QWTheme::Role::Hover : QWTheme::Role::Raised;
    QWTheme::drawRoundedFrame(&p, QRectF(rect()), 9,
                              theme->color(surface),
                              theme->color(accent ? QWTheme::Role::Accent
                                                  : m_hovered ? QWTheme::Role::BubbleBorder
                                                              : QWTheme::Role::Line),
                              accent ? 1.5 : 1.0);

    QFont f = font();
    f.setPixelSize(13);
    // 明确指定文字字体，避免图标字体中的空字形影响测量。
    f.setFamily(AppFont::textFamily());
    p.setFont(f);
    const bool placeholder = currentIndex() < 0;
    p.setPen(theme->color(isEnabled() && !placeholder ? QWTheme::Role::Ink : QWTheme::Role::Ink2));
    p.drawText(rect().adjusted(12, 0, -28, 0), Qt::AlignVCenter | Qt::AlignLeft,
               placeholder ? placeholderText() : currentText());

    // 单个字形直接按当前屏幕的像素比绘制，避免两段线的端帽错位。
    f.setFamily(QWIcon::fontFamily());
    f.setPixelSize(16);
    p.setFont(f);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setPen(theme->color(QWTheme::Role::Ink2));
    p.drawText(QRect(width() - 30, 0, 30, height()), Qt::AlignCenter,
               QWIcon::glyph(QStringLiteral("chevron-down")));
}

void QWComboBox::showPopup()
{
    if (count() == 0 || isPopupOpen())
        return;
    rebuildMenu();
    m_menu->setCurrentRow(currentIndex());   // 选中胶囊立即对齐当前项
    m_popup->setAnchor(this);
    m_popup->setPreferredEdge(QWPopup::Edge::Below);
    m_popup->setAnchorAlign(Qt::AlignLeft);
    m_popup->popup();
}

void QWComboBox::hidePopup()
{
    if (m_popup && m_popup->isVisible())
        m_popup->close();
}

bool QWComboBox::isPopupOpen() const
{
    // 开始淡出时即视为关闭。
    return m_popup && m_popup->isVisible() && !m_popup->isClosing();
}

QWidget *QWComboBox::popupWindow() const
{
    return m_popup;
}

void QWComboBox::wheelEvent(QWheelEvent *event)
{
    QWWheel::scrollParent(this, event);
}

void QWComboBox::mousePressEvent(QMouseEvent *event)
{
    // 左键点开（Qt 内部弹层路径私有化后自行接管点击开合；非左键交基类）
    if (event->button() == Qt::LeftButton && isEnabled() && count() > 0 && !isPopupOpen()) {
        showPopup();
        event->accept();
        return;
    }
    QComboBox::mousePressEvent(event);
}

void QWComboBox::rebuildMenu()
{
    m_menu->clear();
    for (int i = 0; i < count(); ++i)
        m_menu->addItem(itemText(i));
    // 气泡宽 ≥ 闭合态宽（QComboBox 弹层契约）：内容即气泡体（基座留白带
    // 在窗外），内容最小宽 = 闭合态宽 → 气泡与闭合态同宽
    m_menu->setMinimumContentWidth(qMax(120, width()));
}

void QWComboBox::enterEvent(QEnterEvent *event)
{
    QComboBox::enterEvent(event);
    m_hovered = true;
    update();
}

void QWComboBox::leaveEvent(QEvent *event)
{
    QComboBox::leaveEvent(event);
    m_hovered = false;
    update();
}

void QWComboBox::addItem_(const QString &label, const QVariant &data)
{
    addItem(label, data);
}

QString QWComboBox::currentData_() const
{
    return currentData().toString();
}

bool QWComboBox::selectData(const QVariant &data)
{
    const int hit = findData(data);
    if (hit < 0)
        return false;
    setCurrentIndex(hit);
    return true;
}

// ---------------------------------------------------------------- QWTabBar

QWTabBar::QWTabBar(QWidget *parent)
    : QTabBar(parent)
{
    setDocumentMode(true);
    setExpanding(false);
    setDrawBase(false);
    setCursor(Qt::PointingHandCursor);
    // Qt 在布局溢出时才设置箭头方向，构造期按内置按钮名区分。
    if (auto *left = findChild<QToolButton *>("ScrollLeftButton"))
        left->setToolTip(tr("向左滚动"));
    if (auto *right = findChild<QToolButton *>("ScrollRightButton"))
        right->setToolTip(tr("向右滚动"));
}

int QWTabBar::addTab_(const QString &label)
{
    return addTab(label);
}

void QWTabBar::paintEvent(QPaintEvent *event)
{
    // 只接管选中和悬停的底垫，滚动、文本、省略、焦点仍由 QTabBar 处理。
    {
        QPainter p(this);
        const auto draw = [&](int index, QWTheme::Role role) {
            const QRect r = tabRect(index).adjusted(2, 2, -2, -2); // QSS margin
            if (!r.intersects(event->rect()))
                return;
            QWTheme::drawRoundedFrame(&p, r, qMin(r.width(), r.height()) / 2.0,
                                      QWTheme::instance()->color(role), Qt::transparent, 0);
        };
        const int selected = currentIndex();
        if (selected >= 0)
            draw(selected, QWTheme::Role::AccentSoft);
        if (underMouse()) {
            const int hovered = tabAt(mapFromGlobal(QCursor::pos()));
            if (hovered >= 0 && hovered != selected && isTabEnabled(hovered))
                draw(hovered, QWTheme::Role::Hover);
        }
    }
    QTabBar::paintEvent(event);
}

// ---------------------------------------------------------------- QWSwitch

QWSwitch::QWSwitch(QWidget *parent)
    : QAbstractButton(parent)
{
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFixedSize(44, 24);
}

void QWSwitch::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QWTheme *theme = QWTheme::instance();
    // 滑块位置轻量步进收敛到目标（免 QPropertyAnimation 依赖，140ms 观感）
    const qreal target = isChecked() ? 1.0 : 0.0;
    if (!qFuzzyCompare(m_pos, target)) {
        m_pos += (target - m_pos) * 0.45;
        if (qAbs(target - m_pos) < 0.01)
            m_pos = target;
        update();
    }

    const QColor &onInk = theme->color(QWTheme::Role::Accent);
    const QColor &offInk = m_hovered ? theme->color(QWTheme::Role::Hover)
                                     : theme->color(QWTheme::Role::Line);
    // 底轨：开=强调色、关=描边色（悬停微亮）
    p.setPen(Qt::NoPen);
    p.setBrush(isChecked() ? onInk : offInk);
    p.drawRoundedRect(rect(), 12, 12);
    // 滑块：白圆钮，开态右移
    const qreal x = 4 + m_pos * (width() - 24);
    p.setBrush(Qt::white);
    p.drawEllipse(QRectF(x, 4, 16, 16));
}

void QWSwitch::enterEvent(QEnterEvent *event)
{
    QAbstractButton::enterEvent(event);
    m_hovered = true;
    update();
}

void QWSwitch::leaveEvent(QEvent *event)
{
    QAbstractButton::leaveEvent(event);
    m_hovered = false;
    update();
}

// ---------------------------------------------------------------- QWChipButton

QWChipButton::QWChipButton(const QString &text, QWidget *parent)
    : QAbstractButton(parent)
{
    setText(text);
    setCursor(Qt::PointingHandCursor);
    // 主题切换 → 重取 token（自绘面不走 QSS）
    connect(QWTheme::instance(), &QWTheme::changed, this,
            qOverload<>(&QWidget::update));
}

void QWChipButton::setIconName(const QString &lucideName)
{
    m_iconName = lucideName;
    update();
}

void QWChipButton::setBaseBackground(QWTheme::Role role)
{
    m_hasBaseBg = true;
    m_baseBg = role;
    update();
}

QSize QWChipButton::sizeHint() const
{
    QFont f;
    f.setPixelSize(13);
    f.setFamily(AppFont::textFamily());
    const int textW = QFontMetrics(f).horizontalAdvance(text());
    const int glyphW = m_iconName.isEmpty() ? 0 : 16 + 7;
    return QSize(14 + glyphW + textW + 16, 31);
}

void QWChipButton::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QWTheme *theme = QWTheme::instance();
    // 态色：选中 AccentSoft 底 + Accent 描边/墨色（QSS FolderChip:checked 同
    // 语义）；悬停 Hover 垫；常态可选底垫 + Line 描边
    QColor bg = Qt::transparent;
    if (isChecked())
        bg = theme->color(QWTheme::Role::AccentSoft);
    else if (m_hasBaseBg)
        bg = theme->color(m_baseBg);
    if (!isChecked() && m_hovered && isEnabled())
        bg = theme->color(QWTheme::Role::Hover);
    const QColor border = theme->color(isChecked() ? QWTheme::Role::Accent
                                                   : QWTheme::Role::Line);
    const qreal radius = qMin(width(), height()) / 2.0;   // 胶囊（半高自动钳制）
    QWTheme::drawRoundedFrame(&p, QRectF(rect()), radius, bg, border, 1.0);

    // 前置字形（显式图标字体族）+ 文本（钉文本主族）
    QFont f = font();
    f.setPixelSize(13);
    f.setFamily(AppFont::textFamily());
    p.setFont(f);
    const QColor ink = theme->color(isChecked() ? QWTheme::Role::Accent
                                 : isEnabled() ? QWTheme::Role::Ink
                                               : QWTheme::Role::Ink2);
    QRect textRect = rect().adjusted(14, 0, -16, 0);
    if (!m_iconName.isEmpty()) {
        const QString glyph = QWIcon::glyph(m_iconName);
        if (!glyph.isEmpty() && !QWIcon::fontFamily().isEmpty()) {
            QFont gf = f;
            gf.setPixelSize(16);
            gf.setFamily(QWIcon::fontFamily());
            p.setFont(gf);
            p.setPen(ink);
            p.drawText(QRect(textRect.x(), 0, 16, height()),
                       Qt::AlignVCenter | Qt::AlignLeft, glyph);
            textRect.setLeft(textRect.x() + 16 + 7);
        }
    }
    p.setFont(f);
    p.setPen(ink);
    p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, text());
}

void QWChipButton::enterEvent(QEnterEvent *event)
{
    QAbstractButton::enterEvent(event);
    m_hovered = true;
    update();
}

void QWChipButton::leaveEvent(QEvent *event)
{
    QAbstractButton::leaveEvent(event);
    m_hovered = false;
    update();
}
