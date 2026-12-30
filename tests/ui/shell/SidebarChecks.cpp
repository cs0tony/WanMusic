// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include <QCborMap>
#include <QPainter>
#include "api/MusicApiService.h"
#include "api/SourceCatalog.h"
#include "widgets/Config.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/local/LocalLibraryPages.h"
#include "widgets/pages/AccountPage.h"
#include "widgets/pages/SourceHomePage.h"
#include "widgets/pages/settings/SettingsPage.h"
#include "widgets/shell/ShellWindow.h"

// ─────────────────────────── 验收驱动 ───────────────────────────

// WANMUSIC_IC18_DRIVER=assert|shots（[:目录]，默认
// /Users/Shared/wanmusic-ic18-rig/shots）。侧栏图标尺寸和选中态检查。
//   assert = 数值断言轮：主侧栏/底部组图标 17px+
//     设置分区导航 8 项图标 15px+ iconNav QSS 点亮
//     + 行图标名全量经 QWIcon 映射表可解析 + 深浅两态导航抓帧哈希必不同
//     （token 墨 paint 现取——旧静态位图方案滞留旧墨即在此暴露）
//   shots = 深浅×（主 navList 特写/设置 navList 特写）+ 主窗口全景两张
void ShellWindow::runIc18Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_IC18_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-ic18-rig/shots"));
    QDir().mkpath(dir);
    qInfo().noquote() << QStringLiteral("[ic18] driver start %1 -> %2").arg(mode, dir);

    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << QStringLiteral("[ic18] CHECK %1 = %2")
                                 .arg(name, ok ? QStringLiteral("ok")
                                               : QStringLiteral("FAIL"));
    };
    const auto rowsResolve = [](QWNavList *list) {
        if (list->count() < 1)
            return false;
        for (int i = 0; i < list->count(); ++i) {
            const QString icon = list->item(i)->data(QWNavList::NavIconRole).toString();
            if (icon.isEmpty() || QWIcon::glyph(icon).isEmpty())
                return false;
        }
        return true;
    };
    const auto grabHash = [](QWidget *w) {
        const QImage img = w->grab().toImage();
        // Qt6 签名：hash(QByteArrayView, Algorithm)
        return QCryptographicHash::hash(
            QByteArrayView(reinterpret_cast<const char *>(img.constBits()),
                           img.sizeInBytes()),
            QCryptographicHash::Md5);
    };

    if (mode == QLatin1String("assert")) {
        // 主侧栏行异步就绪轮询（启动文件：源目录 RPC 回包时刻不定，≤8s）
        auto poll = new QTimer(this);
        int waited = 0;
        connect(poll, &QTimer::timeout, this, [=, this]() mutable {
            waited += 400;
            if (m_navList->count() < 1 && waited < 8000)
                return;
            poll->stop();
            poll->deleteLater();
            // —— 图标① 主侧栏/底部组：15px 静态位图 → 17px 委托 token 墨 ——
            check("main-nav-rows-nonempty", m_navList->count() >= 1);
            check("main-nav-icon-size-17", m_navList->navIconSize() == 17);
            check("bottom-nav-icon-size-17", m_bottomNav->navIconSize() == 17);
            check("main-nav-iconnav-on", m_navList->property("iconNav").toBool());
            check("bottom-nav-iconnav-on", m_bottomNav->property("iconNav").toBool());
            check("main-nav-icons-resolve", rowsResolve(m_navList));
            check("bottom-nav-icons-resolve", rowsResolve(m_bottomNav));
            check("bottom-nav-rows-4", m_bottomNav->count() == 4);
            // 主侧栏抓帧（主题对拍基态）。歌曲信息起 boot 即持久主题（fresh home
            // theme=0 即浅）——基态=boot 态抓帧 + 显式翻到相反档 + 还原 boot
            // 档（改前假定 boot 恒深，编码的是被修缺口本身）。
            const bool bootDark = QWTheme::isDark();
            const QByteArray mainBoot = grabHash(m_navList);
            // —— 图标② 设置分区导航：无图标 → 8 分区全配语义图标 ——
            openSettingsView(0);
            QTimer::singleShot(600, this, [this, check, rowsResolve, grabHash,
                                           mainBoot, bootDark] {
                QWNavList *nav = m_settings->navList();
                check("settings-nav-qwnavlist", nav != nullptr);
                check("settings-nav-iconnav-on",
                      nav && nav->property("iconNav").toBool());
                check("settings-nav-icon-size-15", nav && nav->navIconSize() == 15);
                check("settings-nav-8-sections", nav && nav->count() == 8);
                check("settings-icons-resolve", nav && rowsResolve(nav));
                if (qEnvironmentVariableIsSet("WANMUSIC_IC18_PROBE")) {
                    // 字体链探针（Debug 行小写吞字定位用，图标验收期诊断）
                    const QFont itemFont = nav ? nav->item(7)->font() : QFont();
                    qInfo().noquote() << QStringLiteral(
                        "[ic18probe] navFont=%1/%2 item7Font=%3/%4 "
                        "appFont=%5/%6 viewportFont=%7/%8")
                        .arg(nav->font().family(),
                             QFontInfo(nav->font()).family(),
                             itemFont.family(), QFontInfo(itemFont).family(),
                             QApplication::font().family(),
                             QFontInfo(QApplication::font()).family(),
                             nav->viewport()->font().family(),
                             QFontInfo(nav->viewport()->font()).family());
                }
                const QByteArray setBoot = nav ? grabHash(nav) : QByteArray();
                // —— 主题切换重绘对拍（token 墨随主题；哈希翻稳固性同验）——
                QWTheme::instance()->setDark(!bootDark);   // 显式翻到相反档
                QTimer::singleShot(600, this, [this, check, grabHash, nav,
                                               mainBoot, setBoot, bootDark] {
                    const QByteArray mainFlip = grabHash(m_navList);
                    const QByteArray setFlip = nav ? grabHash(nav) : QByteArray();
                    check("nav-repaint-on-theme-flip", mainBoot != mainFlip);
                    check("settings-nav-repaint-on-theme-flip",
                          setBoot != setFlip);
                    QWTheme::instance()->setDark(bootDark);   // 还原 boot 档
                    QTimer::singleShot(600, this, [this, check, grabHash, nav,
                                                   mainBoot, setBoot, bootDark] {
                        check("nav-repaint-stable-restored",
                              mainBoot == grabHash(m_navList));
                        check("settings-nav-repaint-stable-restored",
                              setBoot == grabHash(nav));
                        check("theme-restored-boot",
                              QWTheme::isDark() == bootDark);
                        qInfo() << "[ic18] assert sequence done";
                        QTimer::singleShot(300, this,
                                           [] { QApplication::quit(); });
                    });
                });
            });
        });
        poll->start(400);
        return;
    }

    if (mode == QLatin1String("shots")) {
        QTimer::singleShot(4200, this, [this, dir] {
            resize(1140, 900);
            // 深色：主侧栏特写 + 主窗口全景
            m_navList->grab().save(dir + QStringLiteral("/ic18-main-nav-dark.png"));
            grab().save(dir + QStringLiteral("/ic18-window-dark.png"));
            openSettingsView(0);
            QTimer::singleShot(700, this, [this, dir] {
                if (m_settings->navList())
                    m_settings->navList()->grab().save(
                        dir + QStringLiteral("/ic18-settings-nav-dark.png"));
                // 浅色一轮（token 墨随主题重绘）
                QWTheme::instance()->setDark(false);
                QTimer::singleShot(700, this, [this, dir] {
                    if (m_settings->navList())
                        m_settings->navList()->grab().save(
                            dir + QStringLiteral("/ic18-settings-nav-light.png"));
                    closeSettingsView();
                    QTimer::singleShot(400, this, [this, dir] {
                        m_navList->grab().save(
                            dir + QStringLiteral("/ic18-main-nav-light.png"));
                        grab().save(dir + QStringLiteral("/ic18-window-light.png"));
                        QWTheme::instance()->setDark(true);
                        qInfo() << "[ic18] shots done";
                        QTimer::singleShot(400, this,
                                           [] { QApplication::quit(); });
                    });
                });
            });
        });
        return;
    }
    qWarning().noquote() << QStringLiteral("[ic18] unknown mode %1").arg(mode);
}

// ─────────────────────────── 验收驱动 ───────────────────────────

