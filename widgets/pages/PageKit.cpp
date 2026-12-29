// SPDX-License-Identifier: Apache-2.0

#include "PageKit.h"

#include "AppFont.h"
#include "api/MusicApiService.h"

#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWTheme.h"

#include "widgets/controls/QWWidgets.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QBuffer>
#include <QDir>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QThreadPool>
#include <QHBoxLayout>
#include <QImageReader>
#include <QMouseEvent>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPropertyAnimation>
#include <QStyle>
#include <utility>

OnlinePage::OnlinePage(QWidget *parent)
    : QWidget(parent)
{
    connect(SourceCatalog::instance(), &SourceCatalog::currentSourceIdChanged,
            this, &OnlinePage::resetLoading);
    if (auto *api = MusicApiService::instance()) {
        connect(api, &MusicApiService::listLoadingChanged, this, [this, api] {
            if (!m_action.isEmpty() && !api->listLoading(m_action))
                resetLoading();
        });
    }
}

void OnlinePage::setLoading(bool loading)
{
    if (m_loading == loading)
        return;
    m_loading = loading;
    emit loadingChanged();
}

void OnlinePage::watchList(const QString &action)
{
    ++m_request;
    const bool pending = !action.isEmpty() && MusicApiService::instance()->listLoading(action);
    m_action = pending ? action : QString();
    setLoading(pending);
}

void OnlinePage::resetLoading()
{
    watchList({});
}

void OnlinePage::requestPage(const QString &source, const QString &method, const QVariantMap &args,
                             int timeout, const SourceCatalog::ReplyHandler &reply)
{
    const quint64 request = ++m_request;
    m_action.clear();
    setLoading(true);
    SourceCatalog::instance()->request(source, method, args, timeout,
        [self = QPointer<OnlinePage>(this), request, reply](const SourceCatalog::Reply &r) {
            // 旧路由、旧标签或旧源的迟到回包既不落数据，也不能关掉新请求的指示。
            if (!self || request != self->m_request)
                return;
            self->setLoading(false);
            reply(r);
        });
}

void PageKit::paintRoundedCover(QPainter *p, const QRectF &rc, const QPixmap &pm, qreal radius)
{
    QPainterPath path;
    path.addRoundedRect(rc, radius, radius);
    p->save();
    p->setClipPath(path);
    if (pm.isNull()) {
        // 未加载封面时绘制音符占位图。
        p->fillRect(rc, QWTheme::instance()->color(QWTheme::Role::Raised));
        QFont f = p->font();
        f.setFamily(QWIcon::fontFamily());
        f.setPixelSize(qMax(12, int(rc.width() * 0.28)));
        p->setFont(f);
        p->setPen(QWTheme::instance()->color(QWTheme::Role::Ink2));
        p->drawText(rc, Qt::AlignCenter, QWIcon::glyph(QStringLiteral("music")));
    } else {
        QPixmap scaled = pm;
        // 居中裁方
        qreal side = qMin<qreal>(scaled.width(), scaled.height());
        QRectF src((scaled.width() - side) / 2.0, (scaled.height() - side) / 2.0, side, side);
        p->drawPixmap(rc, scaled, src);
    }
    p->restore();
}

namespace {

QFont iconFont(const QFont &base, int pixelSize)
{
    QFont f = base;
    f.setFamily(QWIcon::fontFamily());
    f.setPixelSize(pixelSize);
    return f;
}

} // namespace

// ------------------------------------------------------------- PageKit 自由函数

