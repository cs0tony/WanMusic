// SPDX-License-Identifier: Apache-2.0

// 设置视图通过左侧导航切换内容分区。
// 用户操作写入 Config，远端变更通过 optionChanged 同步。回显时阻断信号，避免循环写入。
#ifndef WANMUSIC_PAGES_SETTINGS_SETTINGSPAGE_H
#define WANMUSIC_PAGES_SETTINGS_SETTINGSPAGE_H

#include <QWidget>

class QComboBox;
class QLabel;
class QStackedWidget;
class QWNavList;

// 启动和切换主题时共用此入口。Style.theme 的 0、1、2 分别表示浅色、深色和跟随系统。
void applyStyleTheme(int theme);

class SettingsPage final : public QWidget
{
    Q_OBJECT
public:
    explicit SettingsPage(QWidget *parent = nullptr);

    // 以左侧导航行号定位分区。
    void showSection(int index);
    QWNavList *navList() const { return m_nav; }

signals:
    // 点击返回按钮通知主窗口关闭设置视图。
    void closeRequested();

private:
    void activateSection(int index);
    QWidget *buildGeneralPage();
    QWidget *buildInterfacePage();
    QWidget *buildPlayerPage();
    QWidget *buildAudioPage();
    QWidget *buildAboutPage();
    QWidget *buildDebugPage();

    QWNavList *m_nav = nullptr;
    QStackedWidget *m_stack = nullptr;
};

#endif // WANMUSIC_PAGES_SETTINGS_SETTINGSPAGE_H
