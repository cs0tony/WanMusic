// SPDX-License-Identifier: Apache-2.0

#include "SourceHomePage.h"

#include "QWPage.h"
#include "BrowsePage.h"
#include "PageKit.h"
#include "MediaIdentity.h"
#include "playback/Playback.h"
#include "RadioSession.h"
#include "api/SourceCatalog.h"
#include "widgets/controls/QWElidedLabel.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include "widgets/controls/QWTheme.h"

#include <QDate>
#include <QGuiApplication>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScrollArea>
#include <QVBoxLayout>

namespace {

QPixmap roundedCover(const QPixmap &pm, int side, int radius)
{
    QPixmap out(side, side);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath path;
    path.addRoundedRect(0, 0, side, side, radius, radius);
    p.setClipPath(path);
    QPixmap src = pm;
    const qreal s = qMin<qreal>(src.width(), src.height());
    QRectF crop((src.width() - s) / 2, (src.height() - s) / 2, s, s);
    p.drawPixmap(QRect(0, 0, side, side), src, crop);
    return out;
}

} // namespace

SourceHomePage::SourceHomePage(QWidget *parent)
    : CachedPage(parent)
{
    // 滚动区上下贴边，页头与分区间距仍为 20。
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(20);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(scroll);

    auto *root = new QWidget(scroll);
    root->setObjectName(QStringLiteral("centralArea"));
    auto *layout = new QVBoxLayout(root);
    layout->setContentsMargins(QWPage::kContent);
    layout->setSpacing(20);

    // 仅在首页返回 imageUrl 时显示封面。
    auto *head = new QWidget(root);
    auto *hl = new QHBoxLayout(head);
    hl->setContentsMargins(QWPage::kHeaderInner);
    hl->setSpacing(14);
    m_headCover = new QLabel(head);
    m_headCover->setFixedSize(48, 48);
    m_headCover->hide();
    hl->addWidget(m_headCover);
    m_title = new QWElidedLabel(head);
    QWPage::setTitleStyle(m_title);
    hl->addWidget(m_title, 2);
    m_subtitle = new QWElidedLabel(head);
    m_subtitle->setObjectName(QStringLiteral("pageHint"));
    m_subtitle->hide();
    m_subtitle->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    hl->addWidget(m_subtitle, 1);
    layout->addWidget(head);

    // 每日推荐特性大卡（home 首曲目分区落这张卡，曲日行不再重复列出）
    m_dailyCard = new DailyFeatureCard(root);
    m_dailyCard->hide();
    layout->addWidget(m_dailyCard);

    m_sections = new BrowseSections(root);
    layout->addWidget(m_sections, 1);
    scroll->setWidget(root);
    rootLayout->addWidget(scroll, 1);

    connect(m_dailyCard, &DailyFeatureCard::playAllRequested, this, [this] {
        Browse::queueRows(m_dailyTracks, m_sourceId, true);
    });
    connect(m_dailyCard, &DailyFeatureCard::artistSearchRequested, this,
            &SourceHomePage::artistSearchRequested);
    connect(m_dailyCard, &DailyFeatureCard::songRequested, this, [this](int index) {
        const QString hash = m_dailyTracks.value(index).toMap().value("hash").toString();
        const int source = MediaIdentity::handle(m_sourceId);
        if (hash.isEmpty() || source < 0)
            return;
        auto *pb = Playback::create(nullptr, nullptr);
        if (pb->queue()->indexOfPath(hash, source) < 0)
            Browse::queueRows(m_dailyTracks, m_sourceId, false);
        const int start = pb->queue()->indexOfPath(hash, source);
        if (start >= 0)
            pb->playIndex(start);
    });
    connect(m_dailyCard, &QAbstractButton::clicked, this, [this] {
        if (!m_dailyPage.isEmpty())
            emit pageRequested(m_dailyPage);
        else
            Browse::queueRows(m_dailyTracks, m_sourceId, true);
    });
    auto *catalog = SourceCatalog::instance();
    connect(m_dailyCard, &DailyFeatureCard::loginRequested, this, [this, catalog] {
        if (m_sourceId == catalog->currentSourceId())
            PageKit::promptSignIn(m_sourceId);
    });
    connect(catalog, &SourceCatalog::signingInChanged, this, &SourceHomePage::updateLogin);
    connect(catalog, &SourceCatalog::changed, this, &SourceHomePage::updateLogin);
    connect(this, &CachedPage::refreshRequested, this, &SourceHomePage::refresh);
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        const auto *e = entry();
        if (state == Qt::ApplicationActive && e && e->revision && e->fresh.hasExpired())
            open();
    });
    connect(this, &CachedPage::contextChanged, this, [this] {
        unbind();
        m_sourceId.clear();
        m_homeData = {};
        rebuild();
        m_sections->hide();
        if (isVisible())
            open();
    });
    connect(m_sections, &BrowseSections::trackPlayRequested, this,
            [this](const QVariantMap &row) { Browse::playTrack(row, m_sourceId); });
    connect(m_sections, &BrowseSections::artistSearchRequested, this,
            &SourceHomePage::artistSearchRequested);
    connect(m_sections, &BrowseSections::cardOpenRequested, this,
            &SourceHomePage::cardOpenRequested);
    connect(m_sections, &BrowseSections::linkOpenRequested, this,
            &SourceHomePage::pageRequested);
    connect(m_sections, &BrowseSections::morePageRequested, this,
            &SourceHomePage::pageRequested);
    connect(m_sections, &BrowseSections::stationPlayRequested, this,
            [this](const QVariantMap &station) {
                RadioSession::instance()->play(m_sourceId, station);
            });
}