namespace PageKit {

QWButton *playButton(QWidget *parent, int height)
{
    auto *button = QWButton::primary(QObject::tr("播放"), parent);
    button->setPill();
    button->setFixedHeight(height);
    button->setIcon(QWIcon::filledPlayIcon(Qt::white, 16));
    button->setIconSize({16, 16});
    return button;
}

QWButton *enqueueButton(QWidget *parent, int height)
{
    auto *button = QWButton::icon("list-plus", QObject::tr("全部加入播放列表"), parent);
    button->setAccessibleName(button->toolTip());
    button->setPill();
    button->setFixedSize(height, height);
    button->setIconSize({16, 16});
    return button;
}

void promptSignIn(const QString &sourceId)
{
    auto *catalog = SourceCatalog::instance();
    if (sourceId.isEmpty() || catalog->signingIn() || catalog->isSignedIn(sourceId))
        return;

    const QString name = catalog->sourceName(sourceId);
    QWDialog::confirm(QStringLiteral("登录 %1").arg(name.isEmpty() ? sourceId : name),
                      QStringLiteral("你将在插件打开的页面中完成登录"),
                      [catalog, sourceId] {
                          // 确认期间目录可能刷新。只为用户看到的那个音源发起一次登录。
                          if (!catalog->signingIn() && !catalog->isSignedIn(sourceId)
                              && !catalog->sourceInfo(sourceId).isEmpty())
                              catalog->signIn(sourceId);
                      }, QStringLiteral("登录"));
}

QString resolveCoverUrl(const QString &raw, int side)
{
    QString url = raw;
    url.replace(QStringLiteral("%7Bsize%7D"), QString::number(side), Qt::CaseInsensitive);
    url.replace(QStringLiteral("{size}"), QString::number(side));
    return url;
}

QString fmtCount(qint64 n)
{
    if (n >= 10000)
        return QStringLiteral("%1万").arg(QString::number(n / 10000.0, 'f', 1));
    return QString::number(n);
}

QString fmtDuration(qint64 ms)
{
    if (ms <= 0)
        return QStringLiteral("--:--");
    const qint64 total = ms / 1000;
    if (total >= 3600)
        return QStringLiteral("%1:%2:%3")
            .arg(int(total / 3600), 2, 10, QLatin1Char('0'))
            .arg(int((total / 60) % 60), 2, 10, QLatin1Char('0'))
            .arg(int(total % 60), 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2").arg(int(total / 60), 2, 10, QLatin1Char('0'))
        .arg(int(total % 60), 2, 10, QLatin1Char('0'));
}

} // namespace PageKit

// ------------------------------------------------------------- CoverLoader

CoverLoader *CoverLoader::instance()
{
    static CoverLoader s_loader;
    return &s_loader;
}

namespace {
QString coverKey(const QString &url, int side)
{
    // 不把 URL 中的 %xx（如 %20）误作 QString::arg 的后续占位符。
    return QString::number(side) + QLatin1Char(':') + url;
}

// 外层滚动页中的列表可高达几千行；只考虑祖先裁剪后实际可见的部分。
QRect visibleTarget(const QWidget *widget, const QModelIndex &index)
{
    if (!widget || !widget->isVisible())
        return {};
    if (const auto *view = qobject_cast<const QAbstractItemView *>(widget)) {
        if (!index.isValid() || index.model() != view->model())
            return {};
        const QRect row = view->visualRect(index);
        return view->viewport()->visibleRegion().intersects(row) ? row : QRect();
    }
    return widget->visibleRegion().isEmpty() ? QRect() : widget->rect();
}
}

CoverLoader::CoverLoader()
    : QObject(nullptr)
    , m_nam(new QNetworkAccessManager(this))
    , m_workers(new QThreadPool(this))
    , m_cache(24 * 1024 * 1024)
    , m_failed(2048)
{
    m_workers->setMaxThreadCount(3);
}

QPixmap CoverLoader::cached(const QString &raw, int side) const
{
    const auto *pm = m_cache.object(coverKey(PageKit::resolveCoverUrl(raw, side), side));
    return pm ? *pm : QPixmap();
}

void CoverLoader::fetch(const QString &raw, int side, const Callback &cb)
{
    request(raw, side, nullptr, {}, cb);
}

QPixmap CoverLoader::forPaint(const QString &raw, int side, const QWidget *widget,
                              const QModelIndex &index)
{
    return raw.isEmpty() ? QPixmap() : request(raw, side, widget, index, {});
}

QPixmap CoverLoader::request(const QString &raw, int side, const QWidget *widget,
                             const QModelIndex &index, const Callback &cb)
{
    const QString url = PageKit::resolveCoverUrl(raw, side);
    const QString key = coverKey(url, side);
    if (const auto *pm = m_cache.object(key)) {
        const QPixmap hit = *pm;
        if (cb)
            cb(hit);
        return hit;
    }
    if (!cb && m_cacheOnly) {
        auto pending = m_pending.find(key);
        if (pending != m_pending.end())
            pending->sampled = true;
        return {};
    }
    const auto *failure = m_failed.object(key);
    if (url.isEmpty() || (failure && !failure->hasExpired())) {
        if (cb)
            cb({});
        return {};
    }
    if (!cb && visibleTarget(widget, index).isEmpty())
        return {};

    auto [it, first] = m_pending.tryEmplace(key);
    if (cb) {
        it->callbacks.append(cb);
    } else {
        const Target target(widget, index);
        if (!it->targets.contains(target))
            it->targets.append(target);
    }
    if (!first)
        return {};

    // 2x 物理像素覆盖 Retina；即使异常超大目标，32 位位图也可单张入缓存。
    const int cap = 2 * qBound(32, side, 1024);
    const QUrl source(url);
    if (QDir::isAbsolutePath(url) || source.isLocalFile()) {
        decode(key, cap, source.isLocalFile() ? source.toLocalFile() : url, {});
        return {};
    }
    auto &sizes = m_downloads[url];
    sizes.append({key, cap});
    if (sizes.size() > 1)
        return {};
    QNetworkRequest req(source);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(15000);
    QNetworkReply *reply = m_nam->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, url] {
        reply->deleteLater();
        const auto sizes = m_downloads.take(url);
        const auto data = reply->error() == QNetworkReply::NoError ? reply->readAll() : QByteArray();
        for (const auto &[key, cap] : sizes) {
            if (!data.isEmpty())
                decode(key, cap, {}, data);
            else
                deliver(key, {});
        }
    });
    return {};
}

