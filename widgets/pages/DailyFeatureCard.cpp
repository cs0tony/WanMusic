// SPDX-License-Identifier: Apache-2.0

#include "PageKit.h"

#include "AppFont.h"
#include "MediaIdentity.h"
#include "playback/Playback.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"

#include <QEasingCurve>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
constexpr int kStackWidth = 300;
constexpr int kSleeve = 156;
constexpr int kRecord = 146;
constexpr int kPickWidth = 236;
constexpr int kPad = 32;
constexpr int kGap = 28;

QFont dailyFont(int size, QFont::Weight weight = QFont::Normal)
{
    QFont font(AppFont::textFamily());
    font.setWeight(weight);
    font.setPixelSize(size);
    return font;
}

// 环形柔影，外缘衰减到透明。避免对动态卡片及其所有子控件逐帧抓图模糊。
void dailyShadow(QPainter &p, const QRectF &box, qreal radius, qreal spread,
                 qreal offset, QColor shade)
{
    // 从负扩展开始，峰值落在轮廓上，偏移量内不会出现一整条等深色带。
    constexpr int half = 6;
    const qreal alpha = shade.alphaF() / (half * (half + 1));
    for (int i = 0; i < half * 2; ++i) {
        const qreal reach = spread * ((i + .5) / half - 1);
        shade.setAlphaF(alpha * qMin(i + 1, half * 2 - i));
        const auto ring = box.adjusted(-reach, -reach, reach, reach).translated(0, offset);
        QWTheme::drawRoundedFrame(&p, ring, radius + reach, shade, Qt::transparent, 0);
    }
}

// 独立在内容父项的 padding 中绘制，不占版面、不裁卡、不扩大按钮命中区。
class DailyShade final : public QWidget
{
public:
    explicit DailyShade(DailyFeatureCard *card) : QWidget(card)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
        card->installEventFilter(this);
        connect(card, &QObject::destroyed, this, &QObject::deleteLater);
        connect(card, &DailyFeatureCard::openChanged, this, [this, card] {
            m_lift = qBound(0., card->open(), 1.);
            update();
        });
        connect(QWTheme::instance(), &QWTheme::changed, this, qOverload<>(&QWidget::update));
    }

    bool eventFilter(QObject *obj, QEvent *event) override
    {
        auto *card = static_cast<QWidget *>(obj);
        switch (event->type()) {
        case QEvent::Hide:
            hide();
            break;
        case QEvent::Show:
            if (!card->parentWidget())
                break;
            setParent(card->parentWidget());
            stackUnder(card);
            show();
            [[fallthrough]];
        case QEvent::Move:
        case QEvent::Resize:
            setGeometry(card->geometry().adjusted(-22, -12, 22, 34));
            break;
        default:
            break;
        }
        return false;
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const QRectF body = rect().adjusted(22, 12, -22, -34);
        p.setClipRegion(QRegion(rect()) - QRegion(body.toRect().adjusted(8, 8, -8, -8)));
        auto shade = QWTheme::instance()->color(QWTheme::Role::CardShadow);
        shade.setAlphaF(shade.alphaF() * (0.76 + m_lift * 0.24));
        dailyShadow(p, body, 24, 18 + m_lift * 4, 7 + m_lift * 4, shade);
    }
private:
    qreal m_lift = 0;
};

QStringList dailyArtists(const QVariantMap &row)
{
    QStringList names;
    const auto artists = row.value("artists").toList();
    for (const auto &artist : artists) {
        const auto name = artist.toMap().value("name").toString().trimmed();
        if (!name.isEmpty())
            names.append(name);
    }
    const auto line = row.value("artist").toString().trimmed();
    if (names.isEmpty() && !line.isEmpty())
        names.append(line);
    return names;
}
} // namespace

// 摘要和前三首共用逐名链接。分隔符、计数、省略号以及行末空白均不是链接。
class DailyArtistLine final : public QWidget
{
public:
    DailyArtistLine(DailyFeatureCard *card, QWidget *parent, bool summary = false)
        : QWidget(parent), m_card(card), m_font(dailyFont(summary ? 13 : 12)),
          m_alpha(summary ? 204 : 153)
    {
        setMouseTracking(true);
        setCursor(Qt::ArrowCursor);
        setAttribute(Qt::WA_NoMousePropagation, !summary);
    }

