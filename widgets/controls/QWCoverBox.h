// SPDX-License-Identifier: Apache-2.0

// 封面和头像共用圆角裁切、占位图标与加载动画，避免方形位图盖住圆角。
#ifndef WANMUSIC_CONTROLS_QWCOVERBOX_H
#define WANMUSIC_CONTROLS_QWCOVERBOX_H

#include "QWTheme.h"

#include <QPixmap>
#include <QWidget>

class QWLoadingOverlay;
class CoverHoverOverlay;

class QWCoverBox final : public QWidget
{
    Q_OBJECT
public:
    explicit QWCoverBox(QWidget *parent = nullptr);

    void setCornerRadius(qreal r);   // 圆角（自动钳制半边；setCircle 时忽略）
    void setCircle(bool on);         // 正圆形态（头像语义）
    void setPlaceholder(const QString &lucideName); // 空位图占位字形（空串=无）
    void setGlyphPixelSize(int px);  // 占位字形字号（默认 16）
    void setSurfaceRole(QWTheme::Role role);        // 面底色（默认 Raised）
    // 位图：居中裁切（KeepAspectRatioByExpanding 语义）+ 圆角裁片；空图=占位
    void setCoverPixmap(const QPixmap &pm);
    // 固定大小的封面随屏幕像素密度重新取图。播放条由播放器管理加载状态。
    void setCoverSource(const QString &url, int requestPixels, bool showLoading = true);
    QPixmap coverPixmap() const { return m_pixmap; }
    void setLoading(bool on);        // 旋转弧线（内置 QWLoadingOverlay）
    bool isLoading() const;

    // 可选的悬停层和封面共用 clicked 信号。加载时隐藏，加载结束后按鼠标位置恢复。
    void setHoverToggleEnabled(bool on);              // 仅显式开启的宿主生效
    void setHoverIconName(const QString &lucideName); // 语义随歌词页状态切换
    QString hoverIconName() const { return m_hoverIconName; }
#ifdef WANMUSIC_ENABLE_UI_TESTS
    // 悬停层的状态和图标边界。
    bool isHoverOverlayShown() const;
    qreal hoverOpacity() const;
    QRectF hoverGlyphRect() const;
    QWidget *hoverOverlayProbe() const;
#endif

signals:
    void clicked();

protected:
    bool event(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    void loadCover();
    QPainterPath clipPath() const;   // 当前形态的圆角裁切路径
    void refreshHoverOverlay();      // 悬停层显隐重算（光标/loading/开关三真值）

    qreal m_radius = 8.0;
    bool m_circle = false;
    QString m_placeholder;
    int m_glyphPx = 16;
    QWTheme::Role m_surface = QWTheme::Role::Raised;
    QPixmap m_pixmap;
    QString m_coverUrl;
    int m_requestPixels = 0;
    bool m_manageLoading = false;
    quint64 m_coverRequest = 0;
    QWLoadingOverlay *m_loadingOverlay = nullptr;
    CoverHoverOverlay *m_hoverOverlay = nullptr;   // 惰性建（显式开启时）
    bool m_hoverEnabled = false;
    bool m_cursorInside = false;
    QString m_hoverIconName;
};

#endif // WANMUSIC_CONTROLS_QWCOVERBOX_H
