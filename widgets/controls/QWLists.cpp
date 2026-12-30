// SPDX-License-Identifier: Apache-2.0

#include "QWLists.h"
#include "QWWheel.h"

#include "QWEmptyState.h"
#include "QWIcon.h"
#include "QWOverlayScrollBar.h"
#include "QWPage.h"
#include "QWTheme.h"

#include <QAbstractItemModel>
#include <QCoreApplication>
#include <QFontInfo>
#include <QHoverEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QWheelEvent>

// ---------------------------------------------------------------- QWListView

QWListView::QWListView(QWidget *parent)
    : QListView(parent)
{
    // —— 虚拟化/滚动统一策略（见头注）——
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setUniformItemSizes(true);
    setBatchSize(40);
    setFrameShape(QFrame::NoFrame);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setMouseTracking(true);
    QWOverlayScrollBar::attach(this);

    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int v) {
        const bool atEnd = v >= verticalScrollBar()->maximum() - 2
            && verticalScrollBar()->maximum() > 0;
        emit atEndChanged(atEnd);
    });
}

void QWListView::setPageMargins()
{
    setViewportMargins(QWPage::kContent);
    QWOverlayScrollBar::attachToFrame(this);
}

void QWListView::setModel(QAbstractItemModel *model)
{
    QListView::setModel(model);
    if (model) {
        connect(model, &QAbstractItemModel::rowsInserted, this, &QWListView::refreshEmpty);
        connect(model, &QAbstractItemModel::rowsRemoved, this, &QWListView::refreshEmpty);
        connect(model, &QAbstractItemModel::modelReset, this, &QWListView::refreshEmpty);
        connect(model, &QAbstractItemModel::layoutChanged, this, &QWListView::refreshEmpty);
    }
    refreshEmpty();
}

void QWListView::setEmptyState(QWEmptyState *empty)
{
    if (m_empty)
        m_empty->deleteLater();
    m_empty = empty;
    if (m_empty) {
        m_empty->setParent(viewport());
        m_empty->hide();
    }
    refreshEmpty();
}

void QWListView::refreshEmpty()
{
    const bool empty = model() && model()->rowCount() == 0;
    if (m_empty) {
        m_empty->setGeometry(viewport()->rect());
        m_empty->setVisible(empty);
        m_empty->raise();
    }
}

bool QWListView::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverMove) {
        // 悬停行提亮由 delegate 负责；这里仅维持 mouse tracking 语义
        return QListView::viewportEvent(event);
    }
    return QListView::viewportEvent(event);
}

void QWListView::wheelEvent(QWheelEvent *event)
{
    // A full-height embedded list has no scroll range of its own. Qt may
    // consume its wheel event before the enclosing page ever sees it.
    if (!verticalScrollBar()->maximum() && !horizontalScrollBar()->maximum()) {
        QWWheel::scrollParent(this, event);
        return;
    }
    // Qt accumulates high-resolution angle deltas. A second animation on
    // the same scrollbar would overwrite later wheel, drag or keyboard input.
    QListView::wheelEvent(event);
}

void QWListView::resizeEvent(QResizeEvent *event)
{
    QListView::resizeEvent(event);
    refreshEmpty();
}

// ---------------------------------------------------------------- QWNavList

namespace {
// 导航行由样式表绘制文字和背景，委托按当前主题绘制图标。
// 图标列左距与导航行内边距一致，iconNav 为文字预留缩进。
class QWNavDelegate final : public QStyledItemDelegate
{
public:
    explicit QWNavDelegate(QObject *parent = nullptr)
        : QStyledItemDelegate(parent) {}

    void setIconPx(int px) { m_iconPx = qMax(8, px); }

#ifndef Q_OS_MACOS
    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &idx) const override
    {
        QSize hint = QStyledItemDelegate::sizeHint(opt, idx);
        // 与 Cocoa 默认导航总行高一致（含上下各 2px 的外边距），大字保留余量。
        hint.setHeight(qMax(36, opt.fontMetrics.height() + 12));
        return hint;
    }
#endif