    void setArtists(const QStringList &artists, const QString &separator, const QString &tail = {})
    {
        m_names = artists;
        m_separator = separator;
        m_text = artists.join(separator) + tail;
        setAccessibleName(m_text);
        m_pressed = -1;
        hover(-1);
        update();
    }

private:
    bool event(QEvent *e) override
    {
        return m_tips.handle(this, e) || QWidget::event(e);
    }
    QWElidedTips m_tips;
    // 字形落墨框和绘制使用同一基线；保留被截断歌手的完整搜索名。
    int layoutLine(const QPointF *point, QPainter *p)
    {
        const QFontMetricsF fm(m_font);
        const QString shown = fm.elidedText(m_text, Qt::ElideRight, width());
        const QPointF origin(0, (height() - fm.height()) / 2 + fm.ascent());
        if (p) {
            p->setFont(m_font);
            p->setPen(QColor(255, 255, 255, m_alpha));
            p->drawText(origin, shown);
            m_tips.clear();
            if (shown != m_text)
                m_tips.add(fm.boundingRect(shown).translated(origin).toAlignedRect(), m_text);
        }
        int start = 0;
        for (int i = 0; i < m_names.size() && start < shown.size(); ++i) {
            const QString &name = m_names[i];
            const QPointF pos = origin + QPointF(fm.horizontalAdvance(shown.left(start)), 0);
            QString part = shown.mid(start, name.size());
            if (part.endsWith(QChar(0x2026)))
                part.chop(1);
            if (point && fm.tightBoundingRect(part).translated(pos).contains(*point))
                return i;
            if (p && i == m_hover) {
                p->setPen(Qt::white);
                p->drawText(pos, part);
                p->drawLine(pos + QPointF(0, 1), pos + QPointF(fm.horizontalAdvance(part), 1));
            }
            start += name.size() + m_separator.size();
        }
        return -1;
    }
    void hover(int index)
    {
        if (m_hover == index)
            return;
        m_hover = index;
        setCursor(index >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        layoutLine(nullptr, &p);
    }
    void mouseMoveEvent(QMouseEvent *e) override { hover(at(e)); }
    void leaveEvent(QEvent *) override { hover(-1); }
    void mousePressEvent(QMouseEvent *e) override
    {
        m_pressed = e->button() == Qt::LeftButton ? at(e) : -1;
        if (m_pressed < 0)
            e->ignore();
    }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        const int i = std::exchange(m_pressed, -1);
        if (i < 0)
            e->ignore();
        else if (e->button() == Qt::LeftButton && i == at(e))
            emit m_card->artistSearchRequested(m_names.at(i));
    }
    int at(const QMouseEvent *e)
    {
        const QPointF pos = e->position();
        return layoutLine(&pos, nullptr);
    }
    DailyFeatureCard *m_card;
    QFont m_font;
    int m_alpha;
    QStringList m_names;
    QString m_text, m_separator;
    int m_hover = -1, m_pressed = -1;
};

class DailyPick final : public QAbstractButton
{
public:
    DailyPick(int row, DailyFeatureCard *card)
        : QAbstractButton(card), m_number(QString::number(row + 1)),
          m_artists(new DailyArtistLine(card, this))
    {
        setObjectName(QStringLiteral("dailyPick%1").arg(row));
        setFixedSize(kPickWidth, 48);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        m_artists->setObjectName("pickArtists");
        m_artists->setGeometry(42, 25, width() - 54, 17);
        connect(this, &QAbstractButton::clicked, card, [card, row] { emit card->songRequested(row); });
    }
    bool event(QEvent *e) override
    {
        return m_tips.handle(this, e) || QAbstractButton::event(e);
    }
    QWElidedTips m_tips;
    void setSong(const QVariantMap &row)
    {
        setText(row.value("title").toString());
        m_artists->setArtists(dailyArtists(row), ", ");
    }

private:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        if (underMouse() || hasFocus())
            QWTheme::drawRoundedFrame(&p, rect(), 12, QColor(255, 255, 255, isDown() ? 42 : 26),
                                      Qt::transparent, 0);
        p.setFont(dailyFont(12, QFont::DemiBold));
        p.setPen(QColor(255, 255, 255, 160));
        p.drawText(QRect(12, 0, 18, height()), Qt::AlignCenter, m_number);
        p.setPen(Qt::white);
        p.setFont(dailyFont(13, QFont::DemiBold));
        m_tips.clear();
        m_tips.draw(p, QRect(42, 6, width() - 54, 18), text());
    }
    void enterEvent(QEnterEvent *e) override { QAbstractButton::enterEvent(e); update(); }
    void leaveEvent(QEvent *e) override { QAbstractButton::leaveEvent(e); update(); }

    QString m_number;
    DailyArtistLine *m_artists;
};

