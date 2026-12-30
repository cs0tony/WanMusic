// SPDX-License-Identifier: Apache-2.0
#include "RadioCard.h"

#include "PageKit.h"
#include "RadioSession.h"
#include "cpp/playback/Playback.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWElidedLabel.h"
#include "widgets/controls/QWWidgets.h"

#include <QLabel>
#include <QPainterPath>
#include <QPointer>

namespace {
using Role = QWTheme::Role;
Playback *player() { return Playback::create(nullptr, nullptr); }
}

RadioCard::RadioCard(const QString &source, const QVariantList &stations, QWTabBar *tabs, QWidget *parent)
    : QWidget(parent), m_source(source), m_stations(stations), m_tabs(tabs)
{
    setFixedHeight(320);
    auto label = [this](const QString &name) {
        auto *l = new QLabel(this);
        l->setObjectName(name);
        l->setTextFormat(Qt::PlainText);
        return l;
    };
    m_station = new QWElidedLabel(this);
    m_station->setObjectName("radioStation");
    m_title = label("radioTitle");
    m_info = label("radioInfo");
    m_info->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    connect(m_info, &QLabel::linkActivated, this, [this](const QString &link) {
        const auto artist = m_artists.value(link.toInt()).toMap();
        const auto exports = SourceCatalog::instance()->sourceInfo(m_source).value("exports").toStringList();
        emit artistRequested(exports.contains("artist") ? artist.value("id").toString() : QString(),
                             artist.value("name").toString());
    });

    m_start = QWButton::primary({}, this);
    m_start->setObjectName("radioStart");
    m_start->setIconSize({20, 20});
    m_toggle = QWButton::primary({}, this);
    m_toggle->setObjectName("radioToggle");
    m_toggle->setIconSize({22, 22});
    m_like = new QWButton(QWButton::Variant::Icon, {}, this);
    m_like->setObjectName("radioLike");
    m_like->setCheckable(true);
    m_next = new QWButton(QWButton::Variant::Icon, {}, this);
    m_next->setObjectName("radioNext");
    m_next->setAccessibleName(tr("下一首"));
    m_next->setToolTip(m_next->accessibleName());
    m_next->setIcon(QWIcon::glyphIcon("skip-forward", palette().brightText().color(), 20));
    for (auto *b : {m_like, m_next}) {
        b->setFixedSize(40, 40);
        b->setIconSize({20, 20});
    }
    auto *radio = RadioSession::instance();
    connect(m_start, &QWButton::clicked, this, [this, radio] {
        radio->play(m_source, m_stations.value(qMax(0, m_tabs->currentIndex())).toMap());
    });
    connect(m_toggle, &QWButton::clicked, player(), &Playback::togglePlay);
    connect(m_next, &QWButton::clicked, radio, &RadioSession::next);
    connect(m_like, &QWButton::clicked, this, &RadioCard::toggleLike);
    connect(tabs, &QWTabBar::currentChanged, this, [this, radio](int index) {
        // 待机时只预选，正在听或调台时立即切换。
        if (!radio->station().isEmpty() || !radio->starting().isEmpty())
            radio->play(m_source, m_stations.value(index).toMap());
        else {
            radio->clearError();
            refresh();
        }
    });
    connect(radio, &RadioSession::changed, this, &RadioCard::refresh);
    connect(player(), &Playback::inplayChanged, this, &RadioCard::refresh);
    connect(player(), &Playback::isLoadedChanged, this, &RadioCard::refresh);
    connect(QWTheme::instance(), &QWTheme::changed, this, &RadioCard::refresh);
    auto *catalog = SourceCatalog::instance();
    connect(catalog, &SourceCatalog::changed, this, &RadioCard::refresh);
    connect(catalog, &SourceCatalog::signingInChanged, this, &RadioCard::refresh);
    connect(catalog, &SourceCatalog::signInStateChanged, this, [this](const QString &id) {
        if (m_source == id)
            refreshLike({});
    });
    connect(catalog, &SourceCatalog::trackLikedChanged, this,
            [this](const QString &sid, const QString &id, bool liked) {
        if (m_source == sid && id == m_likeId) {
            ++m_likeRequest;
            setLiked(liked);
            m_like->show();
            layoutCard();
        }
    });
    refresh();
}

