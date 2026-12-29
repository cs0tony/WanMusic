// SPDX-License-Identifier: Apache-2.0

#include "QWIcon.h"

#include <QApplication>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QPainter>
#include <QPixmap>
#include <QGuiApplication>
#include <algorithm>
#include <iterator>
#include <utility>

namespace {
// 码点对应 lucide-static@1.96.0，与 resources/icons/lucide-mapping.json 同步更新。
struct IconEntry { const char *name; ushort cp; };
constexpr IconEntry kIcons[] = {
    {"radio", 0xe142}, {"eye-off", 0xe0bb}, {"pencil", 0xe1f9}, {"plus", 0xe13d},
    {"play", 0xe13c}, {"download", 0xe0b2}, {"circle-play", 0xe080},
    {"cloud", 0xe088}, {"cloud-download", 0xe089}, {"disc", 0xe0af}, {"trash-2", 0xe18e},
    {"x", 0xe1b2}, {"pause", 0xe12e}, {"package", 0xe129}, {"square", 0xe167},
    {"volume-x", 0xe1ac}, {"volume-2", 0xe1ab}, {"music", 0xe122},
    {"copy", 0xe09e}, {"ellipsis", 0xe0b6}, {"message-circle", 0xe116}, {"user", 0xe19f}, {"code", 0xe093},
    {"minimize", 0xe11a}, {"minimize-2", 0xe11b}, {"maximize-2", 0xe113},
    {"cloud-upload", 0xe091}, {"podcast", 0xe1fa}, {"menu", 0xe115},
    {"languages", 0xe0fe}, {"trash", 0xe18d}, {"chevron-right", 0xe06f},
    {"chevron-left", 0xe06e}, {"list-plus", 0xe23f}, {"chevron-down", 0xe06d},
    {"list-music", 0xe2e0}, {"check", 0xe06c}, {"link", 0xe102},
    {"circle-check", 0xe226}, {"life-buoy", 0xe101}, {"layout-dashboard", 0xe1c1},
    {"calendar", 0xe063}, {"tag", 0xe17f}, {"info", 0xe0f9}, {"home", 0xe0f5},
    {"star", 0xe176}, {"hexagon", 0xe0f3}, {"speaker", 0xe166}, {"heart", 0xe0f2},
    {"headphones", 0xe0f1}, {"chart-bar", 0xe2a2}, {"sliders-horizontal", 0xe29a},
    {"award", 0xe04f}, {"globe", 0xe0e8}, {"skip-forward", 0xe160},
    {"skip-back", 0xe15f}, {"shuffle", 0xe15e}, {"arrow-right", 0xe049},
    {"share", 0xe155}, {"folder", 0xe0d7}, {"folder-plus", 0xe0d9},
    {"server", 0xe153}, {"settings", 0xe154},
    {"folder-minus", 0xe0d8}, {"archive", 0xe041},
    {"search", 0xe151}, {"filter", 0xe0dc}, {"file", 0xe0c0}, {"rss", 0xe14a},
    {"align-left", 0xe185}, {"rotate-cw", 0xe149}, {"file-plus", 0xe0c9},
    {"rotate-ccw", 0xe148}, {"repeat-1", 0xe1fd}, {"palette", 0xe1dd},
    {"repeat", 0xe146}, {"circle-alert", 0xe077},
    {"eye", 0xe0ba}, {"pin", 0xe259}, {"pin-off", 0xe2b6}, {"refresh-cw", 0xe145},
    {"app-window", 0xe426},
    {"airplay", 0xe039},
    {"keyboard", 0xe284}, {"bug", 0xe20c},
};
constexpr const char *kFamilyFallback = "lucide";
QString g_family;
} // namespace

void QWIcon::ensureLoaded()
{
    static const bool done = [] {
        const int id = QFontDatabase::addApplicationFont(
            QStringLiteral(":/WanMusic/resources/fonts/lucide.ttf"));
        if (id < 0) {
            qWarning("QWIcon: lucide.ttf 注册失败");
            return false;
        }
        // 字体内嵌 family 名不写死，运行时取（官方字体 nameID1 = "lucide"）
        const QStringList families = QFontDatabase::applicationFontFamilies(id);
        g_family = families.isEmpty() ? QLatin1String(kFamilyFallback)
                                      : families.first();
#ifdef WANMUSIC_ENABLE_UI_TESTS
        // 记录本次字体注册结果及可用字体族，便于排查字体匹配。
        if (qEnvironmentVariableIsSet("WANMUSIC_BG21_PROBE"))
            qInfo().noquote() << QStringLiteral(
                "[bg21font] lucide registered id=%1 family=%2 all=%3")
                .arg(id).arg(g_family,
                             families.join(QLatin1Char('/')));
#endif
        return true;
    }();
    Q_UNUSED(done)
}

QString QWIcon::fontFamily()
{
    ensureLoaded();
    return g_family;
}

QString QWIcon::glyph(const QString &name)
{
    ensureLoaded();
    for (const IconEntry &e : kIcons) {
        if (name == QLatin1String(e.name))
            return QString(QChar(e.cp));
    }
    qWarning().noquote() << "QWIcon: 未知图标名" << name;
    return QString();
}

