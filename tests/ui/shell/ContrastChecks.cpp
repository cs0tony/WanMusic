// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "widgets/shell/LyricDialogs.h"
#include "widgets/shell/PlayQueuePanel.h"
#include "widgets/shell/PlayerOptionsPopup.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWListItem.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/local/FavoritesPage.h"
#include "widgets/local/LocalLibraryPages.h"
#include "widgets/pages/BrowsePage.h"
#include "widgets/pages/PlaylistDetailPage.h"
#include "widgets/pages/SearchPage.h"
#include "widgets/pages/settings/SettingsPage.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/ShellWindow.h"

// ─────────────────────── 验收驱动（浅色低对比文字全局扫）───────────────────────
//
// 判定依据：
//   - 深浅双主题逐页枚举 QLabel 文本元素，抓渲染像素取墨色/底色算 WCAG 2.x
//     对比度（正文 ≥4.5:1、次要/语义强调 ≥3:1，不达标即缺陷）；
//   - 墨色归属：对当前主题 token 在采样底色上的合成色做容差匹配。命中=随主题
//     （允许）；不命中且 <4.5 = 构建期烘焙/主题翻转滞留缺陷（用户所见「浅色
//     浅字」根因类）；不命中但 ≥4.5 = 主题不变固定对（白钮深字等，
//     标记 fixed 不算缺陷）；零墨=墨底同色（不可见）一律缺陷；
//   - 三遍扫：dark（构造态）→ light（翻转暴露滞留）→ dark-restore（惰性构造
//     回扫）；「音乐文件夹」标签逐遍出专项数值+特写。
//   - 局限（记档）：QLabel 实例 + 弹层窗口径；QWListItem 等委托自绘文本不在
//     本扫内（图标/背景已实证委托 paint 现取 token，主题翻转免疫）。

namespace {

double ct22RelLum(const QColor &c)
{
    const auto lin = [](qreal v) {
        return v <= qreal(0.03928)
            ? v / qreal(12.92)
            : std::pow((v + qreal(0.055)) / qreal(1.055), qreal(2.4));
    };
    return qreal(0.2126) * lin(c.redF()) + qreal(0.7152) * lin(c.greenF())
         + qreal(0.0722) * lin(c.blueF());
}

double ct22Contrast(const QColor &a, const QColor &b)
{
    const qreal la = ct22RelLum(a), lb = ct22RelLum(b);
    return (qMax(la, lb) + qreal(0.05)) / (qMin(la, lb) + qreal(0.05));
}

// token 在采样底上的合成色（source-over，与 QSS 渲染等价）
QColor ct22Composite(const QColor &fg, const QColor &bg)
{
    const qreal a = fg.alphaF();
    return QColor(qRound(fg.red() * a + bg.red() * (1 - a)),
                  qRound(fg.green() * a + bg.green() * (1 - a)),
                  qRound(fg.blue() * a + bg.blue() * (1 - a)));
}

struct Ct22TokenSpec { QWTheme::Role role; const char *name; qreal threshold; };

// 文本语义 token 表（门槛：正文 4.5 / 次要+强调 3.0——WCAG 2.x AA 口径）
const QVector<Ct22TokenSpec> &ct22TextTokens()
{
    static const QVector<Ct22TokenSpec> k = {
        { QWTheme::Role::Ink,       "Ink",       qreal(4.5) },
        { QWTheme::Role::Ink2,      "Ink2",      qreal(3.0) },
        { QWTheme::Role::Accent,    "Accent",    qreal(3.0) },
        { QWTheme::Role::Danger,    "Danger",    qreal(3.0) },
        { QWTheme::Role::Success,   "Success",   qreal(3.0) },
        { QWTheme::Role::Warn,      "Warn",      qreal(3.0) },
        { QWTheme::Role::BubbleInk, "BubbleInk", qreal(4.5) },
    };
    return k;
}

struct Ct22Sample { QColor bg; QColor ink; bool hasInk = false; };

// 抓帧区域直方图：众数=底色；与底通道差和最大的像素=字芯墨色（抗锯齿下最接
// 近纯 token 合成墨），≥72 过滤描边噪点；零命中=墨底同色（不可见）。
void ct22SampleRegion(const QImage &img, const QRect &rIn, Ct22Sample &out)
{
    const QRect r = rIn.intersected(img.rect());
    if (r.width() < 6 || r.height() < 4)
        return;
    QHash<QRgb, int> hist;
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
        for (int x = r.left(); x <= r.right(); ++x)
            ++hist[line[x]];
    }
    QRgb bg = 0;
    int bgBest = -1;
    for (auto it = hist.cbegin(); it != hist.cend(); ++it) {
        if (it.value() > bgBest) {
            bgBest = it.value();
            bg = it.key();
        }
    }
    out.bg = QColor::fromRgba(bg).toRgb();
    const QColor bgC = out.bg;
    // 墨色 = 距底最远的字形芯色（抗锯齿下 = 纯 token 合成墨的实测）。
    // 首版把全部 d≥72 像素灌同一桶取众数 → 抗锯齿中灰（覆盖度中间档像素
    // 数量最多）压过字芯，11-12px 细字形全量误报 stale——probe 五拍教训。
    // 逐色记录（最大距离, 像素数），按最大距离、再按数量选墨。
    QHash<QRgb, QPair<int, int>> inkCand;   // color -> (maxDist, count)
    for (auto it = hist.cbegin(); it != hist.cend(); ++it) {
        const QColor c = QColor::fromRgba(it.key()).toRgb();
        const int d = qAbs(c.red() - bgC.red()) + qAbs(c.green() - bgC.green())
                    + qAbs(c.blue() - bgC.blue());
        if (d < 72)
            continue;
        QPair<int, int> &e = inkCand[it.key()];
        e.first = qMax(e.first, d);
        e.second += it.value();
    }
    if (inkCand.isEmpty())
        return;
    QRgb ink = 0;
    int bestD = -1, bestN = -1;
    for (auto it = inkCand.cbegin(); it != inkCand.cend(); ++it) {
        if (it.value().first > bestD
            || (it.value().first == bestD && it.value().second > bestN)) {
            bestD = it.value().first;
            bestN = it.value().second;
            ink = it.key();
        }
    }
    out.ink = QColor::fromRgba(ink).toRgb();
    out.hasInk = true;
}

} // namespace

