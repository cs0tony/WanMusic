// SPDX-License-Identifier: Apache-2.0
#include "tests/SourceFixture.h"
#include "Checks.h"
#include "api/MusicApiService.h"
#include "cpp/QueueModel.h"
#include "cpp/module/StreamCacheManager.h"
#include "cpp/ipc/IpcClient.h"
#include <QLocalSocket>
#include "cpp/audio/AudioEngine.h"
#include "cpp/playback/Playback.h"
#include "widgets/Config.h"
#include "widgets/Style.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWElidedLabel.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWPopup.h"
#include "widgets/controls/QWSliders.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWToolTip.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/pages/CloudPlaylists.h"
#include "widgets/pages/MusicInfoDialog.h"
#include "widgets/pages/PageKit.h"
#include "widgets/pages/SongListView.h"
#include "widgets/pages/settings/PluginCenterPage.h"
#include "widgets/pages/settings/SettingsPage.h"
#include "widgets/shell/ShellWindow.h"
#include "widgets/AppSettings.h"
#include "../Cache100.inc"
#include "../Spin89.inc"
#include "../Prefs99.inc"
#include "../Comm95.inc"

// ─────────────────────────── 验收驱动 ───────────────────────────

void ShellWindow::runB4Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_B4_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-b4-shots"));
    qInfo() << "[b4] driver start" << mode << dir;
    if (mode == "prefs99" || mode == "prefs99read") {
        QTimer::singleShot(800, this, [this, dir, mode] {
            openSettingsView();
            checkPrefs99(m_settings, dir, mode == "prefs99read");
            QTimer::singleShot(450, this, [] { QApplication::quit(); });
        });
        return;
    }
    if (mode == "spin89") {
        QTimer::singleShot(500, this, [this, dir] {
            checkSpin89(this, dir);
            QApplication::quit();
        });
        return;
    }

    const auto shot = [this, dir](const QString &name) {
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        if (grab().save(path))
            qInfo() << "[b4] shot" << name;
        else
            qWarning() << "[b4] shot FAILED" << path;
    };

    if (mode == QLatin1String("shots")) {
        // 设置页 8 分区逐个截图（插件中心起含界面分区，序 1）+ 插件中心两子面板。
        // 导航：设置视图为窗口级根栈视图。
        QTimer::singleShot(2500, this, [this, shot] {
            openSettingsView();
            for (int section = 0; section < 8; ++section) {
                QTimer::singleShot(section * 900, this, [this, section] {
                    m_settings->showSection(section);
                });
                QTimer::singleShot(section * 900 + 450, this,
                                   [shot, section] { shot(QStringLiteral("settings-%1").arg(section)); });
            }
            // 插件中心子面板：社区 tab（默认搜索一次；GitHub 回包可能 >2s，
            // 截图留 6.5s 等列表落地）
            QTimer::singleShot(8 * 900 + 200, this, [this, shot] {
                m_settings->showSection(5);
                // 拿到插件中心页（SettingsPage 内嵌分区栈）→ 直接经页面级 API
                if (auto *center = m_settings->findChild<PluginCenterPage *>())
                    center->showPane(1);
            });
            QTimer::singleShot(8 * 900 + 6800, this,
                               [shot] { shot(QStringLiteral("plugins-community")); });
            QTimer::singleShot(8 * 900 + 7300, this, [] {
                qInfo() << "[b4] shots sequence done";
                QApplication::quit();
            });
        });
        return;
    }

    if (mode == QLatin1String("persist")) {
        // 落盘抽查：write=改三项 → 退出；check=读回并对照 WANMUSIC_B4_CHECK
        const QString check = qEnvironmentVariable("WANMUSIC_B4_CHECK");
        QTimer::singleShot(2500, this, [this, mode, check, shot] {
            Config *cfg = Config::instance();
            if (mode == QLatin1String("persist") && check.isEmpty()) {
                // 写入三项（设置页 UI 同路径：set_xxx 落盘 + IPC 转发）
                cfg->set_trayLeftClickAction(2);
                cfg->set_fadeMs(350);
                cfg->set_volumeStep(11);
                qInfo() << "[b4] persist write done: trayLeftClickAction=2 fadeMs=350 volumeStep=11";
                shot(QStringLiteral("persist-write"));
                QTimer::singleShot(600, this, [] { QApplication::quit(); });
                return;
            }
            // check：WANMUSIC_B4_CHECK="trayLeftClickAction=2;fadeMs=350;volumeStep=11"
            bool allOk = true;
            const QStringList pairs = check.split(QLatin1Char(';'), Qt::SkipEmptyParts);
            for (const QString &pair : pairs) {
                const int eq = pair.indexOf(QLatin1Char('='));
                if (eq <= 0)
                    continue;
                const QString key = pair.left(eq);
                const int want = pair.mid(eq + 1).toInt();
                const QVariant got = cfg->property(key.toLatin1().constData());
                const bool ok = got.isValid() && got.toInt() == want;
                allOk = allOk && ok;
                qInfo().noquote() << QStringLiteral("[b4] persist check %1 want=%2 got=%3 ok=%4")
                                         .arg(key, QString::number(want), got.toString(),
                                              ok ? QStringLiteral("true")
                                                 : QStringLiteral("false"));
            }
            shot(QStringLiteral("persist-check"));
            qInfo() << "[b4] persist check allOk =" << allOk;
            QTimer::singleShot(600, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("b5")) {
        // 插件中心验收：①菜单图标渲染（插件中心扫尾后 glyphIcon 位图路径）②界面分区
        // 深浅切换实时生效（含播放条/设置页自身）③死代码删除后壳全视图
        QTimer::singleShot(2500, this, [this, shot, dir] {
            // ① 真实右键菜单路径：SongListView::openRowMenu 需要数据行，
            //    驱动里用同一条渲染链（QAction::setIcon(QWIcon::glyphIcon)）
            //    弹同款菜单拍渲染证据；单发定时器 900ms 后自动关
            openSettingsView();
            m_settings->showSection(1);
            QMenu menu(this);
            const QColor ink = QWTheme::instance()->color(QWTheme::Role::Ink2);
            menu.addAction(QStringLiteral("播放"), [] {})->setIcon(
                QWIcon::glyphIcon(QStringLiteral("play"), ink, 16));
            menu.addAction(QStringLiteral("下一首播放"), [] {})->setIcon(
                QWIcon::glyphIcon(QStringLiteral("skip-forward"), ink, 16));
            menu.addAction(QStringLiteral("添加到列表"), [] {})->setIcon(
                QWIcon::glyphIcon(QStringLiteral("list-plus"), ink, 16));
            menu.addSeparator();
            menu.addAction(QStringLiteral("歌曲信息"), [] {})->setIcon(
                QWIcon::glyphIcon(QStringLiteral("info"), ink, 16));
            QTimer::singleShot(900, &menu, [&menu, dir] {
                // 菜单已可见：popup 是独立顶层窗口，widget->grab() 拍不到 → 全屏截
                if (QScreen *s = QGuiApplication::primaryScreen())
                    s->grabWindow(0).save(dir + QStringLiteral("/b5-menu.png"));
                menu.close();
            });
            menu.exec(geometry().center());
        });
        QTimer::singleShot(4200, this, [this, shot] {
            shot(QStringLiteral("b5-settings-interface"));
            // ② 深浅切换：当前深色 → 拨浅色（界面分区全局主题项同路径：写
            //    Style.theme + applyStyleTheme 等价的 QWTheme::setDark；主题起
            //    深浅唯一入口=界面分区全局主题 combo）
            QWTheme::instance()->setDark(false);
            QTimer::singleShot(800, this, [shot] { shot(QStringLiteral("b5-theme-light")); });
            QTimer::singleShot(1600, this, [this] { QWTheme::instance()->setDark(true); });
            QTimer::singleShot(2400, this, [shot] { shot(QStringLiteral("b5-theme-dark")); });
            // ③ 壳全视图（首页 + 播放条，删除 MV/死页后的常规视图；导航起回主视图）
            QTimer::singleShot(3200, this, [this] {
                closeSettingsView();
                m_pages->setCurrentIndex(0);
                m_settings->showSection(0);
            });
            QTimer::singleShot(4000, this, [shot] { shot(QStringLiteral("b5-home-view")); });
            QTimer::singleShot(4600, this, [] {
                qInfo() << "[b5] shots done";
                QApplication::quit();
            });
        });
        return;
    }
    qWarning() << "[b4] unknown driver mode" << mode;
}

// ─────────────────────────── 主题：设置主题项重组 ───────────────────────────

// WANMUSIC_ST26_DRIVER=assert|shots|residue（[:目录]，默认
// /Users/Shared/wanmusic-st26-shots）——设置主题设置项重组取证：
//   assert = 分区检查：通用分区无「全局主题」「深色模式」行（逐页 QLabel
//     文本清点），其余项（应用程序/图片缓存）完好旁证；界面分区有
//     「全局主题」combo、无「深色模式」行、「全局字体」完好；combo 切换端到端：
//     深(1)/浅(0)/跟随系统(2) 三态 → QWTheme::isDark 即时翻转 + Style.theme
//     落盘回读（AppSettings Style/theme）+ 主侧栏抓帧哈希深浅必不同且还原。
//     歌曲信息起 boot 即应用持久主题（applyStyleTheme at boot）：fresh home
//     theme=0 → boot 即浅，boot-dark-baseline（编码修前「boot 恒深」缺口）
//     改 boot-follows-style-theme，翻变链改为深→浅顺序（boot 浅为基线）。
//   residue = 用含未知键 darkMode 的 INI 启动，验证 theme=0 的浅色回显及未知键保留。
//   shots = 设置页通用/界面 ×{浅,深} 四张（fresh home boot 即浅=浅拍先行，
//     终态还原 boot 浅）。
void ShellWindow::runSt26Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_ST26_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-st26-shots"));
    QDir().mkpath(dir);
    qInfo().noquote() << QStringLiteral("[st26] driver start %1 -> %2").arg(mode, dir);

    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("[st26] CHECK %1 = %2%3")
            .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                 detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail));
    };
    const auto waitMs = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto grabHash = [](QWidget *w) {
        const QImage img = w->grab().toImage();
        // Qt6 签名：hash(QByteArrayView, Algorithm)（图标同法）
        return QCryptographicHash::hash(
            QByteArrayView(reinterpret_cast<const char *>(img.constBits()),
                           img.sizeInBytes()),
            QCryptographicHash::Md5);
    };
    const auto shot = [this, dir](const QString &name) {
        const QString path = dir + QStringLiteral("/%1.png").arg(name);
        if (grab().save(path))
            qInfo().noquote() << QStringLiteral("[st26] shot %1").arg(name);
        else
            qWarning().noquote() << QStringLiteral("[st26] shot FAILED %1").arg(path);
    };
    // 分区页容器 = SettingsPage 页栈项（SettingsPage 构造序：0 通用 / 1 界面 /
    // 2 播放器 / 3 音频 / 4 快捷键 / 5 插件中心 / 6 关于 / 7 Debug）；项为
    // QScrollArea 包裹（makeScroll），findChildren 覆盖内容子树
    QStackedWidget *stack = m_settings ? m_settings->findChild<QStackedWidget *>()
                                       : nullptr;
    // 逐页 QLabel 文本清点（heading/pageTitle/Row 标签均 QLabel）
    const auto pageLabels = [](QWidget *page) {
        QSet<QString> texts;
        if (!page)
            return texts;
        for (const QLabel *l : page->findChildren<QLabel *>())
            texts.insert(l->text());
        return texts;
    };
    // 全局主题 combo 探针：三项且首项=浅色主题（与全局字体 combo 区分）
    const auto themeCombo = [](QWidget *page) -> QComboBox * {
        for (QComboBox *cb : page->findChildren<QComboBox *>())
            if (cb->count() == 3 && cb->itemText(0) == QStringLiteral("浅色主题"))
                return cb;
        return nullptr;
    };
    // 用户交互同形：先 setCurrentIndex 再发 activated（激活链=SettingsPage
    // combo handler：set_theme + applyStyleTheme）
    const auto pickTheme = [](QComboBox *cb, int index) {
        if (!cb)
            return;
        cb->setCurrentIndex(index);
        QElapsedTimer timer;
        timer.start();
        emit cb->activated(index);
        qInfo() << "[st26] switch ms" << timer.elapsed() << "widgets" << QApplication::allWidgets().size();
    };

    if (mode == "cache100" && QStandardPaths::isTestModeEnabled()) {
        QTimer::singleShot(1100, this, [dir] {
            checkCache100(dir);
            QApplication::quit();
        });
        return;
    }

    if (mode == QLatin1String("cache") && QStandardPaths::isTestModeEnabled()) {
        QTimer::singleShot(1000, this, [check, dir] {
            QTemporaryDir temp(dir + "/cache-XXXXXX");
            StreamCacheManager manager;
            check("cache-unconfigured", manager.clearCache() == -1);
            if (temp.isValid()) {
                manager.setCacheDir(temp.path());
                const auto key = QCryptographicHash::hash("id:st26", QCryptographicHash::Sha1).toHex();
                QFile active(temp.filePath(QString::fromLatin1(key) + ".wav"));
                QFile idle(temp.filePath(QString(40, 'b') + ".part"));
                QFile personal(temp.filePath("personal.json"));
                check("cache-unrelated-file", personal.open(QIODevice::WriteOnly) && personal.write("[]") == 2);
                personal.close();
                const bool ready = active.open(QIODevice::WriteOnly) && active.write("test") == 4
                    && idle.open(QIODevice::WriteOnly) && idle.write("ab") == 2;
                active.close();
                idle.close();
                check("cache-setup", ready && manager.cacheUsageBytes() == 6);
                if (ready) {
                    auto *ref = manager.obtain(QUrl("http://127.0.0.1:1/st26.wav"), {}, "st26");
                    check("cache-deferred", ref && manager.clearCache() == 4
                          && active.exists() && !idle.exists());
                    manager.release(ref);
                    check("cache-released", !active.exists() && manager.cacheUsageBytes() == 0
                          && personal.exists() && personal.size() == 2);
                }
            }
            auto *cfg = Config::instance();
            if (!temp.isValid()) {
                check("cache-temp", false);
                QApplication::quit();
                return;
            }
            cfg->set_streamCacheDir(temp.path());
            int changes = 0;
            const auto observer = connect(cfg, &Config::streamCacheUsageChanged, cfg, [&changes] { ++changes; });
            const bool cleared = cfg->clearStreamCache();
            QObject::disconnect(observer);
            check("cache-single-result", cleared && changes == 1 && cfg->streamCacheUsageBytes() == 0);
            // 隔离测试进程临时屏蔽回包，走真实的 2 秒超时链路。
            auto *socket = IpcClient::instance()->findChild<QLocalSocket *>();
            if (socket) {
                const QSignalBlocker suppress(socket);
                QElapsedTimer elapsed;
                elapsed.start();
                check("cache-timeout", !cfg->clearStreamCache() && cfg->streamCacheUsageBytes() < 0
                      && elapsed.elapsed() >= 1750);
            } else {
                check("cache-timeout", false);
            }
            QApplication::quit();
        });
        return;
    }

    if (mode == QLatin1String("assert")) {
        QTimer::singleShot(600, this, [this, check, stack, pageLabels,
                                       themeCombo, pickTheme, grabHash] {
            check("stack-ready", stack && stack->count() == 8,
                  stack ? QStringLiteral("count=%1").arg(stack->count())
                        : QString());
            check("lazy-at-boot", stack && !stack->widget(0)->layout()
                  && !stack->widget(1)->layout() && !stack->widget(5)->layout(),
                  QStringLiteral("settings=%1 widgets=%2")
                    .arg(m_settings->findChildren<QWidget *>().size())
                    .arg(QApplication::allWidgets().size()));
            QElapsedTimer first;
            first.start();
            m_settings->showSection(0);
            auto *original = stack->widget(0)->layout();
            const auto generalMs = first.restart();
            m_settings->showSection(1);
            const auto interfaceMs = first.elapsed();
            m_settings->showSection(0);
            check("lazy-reuse", original && original == stack->widget(0)->layout()
                  && !stack->widget(5)->layout(),
                  QStringLiteral("general=%1ms interface=%2ms").arg(generalMs).arg(interfaceMs));
            QWidget *gen = stack ? stack->widget(0) : nullptr;
            m_settings->showSection(1);
            QWidget *iface = stack ? stack->widget(1) : nullptr;
            const QSet<QString> genTexts = pageLabels(gen);
            const QSet<QString> ifaceTexts = pageLabels(iface);
            // ① 通用区：主题项迁出（无「全局主题」/「深色模式」/「主题」组头）
            check("general-no-global-theme", !genTexts.contains(QStringLiteral("全局主题")));
            check("general-no-dark-mode",
                  !genTexts.contains(QStringLiteral("深色模式"))
                      && !genTexts.contains(QStringLiteral("主题")));
            // ② 通用区其余项完好旁证
            check("general-platform-removed",
                  !genTexts.contains(QStringLiteral("平台与账户")));
            check("general-app-kept",
                  genTexts.contains(QStringLiteral("应用程序"))
                      && genTexts.contains(QStringLiteral("自动检查更新"))
                      && genTexts.contains(QStringLiteral("托盘左键点击"))
                      && genTexts.contains(QStringLiteral("记住窗口")));
            check("general-cache-kept",
                  genTexts.contains(QStringLiteral("图片缓存"))
                      && genTexts.contains(QStringLiteral("清除图片缓存")));
            // ③ 界面区：全局主题在场、深色模式退役、字体组完好
            check("interface-has-global-theme",
                  ifaceTexts.contains(QStringLiteral("全局主题")));
            check("interface-no-dark-mode",
                  !ifaceTexts.contains(QStringLiteral("深色模式")));
            check("interface-font-kept",
                  ifaceTexts.contains(QStringLiteral("全局字体"))
                      && ifaceTexts.contains(QStringLiteral("自定义字体")));
            // ④ 全局主题切换端到端（界面区新位置）。歌曲信息起 boot 即应用持久
            // 主题（applyStyleTheme at boot）——fresh home theme=0 → boot 即浅，
            // 原 boot-dark-baseline（编码了修前「boot 恒深」缺口）随之改为
            // boot-follows-style-theme：boot 深浅必须与 Style.theme 对应。
            QComboBox *cb = themeCombo(iface);
            check("interface-theme-combo-found", cb != nullptr);
            Style *style = Style::instance();
            check("combo-index-matches-style",
                  cb && style && cb->currentIndex() == style->theme(),
                  QStringLiteral("cb=%1 style=%2")
                      .arg(cb ? QString::number(cb->currentIndex())
                              : QStringLiteral("null"),
                           style ? QString::number(style->theme())
                                 : QStringLiteral("null")));
            check("boot-follows-style-theme",
                  QWTheme::isDark() == (style && style->theme() == 1),
                  QStringLiteral("isDark=%1 style=%2")
                      .arg(QWTheme::isDark() ? QStringLiteral("1")
                                             : QStringLiteral("0"),
                           style ? QString::number(style->theme())
                                 : QStringLiteral("null")));
            const QByteArray navBoot = grabHash(m_navList);
            // 深（1）：QWTheme 翻深 + Style.theme 回读 + 主侧栏抓帧翻变。
            // （落盘值不在此进程断言：UI 侧 set_xxx 经 IPC 由 daemon 落盘，
            // UI 进程内 AppSettings 缓存不含该值——首轮实测 ini=-1 即此因；
            // 持久链=persist 轮 boot 回读 + SettingsFile 直读 INI。）
            pickTheme(cb, 1);
            check("apply-dark-qwtheme", QWTheme::isDark());
            check("style-readback-dark",
                  style && style->theme() == 1);
            const QByteArray navDark = grabHash(m_navList);
            check("nav-repaint-on-flip", navBoot != navDark);
            // 浅（0）：还原翻变（浅态哈希 = boot 基线哈希，同歌曲信息 boot 轮口径）
            pickTheme(cb, 0);
            check("apply-light-qwtheme",
                  !QWTheme::isDark());
            check("style-readback-light",
                  style && style->theme() == 0,
                  QStringLiteral("style=%1")
                      .arg(style ? QString::number(style->theme())
                                 : QStringLiteral("null")));
            check("nav-repaint-stable-restored", navBoot == grabHash(m_navList));
            // 跟随系统（2）：与 styleHints 同式自洽（offscreen 未知 scheme → 深）
            pickTheme(cb, 2);
            const bool schemeDark
                = QGuiApplication::styleHints()->colorScheme()
                  != Qt::ColorScheme::Light;
            check("apply-follow-system", QWTheme::isDark() == schemeDark,
                  QStringLiteral("isDark=%1 schemeDark=%2")
                      .arg(QWTheme::isDark() ? QStringLiteral("1")
                                             : QStringLiteral("0"),
                           schemeDark ? QStringLiteral("1")
                                      : QStringLiteral("0")));
            check("style-readback-follow",
                  style && style->theme() == 2);
            // 终态落深色（1，非出厂默认）——persist 轮用本 rig home 的 INI
            // boot 回读，证明 UI 写→daemon 落盘→boot 载入全链
            pickTheme(cb, 1);
            qInfo() << "[st26] assert sequence done";
            QTimer::singleShot(300, this, [] { QApplication::quit(); });
        });
        return;
    }

    if (mode == QLatin1String("persist")) {
        // 持久链抽查（设置 persist 双轮同构）：assert 轮已写 [Style] theme=1，
        // 同一测试目录重启 → Style 载入回读 + combo 回显 + SettingsFile
        // 直读 INI 原文（UI 进程缓存不含 IPC 落盘值，须另开 QSettings 读盘）。
        auto poll = new QTimer(this);
        int waited = 0;
        connect(poll, &QTimer::timeout, this, [=, this]() mutable {
            waited += 400;
            if (m_navList->count() < 1 && waited < 8000)
                return;
            poll->stop();
            poll->deleteLater();
            const Style *style = Style::instance();
            check("persist-style-readback", style && style->theme() == 1,
                  QStringLiteral("style=%1")
                      .arg(style ? QString::number(style->theme())
                                 : QStringLiteral("null")));
            m_settings->showSection(1);
            QWidget *iface = stack ? stack->widget(1) : nullptr;
            QComboBox *cb = themeCombo(iface);
            check("persist-combo-echo", cb && cb->currentIndex() == 1,
                  QStringLiteral("cb=%1")
                      .arg(cb ? QString::number(cb->currentIndex())
                              : QStringLiteral("null")));
            // 歌曲信息起 boot 即应用持久主题：theme=1 落盘 → boot 即深
            // （改前此值恒真只是深色默认碰巧对——缺口只咬浅色档；歌曲信息
            // boot-light 轮专证浅色档，此处=深色档应用正确性）
            check("persist-boot-dark-applied", QWTheme::isDark());
            const QString dataDir = qEnvironmentVariable("WANMUSIC_DATA_DIR");
            SettingsFile ini(dataDir + QStringLiteral(
                                 "/com.wanmusicproject.wanmusic/WanMusic.ini"));
            const QVariant rawTheme
                = ini.value(QStringLiteral("Style"), QStringLiteral("theme"));
            check("persist-ini-raw-theme", rawTheme.toInt() == 1,
                  QStringLiteral("raw=%1").arg(rawTheme.toString()));
            qInfo() << "[st26] persist sequence done";
            QTimer::singleShot(300, this, [] { QApplication::quit(); });
        });
        poll->start(400);
        return;
    }

    if (mode == QLatin1String("residue")) {
        // 旧键残容：INI 预写 [Style] theme=0 + darkMode=1（rig 种入，见 run-one）。
        // boot 完成 + 持久值回显 + 旧键不被清除（间距口径：用户数据域不碰）
        auto poll = new QTimer(this);
        int waited = 0;
        connect(poll, &QTimer::timeout, this, [=, this]() mutable {
            waited += 400;
            if (m_navList->count() < 1 && waited < 8000)
                return;
            poll->stop();
            poll->deleteLater();
            check("residue-boot-complete", m_navList->count() >= 1,
                  QStringLiteral("rows=%1").arg(m_navList->count()));
            const Style *style = Style::instance();
            check("residue-theme-honored", style && style->theme() == 0,
                  QStringLiteral("style=%1")
                      .arg(style ? QString::number(style->theme())
                                 : QStringLiteral("null")));
            // 歌曲信息起 boot 即应用持久主题：预写 theme=0 → boot 即浅
            // （改前此值断言「boot 恒深」，编码的是被修缺口本身）
            check("residue-boot-light-applied", !QWTheme::isDark());
            check("residue-old-key-kept",
                  AppSettings::value(QStringLiteral("Style"),
                                     QStringLiteral("darkMode"))
                      .toString() == QLatin1String("1"),
                  QStringLiteral("darkMode=%1")
                      .arg(AppSettings::value(QStringLiteral("Style"),
                                              QStringLiteral("darkMode"))
                               .toString()));
            qInfo() << "[st26] residue sequence done";
            QTimer::singleShot(300, this, [] { QApplication::quit(); });
        });
        poll->start(400);
        return;
    }

    if (mode == QLatin1String("shots")) {
        // 设置页通用/界面 ×{浅,深}（歌曲信息起 fresh home boot 即浅=持久主题已
        // 应用，浅拍先行；深拍 setDark(true)；终态还原 boot 浅。b4 shots 同法
        // 窗口 grab）。注意：外层 lambda 触发后所有步骤都是相对当前时刻的
        // nested singleShot——setDark 不能写成直接语句（会抢先在拍前执行
        // ——首轮实测 QSS 安装先于拍即此因）。
        QTimer::singleShot(4200, this, [this, shot] {
            openSettingsView(0);
            QTimer::singleShot(800, this, [shot] {
                shot(QStringLiteral("st26-settings-general-light"));
            });
            QTimer::singleShot(1300, this, [this] { m_settings->showSection(1); });
            QTimer::singleShot(2100, this, [shot] {
                shot(QStringLiteral("st26-settings-interface-light"));
            });
            QTimer::singleShot(2500, this, [] { QWTheme::instance()->setDark(true); });
            QTimer::singleShot(3300, this, [shot] {
                shot(QStringLiteral("st26-settings-interface-dark"));
            });
            QTimer::singleShot(3800, this, [this] { m_settings->showSection(0); });
            QTimer::singleShot(4600, this, [shot] {
                shot(QStringLiteral("st26-settings-general-dark"));
            });
            QTimer::singleShot(5300, this, [] { QWTheme::instance()->setDark(false); });
            QTimer::singleShot(5900, this, [] {
                qInfo() << "[st26] shots done";
                QApplication::quit();   // 不退则 run-one 空等 150s（首轮实测）
            });
        });
        return;
    }
    qWarning().noquote() << QStringLiteral("[st26] unknown mode %1").arg(mode);
}

