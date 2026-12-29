// SPDX-License-Identifier: Apache-2.0

// 歌词覆盖层负责舞台与播放条的滑入滑出。鼠标静止后移开控件，活动时恢复。
#ifndef WANMUSIC_SHELL_LYRICOVERLAYWIDGET_H
#define WANMUSIC_SHELL_LYRICOVERLAYWIDGET_H

#include <QEasingCurve>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

class LyricPageHost;

class LyricIconButton final : public QPushButton
{
    Q_OBJECT
public:
    LyricIconButton(const QString &lucideName, const QString &toolTip, QWidget *parent,
                    int glyphPx = 16);
    void clearHover();

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;

private:
    QString m_lucideName;
    int m_glyphPx;
    bool m_hovered = false;
    bool m_keyboardFocus = false;
};

// 歌词沉浸覆盖层（详见文件头注释）
class LyricOverlayWidget final : public QWidget
{
    Q_OBJECT
    // 通过可写的几何属性同步滑动动画和内部控件布局。
    Q_PROPERTY(QRect slideGeometry READ slideGeometry WRITE setSlideGeometry)

public:
    enum class Phase { Closed, Opening, Open, Closing };
    Q_ENUM(Phase)

    explicit LyricOverlayWidget(QWidget *parent);

    // 装配：舞台宿主 + 覆盖播放条 + title 栏（浮层 z 序用）
    void initialize(LyricPageHost *stage, QWidget *playBar, QWidget *titleBar);

    void openPage();
    void closePage();

    Phase phase() const { return m_phase; }
    bool isOpen() const { return m_phase == Phase::Open; }
    // 页面处于任一活动态（打开中/已打开/关闭中）——Esc 分层与驱动判定用
    bool active() const { return m_phase != Phase::Closed; }

    QRect slideGeometry() const { return geometry(); }
    void setSlideGeometry(const QRect &rect) { setGeometry(rect); }

    int hideOffset() const { return m_hideOffset; }
    qreal chromeOpacity() const;

    // 窗口尺寸变化：覆盖层跟随父全量矩形；动画中同步终态目标
    void syncWindowResize();

    // 鼠标活动时恢复控件并重新计时。
    void nudgeMouseActivity();
    void setStyleActive(bool active);

    // 驱动可跳过静止等待时间。
    void forceHideChrome();

    // 根据 Style.lyricHideGui 切换自动隐藏。
    void setAutoHideEnabled(bool enabled);

    // 落定后浮到 title 栏之上的顶部按钮组（ShellWindow 逐个 QWK 标记用）
    QList<QWidget *> chromeButtons() const;
    QWidget *translateButton() const { return m_translateBtn; }
    // 主题与样式按钮也作为弹窗的开关锚点。
    QWidget *themeButton() const { return m_themeBtn; }
    QWidget *styleButton() const { return m_styleBtn; }

    // 舞台注入消费的实时值（ShellWindow 同步进 LyricShellPage 宿主属性）
    int playBarY() const;

public slots:
    void setTranslationAvailable(bool available);

signals:
    void collapseRequested();      // 收起钮（ShellWindow::closeLyricPage）
    void themeDialogRequested();   // 歌词界面对话框
    void styleDialogRequested();   // 播放器样式对话框
    void translateToggled(bool open);
    void hideOffsetChanged(int offset);
    void chromeEngaged();          // 滑入落定：按钮浮上 title 栏（QWK 标记时机）
    void chromeDisengaged();       // 滑出启动：撤标 + 按钮收回页内
    void slideOutFinished();       // 播放条回位/状态恢复时机
    void slideInFinished();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void applyLayout();
    void animateHideTo(int target);
    void startSlide(const QRect &to, bool opening);
    void finishSlide();
    QRect pageRect() const;
    int stageBtnY() const;

    LyricPageHost *m_stage = nullptr;
    QWidget *m_playBar = nullptr;
    QWidget *m_titleBar = nullptr;

    LyricIconButton *m_collapseBtn = nullptr;
    LyricIconButton *m_themeBtn = nullptr;
    LyricIconButton *m_styleBtn = nullptr;
    LyricIconButton *m_translateBtn = nullptr;

    Phase m_phase = Phase::Closed;
    int m_hideOffset = 0;
    bool m_autoHideEnabled = true;
    bool m_styleActive = false;

    QPropertyAnimation m_slide;
    QVariantAnimation m_hide;
    QTimer m_hideDelay;
    QTimer m_slideWatchdog;      // 滑动超时后直接设置最终位置
    bool m_mouseFilterInstalled = false;
};

#endif // WANMUSIC_SHELL_LYRICOVERLAYWIDGET_H