    void paint(QPainter *p, const QStyleOptionViewItem &opt,
               const QModelIndex &idx) const override
    {
#ifdef WANMUSIC_ENABLE_UI_TESTS
        if (qEnvironmentVariableIsSet("WANMUSIC_IC18_PROBE")
            && idx.data(Qt::DisplayRole).toString() == QLatin1String("Debug"))
            qInfo().noquote() << QStringLiteral(
                "[ic18probe] Debug row paint opt.font=%1/%2 painter.font=%3/%4 "
                "itemFontRole=%5 widget=%6")
                .arg(opt.font.family(), QFontInfo(opt.font).family(),
                     p->font().family(), QFontInfo(p->font()).family(),
                     idx.data(Qt::FontRole).isNull()
                         ? QStringLiteral("(null)")
                         : idx.data(Qt::FontRole).value<QFont>().family(),
                     idx.data(Qt::DisplayRole).toString());
#endif
        QStyledItemDelegate::paint(p, opt, idx);   // QSS 背景/文字先绘
        const QString name = idx.data(QWNavList::NavIconRole).toString();
        if (name.isEmpty())
            return;
        const QString glyph = QWIcon::glyph(name);
        const QString family = QWIcon::fontFamily();
#ifdef WANMUSIC_ENABLE_UI_TESTS
        // WANMUSIC_BG21_PROBE 记录缺失字形、字体族不匹配及首批绘制结果。
        if (qEnvironmentVariableIsSet("WANMUSIC_BG21_PROBE")
            && (glyph.isEmpty() || family.isEmpty() || m_probeLeft > 0)) {
            if (m_probeLeft > 0)
                --m_probeLeft;
            QFont pf;
            pf.setFamily(family);
            pf.setPixelSize(m_iconPx);
            const QString resolved = family.isEmpty() ? QStringLiteral("(empty)")
                                                      : QFontInfo(pf).family();
            qInfo().noquote() << QStringLiteral(
                "[bg21paint] %1 row=%2 label=%3 glyph=%4 fam=%5 resolved=%6 "
                "iconPx=%7 rect=%8 %9x%10")
                .arg(glyph.isEmpty() || family.isEmpty() ? QStringLiteral("SKIP")
                                                         : QStringLiteral("paint"),
                     QString::number(idx.row()),
                     idx.data(Qt::DisplayRole).toString(),
                     glyph.isEmpty()
                         ? QStringLiteral("(empty)")
                         : QStringLiteral("0x")
                               + QString::number(glyph.at(0).unicode(), 16),
                     family.isEmpty() ? QStringLiteral("(empty)") : family,
                     resolved)
                .arg(m_iconPx)
                .arg(opt.rect.left() + kIconLeft)
                .arg(m_iconPx)
                .arg(m_iconPx);
        }
#endif
        if (glyph.isEmpty() || family.isEmpty())
            return;
        const QRectF r(opt.rect.left() + kIconLeft,
                       opt.rect.center().y() - m_iconPx / 2.0,
                       qreal(m_iconPx), qreal(m_iconPx));
        QFont f;
        f.setFamily(family);
        f.setPixelSize(m_iconPx);
        p->save();
        p->setFont(f);
        // 选中态仅用图标强调，文字颜色仍由样式表控制。
        const bool rowSelected = opt.state & QStyle::State_Selected;
        p->setPen(QWTheme::instance()->color(rowSelected ? QWTheme::Role::Accent
                                                         : QWTheme::Role::Ink));
        p->drawText(r, Qt::AlignCenter, glyph);
        p->restore();
    }

    static constexpr qreal kIconLeft = 12;   // 与 navList::item 基础 padding 同源

private:
    int m_iconPx = 17;
#ifdef WANMUSIC_ENABLE_UI_TESTS
    mutable int m_probeLeft = 240;
#endif
};
} // namespace

QWNavList::QWNavList(QWidget *parent, int sideMargin)
    : QListWidget(parent)
{
    setObjectName(QStringLiteral("navList"));
    setItemDelegate(new QWNavDelegate(this));
    // 视口常露出部分行，按像素计算 pageStep 和末尾偏移，缩略条与内容同尺度。
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(QFrame::NoFrame);
    setCursor(Qt::PointingHandCursor);
    setMouseTracking(true);
    if (sideMargin > 0) {
        setViewportMargins(sideMargin, 0, sideMargin, 0);
        QWOverlayScrollBar::attachToFrame(this);
    } else {
        QWOverlayScrollBar::attach(this);
    }
}

void QWNavList::addNav(const QString &label, const QVariant &userData,
                       const QString &iconName)
{
    auto *item = new QListWidgetItem(label, this);
    item->setData(Qt::UserRole, userData);
    if (!iconName.isEmpty()) {
        item->setData(NavIconRole, iconName);
        // iconNav QSS 缩进规则按需点亮（首个带图标行；property 选择器需重
        // polish 才生效——构造期首次 addNav 时调用，首绘前已完成）
        if (!property("iconNav").toBool()) {
            setProperty("iconNav", true);
            style()->unpolish(this);
            style()->polish(this);
        }
    }
    addItem(item);
}

void QWNavList::setNavIconSize(int px)
{
    const int clamped = qMax(8, px);
    if (m_iconPx == clamped)
        return;
    m_iconPx = clamped;
    // 委托类型恒为本文件匿名空间的 QWNavDelegate（构造器统一安装），且无
    // Q_OBJECT（匿名空间类不进 moc）——static_cast 直取
    if (auto *d = static_cast<QWNavDelegate *>(itemDelegate()))
        d->setIconPx(m_iconPx);
    viewport()->update();
}

bool QWNavList::selectNav(const QVariant &userData)
{
    for (int i = 0; i < count(); ++i) {
        if (item(i)->data(Qt::UserRole) == userData) {
            QSignalBlocker blocker(this);
            setCurrentRow(i);
            return true;
        }
    }
    return false;
}