void SourceHomePage::updateLogin()
{
    auto *catalog = SourceCatalog::instance();
    const auto exports = catalog->sourceInfo(m_sourceId).value(QStringLiteral("exports")).toStringList();
    const bool available = catalog->isEnabled(m_sourceId) && !catalog->isSignedIn(m_sourceId)
        && (!catalog->signingIn() || catalog->signingInId() == m_sourceId)
        && exports.contains(QStringLiteral("signIn"));
    m_dailyCard->setLoginState(available, catalog->signingIn());
}

void SourceHomePage::open()
{
    load(PageCache::Open);
}

void SourceHomePage::refresh()
{
    load(PageCache::Refresh);
}

void SourceHomePage::load(PageCache::Mode mode)
{
    m_sourceId = SourceCatalog::instance()->currentSourceId();
    if (m_sourceId.isEmpty())
        return;
    const auto *current = entry();
    if (!current || !current->revision)
        m_sections->hide();
    bind(m_sourceId, "home", mode, [this](const PageCache::Entry &e) {
        m_sections->setVisible(e.revision != 0);
        m_homeData = Browse::normalize(e.value);
        if (!e.revision)
            m_homeData.subtitle = e.error + tr("  ·  F5 重试");
        rebuild();
    });
}

void SourceHomePage::rebuild()
{
    const Browse::BrowseData &data = m_homeData;

    // 标题缺失时显示音源名。
    QString title = !data.title.isEmpty() ? data.title : QString();
    if (title.isEmpty())
        title = SourceCatalog::instance()->sourceName(m_sourceId);
    m_title->setText(title);
    if (!data.subtitle.isEmpty()) {
        m_subtitle->setText(data.subtitle);
        m_subtitle->show();
    } else {
        m_subtitle->hide();
    }
    const QString headUrl = data.imageUrl;
    m_headCover->clear();
    if (!headUrl.isEmpty()) {
        m_headCover->show();
        const QPointer<SourceHomePage> self(this);
        CoverLoader::instance()->fetch(headUrl, 96, [self, headUrl](const QPixmap &got) {
            if (self && self->m_homeData.imageUrl == headUrl && !got.isNull())
                self->m_headCover->setPixmap(roundedCover(got, 48, 10));
        });
    } else {
        m_headCover->hide();
    }

    // 首页首个含曲目的分区用作每日推荐。
    m_dailyPage.clear();
    m_dailyTracks.clear();
    const Browse::Section *lead = nullptr;
    for (const Browse::Section &s : data.sections) {
        if (!s.tracks.isEmpty()) {
            lead = &s;
            break;
        }
    }
    if (lead) {
        m_dailyTracks = lead->tracks;
        m_dailyPage = lead->morePage;
        m_dailyCard->setSectionTitle(lead->title);
        m_dailyCard->setSongs(m_dailyTracks);
        m_dailyCard->setDateText(
            QDate::currentDate().toString(QStringLiteral("今天 · M月d日")));
        m_dailyCard->setDayText(QDate::currentDate().toString(QStringLiteral("d")));
        updateLogin();
        m_dailyCard->show();
    } else {
        m_dailyCard->setSongs({});
        m_dailyCard->hide();
    }

    // 分区流（home 模式：首曲目分区已被特性卡领走，不再重复列行）
    m_sections->setContentsMargins(0, lead ? 16 : 0, 0, 0);
    m_sections->render(data, m_sourceId, QStringLiteral("home"));
}