void CoverLoader::decode(const QString &key, int cap, const QString &file, QByteArray data)
{
    auto *watcher = new QFutureWatcher<QImage>(this);
    connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, key] {
        watcher->deleteLater();
        deliver(key, QPixmap::fromImage(watcher->future().takeResult()));
    });
    // 工作线程只接触自有文件/字节，不保留视图、网络回复或加载器指针。
    watcher->setFuture(QtConcurrent::run(m_workers, [cap, file, data = std::move(data)]() mutable {
        QBuffer buffer(&data);
        QImageReader reader;
        if (file.isEmpty()) {
            buffer.open(QIODevice::ReadOnly);
            reader.setDevice(&buffer);
        } else {
            reader.setFileName(file);
        }
        const auto fit = [cap](QSize size) {
            return size.scaled(cap, cap, Qt::KeepAspectRatio).expandedTo({1, 1});
        };
        const QSize size = reader.size();
        if (size.isValid() && qMax(size.width(), size.height()) > cap)
            reader.setScaledSize(fit(size));
        QImage image = reader.read();
        if (qMax(image.width(), image.height()) > cap)
            image = image.scaled(fit(image.size()), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        return std::move(image).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }));
}

void CoverLoader::deliver(const QString &key, const QPixmap &pm)
{
    const Pending pending = m_pending.take(key);
    if (pm.isNull()) {
        // 固定冷却，无重试定时器；到期后的下一次真实需求才会重试。
        m_failed.insert(key, new QDeadlineTimer(30000));
    } else {
        m_failed.remove(key);
        m_cache.insert(key, new QPixmap(pm), pm.toImage().sizeInBytes());
        if (pending.sampled)
            emit sampledCoverReady();
        for (const auto &[widget, index] : pending.targets) {
            const QRect area = visibleTarget(widget, index);
            if (area.isEmpty())
                continue;
            auto *target = const_cast<QWidget *>(widget.data());
            if (auto *view = qobject_cast<QAbstractItemView *>(target))
                target = view->viewport();
            target->update(area);
        }
    }
    for (const auto &cb : pending.callbacks)
        cb(pm);
}