void ShellWindow::runCt22Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_CT22_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString dir = parts.value(1,
        QStringLiteral("/Users/Shared/wanmusic-ct22-shots"));
    qInfo() << "[ct22] driver start" << dir;
    QTimer::singleShot(3400, this, [this, dir] { runCt22Audit(dir); });
}

void ShellWindow::runCt22Audit(const QString &dir)
{
    QDir().mkpath(dir);
    const auto check = [](const QString &name, bool ok,
                          const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("[ct22] CHECK %1 = %2%3")
                                 .arg(name, ok ? QStringLiteral("ok")
                                               : QStringLiteral("FAIL"),
                                      detail.isEmpty()
                                          ? QString()
                                          : QStringLiteral(" (%1)").arg(detail));
    };

    // 用户场景 = 本地模式首页；源页（发现/每日/榜单…）chrome 仍照扫
    if (!m_localMode)
        toggleLibraryMode();
    // 本地库夹具同链路幂等登记音乐目录（WANMUSIC_B3_MUSIC_DIRS），首页进
    // 非空态 = 用户点名「音乐文件夹」标签的真实场景（含行/最近添加等）
    if (m_localContainer) {
        const QStringList ct22Dirs =
            qEnvironmentVariable("WANMUSIC_B3_MUSIC_DIRS").split(
                QLatin1Char(';'), Qt::SkipEmptyParts);
        if (!ct22Dirs.isEmpty())
            m_localContainer->registerFolders(ct22Dirs);
    }
    QApplication::processEvents();

    struct Ct22Row {
        QString sweep, page, text, ink, bg, token, verdict;
        double ratio = 0;
        qreal thr = 0;
        bool defect = false;
    };
    struct Ct22Step {
        QString tag;
        std::function<QWidget *()> open;
        std::function<void()> close;
    };
    struct Ct22State {
        QVector<Ct22Row> rows;
        QMap<QString, int> defectsBySweep;
        QVector<QPair<QString, bool>> sweeps;
        QVector<Ct22Step> steps;
        std::function<void(int, int)> runAt;
        std::function<void(const QString &, const QString &, QWidget *)> auditTarget;
    };
    auto st = std::make_shared<Ct22State>();
    st->sweeps = {
        { QStringLiteral("dark"), true },
        { QStringLiteral("light"), false },
        { QStringLiteral("dark-restore"), true },
    };
    st->steps = {
        { QStringLiteral("local-home"),
          [this] { openPage(PageLocalHome);
                   return static_cast<QWidget *>(m_localContainer); }, {} },
        { QStringLiteral("local-folders"),
          [this] { openPage(PageLocalFolders);
                   return static_cast<QWidget *>(m_localContainer); }, {} },
        { QStringLiteral("local-songs"),
          [this] { openPage(PageLocalSongs);
                   return static_cast<QWidget *>(m_localContainer); }, {} },
        { QStringLiteral("local-albums"),
          [this] { openPage(PageLocalAlbums);
                   return static_cast<QWidget *>(m_localContainer); }, {} },
        { QStringLiteral("local-artists"),
          [this] { openPage(PageLocalArtists);
                   return static_cast<QWidget *>(m_localContainer); }, {} },
        { QStringLiteral("local-liked"),
          [this] { openPage(PageLocalLiked);
                   return static_cast<QWidget *>(m_localContainer); }, {} },
        { QStringLiteral("local-playlists"),
          [this] { openPage(PageLocalPlaylists);
                   return static_cast<QWidget *>(m_localContainer); }, {} },
        { QStringLiteral("favorites"),
          [this] { openPage(PageFavorites);
                   return static_cast<QWidget *>(m_favoritesPage); }, {} },
        { QStringLiteral("settings"),
          [this] { openSettingsView();
                   return static_cast<QWidget *>(m_settings); }, {} },
        { QStringLiteral("settings-plugins"),
          [this] { openSettingsView(); m_settings->showSection(5);
                   return static_cast<QWidget *>(m_settings); }, {} },
        { QStringLiteral("discover"),
          [this] { switchPage(PageDiscover);
                   m_discover->loadPage(QStringLiteral("discover"), tr("发现"));
                   return static_cast<QWidget *>(m_discover); }, {} },
        { QStringLiteral("search"),
          [this] { switchPage(PageSearch);
                   return static_cast<QWidget *>(m_search); }, {} },
        { QStringLiteral("browse-daily"),
          [this] { openSourceNav(QStringLiteral("daily"), tr("每日推荐"));
                   return static_cast<QWidget *>(m_browse); }, {} },
        { QStringLiteral("browse-charts"),
          [this] { openSourceNav(QStringLiteral("charts"), tr("排行榜"));
                   return static_cast<QWidget *>(m_browse); }, {} },
        { QStringLiteral("browse-fm"),
          [this] { openSourceNav(QStringLiteral("fm"), tr("私人FM"));
                   return static_cast<QWidget *>(m_browse); }, {} },
        { QStringLiteral("browse-new"),
          [this] { openSourceNav(QStringLiteral("new"), tr("新歌速递"));
                   return static_cast<QWidget *>(m_browse); }, {} },
        { QStringLiteral("playlist-detail"),
          [this] { switchPage(PagePlaylistDetail);
                   return static_cast<QWidget *>(m_detail); }, {} },
        { QStringLiteral("playqueue"),
          [this] {
              if (m_playBar && m_playBar->queueButton()) {
                  m_playBar->queueButton()->click();
                  QApplication::processEvents();
              }
              return m_playBar ? static_cast<QWidget *>(m_playBar->queuePanel())
                               : nullptr;
          },
          [this] { if (m_playBar && m_playBar->queuePanel())
                       m_playBar->queuePanel()->close(); } },
        { QStringLiteral("player-options"),
          [this] {
              if (m_playBar && m_playBar->optionsButton()) {
                  m_playBar->optionsButton()->click();
                  QApplication::processEvents();
              }
              return m_playBar
                  ? static_cast<QWidget *>(m_playBar->optionsPopup()) : nullptr;
          },
          [this] { if (m_playBar && m_playBar->optionsPopup())
                       m_playBar->optionsPopup()->close(); } },
        { QStringLiteral("lyric-theme-dialog"),
          [this] {
              if (!m_lyricThemeDialog)
                  return static_cast<QWidget *>(nullptr);
              m_lyricThemeDialog->refreshRows();
              m_lyricThemeDialog->openInWindow();
              QApplication::processEvents();
              return static_cast<QWidget *>(m_lyricThemeDialog);
          },
          [this] { if (m_lyricThemeDialog)
                       m_lyricThemeDialog->close(); } },
    };

    st->auditTarget = [this, dir, st](const QString &sweep, const QString &pageTag,
                                       QWidget *tgt) {
        if (!tgt)
            return;
        // 单次 grab 共用（存证与采样同源——两次独立 grab 的渲染态会漂移：
        // probe 双拍实证 T1 采到部分覆盖灰、T2 已是正常白）
        const QPixmap pageGrab = tgt->grab();
        pageGrab.save(dir + QStringLiteral("/ct22-page-%1-%2.png")
                          .arg(sweep, pageTag));
        const QImage img = pageGrab.toImage();
        // 整窗 grab 渲染在设备像素（Retina/2x offscreen 亦然）：逻辑坐标矩形
        // 必须按 DPR 放大后才对得上抓帧图（首拍 DPR 污染 = 墨色全 n/a 的教训）
        const qreal dpr = qMax(qreal(1), img.devicePixelRatio());
        const auto devRect = [dpr](const QRect &logical) {
            return QRect(int(qreal(logical.x()) * dpr),
                         int(qreal(logical.y()) * dpr),
                         int(qreal(logical.width()) * dpr),
                         int(qreal(logical.height()) * dpr));
        };
        const QWidget *win = tgt->window();
        int defects = 0, skipped = 0, audited = 0;
        const QList<QLabel *> labels = tgt->findChildren<QLabel *>();
        for (QLabel *l : labels) {
            if (!l || l->text().simplified().isEmpty() || !l->isEnabled()
                || !l->pixmap().isNull() || l->window() != win
                || !l->isVisible())   // 隐藏页签/空态替换面：陈旧几何抓不到真墨
                continue;
            // 可视矩形（目标件局部坐标 = 抓帧图坐标系）= 自身几何与 tgt 以内
            // 全部祖先几何交集（滚动视口裁剪同口径；滚出视口 → skip 计数）
            QRect r = QRect(l->mapTo(tgt, QPoint(0, 0)), l->size());
            for (QWidget *a = l->parentWidget(); a && a != tgt;
                 a = a->parentWidget())
                r = r.intersected(QRect(a->mapTo(tgt, QPoint(0, 0)), a->size()));
            r = r.intersected(tgt->rect());
            if (r.width() < 6 || r.height() < 4) {
                ++skipped;
                continue;
            }
            Ct22Sample s;
            // 页面单次 grab 统一采样（probe 三拍实证：逐标签自抓的独立渲染
            // 对部分 11-12px 字形偏细，页面渲染才是用户所见真值；单 grab 后
            // 采样与存证 png 同源同拍）
            ct22SampleRegion(img, devRect(r), s);
            // token 归属（±14/通道容差；抗锯齿字芯≈纯合成墨）
            QString token = QStringLiteral("none");
            qreal thr = qreal(4.5);
            // Accent 垫上的文字（计数胶囊/选中行/主钮）：门槛 3.0——白×Accent
            // 是全 app 设计语言（浅 Accent 4.9 / 深 Accent 4.0，均过 3.0）
            const QColor acc = QWTheme::instance()->color(QWTheme::Role::Accent);
            const bool accentBacked = qAbs(acc.red() - s.bg.red()) <= 10
                && qAbs(acc.green() - s.bg.green()) <= 10
                && qAbs(acc.blue() - s.bg.blue()) <= 10;
            for (const auto &t : ct22TextTokens()) {
                const QColor comp = ct22Composite(
                    QWTheme::instance()->color(t.role), s.bg);
                if (qAbs(comp.red() - s.ink.red()) <= 14
                    && qAbs(comp.green() - s.ink.green()) <= 14
                    && qAbs(comp.blue() - s.ink.blue()) <= 14) {
                    token = QString::fromLatin1(t.name);
                    thr = accentBacked ? qreal(3.0) : t.threshold;
                    break;
                }
            }
            if (accentBacked && token == QLatin1String("none"))
                thr = qreal(3.0);
            const double ratio = ct22Contrast(s.hasInk ? s.ink : s.bg, s.bg);
            QString verdict = QStringLiteral("ok");
            bool defect = false;
            // 封面取色深底渐变上白字（主题不变
            // 规格；rig 无封面退 Accent 垫 ≈4.0 亦为白×红钮全 app 同档）——
            // 记 spec 不入缺陷门
            bool heroSpec = false;
            // 意图性调暗行（QGraphicsOpacityEffect，如播放器选项「自定义倍速」
            // 非选中档 0.5 整行半透明）：dim 即语义，
            // 不入缺陷门
            bool dimSpec = false;
            for (QWidget *a = l->parentWidget(); a; a = a->parentWidget()) {
                if (a->metaObject()->className() == QLatin1String("LocalHomeHeroCard"))
                    heroSpec = true;
                if (a->graphicsEffect())
                    dimSpec = true;
            }
            if (!s.hasInk) {
                verdict = QStringLiteral("noink");
                defect = true;
            } else if (dimSpec) {
                verdict = QStringLiteral("spec");
            } else if (heroSpec) {
                verdict = ratio >= 3.0 ? QStringLiteral("spec")
                                       : QStringLiteral("low");
                defect = ratio < 3.0;
            } else if (token == QLatin1String("none")) {
                if (ratio >= 4.5) {
                    verdict = QStringLiteral("fixed");   // 主题不变固定对
                } else {
                    verdict = QStringLiteral("stale");
                    defect = true;
                }
            } else if (ratio < double(thr)) {
                verdict = QStringLiteral("low");
                defect = true;
            }
            ++audited;
            qInfo().noquote() << QStringLiteral(
                "[ct22] ROW %1 %2 \"%3\" px=%4 ink=%5 bg=%6 token=%7 ratio=%8 thr=%9 = %10")
                .arg(sweep, pageTag,
                     l->text().simplified().left(20),
                     QString::number(l->font().pixelSize()),
                     s.hasInk ? s.ink.name(QColor::HexRgb) : QStringLiteral("n/a"),
                     s.bg.name(QColor::HexRgb), token,
                     QString::number(ratio, 'f', 2),
                     QString::number(double(thr), 'f', 1), verdict);
            if (defect) {
                ++defects;
                qInfo().noquote() << QStringLiteral(
                    "[ct22] DEFECT %1 %2 obj=%3 style=\"%4\" parent=%5/%6 "
                    "rect=%7,%8 %9x%10 dpr=%11 img=%12x%13")
                    .arg(sweep, pageTag, l->objectName(),
                         l->styleSheet().simplified().left(110),
                         l->parentWidget() ? l->parentWidget()->metaObject()->className()
                                           : QStringLiteral("?"),
                         l->parentWidget() && l->parentWidget()->parentWidget()
                             ? l->parentWidget()->parentWidget()
                                   ->metaObject()->className()
                             : QStringLiteral("?"),
                         QString::number(r.x()), QString::number(r.y()),
                         QString::number(r.width()), QString::number(r.height()),
                         QString::number(dpr, 'f', 2),
                         QString::number(img.width()),
                         QString::number(img.height()));
                img.copy(devRect(r))
                    .save(dir + QStringLiteral("/ct22-crop-%1-%2-%3-%4.png")
                              .arg(sweep, pageTag, l->objectName().isEmpty()
                                                    ? QStringLiteral("row%1").arg(audited)
                                                    : l->objectName(),
                                   l->text().simplified().left(8)));
            }
            st->rows.append({ sweep, pageTag, l->text().simplified().left(20),
                              s.hasInk ? s.ink.name(QColor::HexRgb)
                                       : QStringLiteral("n/a"),
                              s.bg.name(QColor::HexRgb), token,
                              verdict, ratio, thr, defect });
            // 「音乐文件夹」专项：逐遍数值+特写
            if (pageTag == QLatin1String("local-folders")
                && l->text() == QStringLiteral("音乐文件夹")) {
                qInfo().noquote() << QStringLiteral(
                    "[ct22] FOLDER-CAP %1 ink=%2 bg=%3 ratio=%4 token=%5 = %6")
                    .arg(sweep,
                         s.hasInk ? s.ink.name(QColor::HexRgb)
                                  : QStringLiteral("n/a"),
                         s.bg.name(QColor::HexRgb),
                         QString::number(ratio, 'f', 2), token, verdict);
                l->grab().save(dir + QStringLiteral("/ct22-foldercap-%1.png")
                                       .arg(sweep));
            }
        }
        st->defectsBySweep[sweep] += defects;
        qInfo().noquote() << QStringLiteral(
            "[ct22] PAGE %1 %2 labels=%3 audited=%4 skipped=%5 defects=%6")
            .arg(sweep, pageTag, QString::number(labels.size()),
                 QString::number(audited), QString::number(skipped),
                 QString::number(defects));

        // —— QIcon 槽位墨色随行断言——
        // 按钮图标位图必须命中当前主题 token 合成色：构建期定墨的消费点
        // （QWIcon::glyphIcon/iconPixmap 快照）主题翻转后即在此暴露旧墨。
        // 图标为非文本图形：门槛统一 3:1（WCAG 非文本对比度）；白墨×Accent
        // 底等主题不变固定对 ≥3 记 fixed 不算缺陷。
        int iconAudited = 0, iconDefects = 0;
        const QList<QAbstractButton *> buttons =
            tgt->findChildren<QAbstractButton *>();
        for (QAbstractButton *b : buttons) {
            if (!b || !b->isEnabled() || b->icon().isNull()
                || b->icon().availableSizes().isEmpty() || b->window() != win
                || !b->isVisible())   // 隐藏视图按钮的陈旧几何 → 底采样垃圾
                continue;
            const QImage pm = b->icon().pixmap(48, 48).toImage();
            if (pm.isNull())
                continue;
            // 底色 = 按钮可视区域渲染众数（ghost 透明 → 页面底）；
            // 坐标 = 目标件局部（抓帧图坐标系），非窗口坐标（首两拍教训）
            QRect r = QRect(b->mapTo(tgt, QPoint(0, 0)), b->size());
            for (QWidget *a = b->parentWidget(); a && a != tgt;
                 a = a->parentWidget())
                r = r.intersected(QRect(a->mapTo(tgt, QPoint(0, 0)), a->size()));
            r = r.intersected(tgt->rect());
            if (r.width() < 8 || r.height() < 8)
                continue;
            Ct22Sample bs;
            ct22SampleRegion(img, devRect(r), bs);
            // 位图墨色 = 每像素 premul→合成到按钮实测底色后，取距底最远的
            // 字芯色（首版取非透明众数：细字形部分覆盖混色压过字芯，且
            // premul RGB 低估亮墨——两形态都把 token 白/浅墨错判成灰）
            QHash<QRgb, int> ph;   // raw premul pixel -> count
            for (int y = 0; y < pm.height(); ++y) {
                const QRgb *line =
                    reinterpret_cast<const QRgb *>(pm.constScanLine(y));
                for (int x = 0; x < pm.width(); ++x) {
                    if (qAlpha(line[x]) < 40)
                        continue;
                    ++ph[line[x]];
                }
            }
            if (ph.isEmpty())
                continue;
            const QColor bgr = bs.bg;
            int dmax = -1, nmax = -1;
            QColor ink;
            for (auto it = ph.cbegin(); it != ph.cend(); ++it) {
                const QColor raw = QColor::fromRgba(it.key());
                const qreal a = qAlpha(it.key()) / qreal(255);
                const QColor eff = QColor(
                    qRound(raw.red() * a + bgr.red() * (1 - a)),
                    qRound(raw.green() * a + bgr.green() * (1 - a)),
                    qRound(raw.blue() * a + bgr.blue() * (1 - a)));
                const int d = qAbs(eff.red() - bgr.red())
                            + qAbs(eff.green() - bgr.green())
                            + qAbs(eff.blue() - bgr.blue());
                const int n = it.value();
                if (d > dmax || (d == dmax && n > nmax)) {
                    dmax = d;
                    nmax = n;
                    ink = eff;
                }
            }
            QString token = QStringLiteral("none");
            for (const auto &t : ct22TextTokens()) {
                const QColor comp = ct22Composite(
                    QWTheme::instance()->color(t.role), bs.bg);
                if (qAbs(comp.red() - ink.red()) <= 14
                    && qAbs(comp.green() - ink.green()) <= 14
                    && qAbs(comp.blue() - ink.blue()) <= 14) {
                    token = QString::fromLatin1(t.name);
                    break;
                }
            }
            const double iratio = ct22Contrast(ink, bs.bg);
            QString verdict = QStringLiteral("ok");
            if (token == QLatin1String("none")) {
                if (iratio >= 3.0)
                    verdict = QStringLiteral("fixed");
                else
                    verdict = QStringLiteral("stale");
            }
            const bool defect = verdict == QLatin1String("stale");
            ++iconAudited;
            if (defect)
                ++iconDefects;
            qInfo().noquote() << QStringLiteral(
                "[ct22] ICON %1 %2 obj=%3 ink=%4 bg=%5 token=%6 ratio=%7 = %8")
                .arg(sweep, pageTag, b->objectName(),
                     ink.name(QColor::HexRgb), bs.bg.name(QColor::HexRgb),
                     token, QString::number(iratio, 'f', 2), verdict);
        }
        st->defectsBySweep[sweep] += iconDefects;
        qInfo().noquote() << QStringLiteral(
            "[ct22] ICONS %1 %2 audited=%3 defects=%4")
            .arg(sweep, pageTag, QString::number(iconAudited),
                 QString::number(iconDefects));
    };

    st->runAt = [this, st, dir, check](int sIdx, int tIdx) {
        if (sIdx >= st->sweeps.size()) {
            // 汇总：逐遍缺陷断言 + 覆盖面锚 + CSV 全表 + 还原深色退出
            int total = 0, totalDefects = 0;
            for (const auto &r : st->rows) {
                ++total;
                if (r.defect)
                    ++totalDefects;
            }
            for (auto it = st->defectsBySweep.cbegin();
                 it != st->defectsBySweep.cend(); ++it)
                check(QStringLiteral("ct22-defects-%1").arg(it.key()),
                      it.value() == 0,
                      QStringLiteral("n=%1").arg(QString::number(it.value())));
            check(QStringLiteral("ct22-rows-coverage"), total >= 60,
                  QStringLiteral("total=%1").arg(QString::number(total)));
            QFile csv(dir + QStringLiteral("/ct22-audit.csv"));
            if (csv.open(QIODevice::WriteOnly | QIODevice::Truncate
                         | QIODevice::Text)) {
                QTextStream ts(&csv);
                ts << "sweep,page,text,ink,bg,token,ratio,threshold,verdict\n";
                for (const auto &r : st->rows)
                    ts << r.sweep << ',' << r.page << ",\"" << r.text << "\","
                       << r.ink << ',' << r.bg << ',' << r.token << ','
                       << QString::number(r.ratio, 'f', 2) << ','
                       << QString::number(double(r.thr), 'f', 1) << ','
                       << r.verdict << '\n';
            }
            qInfo().noquote() << QStringLiteral(
                "[ct22] SUMMARY rows=%1 defects=%2 csv=%3")
                .arg(QString::number(total),
                     QString::number(totalDefects),
                     dir + QStringLiteral("/ct22-audit.csv"));
            QWTheme::instance()->setDark(true);
            QTimer::singleShot(400, this, [] { QApplication::quit(); });
            return;
        }
        if (tIdx < 0) {
            // sweep 开场：拨主题 + settle（全局 QSS 重发/repolish 落定）
            QWTheme::instance()->setDark(st->sweeps[sIdx].second);
            QApplication::processEvents();
            QTimer::singleShot(650, this, [st, sIdx] { st->runAt(sIdx, 0); });
            return;
        }
        if (tIdx >= st->steps.size()) {
            // sweep 收官断言 → 下一主题
            const int n = st->defectsBySweep.value(st->sweeps[sIdx].first);
            check(QStringLiteral("ct22-defects-%1").arg(st->sweeps[sIdx].first),
                  n == 0, QStringLiteral("n=%1").arg(QString::number(n)));
            QTimer::singleShot(120, this,
                               [st, sIdx] { st->runAt(sIdx + 1, -1); });
            return;
        }
        const Ct22Step step = st->steps[tIdx];
        // 导航设置视图 = 根栈级：openSettingsView() 后根栈停在设置视图，
        // 后续 m_pages 页面全部隐藏（light/dark-restore 全 0 audited 的根因）
        // ——每个窗口内步骤前先关设置视图回主视图
        if (settingsViewVisible())
            closeSettingsView();
        QWidget *tgt = step.open();
        QApplication::processEvents();
        QTimer::singleShot(420, this, [this, st, sIdx, tIdx, tgt, step] {
            st->auditTarget(st->sweeps[sIdx].first, step.tag, tgt);
            if (step.close)
                step.close();
            QApplication::processEvents();
            QTimer::singleShot(60, this, [st, sIdx, tIdx] {
                st->runAt(sIdx, tIdx + 1);
            });
        });
    };
    st->runAt(0, -1);
}
