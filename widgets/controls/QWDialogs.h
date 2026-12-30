// SPDX-License-Identifier: Apache-2.0

// QWDialogHost 维护对话框栈，Esc 只关闭栈顶。QWTip 提供全局短提示，
// QWMenuUtil 负责将菜单限制在可用屏幕内。
#ifndef WANMUSIC_CONTROLS_QWDIALOGS_H
#define WANMUSIC_CONTROLS_QWDIALOGS_H

#include <QColor>
#include <QFrame>
#include <QLabel>
#include <QMenu>
#include <QObject>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

class QWDialogHost;
class QWButton;
class QScrollArea;

// ------------------------------------------------------------- QWDialog

class QWDialog : public QWidget
{
    Q_OBJECT
public:
    explicit QWDialog(QWidget *parent = nullptr);

    // 内容区（调用方填充；所有权归对话框）
    QVBoxLayout *contentLayout() const { return m_content; }
    void setTitle(const QString &title);

    void setButtons(const QString &confirm, const QString &cancel,
                    bool dangerConfirm = false);
    void setConfirmEnabled(bool enabled);
    void setConfirmOnly(const QString &text);
    void setCancelOnly(const QString &text);
    void hideButtons();

    // 仅歌词选项允许点穿背景，确认框必须明确选择。
    void setLightDismiss(bool on);
    bool lightDismiss() const { return m_lightDismiss; }

    // 锚点按钮自行切换弹窗，按下时不作外部点击处理，避免释放事件重新打开弹窗。
    void setToggleAnchor(QWidget *anchor);
    QWidget *toggleAnchor() const { return m_toggleAnchor.data(); }

    // 右上角关闭钮（QWButton 字形钮：token 化墨色/hover，主题联动）。缺省
    // 不创建；确认框类已有明确按钮行不启用。
    void setCloseButtonVisible(bool on);
    bool closeButtonVisible() const;

    // 一次性表单：在调用页所在主窗内打开，保留标题栏拖拽，不创建系统模态窗。
    // 调用方仍通过 contentLayout() 填充；长表单滚动，按钮行不随内容滚走。
    // 只读详情可选点击本层遮罩关闭，嵌套对话框和主窗标题栏不算外点。
    void openInWindow(bool dismissOutside = false);
    void reject();

    // 便捷静态：信息 / 确认框（回调式，非阻塞主循环）
    static void info(const QString &title, const QString &text);
    static void confirm(const QString &title, const QString &text,
                        const std::function<void()> &onAccept,
                        const QString &confirmText = QStringLiteral("确定"),
                        bool danger = false);

signals:
    void accepted();
    void rejected();

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    bool focusNextPrevChild(bool next) override;

private:
    void placeInWindow();
    int m_preferredWidth = 0;
    bool m_closing = false;
    QPointer<QWidget> m_layer;
    QPointer<QWidget> m_ownerPage;
    QPointer<QWidget> m_previousFocus;
    QScrollArea *m_scroll = nullptr;
    QLabel *m_title = nullptr;
    QVBoxLayout *m_content = nullptr;
    QWidget *m_buttonRow = nullptr;
    QWButton *m_confirm = nullptr;
    QWButton *m_cancel = nullptr;
    QWButton *m_closeBtn = nullptr;
    bool m_lightDismiss = false;
    QPointer<QWidget> m_toggleAnchor;
    friend class QWDialogHost;
};

// ------------------------------------------------------------- QWDialogHost

class QWDialogHost final : public QObject
{
    Q_OBJECT
public:
    static QWDialogHost *instance();

    void bindWindow(QWidget *window) { m_window = window; }
    QWidget *owner(QWidget *parent) const;
    void push(QWDialog *dialog);
    void pop(QWDialog *dialog);           // 出链
    int escDepth() const { return m_stack.size(); }
    QWDialog *top() const { return m_stack.isEmpty() ? nullptr : m_stack.last(); }

    // 菜单/覆盖窗等非 QWDialog 层计数（Esc 分层用；菜单自管生命周期）
    void bumpExternalLayer() { ++m_externalLayers; }
    void dropExternalLayer() { m_externalLayers = qMax(0, m_externalLayers - 1); }
    int totalDepth() const { return m_stack.size() + m_externalLayers; }

private:
    explicit QWDialogHost();
    bool eventFilter(QObject *watched, QEvent *event) override;
    QPointer<QWidget> m_window;

    QList<QWDialog *> m_stack;
    int m_externalLayers = 0;
};

// ------------------------------------------------------------- QWTip

class QWTip final : public QWidget
{
    Q_OBJECT
public:
    // 统一挂在主窗，避免活动对话框、菜单或切换应用改变提示的归属。
    static void bindWindow(QWidget *host);
    static constexpr int kTop = 64;
    static constexpr int kHeight = 34;

    // type 取 0、1、2 分别表示信息、警告、错误。
    static void show(const QString &text, int type = 0);
    static void showFor(const QString &text, int type, int msecs);

private:
    explicit QWTip(QWidget *host);
    void place();
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    static QPointer<QWTip> s_tip;
    QTimer m_hide;
    int m_type = 0;
};

// ------------------------------------------------------------- QWMenuUtil

// 使用独立的样式选择器，让账号菜单、安装菜单等普通 QMenu 保持原样。
class QWContextMenu final : public QMenu
{
    Q_OBJECT
public:
    explicit QWContextMenu(QWidget *parent) : QMenu(parent)
    {
        setWindowFlag(Qt::FramelessWindowHint);
        setAttribute(Qt::WA_TranslucentBackground);
    }
};

namespace QWMenuUtil
{
void styleTrackMenu(QMenu *menu);
QIcon trackIcon(const QString &name);
// popup 非阻塞，局部栈对象会随函数返回析构。栈上的右键菜单应使用 execClamped。
void popupClamped(QMenu *menu, const QPoint &globalPos);
// 阻塞式弹出：位置钳制 + exec（菜单项经 addAction(text,ctx,functor) 连接的
// 在 exec 内直接触发；取选中项用返回值）。
QAction *execClamped(QMenu *menu, const QPoint &globalPos);
}

#endif // WANMUSIC_CONTROLS_QWDIALOGS_H
