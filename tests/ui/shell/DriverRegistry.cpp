// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include "LocalHomeChecks.inc"
#include "api/SourceCatalog.h"
#include "widgets/shell/LyricPageHost.h"
#include "widgets/shell/ShellDriver.h"
#include "widgets/shell/ShellWindow.h"
#include "Chrome121.inc"

void ShellWindow::prepareChecks()
{
    // 登录链验收驱动（隔离 HOME + fixture 源用）：WANMUSIC_SHELL_SIGNIN=<id>
    if (const QString signInTarget = qEnvironmentVariable("WANMUSIC_SHELL_SIGNIN");
        !signInTarget.isEmpty()) {
        QTimer::singleShot(3000, this, [signInTarget] {
            qInfo() << "[shell] driver signIn" << signInTarget;
            SourceCatalog::instance()->signIn(signInTarget);
        });
    }

    // 验收驱动钩子：WANMUSIC_SHELL_PAGE=<pageId> 路由直跳（截图自检用）
    if (const QString page = qEnvironmentVariable("WANMUSIC_SHELL_PAGE"); !page.isEmpty()) {
        QTimer::singleShot(1200, this, [this, page] {
            bool ok = false;
            const int id = page.toInt(&ok);
            if (ok)
                openPage(id);
        });
    }

    // 验收驱动（WANMUSIC_SHELL_E2E=1）：页面截图 + 云歌单 CRUD + 评论写链
    ShellDriver::maybeAttach(this);
}

