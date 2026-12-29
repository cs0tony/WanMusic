// SPDX-License-Identifier: Apache-2.0
// Modified for WanMusic.

#pragma once

#include <QString>

// 全局应用字体。mode: 0 = Figtree（英文；中文等缺字由 Qt 按字符回退到系统字体）
//                      1 = 系统默认
//                      2 = fontStyle 指定的字体
namespace AppFont {

// 写进 QGuiApplication。只影响之后创建的 QML Text，已有 Text 由 App 刷新。
void apply(int mode, const QString &fontStyle);

// 当前生效的文本主字体族（apply 时记录：mode0=Figtree / mode1=系统默认 /
// mode2=自定义；apply 未调用时退回 QGuiApplication 当前族）。供自绘纯文本
// 控件钉族用——全局字体链里 lucide 图标族紧随其后甚至居首（globalFont=1
// 默认链即 lucide 打头），自绘路径不经 QSS 合并，缺字回退不稳时纯数字
// 文本会被图标族吞字（进度条时间气泡只剩冒号的根因）。
QString textFamily();

}