void RadioCard::refresh()
{
    auto *radio = RadioSession::instance();
    auto *catalog = SourceCatalog::instance();
    const auto stationSource = catalog->sourceInfo(m_source);
    const auto exports = stationSource.value("exports").toStringList();
    const auto row = radio->track();
    const bool active = !row.isEmpty();
    // stationNext 成功到 daemon 确认曲目之间仍在调台，避免重复起播。
    const bool tuning = !radio->starting().isEmpty() || (!active && !radio->station().isEmpty());
    const bool login = RadioSession::needsLogin(m_source);
    const bool canPlay = catalog->isEnabled(m_source)
        && (stationSource.value("exportsPending").toBool() || exports.contains("stationNext"));
    auto station = radio->starting().isEmpty() ? radio->station() : radio->starting();
    if (station.isEmpty())
        station = m_stations.value(qMax(0, m_tabs->currentIndex())).toMap();
    else {
        const QSignalBlocker blocker(m_tabs);
        for (int i = 0; i < m_tabs->count(); ++i)
            if (m_stations.at(i).toMap().value("id") == station.value("id"))
                m_tabs->setCurrentIndex(i);
    }
    m_station->setText(station.value("name").toString());
    m_heading = active ? row.value("title").toString() : tr("听听新歌");
    m_artists.clear();
    if (!canPlay)
        m_detail = tr("当前音源不支持电台播放");
    else if (tuning && active)
        m_detail = tr("正在调台…");
    else if (active && player()->isLoading())
        m_detail = tr("正在缓冲…");
    else if (!radio->error().isEmpty())
        m_detail = radio->error();
    else if (active) {
        m_detail = row.value("artist").toString();
        if (exports.contains("artist") || exports.contains("search"))
            m_artists = row.value("artists").toList();
    } else
        m_detail = station.value("description").toString();

    const auto ink = QWTheme::instance()->color(Role::DailyPlayInk);
    m_start->setVisible(!active && canPlay);
    m_start->setEnabled(!tuning && !(login && catalog->signingIn()));
    m_start->setText(login ? (catalog->signingIn() ? tr("登录中…") : tr("登录"))
                            : tuning ? tr("正在调台…") : tr("开始收听"));
    m_start->setIcon(login ? QWIcon::glyphIcon("user", ink, 20) : QWIcon::filledPlayIcon(ink, 20));
    m_toggle->setVisible(active);
    m_toggle->setAccessibleName(player()->inplay() ? tr("暂停") : tr("播放"));
    m_toggle->setToolTip(m_toggle->accessibleName());
    m_toggle->setIcon(player()->inplay() ? QWIcon::glyphIcon("pause", ink, 22)
                                        : QWIcon::filledPlayIcon(ink, 22));
    m_next->setVisible(active);
    m_next->setEnabled(!tuning && !radio->awaiting());
    refreshLike(!login && exports.contains("like") && exports.contains("isLiked")
                    ? row.value("id").toString() : QString());
    loadCover(0, row.value("cover").toString());
    loadCover(1, radio->track(1).value("cover").toString());
    layoutCard();
    update();
}

void RadioCard::setLiked(bool liked)
{
    m_like->setChecked(liked);
    m_like->setEnabled(true);
    m_like->setAccessibleName(liked ? tr("取消平台喜欢") : tr("加入平台喜欢"));
    m_like->setToolTip(m_like->accessibleName());
    m_like->setIcon(QWIcon::glyphIcon("heart", liked ? QWTheme::instance()->color(Role::Accent)
                                                     : palette().brightText().color(), 20));
}