void ShellWindow::startChecks()
{
    runBlurChecks();
    if (qEnvironmentVariable("WANMUSIC_SHELL_DRIVER") == QLatin1String("chrome")
        && QStandardPaths::isTestModeEnabled() && QApplication::platformName() == "offscreen"
        && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1) {
        QTimer::singleShot(500, this, [this] {
            runChrome121(this);
            QApplication::quit();
        });
        return;
    }
    // fp 实测/截图驱动（原型专用钩子）：WANMUSIC_SHELL_DRIVER=
    //   open  — 2.5s 后自动打开歌词页（fp 点 b「歌词展开中」）
    //   close — 2.5s 打开、7.5s 关闭（60s 销毁定时随后触发，fp 点 c 观测窗）
    if (const QString driver = qEnvironmentVariable("WANMUSIC_SHELL_DRIVER");
        driver == QLatin1String("open") || driver == QLatin1String("close")
        || driver == QLatin1String("cycle")) {
        QTimer::singleShot(2500, this, &ShellWindow::openLyricPage);
        if (driver == QLatin1String("close"))
            QTimer::singleShot(7500, this, &ShellWindow::closeLyricPage);
        if (driver == QLatin1String("cycle")) {
            // 生命周期回归：开→关（滑出后卸载）→重开（重新装载）→关→销毁→再开
            QTimer::singleShot(7500, this, &ShellWindow::closeLyricPage);
            QTimer::singleShot(9500, this, [this] {
                openLyricPage();
                qInfo() << "[shell] cycle: reopened, source =" << m_lyricHost->lyricSource();
            });
            QTimer::singleShot(12500, this, &ShellWindow::closeLyricPage);
            auto *probe = new VisibilityProbe;
            probe->setParent(this);
            QTimer::singleShot(14000, this, [this, probe] { installEventFilter(probe); });
            // 等真实的 60 秒空闲销毁，不手动催收。覆盖原来的延时 hide/show 窗口。
            QTimer::singleShot(79000, Qt::PreciseTimer, this, [this, probe] {
                const bool ok = !m_lyricHost->viewAlive() && isVisible() && !probe->toggles;
                qInfo().noquote() << "[shell] CHECK idle-no-flash" << (ok ? "= PASS" : "= FAIL");
#ifdef Q_OS_WIN
                const WId before = internalWinId();
#endif
                openLyricPage();
#ifdef Q_OS_WIN
                qInfo().noquote() << "[shell] CHECK rebuild-keeps-native-window"
                                  << (before && internalWinId() == before ? "= PASS" : "= FAIL");
#endif
                qInfo() << "[shell] cycle: rebuilt after destroy, source ="
                        << m_lyricHost->lyricSource();
                QTimer::singleShot(500, this, [] { QApplication::quit(); });
            });
        }
    }

    // —— 验收驱动（本地域六视图截图/收藏夹链/播放联动）——
    runB3Driver();
    const auto home = qEnvironmentVariable("WANMUSIC_LH76_DRIVER");
    if (home.startsWith("assert:") && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1) {
        QTimer::singleShot(500, this, [this, home] {
            resize(1440, 840);
            if (!m_localMode)
                toggleLibraryMode();
            openPage(PageLocalHome);
            checkLocalHome(m_localContainer, home.mid(7));
            QApplication::quit();
        });
    }
    // —— 验收驱动（播放条 loading 覆盖层布局稳定性断言 + 三态截图）——
    runB7Driver();
    // —— 验收驱动（设置分区截图/插件中心/落盘抽查）——
    runB4Driver();
    // —— 验收驱动（壳结构对齐截图/导航历史实测）——
    runB6aDriver();
    // —— 验收驱动（侧栏 10 tab/底部组/下拉探针/登录浮窗/歌词重排）——
    runB8aDriver();
    // —— 验收驱动（自绘 title 栏三视图截图/chrome 断言/导航钮回归）——
    runB8gDriver();
    // —— 验收驱动（顶部死区修复：Qt/原生双侧几何取证 + QWK 命中采样）——
    runTb2Driver();
    // —— 验收驱动（歌词页：全态/几何/隐藏时序）——
    runLyric3Driver();
    // —— 验收驱动（浮层基座：实拍/alpha/单层轮廓/关闭语义/翻转/深浅）——
    runQp5Driver();
    // —— 验收驱动（播放器选项弹层：实拍/导航几何/后端回读/关闭/翻转）——
    runPo6Driver();
    // —— 验收驱动（播放队列面板：实拍/队列链路断言/编辑面/关闭/翻转）——
    runPq7Driver();
    // —— 验收驱动（overlay 滚动条：恒定间距/时序/拖拽断言 + 深浅实拍）——
    runSb8Driver();
    // —— 验收驱动（组件库定型：头像/封面盒/chip/危险弹窗/卡面取证）——
    runB9Driver();
    // —— 验收驱动（启动文件播放链：--ui <文件>/双击启动即播该文件）——
    runM11Driver();
    // —— 验收驱动（下拉弹层重修：阴影量测/几何/取色/开合取证/翻转）——
    runDd13Driver();
    // —— 验收驱动（浮窗交互类：z-order 分组/拖拽互通/MovePolicy/点外关）——
    runFw14Driver();
    // —— 验收驱动（顶栏残留修复：沉浸新语义/弹窗关闭语义/UAF 回归锚）——
    runTr15Driver();
    // —— 验收驱动（列表行布局重构：队列/收藏/音乐源歌曲列表三面）——
    runRw16Driver();
    // —— 验收驱动（收藏功能修复：弹窗链/五角星弹窗化/歌单详情数据链+顶部）——
    runFv17Driver();
    // —— 验收驱动（侧边栏图标修复：主侧栏 17px 委托图标/设置分区导航补图标）——
    runIc18Driver();
    // —— 验收驱动（滑杆/进度条类修复与样式统一：音量百分比数字定宽/
    //    时间与进度条间距 6/手柄两端完整不裁切/全仓 QWSlider 一致性）——
    runSl19Driver();
    // —— 验收驱动（侧栏底部间距：底部组→登录组件空隙 = tab 行距）——
    runGp20Driver();
    // —— 验收驱动（底部组图标间歇不显示：像素断言压力链/冷启动单拍）——
    runBg21Driver();
    // —— 验收驱动（源选择器+切换钮一致性常驻断言/本地模式切源端到端）——
    runTb21Driver();
    // —— 验收驱动（浅色低对比文字全局扫：深浅双主题逐页 WCAG 对比度）——
    runCt22Driver();
    // —— 验收驱动（播放条图标钮圆形统一：全钮圆形像素判定/尺寸家族+实拍）——
    runCb23Driver();
    // —— 验收驱动（封面悬停展开/收起覆盖层：七面断言+深浅实拍）——
    runCv24Driver();
    // —— 验收驱动（侧栏激活 tab 样式重定义：Press 中性垫/图标 Accent/
    //    文字普通 Ink 三层像素判定×深浅+主侧栏/设置侧栏）——
    runNa25Driver();
    // —— 验收驱动（设置主题选项所在分区；
    //    主题切换及配置回读）——
    runSt26Driver();
    // —— 验收驱动（歌曲信息浮窗重排同行/行距断言+实拍；boot 期主题
    //    应用：预写 theme 两档 → 启动即对应深浅+combo 回显+抓帧哈希翻变）——
    runIf27Driver();
}
