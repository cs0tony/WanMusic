// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QColor>
#include <QWidget>

// 歌词舞台使用独立于应用深浅模式的前景。只标记贴在舞台上的控件，
// 避免音量、选项等子弹层也继承舞台的白色前景。
namespace QWStageColors {
inline const QColor ink(238, 238, 238);
inline const QColor hover(0, 0, 0, 51);
inline const QColor surface(28, 28, 31, 190);
inline const QColor track(255, 255, 255, 70);
inline const QColor selected(255, 255, 255, 55);
inline const QColor disabled(238, 238, 238, 128);

inline void apply(QWidget *widget, bool stage)
{
    widget->setProperty("lyricChrome", stage);
    widget->update();
}

inline bool active(const QWidget *widget)
{
    return widget->property("lyricChrome").toBool();
}
} // namespace QWStageColors