void RadioCard::refreshLike(const QString &id)
{
    if (m_likeId == id) {
        if (!id.isEmpty() && m_like->isEnabled() && !m_like->isHidden())
            setLiked(m_like->isChecked());
        return;
    }
    m_likeId = id;
    const auto request = ++m_likeRequest;
    m_like->hide();
    if (id.isEmpty())
        return;
    SourceCatalog::instance()->isLiked(m_source, id,
        [self = QPointer<RadioCard>(this), request, id](const SourceCatalog::Reply &reply) {
            if (!self || self->m_likeRequest != request || !reply.ok)
                return;
            self->setLiked(reply.value.toMap().value(id).toBool());
            self->m_like->show();
            self->layoutCard();
        });
}

void RadioCard::toggleLike()
{
    const bool want = m_like->isChecked();
    setLiked(want);
    m_like->setEnabled(false);
    SourceCatalog::instance()->like(m_source, m_likeId, want,
        [self = QPointer<RadioCard>(this), request = ++m_likeRequest, want](const SourceCatalog::Reply &r) {
            if (!self || self->m_likeRequest != request)
                return;
            self->setLiked(r.ok ? want : !want);
            if (!r.ok && r.code == QLatin1String("signIn"))
                PageKit::promptSignIn(self->m_source);
            else if (!r.ok)
                QWTip::show(r.message.isEmpty() ? self->tr("操作失败") : r.message, 2);
        });
}

void RadioCard::resizeEvent(QResizeEvent *) { layoutCard(); }

void RadioCard::layoutCard()
{
    const int pad = qBound(16, width() / 20, 40);
    const int side = qMin(232, width() / 3);
    m_art = QRect(pad, (height() - side) / 2, side, side);
    const int x = 2 * pad + side + side / 7;
    const int w = qMax(1, width() - pad - x);
    auto lines = [&](QLabel *l, const QString &text) {
        bool cut;
        l->setText(PageKit::elideTwoLine(text.simplified(), l->fontMetrics(), w, &cut).join('\n'));
        l->setToolTip(cut ? text : QString());
        return l->sizeHint().height();
    };
    const int headingH = lines(m_title, m_heading);
    int detailH = m_info->fontMetrics().height();
    if (m_artists.isEmpty()) {
        m_info->setTextFormat(Qt::PlainText);
        detailH = lines(m_info, m_detail);
    } else {
        m_info->setTextFormat(Qt::RichText);
        QStringList links, names;
        bool cut = false;
        const auto exports = SourceCatalog::instance()->sourceInfo(m_source).value("exports").toStringList();
        const auto metrics = m_info->fontMetrics();
        int remaining = w;
        for (int i = 0; i < m_artists.size(); ++i) {
            const auto artist = m_artists.at(i).toMap();
            const auto name = artist.value("name").toString();
            names << name;
            if (cut)
                continue;
            const auto visible = metrics.elidedText(name, Qt::ElideRight, qMax(0, remaining));
            cut = visible != name;
            if (visible.isEmpty())
                continue;
            if (exports.contains("search") || !artist.value("id").toString().isEmpty())
                links << QStringLiteral("<a href='%1' style='color:%2;text-decoration:none'>%3</a>")
                    .arg(i).arg(palette().brightText().color().name(), visible.toHtmlEscaped());
            else
                links << visible.toHtmlEscaped();
            remaining -= metrics.horizontalAdvance(name + QStringLiteral(" · "));
        }
        m_info->setText(links.join(QStringLiteral(" · ")));
        m_info->setToolTip(cut ? names.join(QStringLiteral(" · ")) : QString());
    }
    const bool active = !m_toggle->isHidden();
    const int actionsH = active ? 56 : 38;
    int y = (height() - 18 - headingH - detailH - actionsH - 42) / 2;
    m_station->setGeometry(x + 20, y, qMax(1, w - 20), 18);
    m_title->setGeometry(x, y += 26, w, headingH);
    m_info->setGeometry(x, y += headingH + 8, w, detailH);
    y += detailH + 26;
    m_start->setGeometry(x, y, m_start->sizeHint().width(), 38);
    const int left = m_like->isHidden() ? x : x + 46;
    m_like->move(x - 8, y + 8);
    m_toggle->setGeometry(left, y, 56, 56);
    m_next->move(left + 70, y + 8);
}

