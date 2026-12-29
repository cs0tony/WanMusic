// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs
import WanMusic 1.0

// Only the style panel instantiates the controls and file/color dialogs.
Column {
    spacing: 16

    SettingItem {
        label: "背景样式"
        isBigItem: true
        width: parent.width
        QWideDrop {
            x: 0
            y: 36
            width: parent.width
            model: ["流体", "图片", "视频", "星空"]
            choice: DefaultLyricConfig.bgStyle
            onTransformed: (choiced) => {
                DefaultLyricConfig.bgStyle = choiced;
            }
        }
    }
    SettingItem {
        label: DefaultLyricConfig.bgStyle === 2 ? "背景视频" : "背景图片"
        width: parent.width
        visible: DefaultLyricConfig.bgStyle === 1 || DefaultLyricConfig.bgStyle === 2
        Row {
            anchors.right: parent.right
            spacing: 10
            Rectangle {
                width: 88; height: 36; radius: height / 2
                color: Theme.primaryBlurColor
                border.width: 1
                border.color: Theme.primaryColor
                Text {
                    anchors.centerIn: parent
                    text: "选择"
                    color: Theme.textColor
                    font.pixelSize: 13
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: DefaultLyricConfig.bgStyle === 2 ? videoPick.open() : imagePick.open()
                }
            }
            Rectangle {
                width: 72; height: 36; radius: height / 2
                color: Theme.primaryBlurColor
                border.width: 1
                border.color: Theme.primaryColor
                Text {
                    anchors.centerIn: parent
                    text: "清除"
                    color: Theme.textColor
                    font.pixelSize: 13
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (DefaultLyricConfig.bgStyle === 2) DefaultLyricConfig.bgVideo = "";
                        else DefaultLyricConfig.bgImage = "";
                    }
                }
            }
        }
    }
    FileDialog {
        id: imagePick
        title: "选择背景图片"
        fileMode: FileDialog.OpenFile
        nameFilters: ["图片 (*.jpg *.jpeg *.png *.bmp *.webp)", "所有文件 (*)"]
        onAccepted: DefaultLyricConfig.bgImage = selectedFile.toString()
    }
    FileDialog {
        id: videoPick
        title: "选择背景视频"
        fileMode: FileDialog.OpenFile
        nameFilters: ["视频 (*.mp4 *.mov *.m4v *.avi *.wmv *.webm *.mkv)", "所有文件 (*)"]
        onAccepted: DefaultLyricConfig.bgVideo = selectedFile.toString()
    }
    SettingItem {
        label: "显示歌曲名"
        width: parent.width
        QSwitch {
            height: 36; width: 120
            anchors.right: parent.right
            switchTrue: DefaultLyricConfig.showTitle
            onToggled: DefaultLyricConfig.showTitle = !DefaultLyricConfig.showTitle
        }
    }
    SettingItem {
        label: "显示歌手名"
        width: parent.width
        QSwitch {
            height: 36; width: 120
            anchors.right: parent.right
            switchTrue: DefaultLyricConfig.showArtist
            onToggled: DefaultLyricConfig.showArtist = !DefaultLyricConfig.showArtist
        }
    }
    SettingItem {
        label: "封面倒影"
        width: parent.width
        QSwitch {
            height: 36; width: 120
            anchors.right: parent.right
            switchTrue: DefaultLyricConfig.coverReflection
            onToggled: DefaultLyricConfig.coverReflection = !DefaultLyricConfig.coverReflection
        }
    }
    SettingItem {
        label: "歌词间隔"
        width: parent.width
        QSlider {
            anchors.right: parent.right
            from: 6; to: 20; stepSize: 1
            width: 160; height: 36
            leftText: true
            valueText: (value / 10).toFixed(1) + "x"
            value: Math.round(DefaultLyricConfig.lyricSpacingScale * 10)
            onMoved: DefaultLyricConfig.lyricSpacingScale = value / 10
        }
    }
    SettingItem {
        label: "歌词卡片翻转"
        width: parent.width
        QSlider {
            anchors.right: parent.right
            from: 0; to: 60; stepSize: 5
            width: 160; height: 36
            leftText: true
            valueText: value + "°"
            value: DefaultLyricConfig.lyricCardAngle
            onMoved: DefaultLyricConfig.lyricCardAngle = value
        }
    }
    SettingItem {
        label: "当前行放大"
        width: parent.width
        QSlider {
            anchors.right: parent.right
            from: 100; to: 140; stepSize: 1
            width: 160; height: 36
            leftText: true
            valueText: (value / 100).toFixed(2)
            value: Math.round(DefaultLyricConfig.lyricCurrentScale * 100)
            onMoved: DefaultLyricConfig.lyricCurrentScale = value / 100
        }
    }
    SettingItem {
        label: "非当前行透明度"
        width: parent.width
        QSlider {
            anchors.right: parent.right
            from: 20; to: 100; stepSize: 1
            width: 160; height: 36
            leftText: true
            valueText: value + "%"
            value: Math.round(DefaultLyricConfig.lyricIdleAlpha * 100)
            onMoved: DefaultLyricConfig.lyricIdleAlpha = value / 100
        }
    }

    component ColorRow: SettingItem {
        id: option
        required property color value
        signal choose()
        Rectangle {
            anchors.right: parent.right
            width: 120
            height: 36
            radius: height / 2
            color: Theme.primaryBlurColor
            border.color: Theme.primaryColor
            Row {
                anchors.centerIn: parent
                spacing: 8
                Rectangle {
                    width: 14; height: 14; radius: 7
                    anchors.verticalCenter: parent.verticalCenter
                    color: option.value
                    border.color: Theme.primaryColor
                }
                Text {
                    text: Qt.colorEqual(option.value, "#ffffff") ? "默认" : option.value.toString().toUpperCase()
                    color: Theme.fontColor
                    font.pixelSize: 13
                }
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: option.choose()
            }
        }
    }
    ColorRow {
        label: "当前行逐字颜色"
        value: DefaultLyricConfig.lyricSungColor
        onChoose: picker.edit(true, value)
    }
    ColorRow {
        label: "歌词默认颜色"
        value: DefaultLyricConfig.lyricLineColor
        onChoose: picker.edit(false, value)
    }
    ColorPickerDialog {
        id: picker
        property bool sung: false
        function edit(progress: bool, value: color): void {
            sung = progress
            openColor(value)
        }
        onAccepted: {
            if (sung)
                DefaultLyricConfig.lyricSungColor = selectedColor
            else
                DefaultLyricConfig.lyricLineColor = selectedColor
        }
    }
}