DailyFeatureCard::DailyFeatureCard(QWidget *parent)
    : QAbstractButton(parent), m_artists(new DailyArtistLine(this, this, true)),
      m_play(QWButton::primary(tr("播放"), this)), m_login(QWButton::primary(tr("登录"), this)),
      m_clock(new QTimer(this))
{
    setFixedHeight(212);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    new DailyShade(this);
    m_artists->setObjectName("dailyArtists");
    for (int i = 0; i < 3; ++i) {
        auto *pick = new DailyPick(i, this);
        pick->hide();
        m_picks.append(pick);
    }
    auto *actions = new QHBoxLayout(this);
    actions->setContentsMargins(kPad, 0, kPad, 36);
    actions->setSpacing(10);
    m_play->setObjectName("dailyPlay");
    m_play->setMinimumWidth(112);
    setMouseTracking(true);
    m_play->setToolTip(tr("播放全部推荐歌曲"));
    m_login->setObjectName("dailyLogin");
    m_login->hide();
    // 两个图标共用 14px 画布，右侧多留 4px，连同 Qt 默认间隙约 8px。
    constexpr int iconSize = 14;
    const QSize slot(iconSize + 4, iconSize);
    const qreal dpr = devicePixelRatioF();
    for (auto *button : {m_play, m_login}) {
        const auto glyph = button == m_play
            ? QWIcon::filledPlayIcon(QWTheme::instance()->color(QWTheme::Role::DailyPlayInk), iconSize)
            : QWIcon::glyphIcon(QStringLiteral("user"), Qt::white, iconSize);
        QPixmap icon(slot * dpr);
        icon.setDevicePixelRatio(dpr);
        icon.fill(Qt::transparent);
        QPainter painter(&icon);
        glyph.paint(&painter, QRect(0, 0, iconSize, iconSize));
        painter.end();
        button->setIcon(QIcon(icon));
        button->setIconSize(slot);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(38);
        actions->addWidget(button, 0, Qt::AlignBottom);
    }
    actions->addStretch();
    connect(m_play, &QWButton::clicked, this, &DailyFeatureCard::playAllRequested);
    connect(m_login, &QWButton::clicked, this, &DailyFeatureCard::loginRequested);
    connect(QWTheme::instance(), &QWTheme::changed, this, [this] {
        invalidateFrame();
        update();
    });

    m_clock->setObjectName("dailyMotion");
    m_clock->setInterval(17);
    m_clock->setTimerType(Qt::PreciseTimer);
    connect(m_clock, &QTimer::timeout, this, &DailyFeatureCard::advance);
    auto *pb = Playback::create(nullptr, nullptr);
    connect(pb, &Playback::musicHashChanged, this, &DailyFeatureCard::syncPlayback);
    connect(pb, &Playback::musicSourceChanged, this, &DailyFeatureCard::syncPlayback);
    connect(pb, &Playback::inplayChanged, this, &DailyFeatureCard::syncPlayback);
}

DailyFeatureCard::~DailyFeatureCard()
{
    invalidateFrame();
}

void DailyFeatureCard::invalidateFrame()
{
    if (m_idleFrame.isValid())
        QPixmapCache::remove(m_idleFrame);
}

void DailyFeatureCard::setLocalMode(bool local)
{
    m_local = local;
    m_play->setToolTip(local ? tr("播放全部最近播放的歌曲") : tr("播放全部推荐歌曲"));
    if (local)
        m_login->hide();
    syncPlayback();
}