// ------------------------------------------------------------- FlowLayout

FlowLayout::FlowLayout(QWidget *parent, int hSpacing, int vSpacing)
    : QLayout(parent)
    , m_hSpace(hSpacing)
    , m_vSpace(vSpacing)
{
}

FlowLayout::~FlowLayout()
{
    qDeleteAll(m_items);
    m_items.clear();
}

void FlowLayout::addItem(QLayoutItem *item) { m_items.append(item); }

Qt::Orientations FlowLayout::expandingDirections() const { return {}; }

bool FlowLayout::hasHeightForWidth() const { return true; }

int FlowLayout::heightForWidth(int w) const
{
    return doLayout(QRect(0, 0, w, 0), true);
}

int FlowLayout::count() const { return m_items.size(); }

QLayoutItem *FlowLayout::itemAt(int i) const { return m_items.value(i); }

QLayoutItem *FlowLayout::takeAt(int i)
{
    return i >= 0 && i < m_items.size() ? m_items.takeAt(i) : nullptr;
}

QSize FlowLayout::sizeHint() const { return minimumSize(); }

QSize FlowLayout::minimumSize() const
{
    QSize size;
    for (QLayoutItem *item : m_items)
        size = size.expandedTo(item->minimumSize());
    const QMargins m = contentsMargins();
    size += QSize(m.left() + m.right(), m.top() + m.bottom());
    return size;
}

void FlowLayout::setGeometry(const QRect &rect)
{
    QLayout::setGeometry(rect);
    doLayout(rect, false);
}

int FlowLayout::doLayout(const QRect &rect, bool testOnly) const
{
    const QMargins m = contentsMargins();
    const QRect effective = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
    int x = effective.x();
    int y = effective.y();
    int lineHeight = 0;

    for (QLayoutItem *item : m_items) {
        const int spaceX = m_hSpace;
        const int spaceY = m_vSpace;
        int nextX = x + item->sizeHint().width() + spaceX;
        if (nextX - spaceX > effective.right() + 1 && lineHeight > 0) {
            x = effective.x();
            y = y + lineHeight + spaceY;
            nextX = x + item->sizeHint().width() + spaceX;
            lineHeight = 0;
        }
        if (!testOnly)
            item->setGeometry(QRect(QPoint(x, y), item->sizeHint()));
        x = nextX;
        lineHeight = qMax(lineHeight, item->sizeHint().height());
    }
    return y + lineHeight - rect.y() + m.bottom();
}

// ------------------------------------------------------------- AdaptiveCardGrid

AdaptiveCardGrid::AdaptiveCardGrid(QWidget *parent, Resizer resizer, int spacing)
    : QLayout(parent)
    , m_resizer(std::move(resizer))
    , m_space(spacing)
{
}

AdaptiveCardGrid::~AdaptiveCardGrid()
{
    qDeleteAll(m_items);
    m_items.clear();
}

void AdaptiveCardGrid::addItem(QLayoutItem *item) { m_items.append(item); }

Qt::Orientations AdaptiveCardGrid::expandingDirections() const { return {}; }

bool AdaptiveCardGrid::hasHeightForWidth() const { return true; }

int AdaptiveCardGrid::heightForWidth(int w) const
{
    return doLayout(QRect(0, 0, w, 0), true);
}

int AdaptiveCardGrid::count() const { return m_items.size(); }

QLayoutItem *AdaptiveCardGrid::itemAt(int i) const { return m_items.value(i); }

QLayoutItem *AdaptiveCardGrid::takeAt(int i)
{
    return i >= 0 && i < m_items.size() ? m_items.takeAt(i) : nullptr;
}

QSize AdaptiveCardGrid::sizeHint() const { return minimumSize(); }

