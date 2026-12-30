// SPDX-License-Identifier: Apache-2.0
#include "StorageList.h"

#include "QWPage.h"
#include "AppFont.h"
#include "PageKit.h"
#include "QWDialogs.h"
#include "QWEmptyState.h"
#include "QWIcon.h"
#include "QWToolTip.h"
#include "QWWidgets.h"
#include "playback/Playback.h"

#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QPainterPath>
#include <QStyledItemDelegate>

namespace Storage {
namespace {
using Role = QWTheme::Role;
constexpr int kPad = QWPage::kSide;
constexpr int kButton = 36;
constexpr int kCover = 44;

struct Tool { const char *icon; const char *label; };
constexpr Tool tools[] = {
    {"", ""}, {"folder", "打开"}, {"link", "测试连接"}, {"pencil", "编辑服务器"},
    {"trash-2", "删除服务器"}, {"play", "立即播放"}, {"skip-forward", "下一首播放"},
    {"list-plus", "加入播放列表"}, {"download", "下载到本地"}, {"refresh-cw", "重试"},
    {"x", "取消下载"}, {"x", "移除记录"}, {"trash-2", "删除文件"}, {"folder", "另存为…"}, {"ellipsis", "更多"}
};
static_assert(std::size(tools) == More + 1);

QRect buttonRect(const QRect &row, int fromRight)
{
    return {row.right() + 1 - kPad - 8 - fromRight * kButton,
            row.y() + (row.height() - kButton) / 2, kButton, kButton};
}

QRect textRect(const QRect &row, bool detail)
{
    const int left = row.left() + kPad + 8 + kCover + 14;
    const int right = buttonRect(row, 3).x() - 10;
    if (right - left < 320)
        return {left, row.y() + (detail ? 30 : 7), right - left, detail ? 22 : 24};
    const int mid = left + (right - left) * 51 / 100;
    return {detail ? mid : left, row.y(), detail ? right - mid : mid - left - 15, row.height()};
}

QFont rowFont(bool detail)
{
    QFont font(AppFont::textFamily());
    font.setPixelSize(detail ? 13 : 14);
    if (!detail)
        font.setWeight(QFont::DemiBold);
    return font;
}

void glyph(QPainter *p, const QRect &rect, const QString &name, int px, Role ink)
{
    QFont font(QWIcon::fontFamily());
    font.setPixelSize(px);
    p->setFont(font);
    p->setPen(QWTheme::instance()->color(ink));
    p->drawText(rect, Qt::AlignCenter, QWIcon::glyph(name));
}
}

class List::Delegate final : public QStyledItemDelegate
{
public:
    explicit Delegate(List *list) : QStyledItemDelegate(list), view(list) {}
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return {1, 62};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        const Row row = view->m_reader(index);
        const auto *theme = QWTheme::instance();
        const QRect r = opt.rect;
        const bool active = !row.path.isEmpty()
            && row.path == Playback::create(nullptr, nullptr)->musicHash();
        const bool hover = opt.state & (QStyle::State_MouseOver | QStyle::State_HasFocus);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (active || hover)
            QWTheme::drawRoundedFrame(p, r.adjusted(kPad, 1, -kPad, -1), 12,
                theme->color(active ? Role::AccentSoft : Role::Hover), Qt::transparent, 0);
        const QRect box(r.left() + kPad + 8, r.y() + (r.height() - kCover) / 2, kCover, kCover);
        const QPixmap art = CoverLoader::instance()->forPaint(row.cover, {CoverSize::Row, kCover}, view, index);
        if (art.isNull()) {
            QWTheme::drawRoundedFrame(p, box, 10, theme->color(Role::ChipBg), Qt::transparent, 0);
            glyph(p, box, row.icon, 22, active ? Role::Accent : Role::Ink2);
        } else {
            QPainterPath mask;
            mask.addRoundedRect(box, 10, 10);
            p->save();
            p->setClipPath(mask, Qt::IntersectClip);
            p->setRenderHint(QPainter::SmoothPixmapTransform);
            p->drawPixmap(box, art);
            p->restore();
        }
        const auto text = [&](bool detail, const QString &value, Role ink) {
            const auto area = textRect(r, detail);
            const auto font = rowFont(detail);
            p->setFont(font);
            p->setPen(theme->color(ink));
            p->drawText(area, Qt::AlignVCenter | Qt::AlignLeft,
                        QFontMetrics(font).elidedText(value, Qt::ElideRight, area.width()));
        };
        text(false, row.title, active ? Role::Accent : Role::Ink);
        text(true, row.detail, row.failed ? Role::Danger : Role::Ink2);
        if (row.progress >= 0) {
            const auto detail = textRect(r, true);
            QRectF bar(detail.left(), detail.bottom() - 6, detail.width(), 3);
            QWTheme::drawRoundedFrame(p, bar, 1.5, theme->color(Role::Line), Qt::transparent, 0);
            bar.setWidth(bar.width() * qBound(0., row.progress, 1.));
            QWTheme::drawRoundedFrame(p, bar, 1.5, theme->color(Role::Accent), Qt::transparent, 0);
        }
        const QPoint cursor = view->viewport()->mapFromGlobal(QCursor::pos());
        int pos = row.buttons.size();
        for (const Action action : row.buttons) {
            const QRect rect = buttonRect(r, pos--);
            const bool hot = hover && rect.contains(cursor);
            if (hot)
                QWTheme::drawRoundedFrame(p, rect, 18, theme->color(Role::Raised), Qt::transparent, 0);
            const bool danger = action == DeleteAudio || action == DeleteServer || action == Cancel;
            glyph(p, rect, tools[action].icon, 18, hot ? (danger ? Role::Danger : Role::Accent)
                                                       : Role::Ink2);
        }
        p->restore();
    }

private:
    List *view;
};