void DailyFeatureCard::setSongs(const QVariantList &songs)
{
    m_songs = songs;
    m_play->setEnabled(!songs.isEmpty());
    QStringList urls, names;
    for (int i = 0; i < songs.size(); ++i) {
        const auto row = songs.at(i).toMap();
        if (i < m_picks.size()) {
            m_picks.at(i)->setSong(row);
            urls.append(row.value("cover").toString());
        }
        const auto artist = dailyArtists(row).value(0);
        if (!artist.isEmpty() && !names.contains(artist))
            names.append(artist);
        if (names.size() == 3 && urls.size() == m_picks.size())
            break;
    }
    const auto total = tr("%1 首").arg(songs.size());
    m_artists->setArtists(names, QStringLiteral("、"), names.isEmpty() ? total : tr(" 等 · ") + total);
    setCovers(urls);
    layoutSongs();
    syncPlayback();
}

void DailyFeatureCard::layoutSongs()
{
    const int count = width() >= 1040 ? qMin<int>(m_songs.size(), m_picks.size()) : 0;
    const int right = width() - kPad - (width() >= 620 ? kStackWidth + kGap : 0);
    const int left = right - kPickWidth;
    m_artists->setGeometry(kPad, 98, qMax(0, (count ? left - kGap : right) - kPad), 20);
    for (int i = 0; i < m_picks.size(); ++i) {
        auto *pick = m_picks.at(i);
        pick->move(left, (height() - 50 * count + 2) / 2 + 50 * i);
        pick->setVisible(i < count);
    }
}

void DailyFeatureCard::resizeEvent(QResizeEvent *e)
{
    invalidateFrame();
    QAbstractButton::resizeEvent(e);
    layoutSongs();
}

void DailyFeatureCard::setSectionTitle(const QString &title)
{
    invalidateFrame();
    m_title = title;
    setAccessibleName(title);
    update();
}

void DailyFeatureCard::setArtistsLine(const QString &line)
{
    m_artists->setArtists({}, {}, line);
}

