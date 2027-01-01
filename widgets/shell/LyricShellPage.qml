// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.

//
// 歌词界面运行在独立的 QQuickWidget 引擎中，共用播放、歌词和样式单例。
// 先提供频谱数据再加载界面。外部 QML 插件在同一视图中提供样式选项。
pragma ComponentBehavior: Bound
import QtQuick
import QtCore as Core
import WanMusic 1.0

Item {
    id: root

    // 宿主通过覆盖层同步以下运行状态。
    property int hostHideHeight: 0          // 沉浸自动隐藏偏移（0/76）
    property bool hostOpenTranslate: true   // 翻译开关
    readonly property int hostLyricType: Style.lyricLayoutMode           // 主题模式 0默认/1封面/2歌词
    readonly property int hostLyricMoveMs: Style.lyricCalibrationMs         // 歌词位置校准 ms
    property color hostMainColor: "#18181b"
    property color hostSecondColor: "#25252a"
    property color hostThirdColor: "#343439"

    readonly property var selected: ExtensionCatalog.selectedLyrics
    readonly property string defaultSource: "qrc:/WanMusic/layout/MainLyric.qml"
    readonly property string lyricThemeSource: selected.source || defaultSource

    // 关闭动画期间仍然占用输入，动画完成才让宿主恢复顶栏、播放条及快捷键。
    property bool styleOpen: false
    readonly property bool styleActive: styleLayer.active
    onStyleOpenChanged: {
        if (styleOpen && !styleLayer.active)
            styleLayer.active = true
        else if (!styleOpen && styleLayer.item && styleLayer.item.opacity === 0)
            styleLayer.active = false
    }
    function releaseStyle(): void {
        styleOpen = false
        styleLayer.active = false
    }

    // 频谱渲染目标是 QQuickWidget 的离屏窗口。构造时窗口可能尚未附着，
    // 因此在窗口就绪后赋值并监听 windowChanged。
    GetWave {
        id: shellWave
        engine: Playback.player
        enabled: root.window !== null && Style.waveDisplay
                 && root.selected.builtin === true
                 && loader.status === Loader.Ready && root.visible
        bands: 128
    }
    Component.onCompleted: {
        // 先注入再加载：MainLyric 构造期即消费 Options.getWave.wavePath，
        // 顺序颠倒会产生 null 波形绑定告警。窗口未附着时 renderWindow 留待
        // onWindowChanged 跟随（QQuickWidget 的离屏窗口晚于组件完成）。
        if (root.window)
            shellWave.renderWindow = root.window
        Options.mainLayout = root
        Options.getWave = shellWave
        loader.active = true
    }
    onWindowChanged: win => { if (win) shellWave.renderWindow = win }

    // MusicApi 提供时间轴和 320ms 心跳。暂停时仍需响应跳转、校准和手动滚动后的归位。
    Binding { target: MusicApi; property: "lyricPositionMs"; value: Playback.player.position }
    Binding { target: MusicApi; property: "lyricOffsetMs"; value: root.hostLyricMoveMs }
    Binding {
        target: MusicApi
        property: "lyricFollowActive"
        value: root.visible && loader.status === Loader.Ready && Playback.player.onMedia
    }
    Connections {
        target: MusicApi
        function onLyricFuncted(): void {
            if (loader.item && typeof loader.item.timerFunction === "function")
                loader.item.timerFunction()
        }
    }
    // Widgets 关闭时先卸载场景，QML 引擎和进程单例仍存活。
    Component.onDestruction: MusicApi.lyricFollowActive = false

    Loader {
        id: loader
        anchors.fill: parent
        active: false   // Component.onCompleted 注入 getWave 后再加载（见上）
        source: root.lyricThemeSource
        onItemChanged: root.releaseStyle()
        onLoaded: root.inject(loader.item)
        onStatusChanged: {
            if (status === Loader.Error && source != root.defaultSource)
                ExtensionCatalog.selectLyrics("builtin.default")
        }
    }

    // 只在打开时创建弹层，选项的声明上下文始终是正在运行的歌词插件。
    Loader {
        id: styleLayer
        anchors.fill: parent
        active: false
        focus: active
        sourceComponent: FocusScope {
            id: modal
            objectName: "lyricStyleLayer"
            focus: true
            opacity: 0
            Component.onCompleted: {
                Options.changeTheme()
                forceActiveFocus()
                opacity = 1
            }
            Connections {
                target: root
                function onStyleOpenChanged(): void { modal.opacity = root.styleOpen ? 1 : 0 }
            }
            Behavior on opacity {
                NumberAnimation {
                    duration: 140
                    easing.type: Easing.OutCubic
                    onRunningChanged: {
                        if (!running && !root.styleOpen && modal.opacity === 0)
                            styleLayer.active = false
                    }
                }
            }
            Keys.onEscapePressed: event => {
                root.styleOpen = false
                event.accepted = true
            }
            // 整页遮罩独立接收按下、释放、滚轮和双击，避免误点歌词和封面。
            Rectangle { anchors.fill: parent; color: "#50000000" }
            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.AllButtons
                hoverEnabled: true
                preventStealing: true
                onClicked: root.styleOpen = false
                onWheel: wheel => wheel.accepted = true
            }
            SystemPalette { id: surface }
            Rectangle {
                id: panel
                objectName: "lyricStylePanel"
                anchors.centerIn: parent
                width: Math.max(1, Math.min(640, parent.width - 32))
                height: Math.min(Math.max(88, parent.height - 72), 70 + rows.implicitHeight)
                radius: 14
                color: surface.window
                border.color: surface.mid
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.AllButtons
                    onWheel: wheel => wheel.accepted = true
                    onPressed: modal.forceActiveFocus()
                }
                Text {
                    x: 20; y: 18; height: 24
                    verticalAlignment: Text.AlignVCenter
                    text: qsTr("播放器样式")
                    color: surface.windowText
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                }
                Rectangle {
                    id: closeButton
                    objectName: "lyricStyleClose"
                    x: parent.width - 44; y: 18
                    width: 24; height: 24; radius: 9
                    color: closeMouse.containsMouse ? Theme.hoverColor : "transparent"
                    border.color: activeFocus ? surface.highlight : surface.mid
                    activeFocusOnTab: true
                    Accessible.name: qsTr("关闭")
                    Accessible.role: Accessible.Button
                    Accessible.onPressAction: root.styleOpen = false
                    Keys.onSpacePressed: root.styleOpen = false
                    Keys.onReturnPressed: root.styleOpen = false
                    QTip {
                        text: closeButton.Accessible.name
                        visible: root.styleOpen && closeMouse.containsMouse && !closeMouse.pressed
                    }
                    Repeater {
                        model: [-45, 45]
                        Rectangle {
                            required property int modelData
                            anchors.centerIn: parent
                            rotation: modelData
                            antialiasing: true
                            width: 13; height: 1.5; radius: 0.75
                            color: surface.windowText
                        }
                    }
                    MouseArea {
                        id: closeMouse
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        hoverEnabled: true
                        onClicked: root.styleOpen = false
                    }
                }
                Flickable {
                    id: scroll
                    objectName: "lyricStyleScroll"
                    x: 20; y: 54
                    width: parent.width - 28
                    height: parent.height - 70
                    contentWidth: width
                    contentHeight: rows.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.VerticalFlick
                    QScrollBar.vertical: QScrollBar {}
                    Column {
                        id: rows
                        width: scroll.width - 12
                        spacing: 10
                        SettingItem {
                            label: qsTr("标准歌词大小")
                            QSlider {
                                objectName: "lyricStyleSize"
                                anchors.right: parent.right
                                width: 160
                                from: 0; to: 20; stepSize: 2
                                leftText: true
                                wheelEnabled: false
                                value: Style.lyricSize
                                onMoved: Style.lyricSize = value
                            }
                        }
                        SettingItem {
                            label: qsTr("歌词位置校准")
                            QSlider {
                                objectName: "lyricStyleOffset"
                                anchors.right: parent.right
                                width: 160
                                from: -5000; to: 5000; stepSize: 200
                                leftText: true
                                wheelEnabled: false
                                valueText: (value / 1000).toFixed(1) + "s"
                                value: root.hostLyricMoveMs
                                onMoved: Style.lyricCalibrationMs = value
                            }
                        }
                        SettingItem {
                            label: qsTr("自动进入沉浸模式")
                            QSwitch {
                                objectName: "lyricStyleHide"
                                anchors.right: parent.right
                                width: 120
                                switchTrue: Style.lyricHideGui
                                onToggled: Style.lyricHideGui = !Style.lyricHideGui
                            }
                        }
                        Loader {
                            objectName: "lyricStyleOptions"
                            onLoaded: root.connectStyleSettings(loader.item, item)
                            width: rows.width
                            sourceComponent: loader.item && loader.item.styleOptions
                                             ? loader.item.styleOptions : null
                            visible: status === Loader.Ready
                        }
                    }
                }
            }
        }
    }

    // 有些插件为舞台和面板各建一份 Settings。sync() 只同步存储，不通知
    // 另一份实例的 QML 属性。仅转发插件明确声明的同分组、同位置的设置；
    // 信号发送者随面板一起释放，无需轮询或重载歌曲场景。
    function connectStyleSettings(scene, panel): void {
        if (!scene || !scene.settingsCategory || !panel)
            return
        const target = scene.resources.find(obj => obj instanceof Core.Settings
            && obj.category === scene.settingsCategory)
        if (!target)
            return
        function link(item) {
            for (const source of item.resources) {
                if (!(source instanceof Core.Settings) || source === target
                    || source.category !== target.category || source.location.toString() !== target.location.toString())
                    continue
                for (const key of Object.keys(source)) {
                    if (key === "objectName" || key === "category" || key === "location"
                        || !(key in target) || typeof source[key] === "function")
                        continue
                    const changed = source[key + "Changed"]
                    if (changed)
                        changed.connect(() => { target[key] = source[key] })
                }
                return
            }
            for (const child of item.children) {
                if (child instanceof Loader && child.item)
                    link(child.item)
            }
        }
        link(panel)
    }

    // 向插件注入只读绑定。样式写入必须经过 requestStyle 的白名单。
    function inject(it) {
        if (!it) return;
        const src = {
            position: () => Playback.player.position,
            playbackRate: () => Playback.player.playbackRate,
            playing: () => Playback.inplay,
            mediaActive: () => Playback.player.onMedia,
            lyricsModel: () => MusicApi.lyricsData || [],
            translateModel: () => MusicApi.lyricsTranslate || [],
            currentIndex: () => MusicApi.lyricIndex,
            title: () => Playback.musicTitle,
            artist: () => Playback.musicArtist,
            coverUrl: () => Playback.player.urlStr || "qrc:/WanMusic/resources/app/rainbowMusicIcon.jpg",
            mainColor: () => root.hostMainColor,
            secondColor: () => root.hostSecondColor,
            thirdColor: () => root.hostThirdColor,
            hideHeight: () => root.hostHideHeight,
            lyricSize: () => Style.lyricSize,
            basicCd: () => Style.lyricBasicCd,
            lyricType: () => root.hostLyricType,
            lyricMove: () => root.hostLyricMoveMs,
            openTranslate: () => root.hostOpenTranslate
        };
        for (const k in src)
            if (k in it) it[k] = Qt.binding(src[k]);
        if ("requestStyle" in it)
            it.requestStyle = (key, value) => {
                // 只允许修改受支持的样式项。
                if (key === "basicCd") Style.lyricBasicCd = value === true;
                else if (key === "lyricType") Style.lyricLayoutMode = Math.max(0, Math.min(2, Number(value)));
                else if (key === "waveDisplay" || key === "premiumLyricAnime")
                    Style[key] = value === true;
            };
    }
}
