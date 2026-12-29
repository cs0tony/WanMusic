// SPDX-License-Identifier: Apache-2.0

// 播放器选项分为播放控制、音频处理、声道与增益三个滚动页。
// 控件与 Playback、AudioEngine 和 Config 同步。
#ifndef WANMUSIC_SHELL_PLAYEROPTIONPOPUP_H
#define WANMUSIC_SHELL_PLAYEROPTIONPOPUP_H

#include "../controls/QWPopup.h"

class QLabel;
class QScrollArea;
class QStackedWidget;
class QSlider;
class QTabBar;
class QWSwitch;
class QWComboBox;
class QWButton;
class Playback;

class PlayerOptionsPopup final : public QWPopup
{
    Q_OBJECT
public:
    explicit PlayerOptionsPopup(QWidget *anchor, QWidget *parent = nullptr);

    // QWPopup::popup 非虚，此处同名入口 = 定位 + 显示 + 入场动画
    void popup();

    // 页面索引从零开始，切页后回到顶部。
    void setCurrentPage(int index);
    int currentPage() const;
    QTabBar *tabBar() const { return m_tabs; }   // 驱动切页入口（真实 QWTabBar）

    QWidget *pageBody(int index) const;      // 页内容根（scroll 内 widget）
    QScrollArea *pageScroll(int index) const;

signals:
    void confirmed();   // 点击完成后关闭

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void buildUi();
    QWidget *buildPage1();
    QWidget *buildPage2();
    QWidget *buildPage3();
    QWidget *makeSliderRow(QSlider **out, int from, int to, int stepX100,
                           QWidget *parent, int widthPx = 150);
    void refreshAbButtons();
    void refreshSleepUi();
    void refreshFadeUi();
    void refreshRateUi();
    void refreshDeviceCombo();
    void refreshStatusLine();
    void refreshEqFaders();
    void refreshBodyHeight();
    void goTop();
    void setDim(QWidget *w, bool dim);
    Playback *pb() const;

    QStackedWidget *m_stack = nullptr;
    QTabBar *m_tabs = nullptr;
    QScrollArea *m_scrolls[3] = { nullptr, nullptr, nullptr };
    QWidget *m_pages[3] = { nullptr, nullptr, nullptr };
    QLabel *m_statusText = nullptr;
    QLabel *m_dspText = nullptr;

    // 页 1 控件（真实后端绑定持有）
    QWComboBox *m_rateBox = nullptr;
    QSlider *m_rateSlider = nullptr;
    QLabel *m_rateValue = nullptr;
    QWidget *m_rateRow = nullptr;
    QWSwitch *m_pitchSw = nullptr;
    QWComboBox *m_qualityBox = nullptr;
    QWSwitch *m_followSw = nullptr;
    QWComboBox *m_deviceBox = nullptr;
    QWidget *m_deviceRow = nullptr;
    QWButton *m_abA = nullptr;
    QWButton *m_abB = nullptr;
    QWButton *m_abClear = nullptr;
    QWComboBox *m_sleepBox = nullptr;
    QSlider *m_sleepSlider = nullptr;
    QWidget *m_sleepRow = nullptr;
    QWSwitch *m_fadeSw = nullptr;
    QSlider *m_fadeSlider = nullptr;
    QWidget *m_fadeRow = nullptr;
    QWComboBox *m_seekBox = nullptr;
    QSlider *m_shuffleSlider = nullptr;
    QWSwitch *m_autoPlaySw = nullptr;

    // 页 2 控件
    QWSwitch *m_dspSw = nullptr;
    QWComboBox *m_sampleRateBox = nullptr;
    QWComboBox *m_periodBox = nullptr;
    QSlider *m_semiSlider = nullptr;
    QWSwitch *m_eqSw = nullptr;
    QWComboBox *m_presetBox = nullptr;
    QSlider *m_preampSlider = nullptr;
    QSlider *m_eqQSlider = nullptr;
    QWSwitch *m_headroomSw = nullptr;
    QList<QSlider *> m_faders;
    QList<QLabel *> m_faderValues;

    // 页 3 控件
    QSlider *m_balanceSlider = nullptr;
    QSlider *m_widthSlider = nullptr;
    QSlider *m_gainLSlider = nullptr;
    QSlider *m_gainRSlider = nullptr;
    QWSwitch *m_monoSw = nullptr;
    QWSwitch *m_swapSw = nullptr;
    QWComboBox *m_replayBox = nullptr;
    QSlider *m_replayPreSlider = nullptr;
    QWSwitch *m_clipSw = nullptr;
    QWSwitch *m_limiterSw = nullptr;
    QSlider *m_limiterSlider = nullptr;

    bool m_fadingOut = false;
};

#endif // WANMUSIC_SHELL_PLAYEROPTIONPOPUP_H