// WANMUSIC_GP20_DRIVER=geom（[:目录]）——底部固定组（收藏/WebDAV/下载/插件）到登录组件的空隙
// 必须 = 侧栏 tab 行距（像素相等断言）。量测口径（同坐标系直减）：
//   tab 行距     = 相邻两行 visualItemRect top(1)−bottom(0)（主侧栏与
//                  底部组各自测，QSS navList::item margin 2px×2 同源）
//   登录组件空隙 = 登录行 widget top − 底部组末 tab visualRect bottom
// 深浅双主题各量测一遍（QSS margin 两主题同值）+ 侧栏底部特写实拍两张
// （in-app grab 裁侧栏纵条：底部组顶上方 260px → 侧栏底，tab 行距与
// 登录组件空隙同框）。
void ShellWindow::runGp20Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_GP20_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-gp20-rig/shots"));
    QDir().mkpath(dir);
    qInfo().noquote() << QStringLiteral("[gp20] driver start %1 -> %2").arg(mode, dir);

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("[gp20] CHECK %1 = %2%3")
            .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                 detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail));
    };

    if (mode != QLatin1String("geom")) {
        qWarning().noquote() << QStringLiteral("[gp20] unknown mode %1").arg(mode);
        return;
    }

    QTimer::singleShot(3200, this, [this, check, dir] {
        resize(1140, 900);   // 侧栏 shots 同款窗口：主侧栏 10 tab 完整入镜
        QApplication::processEvents();
        // 胶囊 rect：visualItemRect 是 viewport 坐标 → 统一映射到侧栏坐标
        // （QListWidget 签名收 item 指针；越界行返回空 QRect）
        const auto pillRect = [this](QWNavList *list, int row) {
            const QListWidgetItem *it = list->item(row);
            const QRect r = it ? list->visualItemRect(it) : QRect();
            return QRect(list->viewport()->mapTo(m_sidebar, r.topLeft()), r.size());
        };
        // 量测（调用时刻的活几何；深浅各调一次）：返回 [navGap,bottomTabGap,
        // perceiveGap,contentSpan,bnH] 五元组字符串
        const auto measure = [this, pillRect](const QString &theme) {
            const int navGap = m_navList->count() >= 2
                ? pillRect(m_navList, 1).top() - pillRect(m_navList, 0).bottom() : -1;
            const int bottomTabGap = m_bottomNav->count() >= 2
                ? pillRect(m_bottomNav, 1).top() - pillRect(m_bottomNav, 0).bottom() : -1;
            const int last = m_bottomNav->count() - 1;
            // 几何起 bottomNav/accountRow 挂在 bottomBlock 容器内（parent
            // 局部坐标），统一 mapTo 侧栏坐标系再直减
            const int bnTopSide = m_bottomNav->mapTo(m_sidebar, QPoint(0, 0)).y();
            const int acctTopSide = m_accountRow->mapTo(m_sidebar, QPoint(0, 0)).y();
            // 精确边沿语义（QRect bottom()=y+h−1 约定 +1 还原真实下沿）
            const int perceiveGap = last >= 0
                ? acctTopSide - (pillRect(m_bottomNav, last).bottom() + 1) : -1;
            const int contentSpan = m_bottomNav->count() > 0
                ? pillRect(m_bottomNav, last).bottom()
                  - pillRect(m_bottomNav, 0).top() + 1 : -1;
            const int widgetGap = acctTopSide
                - (bnTopSide + m_bottomNav->height());
            qInfo().noquote() << QStringLiteral(
                "[gp20] MEASURE theme=%1 navGap=%2 bottomTabGap=%3 perceiveGap=%4 "
                "widgetGap=%5 visualH=%6 bottomNavH=%7 contentSpan=%8 navRows=%9 "
                "bnTop=%10 acctTop=%11")
                .arg(theme).arg(navGap).arg(bottomTabGap).arg(perceiveGap)
                .arg(widgetGap)
                .arg(m_bottomNav->count() > 0 ? pillRect(m_bottomNav, 0).height() : -1)
                .arg(m_bottomNav->height()).arg(contentSpan)
                .arg(m_navList->count())
                .arg(bnTopSide).arg(acctTopSide);
            return QStringList{QString::number(navGap),
                               QString::number(bottomTabGap),
                               QString::number(perceiveGap),
                               QString::number(contentSpan),
                               QString::number(m_bottomNav->height())};
        };
        // 墨迹带分析（像素口径 = 用户感知）：与背景 (1,2) 差>15 计 ≥2px 行
        // 为墨迹行；返回 [末 tab 墨迹底→头像墨迹顶空隙, 底组相邻 tab 墨迹
        // 空隙均值]（无有效带返回 -1）。bnTopCrop/bnBotCrop = 底组区在裁图
        // 坐标系内的纵范围
        const auto inkGaps = [](const QImage &cropImg, int bnTopCrop, int bnBotCrop) {
            if (cropImg.isNull())
                return QPair<int, int>{-1, -1};
            const QRgb bg = cropImg.pixel(1, 2);
            QList<QPair<int, int>> bands;
            int curTop = -1, curBot = -1;
            for (int y = 0; y < cropImg.height(); ++y) {
                int n = 0;
                for (int x = 0; x < cropImg.width() && n < 3; ++x) {
                    const QRgb p = cropImg.pixel(x, y);
                    const int d = qAbs(qRed(p) - qRed(bg)) + qAbs(qGreen(p) - qGreen(bg))
                                + qAbs(qBlue(p) - qBlue(bg));
                    if (d > 15)
                        ++n;
                }
                if (n >= 2) {
                    if (curTop < 0)
                        curTop = y;
                    curBot = y;
                } else if (curTop >= 0) {
                    if (curBot - curTop >= 1)
                        bands.append({curTop, curBot});
                    curTop = -1;
                }
            }
            if (curTop >= 0 && curBot - curTop >= 1)
                bands.append({curTop, curBot});
            if (bands.size() < 2)
                return QPair<int, int>{-1, -1};
            // 底组区内的带 = tab 墨迹；全区最末带 = 登录行（头像+文案）
            int lastTabBot = -1, gapSum = 0, gapN = 0, prevBot = -1;
            for (const auto &b : bands) {
                if (b.first > bnBotCrop)
                    break;   // 已越过底组区（登录行带及其后）
                if (b.second < bnTopCrop)
                    continue;   // 主侧栏带
                if (prevBot >= 0) {
                    gapSum += b.first - prevBot - 1;
                    ++gapN;
                }
                prevBot = b.second;
                lastTabBot = b.second;
            }
            if (lastTabBot < 0)
                return QPair<int, int>{-1, -1};
            const int avatarTop = bands.last().first;
            const int avatarGap = avatarTop - lastTabBot - 1;
            const int tabGapAvg = gapN > 0 ? gapSum / gapN : -1;
            return QPair<int, int>{avatarGap, tabGapAvg};
        };
        // 侧栏纵条特写（in-app grab 裁剪）：底部组顶上方 260px → 侧栏底；
        // 返回墨迹空隙 [avatarGap,tabGapAvg]
        const auto shot = [this, dir, inkGaps](const QString &tag) {
            QApplication::processEvents();
            const QImage img = grab().toImage();
            const QRect side(m_sidebar->mapTo(this, QPoint(0, 0)), m_sidebar->size());
            // 几何起底组挂 bottomBlock 容器内（geometry 是容器局部坐标），
            // mapTo 侧栏坐标再算裁剪窗
            const int bnTopSide = m_bottomNav->mapTo(m_sidebar, QPoint(0, 0)).y();
            const int top = qMax(side.top(), side.y() + bnTopSide - 260);
            const QRect crop(side.x(), top, side.width(), side.bottom() - top + 1);
            const QImage cropImg = img.copy(crop);
            if (cropImg.save(dir + QStringLiteral("/gp20-sidebar-%1.png").arg(tag)))
                qInfo() << "[gp20] shot" << tag;
            else
                qWarning() << "[gp20] shot FAILED" << tag;
            // 底组区 → 裁图坐标（viewport 顶 = widget 顶，侧栏前测已证）
            const int bnTopCrop = side.y() + bnTopSide - top;
            const QPair<int, int> gaps =
                inkGaps(cropImg, bnTopCrop, bnTopCrop + m_bottomNav->height() - 1);
            qInfo().noquote() << QStringLiteral(
                "[gp20] INK theme=%1 avatarGap=%2 tabGapAvg=%3")
                .arg(tag).arg(gaps.first).arg(gaps.second);
            return QStringList{QString::number(gaps.first),
                               QString::number(gaps.second)};
        };

        // 启动文件同款轮询：源目录导航异步填充，主侧栏 ≥2 行再量测（≤8s）
        auto poll = new QTimer(this);
        int waited = 0;
        connect(poll, &QTimer::timeout, this, [=, this]() mutable {
            waited += 400;
            if (m_navList->count() < 2 && waited < 8000)
                return;
            poll->stop();
            poll->deleteLater();

            const bool initialDark = QWTheme::instance()->dark();
            const QStringList d = measure(initialDark ? QStringLiteral("dark")
                                                      : QStringLiteral("light"));
            const QStringList di = shot(initialDark ? QStringLiteral("dark")
                                                    : QStringLiteral("light"));
            QWTheme::instance()->setDark(!initialDark);
            QTimer::singleShot(700, this, [this, check, measure, shot, d, di,
                                           initialDark] {
                const QStringList l = measure(initialDark ? QStringLiteral("light")
                                                          : QStringLiteral("dark"));
                const QStringList li = shot(initialDark ? QStringLiteral("light")
                                                        : QStringLiteral("dark"));
                // 断言（深浅同口径）：
                // ①两表 tab 行 rect 空隙一致且两主题同值；
                // ②底部组高度 = 真实内容跨度（死空腔清零，几何核心修之一）；
                // ③接缝 = 4（墨迹同隙方程折算值，见 buildSidebar 注释）；
                // ④墨迹同隙（像素口径 = 用户感知）：登录组件墨迹空隙 vs 底组
                //   tab 墨迹空隙均值差 ≤2px（字形墨高差异容忍）
                check("gp20-tab-gap-uniform",
                      d[0] == d[1] && l[0] == l[1] && d[0] == l[0]
                          && d[0].toInt() >= 0,
                      QStringLiteral("dark nav/bottom=%1/%2 light=%3/%4")
                          .arg(d[0], d[1], l[0], l[1]));
                check("gp20-bottomnav-content-fit",
                      d[3] == d[4] && l[3] == l[4],
                      QStringLiteral("dark span/height=%1/%2 light=%3/%4")
                          .arg(d[3], d[4], l[3], l[4]));
                check("gp20-bottom-gap-junction-4",
                      d[2].toInt() == 4 && l[2].toInt() == 4,
                      QStringLiteral("dark=%1 light=%2").arg(d[2], l[2]));
                const int dAv = di[0].toInt(), dTab = di[1].toInt();
                const int lAv = li[0].toInt(), lTab = li[1].toInt();
                check("gp20-ink-gap-parity",
                      dAv >= 0 && dTab >= 0 && qAbs(dAv - dTab) <= 2
                          && lAv >= 0 && lTab >= 0 && qAbs(lAv - lTab) <= 2,
                      QStringLiteral("dark avatar=%1 tab=%2 light avatar=%3 tab=%4")
                          .arg(dAv).arg(dTab).arg(lAv).arg(lTab));
                QWTheme::instance()->setDark(initialDark);   // 还原
                QTimer::singleShot(400, this, [] { QApplication::quit(); });
            });
        });
        poll->start(400);
    });
}