QSize AdaptiveCardGrid::minimumSize() const
{
    QSize size;
    for (QLayoutItem *item : m_items)
        size = size.expandedTo(item->minimumSize());
    return size;
}

int AdaptiveCardGrid::doLayout(const QRect &rect, bool testOnly) const
{
    const QMargins m = contentsMargins();
    const int avail = rect.width() - m.left() - m.right();
    // cols = max(2, floor((w+spacing)/(150+spacing)))
    const int cols = qMax(2, int((avail + m_space) / (PageKit::kCardW + m_space)));
    const int cardW = (avail + m_space) / cols - m_space;
    const int cellH = PageKit::kCardPadTop + cardW + PageKit::kCardTextH
        + PageKit::kCardPadBottom;
    const int n = m_items.size();
    const int rows = n > 0 ? (n + cols - 1) / cols : 0;

    if (!testOnly) {
        int row = 0, col = 0;
        for (QLayoutItem *item : m_items) {
            if (QWidget *w = item->widget(); w && m_resizer)
                m_resizer(w, cardW);
            item->setGeometry(QRect(QPoint(m.left() + col * (cardW + m_space),
                                           m.top() + row * (cellH + m_space)),
                                    QSize(cardW, cellH)));
            if (++col == cols) {
                col = 0;
                ++row;
            }
        }
    }
    return rows > 0 ? rows * cellH + (rows - 1) * m_space + m.top() + m.bottom() : 0;
}

void AdaptiveCardGrid::setGeometry(const QRect &rect)
{
    QLayout::setGeometry(rect);
    doLayout(rect, false);
}

// ------------------------------------------------------------- CoverCard