void DailyFeatureCard::setCovers(const QStringList &urls)
{
    // fetch 缓存命中时同步回调。空图也要占槽，唱片贴标始终对应第一首。
    invalidateFrame();
    if (m_coverUrls != urls.mid(0, 3)) {
        m_coverUrls = urls.mid(0, 3);
        m_covers = QList<QPixmap>(m_coverUrls.size());
        m_tint = {};
    }
    update();
    const QPointer<DailyFeatureCard> self(this);
    for (int i = 0; i < m_coverUrls.size(); ++i) {
        const QString url = m_coverUrls.at(i);
        if (url.isEmpty())
            continue;
        const CoverSize size{i ? CoverSize::Compact : CoverSize::Card, kSleeve - 18 * i};
        CoverLoader::instance()->fetch(url, size, this, [self, i, url, dpr = devicePixelRatioF()](const QPixmap &pm) {
            if (!self || pm.isNull() || self->m_coverUrls.value(i) != url || self->devicePixelRatioF() != dpr)
                return;
            self->invalidateFrame();
            self->m_covers[i] = pm;
            if (i == 0)
                self->m_tint = pm.toImage().scaled(8, 8, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            self->update();
        });
    }
}

void DailyFeatureCard::setDateText(const QString &date)
{
    invalidateFrame();
    m_date = date;
    update();
}

void DailyFeatureCard::setDayText(const QString &day)
{
    invalidateFrame();
    m_day = day;
    update();
}

void DailyFeatureCard::setLoginState(bool available, bool busy)
{
    m_login->setEnabled(!busy);
    m_login->setText(busy ? tr("登录中…") : tr("登录"));
    m_login->setVisible(!m_local && available);
}

void DailyFeatureCard::syncPlayback()
{
    auto *pb = Playback::create(nullptr, nullptr);
    const bool sameSource = m_local ? pb->musicSource() == MediaIdentity::Local
        : pb->musicSource() > 0 && MediaIdentity::providerId(pb->musicSource())
              == SourceCatalog::instance()->currentSourceId();
    const bool playing = pb->inplay() && sameSource && !pb->musicHash().isEmpty()
        && std::any_of(m_songs.cbegin(), m_songs.cend(), [pb](const QVariant &item) {
            return item.toMap().value("hash").toString() == pb->musicHash();
        });
    if (playing != m_playing) {
        m_playing = playing;
        animateTo(m_hovered);
    }
}

void DailyFeatureCard::enterEvent(QEnterEvent *e)
{
    QAbstractButton::enterEvent(e);
    animateTo(true);
}

void DailyFeatureCard::leaveEvent(QEvent *e)
{
    QAbstractButton::leaveEvent(e);
    animateTo(false);
}

void DailyFeatureCard::hideEvent(QHideEvent *e)
{
    invalidateFrame();
    m_clock->stop();
    m_hovered = false;
    m_out = m_playing ? 1 : 0;
    m_speed = 0;
    setOpen(0);
    QAbstractButton::hideEvent(e);
}

void DailyFeatureCard::setOpen(qreal value)
{
    if (m_open == value)
        return;
    invalidateFrame();
    m_open = value;
    emit openChanged();
    update();
}

void DailyFeatureCard::animateTo(bool open)
{
    invalidateFrame();
    m_hovered = open;
    m_elapsed = 0;
    m_from = m_open;
    m_outFrom = m_out;
    if (isVisible()) {
        m_step.start();
        m_clock->start();
    }
}

void DailyFeatureCard::advance()
{
    // 滚动裁出视口不会触发 hideEvent。停表，重新绘制进入视口时再恢复。
    if (!isVisible() || visibleRegion().isEmpty() || window()->isMinimized()) {
        m_clock->stop();
        m_hovered = false;
        m_speed = 0;
        m_out = m_playing ? 1 : 0;
        setOpen(0);
        return;
    }
    const int ms = qMin<qint64>(m_step.restart(), 100);
    m_elapsed = qMin(1100, m_elapsed + ms);
    auto spring = [this](qreal from, qreal to, int duration) {
        QEasingCurve curve(QEasingCurve::OutBack);
        curve.setOvershoot(0.95);
        return m_elapsed >= duration ? to : from + (to - from) * curve.valueForProgress(qreal(m_elapsed) / duration);
    };
    setOpen(spring(m_from, m_hovered ? 1 : 0, 600));
    m_out = spring(m_outFrom, m_playing ? 1 : m_hovered ? 0.6 : 0, 700);
    const qreal dt = ms / 1000.;
    const qreal target = width() < 620 ? 0 : m_playing ? 1 : m_hovered ? 0.12 : 0;
    m_speed += (target - m_speed) * (2.2 * dt);
    if (qAbs(target - m_speed) < 0.002)
        m_speed = target;
    m_angle = std::fmod(m_angle + m_speed * dt * 200, 360.);
    const int previous = int(m_ripple);
    m_ripple = std::fmod(m_ripple + m_speed * dt * 3, 18.);
    if (m_elapsed < (m_hovered ? 1100 : 700) || previous != int(m_ripple))
        update();
    else if (m_speed > 0) {
        // 封套和背景都已静止。圆标直径 52.56，边缘留出抗锯齿余量。
        const int x = qRound(width() - kPad - kStackWidth + 64 + kSleeve / 2 + 30 + 46 * m_out);
        update(x - 28, height() / 2 - 28, 56, 56);
    } else
        m_clock->stop();
}

void DailyFeatureCard::drawBackdrop(QPainter &p, const QPointF &center)
{
    auto *theme = QWTheme::instance();
    QColor deep = theme->color(QWTheme::Role::DailyStart);
    QColor rich = theme->color(QWTheme::Role::DailyEnd);
    QColor glow = rich.lighter(200);
    if (!m_tint.isNull()) {
        const auto tint = m_tint.scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).pixelColor(0, 0);
        if (tint.hsvSaturationF() > 0.15) {
            const auto h = tint.hue();
            const auto s = qBound(0.5, tint.hsvSaturationF() * 1.2, 0.78);
            deep = QColor::fromHsvF(h / 360., s, .24);
            rich = QColor::fromHsvF((h + 16) % 360 / 360., s * .9, .5);
            glow = QColor::fromHsvF((h + 32) % 360 / 360., s * .55, 1);
        }
    }
    // 底图不随唱片角度变化。先把平滑渐变和封面叠在一块小图上，
    // 避免高分屏每帧对整卡执行多次 alpha 混合和缩放。
    const auto key = QStringLiteral("daily-base/%1/%2/%3")
        .arg(m_covers.value(0).cacheKey()).arg(width()).arg(QWTheme::isDark());
    QPixmap background;
    if (!QPixmapCache::find(key, &background)) {
        background = QPixmap(qMax(1, width() / 2), height() / 2);
        QPainter base(&background);
        base.setRenderHint(QPainter::SmoothPixmapTransform);
        base.scale(qreal(background.width()) / width(), .5);
        QLinearGradient gradient(0, 0, width(), height());
        gradient.setColorAt(0.1, deep);
        gradient.setColorAt(0.85, rich);
        gradient.setColorAt(1, rich.darker(118));
        base.fillRect(rect(), gradient);
        if (!m_tint.isNull()) {
            base.setOpacity(0.28);
            base.drawImage(QRect(0, (height() - width()) / 2, width(), width()), m_tint);
            base.setOpacity(1);
            QLinearGradient shade(0, 0, width() * .6, 0);
            shade.setColorAt(0, deep);
            deep.setAlpha(0);
            shade.setColorAt(1, deep);
            base.fillRect(rect(), shade);
        }
        base.end();
        QPixmapCache::insert(key, background);
    }
    p.drawPixmap(rect(), background);
    QRadialGradient light(center, 260);
    glow.setAlphaF(.32);
    light.setColorAt(0, glow);
    glow.setAlpha(0);
    light.setColorAt(1, glow);
    p.fillRect(QRectF(center.x() - 260, 0, 520, height()), light);
    for (int radius = kRecord / 2 + 6 + int(m_ripple); radius < 380; radius += 18) {
        const qreal alpha = 0.05 * (1 - (radius - kRecord / 2) / (height() * 1.6));
        p.setPen(QColor(255, 255, 255, qRound(255 * alpha * qMin(1., (radius - 79) / 18.))));
        p.drawEllipse(center, radius, radius);
    }
    if (m_hovered && m_elapsed < 1100) {
        const qreal progress = QEasingCurve(QEasingCurve::InOutCubic).valueForProgress(m_elapsed / 1100.);
        const qreal x = (-.25 + 1.5 * progress) * width();
        QLinearGradient sheen(x - width() * .12, 0, x + width() * .12, height() * .36);
        sheen.setColorAt(0, Qt::transparent);
        sheen.setColorAt(.5, QColor(255, 255, 255, qRound(33 * (1 - progress * .5))));
        sheen.setColorAt(1, Qt::transparent);
        p.fillRect(rect(), sheen);
    }
    if (width() >= 900) {
        auto big = dailyFont(240, QFont::ExtraBold);
        big.setLetterSpacing(QFont::AbsoluteSpacing, -12);
        p.setFont(big);
        p.setPen(QColor(255, 255, 255, 14));
        p.drawText(QPointF(kPad + 300, height() * 1.1), m_day);
    }
}

