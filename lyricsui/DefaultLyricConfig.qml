// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.

// 默认歌词界面自有设置，在界面和样式面板间共享。
pragma Singleton
import QtCore
import QtQuick

Settings {
    category: "DefaultLyrics"

    property int bgStyle: 0            // 0 流体 / 1 图片 / 2 视频 / 3 平面星空
    property string bgImage: ""
    property string bgVideo: ""
    property bool showTitle: true      // 封面下方显示歌曲名
    property bool showArtist: true     // 封面下方显示歌手名
    property bool coverReflection: false // 封面下方显示封面倒影
    property real lyricSpacingScale: 1.0
    property int lyricCardAngle: 0
    property real lyricCurrentScale: 1.02
    property real lyricIdleAlpha: 0.26
    property color lyricSungColor: "#ffffff"
    property color lyricLineColor: "#ffffff"
}
