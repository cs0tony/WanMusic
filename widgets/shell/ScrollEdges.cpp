// SPDX-License-Identifier: Apache-2.0
#include "ScrollEdges.h"

#include "PlayBarWidget.h"
#include "TitleBarWidget.h"
#include "QWTheme.h"
#include "widgets/pages/PageKit.h"
#include "cpp/playback/Playback.h"

#include <QApplication>
#include <QAbstractItemDelegate>
#include <QElapsedTimer>
#include <QListView>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <utility>

namespace {
// 固定在逻辑像素空间做低通，2x 屏不会把同一片色雾的成本放大四倍。
// 每次行滑窗后转置，横、纵各两遍，等效标准差约 11 DIP。
constexpr int kStep = 3;
void blurTranspose(const QImage &src, QImage &dest)
{
    constexpr int radius = 4;
    constexpr int n = 2 * radius + 1;
    const int w = src.width();
    auto *out = reinterpret_cast<QRgb *>(dest.bits());
    const int stride = dest.bytesPerLine() / sizeof(QRgb);
    for (int y = 0; y < src.height(); ++y) {
        const auto *row = reinterpret_cast<const QRgb *>(src.constScanLine(y));
        int r = 0, g = 0, b = 0;
        for (int x = -radius; x <= radius; ++x) {
            const QRgb c = row[qBound(0, x, w - 1)];
            r += qRed(c);
            g += qGreen(c);
            b += qBlue(c);
        }
        for (int x = 0; x < w; ++x) {
            out[x * stride + y] = qRgb(
                (r + n / 2) / n, (g + n / 2) / n, (b + n / 2) / n);
            const QRgb add = row[qMin(w - 1, x + radius + 1)];
            const QRgb drop = row[qMax(0, x - radius)];
            r += qRed(add) - qRed(drop);
            g += qGreen(add) - qGreen(drop);
            b += qBlue(add) - qBlue(drop);
        }
    }
}

// 虚拟列表的 viewport 本身没有离屏像素。按 visualRect 画相邻的委托，
// 不移动滚动条、触发分页或创建行控件。普通列表和从左到右的网格均按 y 递增。
void paintRows(QPainter &p, QListView *view, const QRect &band)
{
    auto *model = view->model();
    if (!model)
        return;
    auto indexAt = [view, model](int row) {
        return model->index(row, view->modelColumn(), view->rootIndex());
    };
    const int count = model->rowCount(view->rootIndex());
    int begin = 0, end = count;
    while (begin < end) {
        const int mid = begin + (end - begin) / 2;
        if (view->visualRect(indexAt(mid)).bottom() < band.top())
            begin = mid + 1;
        else
            end = mid;
    }
    QStyleOptionViewItem option;
    option.initFrom(view);
    option.widget = view;
    option.state &= ~(QStyle::State_HasFocus | QStyle::State_MouseOver);
    p.translate(-band.topLeft());
    for (int i = begin; i < count; ++i) {
        const auto idx = indexAt(i);
        option.rect = view->visualRect(idx);
        if (option.rect.isEmpty() || option.rect.top() > band.bottom())
            break;
        if (!option.rect.intersects(band))
            continue;
        if (auto *delegate = view->itemDelegateForIndex(idx))
            delegate->paint(&p, option, idx);
    }
}

QImage sampleBand(QAbstractScrollArea *area, int width, int height, bool top)
{
    const auto *bar = area->verticalScrollBar();
    if (width <= 0 || height <= 0 || (top ? bar->value() <= bar->minimum()
                                         : bar->value() >= bar->maximum()))
        return {};

    QWidget *vp = area->viewport();
    const QRect band(0, top ? -height : vp->height(), vp->width(), height);
    QImage surface((width + kStep - 1) / kStep, (height + kStep - 1) / kStep, QImage::Format_RGB32);
    if (surface.isNull())
        return {};
    const auto *theme = QWTheme::instance();
    surface.fill(theme->color(QWTheme::Role::WindowBg));
    {
        QPainter p(&surface);
        p.scale(qreal(surface.width()) / width, qreal(surface.height()) / height);
        p.translate(vp->mapTo(area->window(), QPoint()).x() - (area->window()->width() - width), 0);
        p.setClipRect(QRect(0, 0, vp->width(), height));
        if (auto *scroll = qobject_cast<QScrollArea *>(area)) {
            auto *body = scroll->widget();
            if (!body)
                return {};
            const auto wanted = band.translated(-body->pos());
            const auto clipped = wanted.intersected(body->rect());
            if (clipped.isEmpty())
                return {};
            body->render(&p, clipped.topLeft() - wanted.topLeft(), clipped, QWidget::DrawChildren);
        } else if (auto *view = qobject_cast<QListView *>(area)) {
            paintRows(p, view, band);
        }
    }

    QImage transpose(surface.height(), surface.width(), surface.format());
    if (transpose.isNull())
        return {};
    for (int i = 0; i < 2; ++i) {
        blurTranspose(surface, transpose);
        blurTranspose(transpose, surface);
    }
    // 靠近页面的一侧多透出一点颜色，文字和播放按键后面加重衬底。
    QLinearGradient tint(0, top ? surface.height() : 0, 0, top ? 0 : surface.height());
    auto base = theme->color(QWTheme::Role::WindowBg);
    base.setAlphaF(0.63);
    tint.setColorAt(0, base);
    base.setAlphaF(0.81);
    tint.setColorAt(0.6, base);
    QPainter painter(&surface);
    painter.fillRect(surface.rect(), tint);
    painter.end();
    return surface;
}
} // namespace