void DailyFeatureCard::drawStack(QPainter &p, const QPointF &center)
{
    const qreal x = width() - kPad - kStackWidth + 64;
    const qreal y = height() / 2.;
    auto shadow = QWTheme::instance()->color(QWTheme::Role::CardShadow);
    shadow.setAlphaF(.5);
    // 封面裁切、阴影和亮边在未旋转的设备像素网格上合成一次。换 DPR、
    // 切主题或某槽异步回包只重绘对应的新材质，动画帧仅施加变换。
    auto drawSleeve = [&](int i) {
        const auto cover = m_covers.value(i);
        const auto dpr = devicePixelRatioF();
        const auto key = QStringLiteral("daily-sleeve/%1/%2/%3/%4")
            .arg(i).arg(cover.cacheKey()).arg(dpr).arg(QWTheme::isDark());
        const int side = kSleeve - 18 * i;
        constexpr int pad = 24;
        QPixmap layer;
        if (!QPixmapCache::find(key, &layer)) {
            const int px = qCeil((side + pad * 2) * dpr);
            layer = QPixmap(px, px);
            layer.setDevicePixelRatio(dpr);
            layer.fill(Qt::transparent);
            QPainter art(&layer);
            art.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
            const QRectF box(pad, pad, side, side);
            const int radius = i ? 10 : 12;
            dailyShadow(art, box, radius, i ? 10 : 14, i ? 6 : 10, shadow);
            PageKit::paintRoundedCover(&art, box, cover, radius);
            if (!i) {
                QPainterPath mask;
                mask.addRoundedRect(box, radius, radius);
                QLinearGradient shine(box.topLeft(), box.bottomRight());
                shine.setColorAt(0, QColor(255, 255, 255, 56));
                shine.setColorAt(.42, Qt::transparent);
                shine.setColorAt(.7, Qt::transparent);
                auto dim = shadow;
                dim.setAlphaF(.18);
                shine.setColorAt(1, dim);
                art.fillPath(mask, shine);
                QWTheme::drawRoundedFrame(&art, box, radius, Qt::transparent,
                                          QColor(255, 255, 255, 36), 1);
            }
            art.end();
            QPixmapCache::insert(key, layer);
        }
        p.save();
        p.translate(x - (30 + 10 * m_open) * i + side / 2,
                    y + (i ? 2 - 4 * m_open : -3 * m_open));
        p.rotate(i ? -(5 + 4 * m_open) * i : -2 * m_open);
        p.setOpacity(1 - .12 * i);
        p.drawPixmap(-side / 2 - pad, -side / 2 - pad, layer);
        p.restore();
    };
    for (int i = m_covers.size() - 1; i >= 1; --i)
        drawSleeve(i);

    // 唱片槽纹和反光随唱片滑出，只有用首封面填充的圆标跟着转。
    p.save();
    p.translate(center);
    constexpr qreal r = kRecord / 2.;
    const auto vinyl = QWTheme::instance()->color(QWTheme::Role::DailyPlayInk).darker(200);
    const auto dpr = devicePixelRatioF();
    const auto key = QStringLiteral("daily-record/%1/%2").arg(dpr).arg(QWTheme::isDark());
    constexpr int extent = kRecord / 2 + 16;
    QPixmap record;
    if (!QPixmapCache::find(key, &record)) {
        const int px = qCeil(2 * extent * dpr);
        record = QPixmap(px, px);
        record.setDevicePixelRatio(dpr);
        record.fill(Qt::transparent);
        QPainter disk(&record);
        disk.setRenderHint(QPainter::Antialiasing);
        disk.translate(extent, extent);
        dailyShadow(disk, QRectF(-r, -r, kRecord, kRecord), r, 10, 6, shadow);
        disk.setPen(Qt::NoPen);
        disk.setBrush(vinyl);
        disk.drawEllipse(QPointF(), r, r);
        disk.setBrush(Qt::NoBrush);
        for (int i = 0; i < 18; ++i) {
            const qreal groove = kRecord * .21 + 2.2 * i;
            disk.setPen(QPen(QColor(255, 255, 255, i % 3 == 0 ? 18 : 9), .7));
            disk.drawEllipse(QPointF(), groove, groove);
        }
        QConicalGradient gloss(QPointF(), 20);
        for (const auto at : {0., .5}) {
            gloss.setColorAt(at, Qt::transparent);
            gloss.setColorAt(at + .08, QColor(255, 255, 255, 33));
            gloss.setColorAt(at + .2, Qt::transparent);
        }
        gloss.setColorAt(1, Qt::transparent);
        disk.setPen(QColor(255, 255, 255, 26));
        disk.setBrush(gloss);
        disk.drawEllipse(QPointF(), r, r);
        disk.end();
        QPixmapCache::insert(key, record);
    }
    p.drawPixmap(-extent, -extent, record);
    const qreal label = kRecord * .18;
    p.rotate(m_angle);
    PageKit::paintRoundedCover(&p, {-label, -label, label * 2, label * 2}, m_covers.value(0), label);
    p.setPen(QPen(shadow, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(QPointF(), label, label);
    p.setPen(Qt::NoPen);
    p.setBrush(vinyl);
    p.drawEllipse(QPointF(), 2.5, 2.5);
    p.restore();

    drawSleeve(0);
}

void DailyFeatureCard::paintEvent(QPaintEvent *event)
{
    if (width() >= 620 && (m_playing || m_hovered) && !m_clock->isActive() && isVisible()
        && !window()->isMinimized() && !visibleRegion().isEmpty())
        animateTo(m_hovered);
    QPainter p(this);
    // 悬停、回弹和播放都保留原始的逐帧合成与局部更新路径。
    const bool idle = !m_clock->isActive() && !m_playing && !m_hovered && m_open == 0;
    if (!idle || !paintIdleFrame(p, event->rect()))
        drawCard(p, event->rect());
}

bool DailyFeatureCard::paintIdleFrame(QPainter &p, const QRect &dirty)
{
    // 只复用对齐物理像素的静止卡面。缩放采样或分数偏移仍走原始绘制。
    const qreal dpr = devicePixelRatioF();
    const auto transform = p.deviceTransform();
    const auto bounds = transform.mapRect(QRectF(rect()));
    if (transform.type() > QTransform::TxScale || transform.m11() != dpr
        || transform.m22() != dpr || bounds != QRectF(bounds.toRect()))
        return false;

    // 文字链接、按钮、三首歌曲各自绘制。播放按钮的投影由卡面负责。
    if (m_playBounds != m_play->geometry()) {
        invalidateFrame();
        m_playBounds = m_play->geometry();
    }
    QPixmap frame;
    if (!QPixmapCache::find(m_idleFrame, &frame)) {
        // 单卡只占 Qt 可回收缓存中的一张图，32 位最多 4 MiB。
        // 未命中时，局部更新不为建缓存而额外画整张。
        constexpr qint64 maxPixels = 1024 * 1024;
        const QSize pixels = bounds.size().toSize();
        if (dirty != rect() || qint64(pixels.width()) * pixels.height() > maxPixels)
            return false;
        frame = QPixmap(pixels);
        if (frame.isNull())
            return false;
        frame.setDevicePixelRatio(dpr);
        frame.fill(Qt::transparent);
        QPainter layer(&frame);
        layer.setLayoutDirection(p.layoutDirection());
        drawCard(layer, rect());
        layer.end();
        m_idleFrame = QPixmapCache::insert(frame);
    }
    p.drawPixmap(0, 0, frame);
    return true;
}

void DailyFeatureCard::drawCard(QPainter &p, const QRect &dirty)
{
    const bool stack = width() >= 620;
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    QPainterPath body;
    body.addRoundedRect(rect(), 24, 24);
    p.setClipPath(body);
    const QPointF center(width() - kPad - kStackWidth + 64 + kSleeve / 2 + 30 + 46 * m_out,
                         height() / 2.);
    // 小面积旋转帧完全落在不透明的唱片上，省去整卡的背景、字形和阴影。
    if (stack && QRectF(center.x() - 45, center.y() - 45, 90, 90).contains(dirty)) {
        drawStack(p, center);
        return;
    }
    drawBackdrop(p, center);
    QWTheme::drawRoundedFrame(&p, rect(), 24, Qt::transparent, QColor(255, 255, 255, 26), 1);
    const int textW = m_artists->width();
    p.setFont(dailyFont(12, QFont::DemiBold));
    p.setPen(QColor(255, 255, 255, 168));
    m_tips.clear();
    m_tips.draw(p, QRect(kPad, 34, textW, 17), m_date);
    auto title = dailyFont(32, QFont::ExtraBold);
    title.setLetterSpacing(QFont::AbsoluteSpacing, -.8);
    p.setFont(title);
    p.setPen(Qt::white);
    m_tips.draw(p, QRect(kPad, 54, textW, 41), m_title);
    auto shade = QWTheme::instance()->color(QWTheme::Role::CardShadow);
    shade.setAlphaF(.35);
    dailyShadow(p, m_play->geometry(), 19, 8, 4, shade);
    if (stack)
        drawStack(p, center);
}
