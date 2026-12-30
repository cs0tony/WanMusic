// SPDX-License-Identifier: Apache-2.0

// 自绘标题栏，提供导航、设置与窗口操作。可拖动区域由窗口集成层注册。
#ifndef WANMUSIC_SHELL_TITLEBARWIDGET_H
#define WANMUSIC_SHELL_TITLEBARWIDGET_H

#include <QTimer>
#include <QImage>
#include <QWidget>

class QLabel;
class QWButton;
class QWLoadingOverlay;

class TitleBarWidget final : public QWidget
{
    Q_OBJECT
public:
    explicit TitleBarWidget(QWidget *parent = nullptr);
    void setScrollEdge(const QImage &edge, bool scrolled = false)
    {
        m_scrollEdge = edge;
        m_scrolled = scrolled;
        update();
    }

    QWButton *backButton() const { return m_back; }
    QWButton *forwardButton() const { return m_forward; }
    QLabel *breadcrumbLabel() const { return m_breadcrumb; }
    QWButton *fullScreenButton() const { return m_fullScreen; }
    QWButton *settingsButton() const { return m_settings; }
    // 非 macOS 的窗口系统钮（macOS 上为 nullptr，红绿灯走原生）
    QWButton *minimizeButton() const { return m_minimize; }
    QWButton *maximizeButton() const { return m_maximize; }
    QWButton *closeButton() const { return m_close; }

    // 将交互控件注册为标题栏内的可点击区域。
    QList<QWidget *> interactiveChildren() const;
    // 窗口代理接管后才显示自绘三键，保留系统边框时不重复显示。
    void setNativeFrame(bool native);

    // 沉浸模式保留右侧窗口操作，隐藏左侧导航。
    void setImmersive(bool immersive, bool stageMode = false);
    void setStageButtonsOpacity(qreal opacity);
    bool immersive() const { return m_immersive; }
    bool stageMode() const { return m_stageMode; }

    // 仅在存在前进历史且未进入沉浸模式时显示前进按钮。
    void setForwardAvailable(bool available);
    void setPageLoading(bool loading);
    bool forwardAvailable() const { return m_forwardAvailable; }

    void syncWindowState();

    // 最大化/还原切换（双击 title 栏与最大化钮共用；macOS 双击走系统原生）
    void toggleMaximizeRestore();
    // 进入全屏前记录窗口状态，退出时恢复。
    void toggleFullScreen();

private:
    QImage m_scrollEdge;
    bool m_scrolled = false;
    bool m_contentHovered = false;
    QWButton *m_back = nullptr;
    QWButton *m_forward = nullptr;
    QLabel *m_breadcrumb = nullptr;
    QWLoadingOverlay *m_spinner = nullptr;
    QTimer m_showDelay;
    bool m_pageLoading = false;
    QWButton *m_fullScreen = nullptr;
    QWButton *m_settings = nullptr;
    QWButton *m_minimize = nullptr;   // 仅非 macOS 创建
    QWButton *m_maximize = nullptr;
    QWButton *m_close = nullptr;
    Qt::WindowStates m_prevStates = Qt::WindowMaximized;
    bool m_nativeFrame = true;
    qreal m_stageButtonsOpacity = 1.0;
    bool m_immersive = false;
    bool m_stageMode = false;
    bool m_forwardAvailable = false;

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    // 左行可见性合成（沉浸态切换 / 前进可用性变化共用单点）
    void applyLeftRow();
};

#endif // WANMUSIC_SHELL_TITLEBARWIDGET_H