// ─────────────────────────── 验收驱动 ───────────────────────────

// WANMUSIC_BG21_DRIVER=stress|quick（[:目录]，默认
// /Users/Shared/wanmusic-bg21-rig/shots）——侧栏底部组（收藏/WebDAV/下载/插件）
// 图标间歇不显示排查取证。
// 像素口径：整窗 in-app grab 后，底组每行裁「图标列」竖条（item 左缘 +8..+36px，
// 委托 kIconLeft=12 + 字形 17px 落此窗；文本列起点 40px 不重叠），与侧栏底色
// 差>24 计墨点，≥25 判图标在场；文本列（+40..+120px）同法计数为对照——
// 「行在字在而图标独失」与「整行消失」由此可分。
//   quick = 冷启动单拍：settle 后一次断言 + 特写实拍即退（rig 脚本多轮冷启动
//           循环跑它，抓「跨 launch 才出现」的间歇失败）
//   stress = 同一窗口内的连续压力测试：基线（深）→ setDark 风暴 24×60ms ×3 组（组末
//           settle 断言 + 风暴中每 3 拍即时抓帧存证）→ resize 抖动 ×12（组末
//           断言 + 几何一致检查）→ setNavIconSize 15/17（委托重建路径）→
//           unpolish/polish ×20 连打（0ms/+80ms 即时抓帧 + settle 断言）→
//           浅色终拍 → 深色还原拍。全程 [bg21] 前缀，CHECK=PASS/FAIL 可 grep。
void ShellWindow::runBg21Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_BG21_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-bg21-rig/shots"));
    QDir().mkpath(dir);
    qInfo().noquote() << QStringLiteral("[bg21] driver start %1 -> %2").arg(mode, dir);

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("[bg21] CHECK %1 = %2%3")
            .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                 detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail));
    };
    // 图标列墨点计数（windowGrab = 整窗图；zone 预裁到图内，越界安全）
    const auto inkIn = [](const QImage &img, QRect zone, const QRgb bg) {
        zone = zone.intersected(img.rect());
        int n = 0;
        for (int y = zone.top(); y <= zone.bottom(); ++y)
            for (int x = zone.left(); x <= zone.right(); ++x) {
                const QRgb p = img.pixel(x, y);
                if (qAbs(qRed(p) - qRed(bg)) + qAbs(qGreen(p) - qGreen(bg))
                        + qAbs(qBlue(p) - qBlue(bg)) > 24)
                    ++n;
            }
        return n;
    };
    // 底组逐行断言 + 几何/墨迹日志；tag 进截图名。返回失败行数（0=全绿）。
    const auto assertBottom = [this, check, inkIn, dir](const QString &tag) {
        QApplication::processEvents();
        const QImage img = grab().toImage();
        const QPoint side0 = m_sidebar->mapTo(this, QPoint(0, 0));
        const QRgb bg = img.pixel(side0.x() + 2,
                                  m_bottomNav->mapTo(m_sidebar, QPoint(0, 0)).y() + 1);
        int bad = 0;
        QStringList rowDetail;
        const int last = m_bottomNav->count() - 1;
        for (int row = 0; row <= last; ++row) {
            const QListWidgetItem *it = m_bottomNav->item(row);
            const QRect vr = it ? m_bottomNav->visualItemRect(it) : QRect();
            if (vr.isNull()) {
                ++bad;
                rowDetail << QStringLiteral("%1:norect").arg(row);
                continue;
            }
            const QRect rowWin(m_bottomNav->viewport()->mapTo(this, vr.topLeft()), vr.size());
            const QRect iconZone(rowWin.left() + 8, rowWin.top() + 2, 28,
                                 rowWin.height() - 4);
            const QRect textZone(rowWin.left() + 40, rowWin.top() + 2, 80,
                                 rowWin.height() - 4);
            const int iconInk = inkIn(img, iconZone, bg);
            const int textInk = inkIn(img, textZone, bg);
            const bool ok = iconInk >= 25;
            if (!ok)
                ++bad;
            rowDetail << QStringLiteral("%1:i%2%3/t%4").arg(row).arg(iconInk)
                             .arg(ok ? QLatin1String("") : QLatin1String("X"))
                             .arg(textInk);
        }
        const QRect firstRect = m_bottomNav->visualItemRect(m_bottomNav->item(0));
        const QRect lastRect = m_bottomNav->visualItemRect(m_bottomNav->item(qMax(0, last)));
        const int span = firstRect.isNull() || lastRect.isNull()
            ? -1 : lastRect.bottom() - firstRect.top() + 1;
        qInfo().noquote() << QStringLiteral(
            "[bg21] GEOM tag=%1 bnH=%2 span=%3 rows=%4 theme=%5")
            .arg(tag).arg(m_bottomNav->height()).arg(span)
            .arg(m_bottomNav->count())
            .arg(QWTheme::isDark() ? QStringLiteral("dark") : QStringLiteral("light"));
        check(QStringLiteral("bottom-icons-ink-%1").arg(tag), bad == 0,
              rowDetail.join(QStringLiteral(" ")));
        img.save(dir + QStringLiteral("/bg21-%1.png").arg(tag));
        return bad;
    };
    // setDark 风暴一组：24 拍 ×60ms（用堆计数防止栈引用悬垂），每第 3
    // 拍即时抓帧存证；组尾 settle 400ms 回调 done（按值捕获链回主序）
    const auto storm = [this, dir](int group, const std::function<void()> &done) {
        auto *cnt = new int(0);
        auto *timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this, cnt, timer, group, done, dir] {
            QWTheme::instance()->setDark(*cnt % 2 == 0);
            ++*cnt;
            if (*cnt % 3 == 0)
                grab().save(dir + QStringLiteral("/bg21-storm-g%1-f%2.png")
                                    .arg(group).arg(*cnt));
            if (*cnt >= 24) {
                timer->stop();
                timer->deleteLater();
                delete cnt;
                QTimer::singleShot(400, this, done);
            }
        });
        timer->start(60);
    };

    if (mode == QLatin1String("quick")) {
        // 冷启动单拍：底组行静态（构造期建齐），settle 一拍足够
        QTimer::singleShot(3400, this, [this, assertBottom] {
            assertBottom(QStringLiteral("quick"));
            QTimer::singleShot(400, this, [] { QApplication::quit(); });
        });
        return;
    }
    if (mode != QLatin1String("stress")) {
        qWarning().noquote() << QStringLiteral("[bg21] unknown mode %1").arg(mode);
        return;
    }

    QTimer::singleShot(3400, this, [this, check, assertBottom, storm, dir] {
        resize(1140, 900);
        QApplication::processEvents();
        // —— ① 基线（深色）——
        assertBottom(QStringLiteral("base-dark"));
        // —— ③~⑥ 收尾链：resize 抖动 → 委托重建 → repolish 连打 → 深浅终拍 ——
        const auto afterStorms = [this, check, assertBottom, dir]() {
            // ③ resize 抖动 ×12（堆计数）+ 组末 settle 断言 + 几何一致检查
            auto *rc = new int(0);
            const QRect g0 = m_bottomNav->geometry();
            auto *rt = new QTimer(this);
            connect(rt, &QTimer::timeout, this, [this, rc, rt, check, assertBottom, g0, dir] {
                resize(*rc % 2 == 0 ? QSize(760, 620) : QSize(1140, 900));
                ++*rc;
                if (*rc >= 12) {
                    rt->stop();
                    rt->deleteLater();
                    delete rc;
                    QTimer::singleShot(400, this, [this, check, assertBottom, g0, dir] {
                        assertBottom(QStringLiteral("post-resize"));
                        // 底组尺寸在 resize 抖动后必须不变（fixedHeight 恒定）
                        check("bottomnav-geom-stable-resize",
                              m_bottomNav->geometry().size() == g0.size(),
                              QStringLiteral("g0=%1x%2 now=%3x%4")
                                  .arg(g0.width()).arg(g0.height())
                                  .arg(m_bottomNav->width()).arg(m_bottomNav->height()));
                        // ④ 委托重建路径：setNavIconSize 15 → 17（委托指针重取 +
                        // viewport 重绘）
                        m_bottomNav->setNavIconSize(15);
                        QTimer::singleShot(120, this, [this, assertBottom, dir] {
                            m_bottomNav->setNavIconSize(17);
                            QTimer::singleShot(300, this, [this, assertBottom, dir] {
                                assertBottom(QStringLiteral("post-delegate"));
                                // ⑤ unpolish/polish ×20 连打 + 0ms/+80ms 即时抓帧
                                //（几何拟合定时器窗口内的中间帧存证）
                                for (int i = 0; i < 20; ++i) {
                                    m_bottomNav->style()->unpolish(m_bottomNav);
                                    m_bottomNav->style()->polish(m_bottomNav);
                                    if (i == 0)
                                        grab().save(
                                            dir + QStringLiteral("/bg21-repolish-t0.png"));
                                }
                                QTimer::singleShot(80, this, [this, assertBottom, dir] {
                                    grab().save(
                                        dir + QStringLiteral("/bg21-repolish-t80.png"));
                                    QTimer::singleShot(320, this, [this, assertBottom] {
                                        assertBottom(QStringLiteral("post-repolish"));
                                        // ⑥ 浅色终拍 + 深色还原拍（验收实拍）
                                        QWTheme::instance()->setDark(false);
                                        QTimer::singleShot(600, this, [this, assertBottom] {
                                            assertBottom(QStringLiteral("light"));
                                            QWTheme::instance()->setDark(true);
                                            QTimer::singleShot(600, this,
                                                               [this, assertBottom] {
                                                                   assertBottom(QStringLiteral(
                                                                       "dark-final"));
                                                                   qInfo()
                                                                       << "[bg21] stress "
                                                                          "sequence done";
                                                                   QTimer::singleShot(
                                                                       300, this, [] {
                                                                           QApplication::quit();
                                                                       });
                                                               });
                                        });
                                    });
                                });
                            });
                        });
                    });
                }
            });
            rt->start(40);
        };
        // ② setDark 风暴 ×3 组（每组 24 拍），组末 settle 断言
        storm(1, [this, assertBottom, storm, afterStorms] {
            assertBottom(QStringLiteral("post-storm-1"));
            storm(2, [this, assertBottom, storm, afterStorms] {
                assertBottom(QStringLiteral("post-storm-2"));
                storm(3, [this, assertBottom, afterStorms] {
                    assertBottom(QStringLiteral("post-storm-3"));
                    QTimer::singleShot(50, this, afterStorms);
                });
            });
        });
    });
}