// ───────────────────────── 验收驱动（歌曲信息浮窗重排 + boot 主题应用）─────────
// 见 ShellWindow.h 注释。播放器选项/播放队列 grabAt 教训已吸收：deferred singleShot 全部
// 按值捕获，无 [&] 拖本地引用进 deferred 的写法。
void ShellWindow::runIf27Driver()
{
    const QString spec = qEnvironmentVariable("WANMUSIC_IF27_DRIVER");
    if (spec.isEmpty())
        return;
    const QStringList parts = spec.split(QLatin1Char(':'));
    const QString mode = parts.value(0);
    const QString dir = parts.value(1, QStringLiteral("/Users/Shared/wanmusic-if27-shots"));
    QDir().mkpath(dir);
    qInfo().noquote() << QStringLiteral("[if27] driver start %1 -> %2").arg(mode, dir);

    if (mode == "comments" && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1) {
        QTimer::singleShot(1200, this, [this, dir] {
            checkCommentPages(this, dir);
            QApplication::quit();
        });
        return;
    }
    const auto check = [](const QString &name, bool ok, const QString &detail = QString()) {
        qInfo().noquote() << QStringLiteral("[if27] CHECK %1 = %2%3")
            .arg(name, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                 detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail));
    };
    const auto waitMs = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitUntil = [](const std::function<bool()> &cond, int maxMs) {
        QElapsedTimer t;
        t.start();
        while (!cond() && t.elapsed() < maxMs) {
            QEventLoop loop;
            QTimer::singleShot(60, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return cond();
    };
    const auto grabHash = [](QWidget *w) {
        const QImage img = w->grab().toImage();
        // Qt6 签名：hash(QByteArrayView, Algorithm)（图标/主题同法）
        return QCryptographicHash::hash(
            QByteArrayView(reinterpret_cast<const char *>(img.constBits()),
                           img.sizeInBytes()),
            QCryptographicHash::Md5);
    };

    // —— boot 档位（任务二验收）：rig 预写 INI theme → boot 完成即应用 ——
    if (mode == QLatin1String("boot-light") || mode == QLatin1String("boot-dark")) {
        const int expectTheme = mode == QLatin1String("boot-dark") ? 1 : 0;
        const bool expectDark = expectTheme == 1;
        auto poll = new QTimer(this);
        int waited = 0;
        connect(poll, &QTimer::timeout, this, [=, this]() mutable {
            waited += 400;
            if (m_navList->count() < 1 && waited < 8000)
                return;
            poll->stop();
            poll->deleteLater();
            const Style *style = Style::instance();
            check("boot-theme-readback", style && style->theme() == expectTheme,
                  QStringLiteral("style=%1")
                      .arg(style ? QString::number(style->theme()) : QStringLiteral("null")));
            // 核心断言：boot 完成（无任何用户交互）QWTheme 已是持久档对应深浅
            check("boot-theme-applied", QWTheme::isDark() == expectDark,
                  QStringLiteral("isDark=%1 expectDark=%2")
                      .arg(QWTheme::isDark() ? QStringLiteral("1") : QStringLiteral("0"),
                           expectDark ? QStringLiteral("1") : QStringLiteral("0")));
            const QByteArray navBoot = grabHash(m_navList);
            // 先验证启动应用，再触发首次创建的主题控件并检查其回显。
            QStackedWidget *stack
                = m_settings ? m_settings->findChild<QStackedWidget *>() : nullptr;
            m_settings->showSection(1);
            QWidget *iface = stack ? stack->widget(1) : nullptr;
            QComboBox *cb = nullptr;
            if (iface) {
                for (QComboBox *c : iface->findChildren<QComboBox *>())
                    if (c->count() == 3
                        && c->itemText(0) == QStringLiteral("浅色主题")) {
                        cb = c;
                        break;
                    }
            }
            check("boot-combo-echo", cb && cb->currentIndex() == expectTheme,
                  QStringLiteral("cb=%1")
                      .arg(cb ? QString::number(cb->currentIndex())
                              : QStringLiteral("null")));
            // 抓帧翻变：boot 态 = 标准渲染态旁证（翻到相反档哈希必异、还原同）
            QWTheme::instance()->setDark(!expectDark);
            waitMs(500);
            const QByteArray navFlipped = grabHash(m_navList);
            check("boot-hash-flips", navFlipped != navBoot);
            QWTheme::instance()->setDark(expectDark);
            waitMs(500);
            check("boot-hash-restored", navBoot == grabHash(m_navList));
            qInfo() << "[if27] boot sequence done";
            QTimer::singleShot(300, this, [] { QApplication::quit(); });
        });
        poll->start(400);
        return;
    }

    // —— popup：浮窗重排同行/行距数值断言 + 字段真实性 + 深浅实拍 ——
    if (mode == QLatin1String("popup")) {
        // 信息行几何断言：key（行首标签）与其值 QLabel 同一行（垂直中心差
        // ≤2px、值在 key 右侧）+ 相邻行距 ≤40px（修前页面纵向拉伸摊行，
        // 行距 ~100px+ 且 key AlignTop/value 居中错位半个行高）
        const auto checkRows = [check, waitUntil](QWidget *dlg, const QStringList &keys,
                                                  const QString &tag) {
            int prevCenter = -1;
            for (const QString &k : keys) {
                QLabel *keyL = nullptr;
                for (QLabel *l : dlg->findChildren<QLabel *>())
                    if (l->text() == k) {
                        keyL = l;
                        break;
                    }
                if (!keyL) {
                    check(tag + "-key-" + k, false, QStringLiteral("key missing"));
                    continue;
                }
                const QRect kg = keyL->geometry();
                QLabel *valL = nullptr;
                for (QLabel *l : dlg->findChildren<QLabel *>()) {
                    if (l == keyL || l->parentWidget() != keyL->parentWidget())
                        continue;
                    const QRect lg = l->geometry();
                    if (lg.left() >= kg.right() - 4
                        && qAbs(lg.center().y() - kg.center().y()) <= 2) {
                        valL = l;
                        break;
                    }
                }
                check(tag + "-same-row-" + k, valL != nullptr,
                      valL ? QStringLiteral("val=%1")
                                 .arg(valL->text().left(24))
                           : QStringLiteral("no same-row label"));
                if (valL) {
                    const QRect box(valL->mapTo(dlg, QPoint()), valL->size());
                    check(tag + "-visible-" + k, valL->isVisible() && dlg->rect().contains(box)
                          && QRegion(valL->rect()).subtracted(valL->visibleRegion()).isEmpty(),
                          QStringLiteral("x=%1 w=%2 dialog=%3").arg(box.x()).arg(box.width()).arg(dlg->width()));
                    if (k == QStringLiteral("哈希")) {
                        valL->setSelection(0, valL->text().size());
                        check(tag + "-select-original", !valL->text().isEmpty()
                              && valL->textInteractionFlags().testFlag(Qt::TextSelectableByMouse)
                              && valL->selectedText() == valL->text());
                        valL->setSelection(0, 0);
                        if (valL->fontMetrics().horizontalAdvance(valL->text()) > valL->width()) {
                            auto *value = qobject_cast<QWElidedLabel *>(valL);
                            check(tag + "-hash-elided", value && value->isElided()
                                  && value->displayText().contains(QChar(0x2026)));
                            const QPoint pos = valL->rect().center();
                            QEnterEvent enter(pos, valL->mapTo(dlg, pos), valL->mapToGlobal(pos));
                            QApplication::sendEvent(valL, &enter);
                            check(tag + "-hover-original", waitUntil([valL] {
                                for (auto *w : QApplication::allWidgets())
                                    if (qobject_cast<QWToolTip *>(w) && w->isVisible()
                                        && w->accessibleName() == valL->text())
                                        return true;
                                return false;
                            }, 1500));
                            QEvent leave(QEvent::Leave);
                            QApplication::sendEvent(valL, &leave);
                        }
                    }
                }
                const int center = kg.center().y();
                if (prevCenter >= 0)
                    check(tag + "-pitch-" + k, center > prevCenter
                                                    && center - prevCenter <= 40,
                          QStringLiteral("pitch=%1").arg(center - prevCenter));
                prevCenter = center;
            }
        };
        const auto findDialog = [this](const QString &className) -> QWDialog * {
            QWDialog *dlg = QWDialogHost::instance()->top();
            return dlg && dlg->isVisible() && !dlg->isWindow() && dlg->window() == this
                       && !dlg->windowHandle() && dlg->metaObject()->className() == className
                   ? dlg : nullptr;
        };
        const auto shotDlg = [check, dir](QWidget *dlg, const QString &name) {
            const QString path = dir + QStringLiteral("/%1.png").arg(name);
            check(name + "-grab", dlg && dlg->grab().save(path), path);
            check(name + "-host-grab", dlg && dlg->window()->grab().save(
                      dir + QStringLiteral("/%1-host.png").arg(name)));
        };

        // 合成列表行（OnlineListModel 行形状：title/artist/album/hash/source/
        // duration 秒/cover）——showSongInfo 与列表右键同一路径
        QVariantMap row;
        row.insert(QStringLiteral("title"), QStringLiteral("IF27 列表歌曲"));
        row.insert(QStringLiteral("artist"), QStringLiteral("IF27 歌手乙"));
        row.insert(QStringLiteral("album"), QStringLiteral("IF27 专辑"));
        row.insert(QStringLiteral("hash"), QStringLiteral("if27hash0123456789abcdef"));
        row.insert(QStringLiteral("source"), 0);
        row.insert(QStringLiteral("duration"), 215);
        QTimer::singleShot(3500, this, [this, check, waitMs, waitUntil, checkRows,
                                        findDialog, shotDlg, row] {
            // 队列夹具（播放队列同法）：b6d 60s wav 异路径入队 + 真实起播链
            Playback *pb = Playback::create(nullptr, nullptr);
            const QString src = qEnvironmentVariable(
                "WANMUSIC_PQ7_FIXTURE",
                QStringLiteral("/Users/Shared/wanmusic-b6d-fixture/b6d-tone-60s.wav"));
            const QDir out(QDir::tempPath() + QStringLiteral("/wanmusic-if27-rig"));
            out.mkpath(QStringLiteral("."));
            const QString dst = out.filePath(QStringLiteral("if27-0.wav"));
            if (!QFileInfo::exists(dst))
                QFile::copy(src, dst);
            const bool enqueued = pb->enqueue(QStringLiteral("IF27 测试歌曲"),
                                              dst, QStringLiteral("IF27 歌手甲"), -1);
            check("popup-enqueue", enqueued);
            pb->playIndex(0);
            // musicHash 在起播链上置位（setMusicHash(track.path)）——浮窗开窗门
            check("popup-hash-ready",
                  waitUntil([pb] { return !pb->musicHash().isEmpty(); }, 8000),
                  pb->musicHash().left(32));
            waitMs(600);   // 引擎元数据落地窗口（时长/码率 tag 解析）

            // ── 深色拍：显式 setDark(true)（歌曲信息起 boot 即持久主题=浅，
            //    fresh home 无 INI——「深色拍」必须显式入深，不能假定 boot 深）──
            QWTheme::instance()->setDark(true);
            waitMs(500);
            // 深色拍：MusicInfoDialog（播放条详情钮同路径 open）──
            MusicInfoDialog::open(this);
            waitMs(600);
            auto *mi = qobject_cast<MusicInfoDialog *>(findDialog(QStringLiteral("MusicInfoDialog")));
            check("popup-musicinfo-open", mi != nullptr);
            if (mi) {
                // 字段真实性：哈希=Playback 事实源；时长/码率=引擎元数据
                // （wav 夹具可解出，非空）；同行几何断言见 checkRows
                checkRows(mi, {QStringLiteral("专辑"), QStringLiteral("时长"),
                               QStringLiteral("格式"), QStringLiteral("码率"),
                               QStringLiteral("音质"), QStringLiteral("音源"),
                               QStringLiteral("哈希")},
                          QStringLiteral("mi"));
                const auto rowValue = [&mi](const QString &k) -> QString {
                    QLabel *keyL = nullptr;
                    for (QLabel *l : mi->findChildren<QLabel *>())
                        if (l->text() == k) {
                            keyL = l;
                            break;
                        }
                    if (!keyL)
                        return {};
                    for (QLabel *l : mi->findChildren<QLabel *>()) {
                        const QRect lg = l->geometry();
                        if (l != keyL && lg.left() >= keyL->geometry().right() - 4
                            && qAbs(lg.center().y() - keyL->geometry().center().y())
                                   <= 2)
                            return l->text();
                    }
                    return {};
                };
                QLabel *titleL = nullptr;
                for (QLabel *l : mi->findChildren<QLabel *>())
                    if (l->text() == pb->musicTitle()) {
                        titleL = l;
                        break;
                    }
                check("mi-field-title", titleL != nullptr, pb->musicTitle());
                check("mi-field-hash", rowValue(QStringLiteral("哈希"))
                                           == pb->musicHash(),
                      rowValue(QStringLiteral("哈希")).left(24));
                check("mi-field-duration-nonempty",
                      !rowValue(QStringLiteral("时长")).isEmpty(),
                      rowValue(QStringLiteral("时长")));
                check("mi-field-bitrate-nonempty",
                      !rowValue(QStringLiteral("码率")).isEmpty(),
                      rowValue(QStringLiteral("码率")));
                shotDlg(mi, QStringLiteral("if27-musicinfo-dark"));
                mi->close();
            }
            waitMs(400);

            // ── 深色拍：CloudPlaylists::showSongInfo（列表右键歌曲信息同路径）──
            CloudPlaylists::showSongInfo(this, row);
            waitMs(600);
            QWidget *si = findDialog(QStringLiteral("QWDialog"));
            check("popup-songinfo-open", si != nullptr);
            if (si) {
                checkRows(si, {QStringLiteral("歌手"), QStringLiteral("专辑"),
                               QStringLiteral("时长"), QStringLiteral("音质"),
                               QStringLiteral("来源"), QStringLiteral("哈希")},
                          QStringLiteral("si"));
                // 字段真实性（合成行回读：值标签文本=行字段；时长 215s→3:35）
                const QStringList expects = { QStringLiteral("IF27 歌手乙"),
                                              QStringLiteral("IF27 专辑"),
                                              PageKit::fmtDuration(215000),
                                              QStringLiteral("高"),
                                              MusicApiService::instance()->sourceNameOf(0),
                                              QStringLiteral("if27hash0123456789abcdef") };
                const QStringList keys = { QStringLiteral("歌手"), QStringLiteral("专辑"),
                                           QStringLiteral("时长"), QStringLiteral("音质"),
                                           QStringLiteral("来源"), QStringLiteral("哈希") };
                for (int i = 0; i < keys.size(); ++i) {
                    QLabel *keyL = nullptr;
                    for (QLabel *l : si->findChildren<QLabel *>())
                        if (l->text() == keys.at(i)) {
                            keyL = l;
                            break;
                        }
                    QString got;
                    if (keyL) {
                        for (QLabel *l : si->findChildren<QLabel *>()) {
                            const QRect lg = l->geometry();
                            if (l != keyL && lg.left() >= keyL->geometry().right() - 4
                                && qAbs(lg.center().y() - keyL->geometry().center().y())
                                       <= 2) {
                                got = l->text();
                                break;
                            }
                        }
                    }
                    check(QStringLiteral("si-field-") + keys.at(i),
                          got == expects.at(i),
                          QStringLiteral("got=%1 expect=%2")
                              .arg(got.left(32), expects.at(i).left(32)));
                }
                shotDlg(si, QStringLiteral("if27-songinfo-dark"));
                si->close();
            }
            waitMs(400);

            // ── 浅色拍（QWDialog 构造期取 token 快照，须重开窗——短命重建口径）──
            QWTheme::instance()->setDark(false);
            waitMs(500);
            MusicInfoDialog::open(this);
            waitMs(600);
            auto *mi2 = findDialog(QStringLiteral("MusicInfoDialog"));
            check("popup-musicinfo-light-open", mi2 != nullptr);
            shotDlg(mi2, QStringLiteral("if27-musicinfo-light"));
            if (mi2)
                mi2->close();
            waitMs(400);
            auto longRow = row;
            longRow["hash"] = QStringLiteral("0123456789abcdef").repeated(6);
            CloudPlaylists::showSongInfo(this, longRow);
            waitMs(600);
            QWidget *si2 = findDialog(QStringLiteral("QWDialog"));
            if (si2)
                checkRows(si2, {QStringLiteral("歌手"), QStringLiteral("专辑"),
                                QStringLiteral("时长"), QStringLiteral("音质"),
                                QStringLiteral("来源"), QStringLiteral("哈希")},
                          QStringLiteral("long-songinfo"));
            shotDlg(si2, QStringLiteral("if27-songinfo-light"));
            if (si2) {
                bool closed = false;
                for (QAbstractButton *button : si2->findChildren<QAbstractButton *>()) {
                    if (button->isVisible() && button->text() == QStringLiteral("关闭")) {
                        button->click();
                        closed = QWDialogHost::instance()->top() != si2;
                        break;
                    }
                }
                check("songinfo-close-button", closed);
            }
            QWTheme::instance()->setDark(true);
            qInfo() << "[if27] popup sequence done";
            QTimer::singleShot(300, this, [] { QApplication::quit(); });
        });
        return;
    }
    qWarning().noquote() << QStringLiteral("[if27] unknown mode %1").arg(mode);
}