QPainterPath QWIcon::solidPlaybackGlyph(const QString &name)
{
    struct Entry { const char *name; QPainterPath path; };
    static Entry cache[] = {{"play", {}}, {"pause", {}}, {"skip-back", {}}, {"skip-forward", {}}};
    auto *entry = std::find_if(std::begin(cache), std::end(cache), [&](const Entry &item) {
        return name == QLatin1String(item.name);
    });
    if (entry == std::end(cache))
        return {};
    if (!entry->path.isEmpty())
        return entry->path;

    // 按 drawText(AlignCenter) 的字框居中，保留 Lucide 自带的左右留白与光学偏移。
    constexpr int em = 1000;
    QFont font(fontFamily());
    font.setPixelSize(em);
    const QFontMetricsF metrics(font);
    const auto text = glyph(name);
    QPainterPath outline;
    outline.addText(-metrics.horizontalAdvance(text) / 2, (metrics.ascent() - metrics.descent()) / 2,
                    font, text);

    // 内圈绕向与外圈相反。只留下未被其他轮廓包含的子路径，保留原始贝塞尔曲线，
    // 既填实暂停的两条竖杠，也不会跨过上一首/下一首的竖线与箭头之间的空隙。
    QList<QPainterPath> parts;
    for (int i = 0; i < outline.elementCount(); ++i) {
        const auto e = outline.elementAt(i);
        if (e.isMoveTo()) {
            parts.append(QPainterPath(e));
        } else if (e.isLineTo()) {
            parts.last().lineTo(e);
        } else if (e.isCurveTo()) {
            parts.last().cubicTo(e, outline.elementAt(i + 1), outline.elementAt(i + 2));
            i += 2;
        }
    }
    QPainterPath solid;
    for (const auto &part : std::as_const(parts)) {
        if (!part.isEmpty() && std::none_of(parts.cbegin(), parts.cend(), [&](const auto &other) {
                return &part != &other && other.contains(part.elementAt(0));
            }))
            solid.addPath(part);
    }
    entry->path = QTransform::fromScale(1.0 / em, 1.0 / em).map(solid);
    return entry->path;
}

QIcon QWIcon::glyphIcon(const QString &name, const QColor &color, int size,
                        bool rotate180)
{
    const QString glyph = QWIcon::glyph(name);
    if (glyph.isEmpty() || size <= 0)
        return {};
    const qreal dpr = qApp->devicePixelRatio();
    const int side = qRound(size * dpr);
    QPixmap pm(side, side);
    // Paint in logical pixels. Setting DPR after painting shrinks glyphs on Retina.
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    {
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        QFont f;
        f.setFamily(QWIcon::fontFamily());
        f.setPixelSize(size);
        p.setFont(f);
        if (rotate180) {
            p.translate(size / 2.0, size / 2.0);
            p.rotate(180);
            p.translate(-size / 2.0, -size / 2.0);
        }
        p.setPen(color);
        p.drawText(QRect(0, 0, size, size), Qt::AlignCenter, glyph);
    }
    return QIcon(pm);
}

QIcon QWIcon::filledPlayIcon(const QColor &color, int size)
{
    if (size <= 0)
        return {};
    const qreal dpr = qApp->devicePixelRatio();
    const int side = qRound(size * dpr);
    QPixmap pm(side, side);
    pm.fill(Qt::transparent);
    pm.setDevicePixelRatio(dpr);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 16., size / 16.);
    p.setPen(QPen(color, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(color);
    p.drawPolygon(QPolygonF{{3.5, 2.5}, {13, 8}, {3.5, 13.5}});
    p.end();
    return QIcon(pm);
}

QIcon QWIcon::iconPixmap(const QString &name, const QColor &color, int pixelSize)
{
    return glyphIcon(name, color, pixelSize);
}

QWIconWidget::QWIconWidget(const QString &lucideName, QWidget *parent)
    : QWidget(parent)
    , m_name(lucideName)
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    // 缺省 Fixed：布局槽位吃 sizeHint（可被调用方 setFixedSize/SizePolicy 覆盖）
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    // 主题切换 → 重取 token 重绘（自绘面与 QSS 无关，必须显式连）
    connect(QWTheme::instance(), &QWTheme::changed, this, qOverload<>(&QWidget::update));
}

void QWIconWidget::setIconName(const QString &lucideName)
{
    if (m_name == lucideName)
        return;
    m_name = lucideName;
    update();
}

void QWIconWidget::setIconSize(int px)
{
    if (m_px == px)
        return;
    m_px = qMax(8, px);
    updateGeometry();
    update();
}

void QWIconWidget::setRole(QWTheme::Role role)
{
    if (m_role == role)
        return;
    m_role = role;
    update();
}

void QWIconWidget::setBadge(QWTheme::Role bgRole, qreal radius)
{
    m_badge = true;
    m_badgeRole = bgRole;
    m_badgeRadius = radius;
    update();
}

void QWIconWidget::clearBadge()
{
    if (!m_badge)
        return;
    m_badge = false;
    update();
}

QSize QWIconWidget::sizeHint() const
{
    // 根据字形尺寸为图标预留内边距。
    const int pad = m_badge ? m_px * 7 / 8 + 8 : m_px / 4;
    return QSize(m_px + pad * 2, m_px + pad * 2);
}

void QWIconWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (m_badge)   // iconBox 底垫：drawRoundedFrame 填充法 AA 圆角面（无边框）
        QWTheme::drawRoundedFrame(&p, QRectF(rect()), m_badgeRadius,
                                  QWTheme::instance()->color(m_badgeRole),
                                  Qt::transparent, 0);
    if (m_name.isEmpty())
        return;
    const QString glyph = QWIcon::glyph(m_name);
    if (glyph.isEmpty() || QWIcon::fontFamily().isEmpty())
        return;
    QFont f;
    f.setFamily(QWIcon::fontFamily());
    f.setPixelSize(m_px);
    p.setFont(f);
    p.setPen(QWTheme::instance()->color(m_role));
    p.drawText(rect(), Qt::AlignCenter, glyph);
}