ScrollEdges::ScrollEdges(QWidget *pages, QWidget *settings, TitleBarWidget *title, PlayBarWidget *player)
    : QObject(title), m_pages(pages), m_settings(settings), m_title(title), m_player(player)
{
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &ScrollEdges::refresh);
    connect(QWTheme::instance(), &QWTheme::changed, this, &ScrollEdges::invalidate);
    connect(CoverLoader::instance(), &CoverLoader::sampledCoverReady, this, &ScrollEdges::schedule);
    connect(Playback::create(nullptr, nullptr), &Playback::musicHashChanged, this, &ScrollEdges::schedule);
    // 设置分区、在线分区及本地子页都可能在首显之后动态创建。
    qApp->installEventFilter(this);
}

void ScrollEdges::invalidate()
{
    m_title->setScrollEdge({});
    if (m_player)
        m_player->setScrollEdge({});
    schedule();
}

void ScrollEdges::schedule()
{
    // 单次定时合并触控板连滚和布局突发。静止时不轮询，也不监听 Paint。
    if (!m_timer.isActive() && m_title->isVisible())
        m_timer.start(16);
}

bool ScrollEdges::eventFilter(QObject *object, QEvent *event)
{
    switch (event->type()) {
    case QEvent::Show:
    case QEvent::Hide: {
        if (object == m_title || object == m_player) {
            invalidate();
            break;
        }
        auto *area = qobject_cast<QAbstractScrollArea *>(object);
        if (!area || area->window() != m_title->window()
            || (!qobject_cast<QScrollArea *>(area) && !qobject_cast<QListView *>(area)))
            break;
        if (!(m_pages && m_pages->isAncestorOf(area)) && !(m_settings && m_settings->isAncestorOf(area)))
            break;
        auto *bar = area->verticalScrollBar();
        if (event->type() == QEvent::Show) {
            if (m_areas.contains(area))
                break;
            m_areas.append(area);
            connect(bar, &QScrollBar::valueChanged, this, &ScrollEdges::schedule, Qt::UniqueConnection);
            connect(bar, &QScrollBar::rangeChanged, this, &ScrollEdges::schedule, Qt::UniqueConnection);
        } else {
            m_areas.removeAll(area);
            disconnect(bar, nullptr, this, nullptr);
        }
        invalidate();
        break;
    }
    case QEvent::Resize:
    case QEvent::DevicePixelRatioChange:
        if (object == m_title || object == m_player || object == m_body)
            schedule();
        break;
    case QEvent::LayoutRequest:
        if (object == m_body)
            schedule();
        break;
    default:
        break;
    }
    return false;
}

void ScrollEdges::refresh()
{
    if (!m_title->isVisible() || m_title->stageMode() || !m_player)
        return;
    // 嵌套的等高歌曲列表让外层滚动区绘制；常规歌单则由有滚动范围的列表接管。
    QAbstractScrollArea *area = nullptr;
    for (const auto &candidate : std::as_const(m_areas)) {
        if (candidate && candidate->isVisible() && candidate->width() >= m_title->width() / 2
            && candidate->verticalScrollBar()->maximum() > candidate->verticalScrollBar()->minimum()
            && (!area || candidate->height() > area->height()))
            area = candidate;
    }
    auto *scroll = qobject_cast<QScrollArea *>(area);
    auto *view = qobject_cast<QListView *>(area);
    m_body = scroll ? scroll->widget() : area;
    auto *model = view ? view->model() : nullptr;
    if (m_model != model) {
        delete m_binding;
        m_binding = nullptr;
        m_model = model;
        if (model) {
            m_binding = new QObject(this);
            auto dirty = [this] { schedule(); };
            connect(model, &QAbstractItemModel::dataChanged, m_binding, dirty);
            connect(model, &QAbstractItemModel::modelReset, m_binding, dirty);
            connect(model, &QAbstractItemModel::layoutChanged, m_binding, dirty);
            connect(model, &QAbstractItemModel::rowsMoved, m_binding, dirty);
        }
    }
    if (!area) {
        m_title->setScrollEdge({});
        m_player->setScrollEdge({});
        return;
    }
    QElapsedTimer elapsed;
    elapsed.start();
    {
        const auto cacheOnly = CoverLoader::instance()->cacheOnlyScope();
        const int width = m_pages && m_pages->isVisible() ? m_pages->width() : area->width();
        const auto *bar = area->verticalScrollBar();
        m_title->setScrollEdge(sampleBand(area, width, m_title->height(), true),
                               bar->value() > bar->minimum());
        if (m_player->isVisible() && !m_player->property("lyricOverlay").toBool())
            m_player->setScrollEdge(sampleBand(area, width, m_player->height(), false));
    }
    emit sampled(elapsed.nsecsElapsed() / 1000);
}
