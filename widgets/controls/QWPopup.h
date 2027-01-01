// SPDX-License-Identifier: Apache-2.0

// 锚定控件的弹层，空间不足时沿屏幕边缘翻转。内容区保持透明，
// 统一绘制圆角和阴影。Grabbing 用于瞬时菜单，NonActivating 保留宿主焦点，
// InWindow 在宿主内绘制。外部点击和 Esc 最终都通过 closeEvent 通知调用方。
// 嵌套窗口从属于直接宿主，标题栏起拖由 MovePolicy 控制跟随或关闭。
#ifndef WANMUSIC_CONTROLS_QWPOPUP_H
#define WANMUSIC_CONTROLS_QWPOPUP_H

#include <QPointer>
#include <QEasingCurve>
#include <QPointF>
#include <QWidget>

class QWTheme;

class QWPopup : public QWidget
{
    Q_OBJECT
public:
    // 弹层相对锚点的边缘偏好（放不下自动翻转）
    enum class Edge { Below, Above, Left, Right };
    // InWindow 是宿主的普通子控件，随宿主裁剪，沿用非抓取式外点和 Esc。
    enum class ActivateMode { Grabbing, NonActivating, InWindow };
    // 宿主移动时默认跟随，也可立即关闭。
    enum class MovePolicy { Follow, CloseOnMove };

    explicit QWPopup(ActivateMode mode = ActivateMode::Grabbing,
                     QWidget *parent = nullptr);
    ~QWPopup() override;

    // 内容注入（所有权归弹层； margins 已由基座承担，内容别再自画方底）
    void setContent(QWidget *content);
    QWidget *content() const { return m_content; }

    // 可按控件内的局部区域定位，例如右键点击的一个点。
    void setAnchor(QWidget *anchor, const QRect &localRect = {});
    QWidget *anchor() const { return m_anchor.data(); }

    void setPreferredEdge(Edge edge) { m_edge = edge; }
    void setAnchorAlign(Qt::Alignment align) { m_align = align; }
    void setAnchorGap(int px) { m_gap = px; }
    void setMenuFrame(bool enabled) { m_menuFrame = enabled; update(); }
    void setShadowEnabled(bool on) { m_shadow = on; update(); }

    void setMovePolicy(MovePolicy policy) { m_movePolicy = policy; }
    MovePolicy movePolicy() const { return m_movePolicy; }

    // 参数变化时重算留白带，避免阴影在窗口边界被截断。
    void setShadowParams(const QPointF &offset, qreal blur);

    // 开关动画默认禁用。
    void setEnterAnimation(int duration, qreal fromOpacity, qreal fromScale,
                           const QEasingCurve &easing);
    void setExitAnimation(int duration, qreal toOpacity, qreal toScale,
                          const QEasingCurve &easing);

    // 阴影留白带宽度（宿主做「气泡宽 = 锚点宽」换算用：内容最小宽 =
    // 目标气泡宽 - 2×本值；随阴影参数自适应，恒 ≥ 16 且 ≥ offset+extent+2）
    int contentMargin() const;

    void popup();          // 定位 + 显示（幂等；等价 QMenu::popup 语义）
    virtual void reposition();  // 按锚点现位置重排（锚点移动/内容变尺寸后调用）
    bool isOpen() const { return isVisible(); }
    bool isClosing() const { return m_phase == Phase::Exiting; }

    // 气泡矩形（窗口坐标；外圈为阴影留白带，断言角部 alpha 用）
    QRect bubbleRect() const;

    // 检查点击位置是否位于标记为 qwDragChrome 的标题栏子树内。
    bool landsOnHostDragChrome(const QPoint &global) const;

    // 判断点击是否落在任一已打开的弹层中。
    static bool landsOnAnyOpenPopup(const QPoint &global);
    static bool hasOpenPopup() { return !openPopups().isEmpty(); }

signals:
    void closed();   // 任何途径关闭（Esc/外点/宿主/程序化）后发

protected:
    QRect anchorAvailableGeometry() const;
    QPoint anchoredPosition() const;   // 供子类在最终锚点上叠加滑动动画
    void paintEvent(QPaintEvent *event) override;
    void paintShadowAndBubble(QPainter *p, const QWTheme *theme, const QRectF &bubble);
    void keyPressEvent(QKeyEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    // 非激活弹层默认点击外部关闭。锚点及标题栏拖动区单独处理。
    virtual bool shouldDismissOnOutsidePress() const { return true; }

private:
    struct AnimSpec {
        int duration = 0;
        qreal fromOpacity = 1.0;
        qreal toOpacity = 1.0;
        qreal fromScale = 1.0;
        qreal toScale = 1.0;
        QEasingCurve easing;
        bool valid() const { return duration > 0; }
    };

    void installCloseWatchers();
    QRect desiredBubbleRect() const;   // 按边缘偏好/对齐/翻转后的全局气泡矩形
    void updateShadowGeometry();       // 阴影参数 → 留白带/布局 margin 重算
    void applyTransientParentChain();
    // 动画（enter/exit 共用一套驱动；快照 = 内容 grab，窗口全程原尺寸）
    void startAnim(const AnimSpec &spec);
    void finishAnim();
    QPixmap contentSnapshot();         // 内容快照（按窗口 DPR；绘制级缩放用）

    enum class Phase { Idle, Entering, Exiting };
    ActivateMode m_mode;
    QPointer<QWidget> m_anchor;
    QRect m_anchorRect;
    QWidget *m_content = nullptr;
    Edge m_edge = Edge::Below;
    Qt::Alignment m_align = Qt::AlignLeft;
    int m_gap = 8;
    bool m_menuFrame = false;
    bool m_shadow = true;
    bool m_watchersInstalled = false;   // 宿主 hide/destroy 监听只装一次
    MovePolicy m_movePolicy = MovePolicy::Follow;

    // 1px 下移使下缘仅比上缘多 2px，横向无偏移。
    QPointF m_shadowOffset{0, 1};
    qreal m_shadowBlur = 16;
    int m_margin = 16;                  // 留白带 = max(16, max|offset|+extent+2)

    AnimSpec m_enter, m_exit;
    Phase m_phase = Phase::Idle;
    bool m_forceClose = false;          // 出场动画毕放行真关（防无限淡出振荡）
    class QVariantAnimation *m_anim = nullptr;   // 0..1 原始进度（easing 内插）
    QPixmap m_snap;                     // 内容快照（动画期间替真身绘制）
    qreal m_scale = 1.0;                // 当前绘制缩放（1 = 原尺寸）

    static QList<QWPopup *> &openPopups();   // NonActivating Esc/外点分层（栈顶优先）
};

#endif // WANMUSIC_CONTROLS_QWPOPUP_H
