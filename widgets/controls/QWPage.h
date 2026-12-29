// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QHBoxLayout>
#include <QLabel>

namespace QWPage {
// 主视图页的滚动区铺满页面。左右留白只给一次，放在内容或固定页头上。
inline constexpr int kSide = 24;
// 按钮按标题行高留出上下内边距，图标尺寸独立。封面详情的独立操作行保持原高。
inline constexpr int kTitleActionHeight = 26;
inline constexpr int kMultiLineTitleActionHeight = 30;
inline constexpr int kActionHeight = 28;
// 只在标题行留出顶部间距，不压缩滚动视口或滚动条。
inline constexpr int kTitleTop = 12;
inline constexpr QMargins kHeader(kSide, kTitleTop, kSide, 0);
inline constexpr QMargins kHeaderInner(0, kTitleTop, 0, 0);
inline constexpr QMargins kSettings(kSide, kTitleTop, kSide, 24);
inline constexpr QMargins kContent(kSide, 0, kSide, 0);

// 同行按钮高度不一，文字跟随页头顶沿，不能跟随按钮垂直居中。
inline void setTitleStyle(QLabel *label)
{
    label->setObjectName(QStringLiteral("pageTitle"));
    label->setAlignment(Qt::AlignLeading | Qt::AlignTop);
}

inline QHBoxLayout *inset(QWidget *widget)
{
    auto *row = new QHBoxLayout;
    row->setContentsMargins(kContent);
    row->addWidget(widget);
    return row;
}
} // namespace QWPage