List::List(QWidget *parent, QAbstractItemModel *model, Reader reader, Handler handler)
    : QWListView(parent), m_reader(std::move(reader)), m_handler(std::move(handler)),
      m_state(new QWEmptyState(this))
{
    setItemDelegate(new Delegate(this));
    setSelectionMode(NoSelection);
    setEmptyState(m_state);
    setModel(model);
    connect(QWTheme::instance(), &QWTheme::changed, viewport(), qOverload<>(&QWidget::update));
    connect(Playback::create(nullptr, nullptr), &Playback::musicHashChanged,
            viewport(), qOverload<>(&QWidget::update));
}

void List::setEmpty(const QString &icon, const QString &title, const QString &hint)
{
    m_state->setup(icon, title, hint);
}

Action List::hit(const QModelIndex &index, const QPoint &point) const
{
    if (!index.isValid())
        return NoAction;
    const auto rect = visualRect(index);
    if (!rect.adjusted(kPad, 0, -kPad, 0).contains(point))
        return NoAction;
    const Row row = m_reader(index);
    int pos = row.buttons.size();
    for (const Action action : row.buttons)
        if (buttonRect(rect, pos--).contains(point))
            return action;
    return row.menu.value(0, NoAction);
}

void List::mousePressEvent(QMouseEvent *event)
{
    m_pressed = indexAt(event->pos());
    m_action = hit(m_pressed, event->pos());
    QWListView::mousePressEvent(event);
}

void List::mouseMoveEvent(QMouseEvent *event)
{
    viewport()->setCursor(hit(indexAt(event->pos()), event->pos()) == NoAction
                              ? Qt::ArrowCursor : Qt::PointingHandCursor);
    QWListView::mouseMoveEvent(event);
}

void List::mouseReleaseEvent(QMouseEvent *event)
{
    QWListView::mouseReleaseEvent(event);
    const auto index = indexAt(event->pos());
    const Action action = hit(index, event->pos());
    if (event->button() != Qt::LeftButton || action == NoAction || !m_pressed.isValid()
        || m_pressed != index || action != m_action)
        return;
    m_pressed = QModelIndex();
    if (action == More)
        menu(index, event->globalPosition().toPoint());
    else
        m_handler(index, action);
}

void List::contextMenuEvent(QContextMenuEvent *event)
{
    menu(event->reason() == QContextMenuEvent::Keyboard ? currentIndex() : indexAt(event->pos()),
         event->globalPos());
}

void List::menu(const QModelIndex &index, const QPoint &point)
{
    if (!index.isValid())
        return;
    auto *popup = new QWContextMenu(this);
    connect(popup, &QMenu::aboutToHide, popup, &QObject::deleteLater);
    for (const auto action : m_reader(index).menu) {
        if (action == NoAction)
            continue;
        const auto icon = QWIcon::glyphIcon(tools[action].icon,
                                           QWTheme::instance()->color(Role::Ink2), 17);
        popup->addAction(icon, tools[action].label, this,
            [this, item = QPersistentModelIndex(index), action] {
                if (item.isValid() && m_reader(item).menu.contains(action))
                    m_handler(item, action);
            });
    }
    QWMenuUtil::popupClamped(popup, point);
}

void List::keyPressEvent(QKeyEvent *event)
{
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        && currentIndex().isValid()) {
        const Action action = m_reader(currentIndex()).menu.value(0, NoAction);
        if (action != NoAction)
            m_handler(currentIndex(), action);
        return;
    }
    QWListView::keyPressEvent(event);
}

bool List::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        const auto *help = static_cast<QHelpEvent *>(event);
        const auto index = indexAt(help->pos());
        if (index.isValid()) {
            const Row row = m_reader(index);
            const auto rect = visualRect(index);
            int pos = row.buttons.size();
            for (const auto action : row.buttons) {
                const auto box = buttonRect(rect, pos--);
                if (box.contains(help->pos())) {
                    QWToolTip::showForRect(viewport(), box, tools[action].label, help->globalPos());
                    return true;
                }
            }
            for (const bool detail : {false, true}) {
                const auto box = textRect(rect, detail);
                const auto &text = detail ? row.detail : row.title;
                if (box.contains(help->pos())
                    && QFontMetrics(rowFont(detail)).elidedText(text, Qt::ElideRight, box.width()) != text) {
                    QWToolTip::showForRect(viewport(), box, text, help->globalPos());
                    return true;
                }
            }
        }
        return true;
    }
    return QWListView::viewportEvent(event);
}

QWChipButton *button(QHBoxLayout *bar, const QString &name, const QString &icon,
                     const QString &text)
{
    auto *chip = new QWChipButton(text);
    chip->setIconName(icon);
    chip->setObjectName(name);
    chip->setFixedHeight(QWPage::kTitleActionHeight);
    bar->addWidget(chip);
    return chip;
}

void play(Action action, const Row &item, const QString &artist, int source)
{
    auto *pb = Playback::create(nullptr, nullptr);
    if (action == Next) {
        pb->playNext(item.title, item.path, artist, source, item.cover);
        QWTip::show("已设为下一首播放");
    } else if (action == Enqueue) {
        QWTip::show(pb->enqueue(item.title, item.path, artist, source, item.cover)
                        ? "已加入播放列表" : "已在播放列表中");
    } else if (action == Play) {
        pb->playItem(item.title, item.path, artist, source, item.cover);
    }
}
}