namespace PageKit {

// 标题最多两行，超长内容在末行省略。
QStringList elideTwoLine(const QString &text, const QFontMetrics &fm, int width, bool *cut)
{
    if (cut)
        *cut = false;
    if (fm.horizontalAdvance(text) <= width)
        return { text };
    int lo = 0, hi = text.size(), fit = 0;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (fm.horizontalAdvance(text.left(mid)) <= width) {
            fit = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    int sp = text.lastIndexOf(QLatin1Char(' '), fit);
    if (sp <= 0)
        sp = fit;
    const QString rest = text.mid(sp).trimmed();
    const QString shown = fm.elidedText(rest, Qt::ElideRight, width);
    if (cut)
        *cut = shown != rest;
    return { text.left(sp).trimmed(), shown };
}

} // namespace PageKit

CoverCard::CoverCard(QWidget *parent)
    : QAbstractButton(parent)
{
    setCursor(Qt::PointingHandCursor);
    setFixedSize(PageKit::kCardW + PageKit::kCardPadRight,
                 PageKit::kCardPadTop + PageKit::kCardW + PageKit::kCardTextH
                     + PageKit::kCardPadBottom);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setMouseTracking(true);
    connect(QWTheme::instance(), &QWTheme::changed, this, qOverload<>(&QWidget::update));
}

QRect CoverCard::coverRect() const
{
    // 封面与两行文字共用左缘。抬升只作用封面，播放圆钮和命中区域随之移动。
    const int dy = int(-3.0 * m_lift);
    return QRect(0, PageKit::kCardPadTop + dy, m_w, m_w);
}

void CoverCard::setCardSize(int w, int /*h*/)
{
    m_w = qMax(120, w);
    setFixedSize(m_w + PageKit::kCardPadRight, fullHeight());
    update();
}

void CoverCard::setData(const QString &coverUrl, const QString &title, const QString &subtitle,
                        const QString &fallbackIcon, bool playable)
{
    m_title = title;
    m_subtitle = subtitle;
    m_coverUrl = coverUrl;
    m_fallbackIcon = fallbackIcon;
    m_playable = playable;
    setAccessibleName(title);
    update();
}

void CoverCard::enterEvent(QEnterEvent *e)
{
    QAbstractButton::enterEvent(e);
    auto *anim = new QPropertyAnimation(this, "lift", this);
    anim->setDuration(220);
    anim->setEndValue(1.0);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void CoverCard::leaveEvent(QEvent *e)
{
    QAbstractButton::leaveEvent(e);
    auto *anim = new QPropertyAnimation(this, "lift", this);
    anim->setDuration(220);
    anim->setEndValue(0.0);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void CoverCard::mouseMoveEvent(QMouseEvent *e)
{
    // 播放圆钮：封面右下 margin 10 的 38 圆
    const QRect rc = coverRect();
    const QPointF center(rc.right() - 10.0 - 19, rc.bottom() - 10.0 - 19);
    const bool over = m_playable && QLineF(e->position(), center).length() <= 24.0;
    if (over != m_playHover) {
        m_playHover = over;
        update();
    }
    QAbstractButton::mouseMoveEvent(e);
}

void CoverCard::mouseReleaseEvent(QMouseEvent *e)
{
    // 点击播放按钮仅发出 playClicked，避免同时打开卡片详情。
    if (m_playable && e->button() == Qt::LeftButton) {
        const QRect rc = coverRect();
        const QPointF center(rc.right() - 10.0 - 19, rc.bottom() - 10.0 - 19);
        if (QLineF(e->position(), center).length() <= 26.0) {
            emit playClicked();
            return;
        }
    }
    QAbstractButton::mouseReleaseEvent(e);
}

void CoverCard::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QWTheme *t = QWTheme::instance();
    const QRect rc = coverRect();
    const int titleY = PageKit::kCardPadTop + m_w + 8;

    const QPixmap cover = CoverLoader::instance()->forPaint(m_coverUrl, 256, this);
    if (cover.isNull()) {
        // 无封面占位（BrowseMediaCard：中性底 + 音符字形 opacity .5）
        QPainterPath path;
        if (m_portrait) path.addEllipse(rc);
        else path.addRoundedRect(rc, 10, 10);
        p.fillPath(path, t->color(QWTheme::Role::ChipBg));
        const bool category = !m_fallbackIcon.isEmpty();
        p.setFont(iconFont(font(), category ? 40 : 36));
        QColor gc = t->color(QWTheme::Role::Ink2);
        if (!category)
            gc.setAlphaF(0.5);
        p.setPen(gc);
        p.drawText(rc, Qt::AlignCenter,
                   QWIcon::glyph(category ? m_fallbackIcon : QStringLiteral("music")));
    } else if (m_portrait) {
        PageKit::paintRoundedCover(&p, rc, cover, rc.width() / 2.);
    } else {
        // 阴影随卡片抬升加深，在标题区域前衰减到透明。
        constexpr int layers = 8;
        constexpr int weightSum = layers * (layers + 1) / 2;
        QColor shadow = t->color(QWTheme::Role::CardShadow);
        const qreal alpha = shadow.alphaF() * (0.5 + 0.3 * m_lift) / weightSum;
        const int extent = titleY - (rc.bottom() + 1);
        for (int i = 1; i <= layers; ++i) {
            shadow.setAlphaF(alpha * (layers + 1 - i));
            const qreal inset = 2 + (i - 1) * 0.5;
            const QRectF strip(rc.left() + inset, rc.bottom() + 1 - 20,
                               rc.width() - 2 * inset, 20 + extent * i / qreal(layers));
            QWTheme::drawRoundedFrame(&p, strip, 10, shadow, Qt::transparent, 0);
        }
        PageKit::paintRoundedCover(&p, rc, cover, 10);
    }

    // 悬停播放圆钮：38 圆 Accent 底白 glyph，浮现=alpha，缩放 0.8→1（OutBack 近似）
    if (m_playable && m_lift > 0.01) {
        const QPointF center(rc.right() - 10.0 - 19, rc.bottom() - 10.0 - 19);
        const qreal r = 19.0 * (0.8 + 0.2 * m_lift);
        p.setOpacity(m_lift);
        p.setPen(Qt::NoPen);
        p.setBrush(t->color(QWTheme::Role::Accent));
        p.drawEllipse(center, r, r);
        p.setFont(iconFont(font(), qMax(10, int(20 * (0.8 + 0.2 * m_lift)))));
        p.setPen(Qt::white);
        p.drawText(QRectF(center.x() - r, center.y() - r, r * 2, r * 2), Qt::AlignCenter,
                   QWIcon::glyph(QStringLiteral("play")));
        p.setOpacity(1.0);
    }

    // 标题两行折行（13px DemiBold）+ 一行副题（11px）。字体钉文本主族：
    // AppFont 链 lucide 居首（globalFont=1 默认）时数字字形被吞/度量失真
    // （首页卡片实报）。
    QFont f = this->font();
    f.setFamily(AppFont::textFamily());
    f.setPixelSize(13);
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(t->color(QWTheme::Role::Ink));
    const int textW = m_w;
    m_tips.clear();
    bool cut;
    const QStringList lines = PageKit::elideTwoLine(m_title, QFontMetrics(f), textW, &cut);
    const auto align = Qt::AlignVCenter | (m_portrait ? Qt::AlignHCenter : Qt::AlignLeft);
    int y = titleY;
    for (const QString &line : lines) {
        QRect bounds;
        p.drawText(QRect(0, y, textW, 17), align, line, cut ? &bounds : nullptr);
        if (cut)
            m_tips.add(bounds, m_title);
        y += 16;
    }
    f.setWeight(QFont::Normal);
    f.setPixelSize(11);
    p.setFont(f);
    p.setPen(t->color(QWTheme::Role::Ink2));
    QString sub = m_subtitle;
    bool numeric = false;
    const qint64 n = sub.toLongLong(&numeric);
    if (numeric)
        sub = PageKit::fmtCount(n);
    m_tips.draw(p, QRect(0, y + 2, textW, 16), sub, align);
}

// ------------------------------------------------------------- SectionTitle

SectionTitle::SectionTitle(const QString &title, bool withMore, QWidget *parent)
    : QWidget(parent)
    , m_title(title)
    , m_more(withMore)
{
    setFixedHeight(30);
    setMouseTracking(true);
}

QRect SectionTitle::moreRect() const
{
    if (!m_more)
        return {};
    // 「更多」胶囊钮
    QFont f = font();
    f.setPixelSize(11);
    const int w = QFontMetrics(f).horizontalAdvance(tr("更多")) + 28;
    return QRect(width() - w, (height() - 28) / 2, w, 28);
}

void SectionTitle::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QWTheme *t = QWTheme::instance();
    QFont f = this->font();
    // 区标题 17px DemiBold
    f.setPixelSize(17);
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(t->color(QWTheme::Role::Ink));
    m_tips.clear();
    m_tips.draw(p, rect().adjusted(0, 0, m_more ? -moreRect().width() - 12 : 0, 0), m_title);

    if (m_more) {
        const QRect rc = moreRect();
        QWTheme::drawRoundedFrame(&p, QRectF(rc), 14,
                                  t->color(m_moreHover ? QWTheme::Role::Hover
                                                       : QWTheme::Role::Raised),
                                  t->color(QWTheme::Role::Line), 1.0);
        f.setPixelSize(11);
        f.setWeight(QFont::Normal);
        p.setFont(f);
        p.setPen(t->color(QWTheme::Role::Ink2));
        p.drawText(rc, Qt::AlignCenter, tr("更多"));
    }
}

void SectionTitle::mouseMoveEvent(QMouseEvent *e)
{
    const bool hover = m_more && moreRect().contains(e->position().toPoint());
    if (hover != m_moreHover) {
        m_moreHover = hover;
        setCursor(hover ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::mouseMoveEvent(e);
}

void SectionTitle::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && m_more && moreRect().contains(e->position().toPoint()))
        emit moreClicked();
    QWidget::mouseReleaseEvent(e);
}

void SectionTitle::leaveEvent(QEvent *e)
{
    if (m_moreHover) {
        m_moreHover = false;
        update();
    }
    QWidget::leaveEvent(e);
}