// ─────────────────────────── 验收驱动 ───────────────────────────

// WANMUSIC_TB21_DRIVER=geom|empty|unselected|restored|settings|local-selected|switch|shots（[:目录]，默认
// /Users/Shared/wanmusic-tb21-rig/shots）——侧栏快速切换行「源选择器+切换钮」
// 一致性常驻断言 + 本地模式切源端到端。
//   geom：深浅双主题各一遍——①高度断言（选择器==切换钮==30；侧栏 36/32
//     曾回归 B8c2 控件级家族 30 口径，此断言防再漂移）②行内垂直居中（两件
//     y 相等）③底色像素断言（两件静息采样点逐通道 ≤2 == blend token，深浅
//     两套 #201d20/#ffffff 各测）④行特写实拍×2（tb21-row-{dark,light}.png）。
//   像素口径：整窗 in-app grab，采样点=两件左上/右下内缩 5px（圆角半径 9 的
//     弧心距 5.66px，处于纯填充区且避开字形墨/边框环/箭头带）。
//   empty：空目录。unselected：已装未选，随后模拟握手配置晚于目录到达。
//   restored：已持久化有效 ID 的源模式，兼容旧配置缺少 libraryMode 的情况。
//   settings：本地库在设置页首次指定默认源。local-selected：用同一目录重启后检查。
//   switch：本地模式选源端到端（音乐源选择器③ 放开后的验收锚）——combo activated
//     真链路（用户路径同一 connect）：本地→直选源→进源模式+落源首页+目录/
//     持久化双写→切回本地→（第二轮）再选源→切回本地。
//   shots：= geom 别名（仅实拍核图用，目录不同）。
void ShellWindow::runTb21Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_TB21_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-tb21-rig/shots"));
    QDir().mkpath(dir);
    qInfo().noquote() << QStringLiteral("[tb21] driver start %1 -> %2").arg(mode, dir);

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("[tb21] CHECK %1 = %2%3")
            .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                 detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail));
    };
    // 整窗 in-app grab（offscreen DPR=1，图像坐标=逻辑坐标）
    const auto windowGrab = [this]() {
        QApplication::processEvents();
        return grab().toImage();
    };
    // 行特写：侧栏横幅全宽裁剪（切换行 ±8px 上下文）。
    // 注意：singleShot 回调晚于本函数栈帧，全部捕获按值（几何同纪律）
    const auto shotRow = [this, windowGrab, dir](const QString &tag) {
        const QImage img = windowGrab();
        const QPoint side = m_sidebar->mapTo(this, QPoint(0, 0));
        const int rowTop = m_sourceBox->mapTo(this, QPoint(0, 0)).y();
        const int rowBottom = m_modeToggle->mapTo(this, QPoint(0, 0)).y()
            + m_modeToggle->height();
        const QRect crop(side.x() + 4, rowTop - 8, m_sidebar->width() - 8,
                         rowBottom - rowTop + 16);
        if (img.copy(crop).save(dir + QStringLiteral("/tb21-row-%1.png").arg(tag)))
            qInfo() << "[tb21] shot row" << tag;
        else
            qWarning() << "[tb21] shot FAILED" << tag;
    };

    const bool restoring = mode == QLatin1String("restored") || mode == QLatin1String("local-selected");
    if (mode == QLatin1String("empty") || mode == QLatin1String("unselected")
        || mode == QLatin1String("settings") || restoring) {
        auto *poll = new QTimer(this);
        auto *catalog = SourceCatalog::instance();
        auto *cfg = Config::instance();
        connect(poll, &QTimer::timeout, this, [=, this, tries = 0]() mutable {
            if (++tries < 100 && (!catalog->ready()
                || (mode != QLatin1String("empty") && m_sourceBox->count() == 0)))
                return;
            poll->stop();
            poll->deleteLater();
            bool passed = true;
            const auto expect = [&](const QString &name, bool ok) {
                check(name, ok);
                passed &= ok;
            };
            expect("catalog-loaded", catalog->ready());
            if (!restoring) {
                expect("local-default", m_localMode && cfg->libraryMode() == QLatin1String("local")
                       && m_pages->currentWidget() == m_localContainer);
                expect("no-implicit-source", cfg->musicSourceId().isEmpty()
                       && catalog->currentSourceId().isEmpty()
                       && MusicApiService::instance()->songSource() == -1
                       && m_sourceBox->currentIndex() == -1);
                expect("selector-enabled-with-options",
                       m_sourceBox->isEnabled() == (mode != QLatin1String("empty")));
                expect("toggle-disabled", !m_modeToggle->isEnabled());
                const auto depth = m_backHist.size();
                toggleLibraryMode();
                expect("toggle-no-op", m_localMode && m_backHist.size() == depth);
            }
            if (mode == QLatin1String("empty")) {
                expect("no-rows", m_sourceBox->count() == 0);
            } else {
                if (mode == QLatin1String("settings")) {
                    m_settings->showSection(2);
                    auto *box = m_settings->findChild<QWComboBox *>(QStringLiteral("defaultMusicSource"));
                    expect("settings-no-implicit-source", box && box->currentIndex() == -1);
                    if (box)
                        emit box->activated(box->count() - 1);
                    expect("settings-sync", box && box->currentData() == m_sourceBox->currentData());
                } else if (mode == QLatin1String("unselected")) {
                    const QString id = m_sourceBox->itemData(m_sourceBox->count() - 1).toString();
                    cfg->applySnapshot({{QStringLiteral("libraryMode"), QStringLiteral("source")}});
                    expect("wait-for-valid-source", m_localMode && !m_modeToggle->isEnabled());
                    cfg->applySnapshot({{QStringLiteral("musicSourceId"), id}});
                }
                const QString id = cfg->musicSourceId();
                expect("restored-source", catalog->isEnabled(id)
                       && catalog->currentSourceId() == id && m_sourceBox->currentData().toString() == id
                       && MusicApiService::instance()->songSource() > 0);
                if (mode == QLatin1String("settings") || mode == QLatin1String("local-selected")) {
                    expect("local-with-source", m_localMode && m_modeToggle->isEnabled()
                           && cfg->libraryMode() == QLatin1String("local")
                           && m_pages->currentWidget() == m_localContainer);
                } else {
                    expect("restored-source-nav", !m_localMode && m_modeToggle->isEnabled()
                           && m_navList->count() > 0 && m_pages->currentWidget() == m_home);
                    expect("plain-home-title", m_breadcrumb->text() == QStringLiteral("首页"));
                }
            }
            QApplication::exit(passed ? 0 : 1);
        });
        poll->start(100);
        return;
    }

    if (mode == QLatin1String("switch")) {
        // ── 本地模式选源端到端（音乐源选择器③）──
        QTimer::singleShot(3200, this, [this, check, dir, windowGrab] {
            auto poll = new QTimer(this);
            int waited = 0;
            connect(poll, &QTimer::timeout, this, [=, this]() mutable {
                waited += 400;
                if (m_sourceBox->count() == 0 && waited < 10000)
                    return;
                poll->stop();
                poll->deleteLater();
                if (m_sourceBox->count() == 0) {
                    check("sw-catalog-ready", false,
                          QStringLiteral("combo empty after %1ms").arg(waited));
                    QApplication::quit();
                    return;
                }
                check("sw-catalog-ready", true,
                      QStringLiteral("rows=%1").arg(m_sourceBox->count()));
                // A 上次处于源模式时先切回本地。
                if (!m_localMode)
                    toggleLibraryMode();
                QTimer::singleShot(600, this, [this, check, dir, windowGrab] {
                    const int localIdx = m_pages->indexOf(m_localContainer);
                    check("sw-enter-local", m_localMode);
                    check("sw-local-page", m_pages->currentIndex() == localIdx,
                          QStringLiteral("page=%1 localIdx=%2")
                              .arg(QString::number(m_pages->currentIndex()),
                                   QString::number(localIdx)));
                    // 音乐源选择器③ 核心断言：本地模式选择器可用（原 setEnabled(false) 已除）
                    check("sw-combo-enabled-in-local", m_sourceBox->isEnabled());
                    check("sw-account-hidden", !m_accountRow->isVisible());
                    // B 本地模式直选源（combo activated 真链路=用户同一路径）
                    QString idA;
                    const QVariantList sources = SourceCatalog::instance()->sources();
                    for (const QVariant &entry : sources) {
                        const QVariantMap info = entry.toMap();
                        if (info.value(QStringLiteral("enabled")).toBool()
                            && !info.value(QStringLiteral("id")).toString().isEmpty()) {
                            idA = info.value(QStringLiteral("id")).toString();
                            break;
                        }
                    }
                    const int idxA = idA.isEmpty() ? -1 : m_sourceBox->findData(idA);
                    check("sw-combo-has-source", idxA >= 0, idA);
                    if (idxA < 0) {
                        QApplication::quit();
                        return;
                    }
                    emit m_sourceBox->activated(idxA);
                    QTimer::singleShot(900, this, [this, check, dir, idA, windowGrab] {
                        const int localIdx = m_pages->indexOf(m_localContainer);
                        check("swA-exit-local", !m_localMode);
                        check("swA-catalog-current",
                              SourceCatalog::instance()->currentSourceId() == idA,
                              QStringLiteral("cur=%1 want=%2")
                                  .arg(SourceCatalog::instance()->currentSourceId(), idA));
                        check("swA-config-persist",
                              Config::instance()->musicSourceId() == idA,
                              QStringLiteral("cfg=%1 want=%2")
                                  .arg(Config::instance()->musicSourceId(), idA));
                        const int homeIdx = m_pages->indexOf(m_home);
                        check("swA-source-home", m_pages->currentIndex() == homeIdx,
                              QStringLiteral("page=%1 homeIdx=%2")
                                  .arg(QString::number(m_pages->currentIndex()),
                                       QString::number(homeIdx)));
                        const QString bcA = m_breadcrumb->text();
                        check("swA-breadcrumb-switched", bcA == QStringLiteral("首页"), bcA);
                        check("swA-account-visible", m_accountRow->isVisible());
                        check("swA-combo-selects",
                              m_sourceBox->currentData().toString() == idA,
                              m_sourceBox->currentData().toString());
                        windowGrab().save(dir + QStringLiteral("/tb21-2-source-home.png"));
                        // C 切回本地（切换钮同路径）
                        toggleLibraryMode();
                        QTimer::singleShot(600, this, [this, check, dir, idA,
                                                       windowGrab] {
                            const int localIdx = m_pages->indexOf(m_localContainer);
                            check("swA-back-local", m_localMode);
                            check("swA-back-page", m_pages->currentIndex() == localIdx,
                                  QStringLiteral("page=%1 localIdx=%2")
                                      .arg(QString::number(m_pages->currentIndex()),
                                           QString::number(localIdx)));
                            check("swA-back-combo-enabled", m_sourceBox->isEnabled());
                            // D 第二轮：换一个源再走一遍（无第二源则同源重放——
                            // 同一 ID 不触发目录变更，只验模式链）
                            QString idB = idA;
                            const QVariantList sources =
                                SourceCatalog::instance()->sources();
                            for (const QVariant &entry : sources) {
                                const QVariantMap info = entry.toMap();
                                const QString id =
                                    info.value(QStringLiteral("id")).toString();
                                if (info.value(QStringLiteral("enabled")).toBool()
                                    && !id.isEmpty() && id != idA) {
                                    idB = id;
                                    break;
                                }
                            }
                            const bool differentSource = idB != idA;
                            const int idxB = m_sourceBox->findData(idB);
                            check("swB-combo-has-source", idxB >= 0,
                                  QStringLiteral("%1 (different=%2)")
                                      .arg(idB, differentSource
                                                      ? QStringLiteral("true")
                                                      : QStringLiteral("false")));
                            if (idxB >= 0)
                                emit m_sourceBox->activated(idxB);
                            QTimer::singleShot(900, this, [this, check, dir, idB,
                                                           differentSource,
                                                           windowGrab] {
                                const int homeIdx = m_pages->indexOf(m_home);
                                check("swB-exit-local", !m_localMode);
                                if (differentSource) {
                                    check("swB-catalog-current",
                                          SourceCatalog::instance()->currentSourceId()
                                              == idB,
                                          QStringLiteral("cur=%1 want=%2")
                                              .arg(SourceCatalog::instance()
                                                       ->currentSourceId(),
                                                   idB));
                                    const QString bcB = m_breadcrumb->text();
                                    check("swB-breadcrumb-switched", bcB == QStringLiteral("首页"), bcB);
                                } else {
                                    // 同源重放：目录写早退，只验模式/页面链
                                    check("swB-sameid-mode-chain",
                                          !m_localMode
                                              && m_pages->currentIndex() == homeIdx,
                                          QStringLiteral("local=%1 page=%2 home=%3")
                                              .arg(m_localMode
                                                       ? QStringLiteral("true")
                                                       : QStringLiteral("false"),
                                                   QString::number(
                                                       m_pages->currentIndex()),
                                                   QString::number(homeIdx)));
                                }
                                check("swB-source-home",
                                      m_pages->currentIndex() == homeIdx,
                                      QStringLiteral("page=%1 home=%2")
                                          .arg(QString::number(
                                                   m_pages->currentIndex()),
                                               QString::number(homeIdx)));
                                // E 终态切回本地并留档
                                toggleLibraryMode();
                                QTimer::singleShot(600, this, [this, check, dir,
                                                               windowGrab] {
                                    const int localIdx =
                                        m_pages->indexOf(m_localContainer);
                                    check("sw-final-back-local", m_localMode);
                                    check("sw-final-local-page",
                                          m_pages->currentIndex() == localIdx,
                                          QStringLiteral("page=%1 localIdx=%2")
                                              .arg(QString::number(
                                                       m_pages->currentIndex()),
                                                   QString::number(localIdx)));
                                    windowGrab().save(
                                        dir + QStringLiteral("/tb21-3-back-local.png"));
                                    QTimer::singleShot(300, this,
                                                       [] { QApplication::quit(); });
                                });
                            });
                        });
                    });
                });
            });
            poll->start(400);
        });
        return;
    }

    // ── geom / shots（别名）：一致性量测×深浅 + 行特写 ──
    QTimer::singleShot(3200, this, [this, check, dir, windowGrab, shotRow] {
        auto poll = new QTimer(this);
        int waited = 0;
        connect(poll, &QTimer::timeout, this, [=, this]() mutable {
            waited += 400;
            if (m_sourceBox->count() == 0 && waited < 10000)
                return;
            poll->stop();
            poll->deleteLater();

            // 量测（每主题一遍）：高度/居中/blend 像素采样（左上+右下内缩 5px）
            const auto measure = [this, dir, shotRow, windowGrab](const QString &theme) {
                const QImage img = windowGrab();
                const QRect comboR(m_sourceBox->mapTo(this, QPoint(0, 0)),
                                   m_sourceBox->size());
                const QRect toggleR(m_modeToggle->mapTo(this, QPoint(0, 0)),
                                    m_modeToggle->size());
                const auto *palette = QWTheme::instance();
                const auto overlay = palette->color(QWTheme::Role::Hover);
                const auto side = palette->color(QWTheme::Role::SideBg);
                QImage swatch(1, 1, QImage::Format_ARGB32_Premultiplied);
                swatch.fill(side);
                QPainter(&swatch).fillRect(swatch.rect(), overlay);
                const QColor blend = swatch.pixelColor(0, 0);
                const QColor c1 = img.pixelColor(comboR.left() + 5, comboR.top() + 5);
                const QColor c2 = img.pixelColor(comboR.right() - 5, comboR.bottom() - 5);
                const QColor t1 = img.pixelColor(toggleR.left() + 5, toggleR.top() + 5);
                const QColor t2 = img.pixelColor(toggleR.right() - 5, toggleR.bottom() - 5);
                const auto dch = [](const QColor &a, const QColor &b) {
                    return qMax(qAbs(a.red() - b.red()),
                                qMax(qAbs(a.green() - b.green()),
                                     qAbs(a.blue() - b.blue())));
                };
                qInfo().noquote() << QStringLiteral(
                    "[tb21] MEASURE theme=%1 comboH=%2 toggleH=%3 comboY=%4 toggleY=%5 "
                    "comboW=%6 toggleW=%7 comboEnabled=%8 localMode=%9 "
                    "d(cTL,blend)=%10 d(cBR,blend)=%11 d(tTL,blend)=%12 "
                    "d(tBR,blend)=%13 d(cTL,tTL)=%14 d(cBR,tBR)=%15")
                    .arg(theme)
                    .arg(QString::number(m_sourceBox->height()),
                         QString::number(m_modeToggle->height()),
                         QString::number(comboR.y()), QString::number(toggleR.y()),
                         QString::number(comboR.width()),
                         QString::number(toggleR.width()),
                         m_sourceBox->isEnabled() ? QStringLiteral("1")
                                                  : QStringLiteral("0"),
                         m_localMode ? QStringLiteral("1") : QStringLiteral("0"))
                    .arg(QString::number(dch(c1, blend)),
                         QString::number(dch(c2, blend)),
                         QString::number(dch(t1, blend)),
                         QString::number(dch(t2, blend)),
                         QString::number(dch(c1, t1)),
                         QString::number(dch(c2, t2)));
                shotRow(theme);
                m_searchInput->clearFocus();
                const QPoint sample = m_searchInput->mapTo(this, QPoint(m_searchInput->width() - 12, 10));
                const auto idle = windowGrab().pixelColor(sample);
                m_searchInput->setFocus();
                const auto active = windowGrab().pixelColor(sample);
                m_searchInput->clearFocus();
                return QStringList{QString::number(m_sourceBox->height()),
                                   QString::number(m_modeToggle->height()),
                                   QString::number(comboR.y()),
                                   QString::number(toggleR.y()),
                                   QString::number(dch(c1, blend)),
                                   QString::number(dch(c2, blend)),
                                   QString::number(dch(t1, blend)),
                                   QString::number(dch(t2, blend)),
                                   QString::number(dch(c1, t1)),
                                   QString::number(dch(c2, t2)),
                                   QString::number(dch(idle, blend)),
                                   QString::number(dch(active, palette->color(QWTheme::Role::WindowBg)))};
            };

            const bool initialDark = QWTheme::instance()->dark();
            const QStringList d = measure(initialDark ? QStringLiteral("dark")
                                                      : QStringLiteral("light"));
            QWTheme::instance()->setDark(!initialDark);
            QTimer::singleShot(700, this, [this, check, measure, d, initialDark] {
                const QStringList l = measure(initialDark ? QStringLiteral("light")
                                                          : QStringLiteral("dark"));
                // 断言（深浅同口径）：
                // ①高度同源：选择器==切换钮==30（侧栏
                //   36/32 曾回归——本断言常驻防漂移）
                // ②行内垂直居中：两件 y 相等（36 行内 30/30 居中 y=3）
                // ③底色 token：两件静息采样点逐通道 ≤2 == blend（深浅两套）
                // ④底色同源：选择器 vs 切换钮采样点逐通道 ≤2
                const auto maxOf = [](const QStringList &v, const QList<int> &idx) {
                    int m = -1;
                    for (const int i : idx)
                        m = qMax(m, v.value(i).toInt());
                    return m;
                };
                check("tb21-height-parity",
                      d[0] == d[1] && l[0] == l[1],
                      QStringLiteral("dark %1/%2 light %3/%4")
                          .arg(d[0], d[1], l[0], l[1]));
                check("tb21-height-30",
                      d[0].toInt() == 30 && d[1].toInt() == 30
                          && l[0].toInt() == 30 && l[1].toInt() == 30,
                      QStringLiteral("dark %1/%2 light %3/%4")
                          .arg(d[0], d[1], l[0], l[1]));
                check("tb21-row-centered",
                      d[2] == d[3] && l[2] == l[3],
                      QStringLiteral("dark y %1/%2 light y %3/%4")
                          .arg(d[2], d[3], l[2], l[3]));
                check("tb21-fill-token-blend",
                      maxOf(d, {4, 5, 6, 7}) <= 2 && maxOf(l, {4, 5, 6, 7}) <= 2,
                      QStringLiteral("dark d=%1/%2/%3/%4 light d=%5/%6/%7/%8 "
                                     "(vs blend, ≤2)")
                          .arg(d[4], d[5], d[6], d[7], l[4], l[5], l[6], l[7]));
                check("tb21-search-focus-fill",
                      maxOf(d, {10, 11}) <= 2 && maxOf(l, {10, 11}) <= 2,
                      QStringLiteral("idle/focus %1/%2 %3/%4").arg(d[10], d[11], l[10], l[11]));
                check("tb21-fill-parity",
                      d[8].toInt() <= 2 && d[9].toInt() <= 2
                          && l[8].toInt() <= 2 && l[9].toInt() <= 2,
                      QStringLiteral("dark d=%1/%2 light d=%3/%4 (combo vs toggle, ≤2)")
                          .arg(d[8], d[9], l[8], l[9]));
                // ⑤modeToggle 系图标钮回归方（QSS min-width 退役锚）：全部
                //   objectName=modeToggle 的按钮宽==高（侧栏切换钮 30、顶栏系
                //   28）——QSS 尺寸约束再越权顶宽时此处先红
                const QList<QPushButton *> modeToggles =
                    findChildren<QPushButton *>();
                int squareTotal = 0, squareBad = 0;
                QString squareDetail;
                for (const QPushButton *btn : modeToggles) {
                    if (btn->objectName() != QLatin1String("modeToggle"))
                        continue;
                    ++squareTotal;
                    if (btn->width() != btn->height()) {
                        ++squareBad;
                        squareDetail += QStringLiteral(" %1x%2(%3)")
                            .arg(QString::number(btn->width()),
                                 QString::number(btn->height()), btn->objectName());
                    }
                }
                check("tb21-iconbtn-square",
                      squareTotal >= 2 && squareBad == 0,
                      QStringLiteral("total=%1 bad=%2%3")
                          .arg(QString::number(squareTotal),
                               QString::number(squareBad), squareDetail));
                QWTheme::instance()->setDark(initialDark);   // 还原
                QTimer::singleShot(400, this, [] { QApplication::quit(); });
            });
        });
        poll->start(400);
    });
}

