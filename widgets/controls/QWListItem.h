// SPDX-License-Identifier: Apache-2.0

// 菜单和媒体列表共用行控件。来源和时长在悬停时换成操作按钮，
// 为两者预留较大的宽度以固定标题位置。仅在文字截断时显示提示。
#ifndef WANMUSIC_CONTROLS_QWLISTITEM_H
#define WANMUSIC_CONTROLS_QWLISTITEM_H

#include "QWElidedTips.h"
#include <QPixmap>
#include <QWidget>
#include <functional>

class QWListItem : public QWidget
{
    Q_OBJECT
public:
    explicit QWListItem(QWidget *parent = nullptr);

    void setTitle(const QString &title);
    void setSubtitle(const QString &subtitle);     // 非空 → 双行态（行高 44）
    void setIconName(const QString &lucideName);   // 前置图标（QWIcon 字形）
    void setTrailingText(const QString &text);     // 右端尾注（次级文本）
    void setActionWidget(QWidget *widget);         // 右端操作钮槽（所有权归行）

    void setSelected(bool on);
    bool isSelected() const { return m_selected; }
    QString title() const { return m_title; }

    void setLeadingText(const QString &text);
    QString leadingText() const { return m_leading; }
    void setCurrent(bool on);
    bool isCurrent() const { return m_current; }

    // 非负半径使用整行背景，默认值 -1 使用内缩背景。
    void setPillShape(qreal radius);
    qreal pillShape() const { return m_pillRadius; }

    // 勾选与选中相互独立。可勾选行始终保留图标列，使各行文字对齐。
    void setCheckable(bool on);
    void setChecked(bool on);
    bool isCheckable() const { return m_checkable; }
    bool isChecked() const { return m_checked; }

    void setCoverPixmap(const QPixmap &cover);
    void setCoverProvider(std::function<QPixmap()> provider, bool reserveSpace = false);
    void setInfoText(const QString &text);       // 来源（右对齐，时长左侧）
    void setDurationText(const QString &text);   // 时长（右对齐贴行右缘）
    QString infoText() const { return m_info; }
    QString durationText() const { return m_duration; }
    void setHovered(bool on); // 布局变化时可主动同步静止光标下的行
    bool isTrailingSwapped() const { return m_hovered && trailingSwap(); }
    // 最近一次绘制的文字矩形，使用行内坐标。
    QRect lastTitleRect() const { return m_paintTitleRect; }
    QRect lastInfoRect() const { return m_paintInfoRect; }
    QRect lastDurationRect() const { return m_paintDurationRect; }

    QSize sizeHint() const override;

signals:
    void clicked();
    void hoveredChanged(bool hovered);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool event(QEvent *event) override;

private:
    void relayoutAction();
    bool selectingRows() const { return m_checkable && !m_leading.isEmpty(); }
    bool trailingSwap() const;             // 信息链 + 操作钮组同设
    int trailingReserve(bool includeAction = true) const;           // 文本区右限预留（悬停切换零位移）
    void contentSpan(int *textX, int *rightLimit) const;   // 主/副文本可用区间

    QString m_title;
    QString m_subtitle;
    QString m_trailing;
    QString m_iconName;
    QString m_leading;
    QString m_info;
    QString m_duration;
    std::function<QPixmap()> m_coverProvider;
    bool m_hasCover = false;
    bool m_reserveCover = false;
    QWidget *m_action = nullptr;
    qreal m_pillRadius = -1.0;   // >=0 全行胶囊半径；<0 内缩胶囊（缺省）
    bool m_hovered = false;
    bool m_selected = false;
    bool m_current = false;
    bool m_checkable = false;
    bool m_checked = false;
    QWElidedTips m_tips;
    QRect m_paintTitleRect;         // 最近一次 paint 的主文本矩形
    QRect m_paintInfoRect;          // … 信息链矩形（悬停交换态为空）
    QRect m_paintDurationRect;      // … 时长矩形（悬停交换态为空）
};

#endif // WANMUSIC_CONTROLS_QWLISTITEM_H
