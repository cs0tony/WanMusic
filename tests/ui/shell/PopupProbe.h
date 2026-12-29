// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "widgets/controls/QWPopup.h"

namespace PopupProbe {
inline QRect bubbleGlobal(QWidget *widget)
{
    const QRect bubble = static_cast<QWPopup *>(widget)->bubbleRect();
    return QRect(widget->mapToGlobal(bubble.topLeft()), bubble.size());
}

inline QPixmap foreground(QWidget *popup)
{
    if (popup->isWindow())
        return popup->grab();
    // 子控件 grab 会合成宿主的不透明背景，另取透明底上的前景检查圆角和阴影。
    const qreal dpr = popup->devicePixelRatioF();
    QPixmap raw(popup->size() * dpr);
    raw.setDevicePixelRatio(dpr);
    raw.fill(Qt::transparent);
    popup->render(&raw, QPoint(), QRegion(), QWidget::DrawChildren);
    return raw;
}

template<class Check>
QImage capture(QWidget *popup, const QString &prefix, const QString &tag, Check check)
{
    if (!popup || !popup->isVisible()) {
        check(tag + "-grab", false, QStringLiteral("popup invisible"));
        return {};
    }
    if (!popup->isWindow()) {
        const QString hostPath = prefix + tag + "-host.png";
        check(tag + "-host-grab", popup->window()->grab().save(hostPath), hostPath);
    }
    const QPixmap pm = foreground(popup);
    const QString path = prefix + tag + ".png";
    check(tag + "-grab", pm.save(path), path);
    return pm.toImage();
}

// 登录窗口 / 播放器选项 / 播放队列同一标准：单轮廓，透明角，气泡中心不透明，双侧投影等深。
template<class Check>
auto outlineCheck(const QString &prefix, Check check)
{
    return [prefix, check](QWidget *popup, const QString &tag) {
        const QImage img = capture(popup, prefix, tag, check);
        if (img.isNull()) {
            check(tag + "-image", false, QStringLiteral("load fail"));
            return;
        }
        const int midY = img.height() / 2;
        const int cornerA = img.pixelColor(0, 0).alpha();
        const int centerA = img.pixelColor(img.width() / 2, midY).alpha();
        int runs = 0;
        bool inRun = false;
        for (int x = 0; x < img.width(); ++x) {
            const bool opaque = img.pixelColor(x, midY).alpha() >= 250;
            if (opaque && !inRun)
                ++runs;
            inRun = opaque;
        }
        const int margin = static_cast<QWPopup *>(popup)->contentMargin();
        const int x = qBound(0, int((margin - 3) * img.devicePixelRatio()), img.width() - 1);
        const int left = img.pixelColor(x, midY).alpha();
        const int right = img.pixelColor(img.width() - x - 1, midY).alpha();
        check(tag + "-corner-alpha", cornerA == 0, QString::number(cornerA));
        check(tag + "-bubble-opaque", centerA == 255, QString::number(centerA));
        check(tag + "-single-outline", runs == 1, QString::number(runs));
        check(tag + "-shadow-ring", left > 0 && left <= 16 && left == right,
              QStringLiteral("alpha L/R=%1/%2 at x=%3").arg(left).arg(right).arg(x));
    };
}
} // namespace PopupProbe