void RadioCard::loadCover(int slot, const QString &url)
{
    if (m_urls[slot] == url)
        return;
    m_urls[slot] = url;
    m_covers[slot] = {};
    if (slot == 0)
        m_tint = {};
    fetchCover(slot);
}

bool RadioCard::event(QEvent *e)
{
    if (e->type() == QEvent::DevicePixelRatioChange) {
        fetchCover(0);
        fetchCover(1);
    }
    return QWidget::event(e);
}

void RadioCard::fetchCover(int slot)
{
    const QString url = m_urls[slot];
    if (url.isEmpty())
        return;
    // 按布局允许的最大边长缩图，卡片收窄时无需再请求。
    const CoverSize size{slot ? CoverSize::Card : CoverSize::Detail, slot ? 200 : 232};
    CoverLoader::instance()->fetch(url, size, this,
        [self = QPointer(this), slot, url, dpr = devicePixelRatioF()](const QPixmap &pm) {
            if (!self || self->m_urls[slot] != url || pm.isNull() || self->devicePixelRatioF() != dpr)
                return;
            self->m_covers[slot] = pm;
            if (slot == 0)
                self->m_tint = pm.toImage().scaled(2, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            self->update();
        });
}

void RadioCard::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    auto *theme = QWTheme::instance();
    QPainterPath clip;
    clip.addRoundedRect(rect(), 24, 24);
    QLinearGradient grad(rect().topLeft(), rect().bottomRight());
    grad.setColorAt(0, m_tint.isNull() ? theme->color(Role::RadioStart)
                                       : m_tint.pixelColor(0, 0).darker(170));
    grad.setColorAt(1, m_tint.isNull() ? theme->color(Role::RadioEnd)
                                       : m_tint.pixelColor(1, 0).darker(245));
    p.fillPath(clip, grad);

    QColor white = palette().brightText().color();
    p.setPen(white);
    QFont f(QWIcon::fontFamily());
    f.setPixelSize(14);
    p.setFont(f);
    p.drawText(m_station->geometry().translated(-20, 0), Qt::AlignVCenter, QWIcon::glyph("radio"));

    const bool active = !m_toggle->isHidden();
    auto cover = [&](int slot, QRectF box) {
        p.save();
        if (slot) {
            p.setOpacity(0.55);
            p.translate(box.center());
            p.rotate(6);
            p.translate(-box.center());
        }
        const auto pm = m_covers[slot];
        if (pm.isNull()) {
            auto bg = white;
            bg.setAlphaF(0.12);
            QWTheme::drawRoundedFrame(&p, box, 16, bg, Qt::transparent, 0);
            f.setPixelSize(qMin(64, int(box.width() / 3)));
            p.setFont(f);
            p.drawText(box, Qt::AlignCenter, QWIcon::glyph(active ? "music" : "radio"));
        } else {
            QPainterPath path;
            path.addRoundedRect(box, 16, 16);
            p.setClipPath(path);
            const int side = qMin(pm.width(), pm.height());
            p.drawPixmap(box, pm, QRectF((pm.width() - side) / 2, (pm.height() - side) / 2, side, side));
        }
        p.restore();
    };
    if (active && !RadioSession::instance()->track(1).isEmpty())
        cover(1, m_art.adjusted(16, 16, -16, -16).translated(m_art.width() / 7, 0));
    const int inset = active && !player()->inplay() ? m_art.width() * 3 / 100 : 0;
    cover(0, m_art.adjusted(inset, inset, -inset, -inset));
}