// ─────────────────────────── 验收驱动 ───────────────────────────

// WANMUSIC_NA25_DRIVER=assert|shots（[:目录]，默认 /Users/Shared/wanmusic-na25-shots）
// ——侧栏激活 tab 样式重定义。
// 取色裁判 = 侧栏容器 grab（半透明胶囊需要不透明底合成；透明 navList 单独
// grab 无底可叠——图标的 navList grab 只作哈希不作取色），行 rect 自
// viewport mapTo 宿主再按 DPR 缩放。assert 六层×深浅×主侧栏/设置侧栏：
//   ① 激活行胶囊底 = Press 合成色（行 rect 直方图众数；Press 半透明中性——
//      合成后红主导性 r−max(g,b)≈−2，旧 AccentSoft 彩胶囊同点 ≈+24，混写即
//      暴露）
//   ② 激活行图标墨 = Accent（图标列最大离底像素 ≈ Accent 不透明原色且红主
//      导≥60——Ink2 灰墨红主导≈0，delegate 选中分支漏写即 FAIL）
//   ③ 激活行文字墨 = 普通 Ink（文字列最大离底像素 ≈ Ink 且非红主导——旧
//      Accent 彩字即 FAIL）
//   ④ 非激活行 = 透明底（众数=有效基底，自校准不猜容器底）+ 图标与文字 Ink 合成
//      墨（非激活/常态不变项旁证）
//   ⑤ 悬停行垫 = Hover 合成色（真光标落位合成——Qt 6.12 :hover 由平台光标
//      位置合成，播放条按钮同法）
//   ⑥ QSS 规则文本在场：selected = Press 底 + Ink 字 + 无 font-weight（旧
//      AccentSoft 底/Accent 字/加粗一并退役）
//   底部组（同一 QSS 作用于 QWNavList）随 currentRow 有无跑全量或非激活旁
//   证；shots = 主侧栏整列 grab（含底部组+登录行）+ 设置侧栏纵条裁剪 ×
//   {深,浅} 四张（终态还原深色）。
void ShellWindow::runNa25Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_NA25_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-na25-shots"));
    QDir().mkpath(dir);
    qInfo().noquote() << QStringLiteral("[na25] driver start %1 -> %2").arg(mode, dir);

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("[na25] CHECK %1 = %2%3")
            .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                 detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail));
    };
    const auto waitMs = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    // 半透明 token 合成到不透明基底（下拉菜单 sampleRowColor 同法）
    const auto over = [](const QColor &fg, const QColor &bg) {
        const qreal a = fg.alphaF();
        return QColor(int(fg.red() * a + bg.red() * (1 - a)),
                      int(fg.green() * a + bg.green() * (1 - a)),
                      int(fg.blue() * a + bg.blue() * (1 - a)));
    };
    // 红主导性 r−max(g,b)：Accent 深+150/浅+137；Ink/Ink2/Press 合成 ≈0/负
    const auto redDom = [](const QColor &c) {
        return c.red() - qMax(c.green(), c.blue());
    };

    if (mode == QLatin1String("assert")) {
        // —— 取色器：行 rect viewport→宿主坐标 + DPR 缩放；众数=底、最大
        //    离底=墨芯（AA 下最接近纯 token 墨的像素，对比度直方图同思路）——
        const auto grabImg = [](QWidget *host) {
            return host->grab().toImage().convertToFormat(QImage::Format_ARGB32);
        };
        const auto dprRect = [](const QImage &img, const QRect &r) {
            const qreal d = img.devicePixelRatio();
            return QRect(int(r.x() * d), int(r.y() * d),
                         int(r.width() * d), int(r.height() * d));
        };
        const auto rowRect = [](QWNavList *list, QWidget *host, int row) {
            const QListWidgetItem *it = list->item(row);
            const QRect r = it ? list->visualItemRect(it) : QRect();
            return QRect(list->viewport()->mapTo(host, r.topLeft()), r.size());
        };
        const auto regionMode = [](const QImage &img, const QRect &rIn) {
            const QRect r = rIn.intersected(img.rect());
            QHash<QRgb, int> hist;
            for (int y = r.top(); y <= r.bottom(); ++y) {
                const QRgb *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
                for (int x = r.left(); x <= r.right(); ++x)
                    ++hist[line[x]];
            }
            QRgb best = 0;
            int bestN = -1;
            for (auto it = hist.cbegin(); it != hist.cend(); ++it)
                if (it.value() > bestN) { bestN = it.value(); best = it.key(); }
            return QColor(best);
        };
        const auto inkCore = [](const QImage &img, const QRect &rIn, const QColor &bg) {
            const QRect r = rIn.intersected(img.rect());
            QColor best;
            int bestD = -1;
            for (int y = r.top(); y <= r.bottom(); ++y) {
                for (int x = r.left(); x <= r.right(); ++x) {
                    const QColor c = img.pixelColor(x, y);
                    const int d = qAbs(c.red() - bg.red()) + qAbs(c.green() - bg.green())
                                  + qAbs(c.blue() - bg.blue());
                    if (d > bestD) { bestD = d; best = c; }
                }
            }
            return best;
        };
        const auto nearEnough = [](const QColor &a, const QColor &b, int tol) {
            return qAbs(a.red() - b.red()) <= tol
                && qAbs(a.green() - b.green()) <= tol
                && qAbs(a.blue() - b.blue()) <= tol;
        };
        // 单列表断言（icon 列 [左+10, +34) 覆盖委托 17/15px 字形 @ 左距 12
        // （QWNavDelegate kIconLeft，匿名空间类不可直引——字面同源注释）；
        // 文字列 [左+40, 右−4) 与 iconNav 缩进同源）。侧栏选中态顶层 lambda 按值
        // 捕获进 deferred singleShot——本驱动不复制播放条按钮 grabAt 的 [&] 写法。
        const auto assertList = [=, this](QWNavList *list, QWidget *host, const QString &tag,
                                    bool withHover, bool hasSel, int selRow, int nrmRow) {
            if (!list || !host || list->count() < 2) {
                check(tag + "-rows-ready", false);
                return;
            }
            const QImage img = grabImg(host);
            const QColor base = regionMode(img, dprRect(img, rowRect(list, host, nrmRow)));
            const QColor press = QWTheme::instance()->color(QWTheme::Role::Press);
            const QColor hover = QWTheme::instance()->color(QWTheme::Role::Hover);
            const QColor accent = QWTheme::instance()->color(QWTheme::Role::Accent);
            const QColor ink = QWTheme::instance()->color(QWTheme::Role::Ink);
            if (hasSel) {
                const QRect selR = dprRect(img, rowRect(list, host, selRow));
                const QColor selMode = regionMode(img, selR);
                // ① 激活胶囊底 = Press 半透明中性（无 Accent 通道）
                check(tag + "-selected-bg-press-neutral",
                      nearEnough(selMode, over(press, base), 6) && redDom(selMode) <= 12,
                      QStringLiteral("got=%1 want=%2 redDom=%3")
                          .arg(selMode.name(), over(press, base).name())
                          .arg(redDom(selMode)));
                // ② 激活图标墨 = Accent（红主导强特征）
                const QRect iconSel(selR.left() + 10, selR.top() + 2, 24,
                                    qMax(6, selR.height() - 4));
                const QColor iconInk = inkCore(img, iconSel, selMode);
                check(tag + "-selected-icon-accent",
                      nearEnough(iconInk, accent, 40) && redDom(iconInk) >= 60,
                      QStringLiteral("got=%1 want=%2 redDom=%3")
                          .arg(iconInk.name(), accent.name()).arg(redDom(iconInk)));
                // ③ 激活文字墨 = 普通 Ink（非红主导=不再彩字）
                const QRect textSel(selR.left() + 40, selR.top() + 2,
                                    qMax(6, selR.width() - 44),
                                    qMax(6, selR.height() - 4));
                const QColor txtInk = inkCore(img, textSel, selMode);
                check(tag + "-selected-text-ink",
                      nearEnough(txtInk, ink, 40) && redDom(txtInk) <= 20,
                      QStringLiteral("got=%1 want=%2 redDom=%3")
                          .arg(txtInk.name(), ink.name()).arg(redDom(txtInk)));
            }
            // ④ 非激活行 = 基底透明 + 图标与文字 Ink（不变项旁证）
            const QRect nrmR = dprRect(img, rowRect(list, host, nrmRow));
            const QRect iconNrm(nrmR.left() + 10, nrmR.top() + 2, 24,
                                qMax(6, nrmR.height() - 4));
            const QColor iconNrmInk = inkCore(img, iconNrm, base);
            const QColor textNrmInk = inkCore(img, nrmR.adjusted(40, 2, -4, -2), base);
            check(tag + "-normal-row-ink",
                  nearEnough(iconNrmInk, ink, 40) && nearEnough(textNrmInk, ink, 40)
                  && redDom(iconNrmInk) <= 20,
                  QStringLiteral("got=%1 want=%2 redDom=%3")
                      .arg(iconNrmInk.name(), ink.name())
                      .arg(redDom(iconNrmInk)));
            // ⑤ 悬停垫 = Hover（真光标落位 + 视图 HoverMove 合成；仅主侧栏跑
            //    ——设置侧栏同 QSS）。实测（na25-assert2 诊断轮）：offscreen 下
            //    Qt6.12 平台光标合成对 QAbstractItemView 视口不派发（WA_Under
            //    Mouse=0，indexAt 已中行）——播放条按钮/封面的钮/封面料件走 QWidget
            //    合成路径可用，item view 悬停索引须显式 HoverMove 进视口
            //    （QAbstractItemView::viewportEvent 悬停索引更新路径）。
            if (withHover) {
                QCursor::setPos(host->mapToGlobal(rowRect(list, host, nrmRow).center()));
                QApplication::processEvents();
                waitMs(80);
                QApplication::processEvents();
                const QPoint vpPos
                    = list->viewport()->mapFrom(host, rowRect(list, host, nrmRow).center());
                QHoverEvent hv(QEvent::HoverMove, vpPos, vpPos);
                QApplication::sendEvent(list->viewport(), &hv);
                QApplication::processEvents();
                waitMs(40);
                QApplication::processEvents();
                const QColor hMode = regionMode(grabImg(host), nrmR);
                const QModelIndex hIdx = list->indexAt(vpPos);
                check(tag + "-hover-pad-hover-token",
                      nearEnough(hMode, over(hover, base), 6),
                      QStringLiteral("got=%1 want=%2 vp=%3,%4 row=%5")
                          .arg(hMode.name(), over(hover, base).name())
                          .arg(vpPos.x()).arg(vpPos.y()).arg(hIdx.row()));
                // 悬停撤场（合成悬停无平台离场事件——不撤则垫滞留行1，次轮
                // 主题的基底取样即被污染）
                QHoverEvent hl(QEvent::HoverLeave, QPointF(-1, -1), vpPos);
                QApplication::sendEvent(list->viewport(), &hl);
                QApplication::processEvents();
                waitMs(40);
                QApplication::processEvents();
                // 离场：光标停主侧栏底部空白（后续设置页取色不受悬停污染）
                QCursor::setPos(m_sidebar->mapToGlobal(
                    QPoint(4, m_sidebar->height() - 6)));
                QApplication::processEvents();
                waitMs(60);
                QApplication::processEvents();
            }
        };
        // 单主题轮（主侧栏+设置侧栏+底部组+QSS 文本）——按值捕获进 deferred
        const auto runPhase = [=, this](const QString &theme) {
            assertList(m_navList, m_sidebar, QStringLiteral("main-") + theme,
                       true, true, 0, 1);
            assertList(m_settings ? m_settings->navList() : nullptr, m_settings,
                       QStringLiteral("settings-") + theme, false, true, 0, 1);
            if (m_bottomNav && m_bottomNav->count() >= 1) {
                const int cur = m_bottomNav->currentRow();
                if (cur >= 0)
                    assertList(m_bottomNav, m_sidebar, QStringLiteral("bottom-") + theme,
                               false, true, cur, cur == 0 ? 1 : 0);
                else
                    assertList(m_bottomNav, m_sidebar, QStringLiteral("bottom-") + theme,
                               false, false, -1, 0);
            }
            const QString want = QStringLiteral(
                "QListWidget#navList::item:selected { background: %1; color: %2; } ")
                .arg(QWTheme::instance()->colorName(QWTheme::Role::Press),
                     QWTheme::instance()->colorName(QWTheme::Role::Ink));
            const QString stale = QStringLiteral("navList::item:selected { background: %1")
                .arg(QWTheme::instance()->colorName(QWTheme::Role::AccentSoft));
            check(QStringLiteral("qss-selected-rule-%1").arg(theme),
                  this->styleSheet().contains(want)
                      && !this->styleSheet().contains(stale),
                  QStringLiteral("want=%1").arg(want.trimmed()));
        };

        auto poll = new QTimer(this);
        int waited = 0;
        connect(poll, &QTimer::timeout, this, [=, this]() mutable {
            waited += 400;
            if (m_navList->count() < 2 && waited < 8000)
                return;
            poll->stop();
            poll->deleteLater();
            openSettingsView(0);
            QTimer::singleShot(600, this, [this, runPhase] {
                runPhase(QStringLiteral("dark"));
                QWTheme::instance()->setDark(false);
                QTimer::singleShot(600, this, [this, runPhase] {
                    runPhase(QStringLiteral("light"));
                    QWTheme::instance()->setDark(true);
                    QTimer::singleShot(600, this, [this, runPhase] {
                        qInfo().noquote() << QStringLiteral("[na25] assert sequence done");
                        QTimer::singleShot(300, this, [] { QApplication::quit(); });
                    });
                });
            });
        });
        poll->start(400);
        return;
    }

    if (mode == QLatin1String("shots")) {
        QTimer::singleShot(4200, this, [this, dir] {
            resize(1140, 900);
            QApplication::processEvents();
            // 深色：主侧栏整列（含底部组+登录行，主视图在场拍）
            m_sidebar->grab().toImage().save(
                dir + QStringLiteral("/na25-sidebar-dark.png"));
            // 设置侧栏：先开视图再拍（m_settings 在 root stack 未开时无有效
            // 布局——首拍即空图，图标 shots 同法先 openSettingsView）
            openSettingsView(0);
            QTimer::singleShot(700, this, [this, dir] {
                if (m_settings) {
                    const QImage setImg = m_settings->grab().toImage();
                    setImg.copy(0, 0, qMin(230, setImg.width()), setImg.height())
                        .save(dir + QStringLiteral("/na25-settings-side-dark.png"));
                }
                // 浅色一轮（token 墨随主题重绘）
                QWTheme::instance()->setDark(false);
                QTimer::singleShot(700, this, [this, dir] {
                    QApplication::processEvents();
                    if (m_settings) {
                        const QImage setImg = m_settings->grab().toImage();
                        setImg.copy(0, 0, qMin(230, setImg.width()), setImg.height())
                            .save(dir + QStringLiteral("/na25-settings-side-light.png"));
                    }
                    closeSettingsView();
                    QTimer::singleShot(400, this, [this, dir] {
                        m_sidebar->grab().toImage().save(
                            dir + QStringLiteral("/na25-sidebar-light.png"));
                        QWTheme::instance()->setDark(true);
                        qInfo().noquote() << QStringLiteral("[na25] shots done");
                        QTimer::singleShot(400, this,
                                           [] { QApplication::quit(); });
                    });
                });
            });
        });
        return;
    }
    qWarning().noquote() << QStringLiteral("[na25] unknown mode %1").arg(mode);
}
