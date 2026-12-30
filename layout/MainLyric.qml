// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.
//
// 歌词界面模块（默认主题）：流体背景 / 封面 / 歌曲文本 / 歌词。
// 数据由宿主经下方注入属性提供，改样式一律经 request（宿主白名单），因此可用同接口插件替换。
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Templates

import QtQuick.Shapes
import QtQuick.Effects
import WanMusic 1.0

Item {
    id: mainLyrics
    // Without shader support an effect layer hides its source, including all
    // lyrics. Keep the plain text visible in that case, including timed lines.
    readonly property bool shaderEffects: GraphicsInfo.api !== GraphicsInfo.Software
    // ── 宿主注入（契约）──
    property real position: 0               // 播放进度 ms
    property real playbackRate: 1.0
    property bool playing: false
    property bool mediaActive: false        // 媒体在播放
    property var lyricsModel: []            // 歌词行 {time,text,info}
    property var translateModel: []         // 译文，与歌词行同下标
    property int currentIndex: 0            // 当前行索引（宿主定时器遍历列表后注入）
    property string title: ""
    property string artist: ""
    property string coverUrl: ""
    property color mainColor: "#18181b"
    property color secondColor: "#25252a"
    property color thirdColor: "#343439"
    property int hideHeight: 0              // 宿主沉浸模式偏移
    property int lyricSize: 0               // 歌词大小设置

    // 受控写入口：模块不直接改宿主状态，改样式一律经此请求（宿主按白名单处理）
    property var requestStyle: null
    function request(key: string, value: var): void {
        if (requestStyle) requestStyle(key, value);
    }

    // ── 对外状态（宿主注入，模块只渲染）──
    property bool basicCd: false             // false=封面卡片 true=经典黑胶
    property int lyricType: 0                // 0=默认 1=封面 2=歌词
    property bool openTranslate: true        // 是否显示译文
    property int lyricMove: 0                // 歌词位置校准 ms
    property bool typeChangeXAnime: false    // 主题模式位移过渡（模块内部使用）
    readonly property bool hasTranslate: translateModel.length > 0
    readonly property int standHeight: lyricSize + height / 32 + width / 56
    readonly property int piclong: width < 1280 ? height / 3 + width / 8 - 100 : height / 3 + 60

    // 主题模式变化时播放位移动画；模块创建时的初始赋值不触发
    property bool uiReady: false
    Component.onCompleted: uiReady = true
    onLyricTypeChanged: if (uiReady) typeChangeXAnime = true

    // 宿主每 320ms 调用一次：按注入的索引刷新列表位置与等待动画
    function timerFunction(): void { lyricContent.tick(mainLyrics.currentIndex) }

    // 频谱波形（作为模糊源，不直接显示）
    Shape {
        id: waveItem
        width: 512
        height: 80
        visible: false
        asynchronous: true
        vendorExtensionsEnabled: true

        ShapePath {
            id: wavePath
            fillColor: Qt.hsva(mainLyrics.mainColor.hsvHue,mainLyrics.mainColor.hsvSaturation,mainLyrics.mainColor.hsvValue * 0.5 + 0.5,0.7)
            strokeWidth: 0
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            startX: 0
            startY: waveItem.height
            PathPolyline {
                path: Options.getWave.wavePath
            }
        }
    }

    MultiEffect {
        x: 0
        y: mainLyrics.height - 158 + mainLyrics.hideHeight
        width: mainLyrics.width
        height: 80
        z: 9
        source: waveItem
        blurEnabled: true
        blurMax: 32
        blur: 1.0
        visible: Style.waveDisplay
    }

    DefaultLyricBackground {
        anchors.fill: parent
        mainColor: mainLyrics.mainColor
        secondColor: mainLyrics.secondColor
        thirdColor: mainLyrics.thirdColor
        coverUrl: mainLyrics.coverUrl
    }

    Item {
        id: musicpic
        z: 5
        width: mainLyrics.piclong
        height: mainLyrics.piclong
        clip: false
        visible: !mainLyrics.basicCd
        x: mainLyrics.lyricType === 0 ? mainLyrics.width * 0.23 - mainLyrics.piclong * 0.5 : mainLyrics.lyricType === 1 ? mainLyrics.width * 0.5 - mainLyrics.piclong * 0.5 : -100 - mainLyrics.piclong
        y: mainLyrics.height * 0.6 - mainLyrics.piclong
        scale: mainLyrics.playing ? 1.0 : 0.84
        Behavior on scale { NumberAnimation { duration: 320; easing.type: Easing.BezierSpline; easing.bezierCurve: [ 0.20, 0.04, 0.00, 1.64, 1, 1 ] } }
        Behavior on x { enabled: mainLyrics.typeChangeXAnime; NumberAnimation { duration: 360; easing.type: Easing.BezierSpline; easing.bezierCurve: [ 0.30, 0.08, 0.00, 1.00, 1, 1 ]; onFinished: mainLyrics.typeChangeXAnime = false } }
        Loader {
            active: DefaultLyricConfig.coverReflection && musicpic.visible && mainLyrics.lyricType !== 2
            y: musicpic.height + 4
            width: musicpic.width
            height: Math.round(musicpic.height * 0.38)
            sourceComponent: CoverCanvas { cover: sourcepic; reflected: true }
        }
        RectangularShadow {
            id: musicpicShadow
            anchors.fill: musicpic
            z: 0
            offset.x: 2
            offset.y: 12
            radius: 24
            blur: 32
            visible: true
            color: "#55000000"
        }
        Image {
            id: sourcepic
            anchors.fill: musicpic
            fillMode: Image.PreserveAspectCrop
            visible: false
            source: mainLyrics.coverUrl || "qrc:/WanMusic/resources/app/rainbowMusicIcon.jpg"
            sourceSize: Qt.size(512, 512)
        }
        // MultiEffect has no software renderer. Reuse the reflection's crop
        // and corner geometry there so both sides meet at the same edge.
        Loader {
            anchors.fill: parent
            active: !mainLyrics.shaderEffects && musicpic.visible
            sourceComponent: CoverCanvas { cover: sourcepic; reflected: false }
        }
        Rectangle {
            id: maskpic
            anchors.fill: musicpic
            color: "#000000"
            radius: 24
            layer.enabled: true
            visible: false
        }
        MultiEffect {
            z: 1
            anchors.fill: musicpic
            visible: mainLyrics.shaderEffects
            source: sourcepic
            maskEnabled: true
            maskSource: maskpic
            maskThresholdMin: 0.5
            maskSpreadAtMin: 1.0
        }
    }

    Text {
        id: titleMax
        height: mainLyrics.standHeight
        text: Playback.musicTitle
        font.weight: 600
        width: mainLyrics.piclong
        elide: Text.ElideRight
        visible: !mainLyrics.shaderEffects && titleShadow.visible
        x: titleShadow.x
        y: titleShadow.y
        font.pixelSize: mainLyrics.standHeight / 2
        verticalAlignment: Text.AlignVCenter
        horizontalAlignment: mainLyrics.lyricType === 1 ? Text.AlignHCenter : Text.AlignLeft
        layer.enabled: mainLyrics.shaderEffects
        color: "#ffffff"
    }
    MultiEffect {
        id: titleShadow
        objectName: "lyricCoverTitle"
        x: musicpic.x
        y: mainLyrics.height * 0.6 + 20
        width: mainLyrics.piclong
        height: mainLyrics.standHeight
        source: titleMax
        visible: x !== -400 && !mainLyrics.basicCd && DefaultLyricConfig.showTitle
        shadowEnabled: true
        shadowBlur: 1.0
        blurMax: 16
        shadowColor: "#30000000"
    }
    Text {
        id: artistMax
        objectName: "lyricCoverArtist"
        x: musicpic.x
        anchors.top: DefaultLyricConfig.showTitle ? titleShadow.bottom : titleShadow.top
        height: mainLyrics.standHeight / 3
        text: Playback.musicArtist
        width: mainLyrics.piclong
        elide: Text.ElideRight
        horizontalAlignment: mainLyrics.lyricType === 1 ? Text.AlignHCenter : Text.AlignLeft
        font.bold: false
        font.pixelSize: mainLyrics.standHeight / 3.6
        verticalAlignment: Text.AlignVCenter
        visible: x !== -400 && !mainLyrics.basicCd && DefaultLyricConfig.showArtist
        color: "#cdffffff"
    }

    Loader {
        active: mainLyrics.basicCd
        visible: mainLyrics.basicCd
        sourceComponent: CdAlbum {
            width: mainLyrics.piclong
            height: mainLyrics.piclong
            y: (mainLyrics.height - height) * 0.5
            x: musicpic.x
            rotation: mainLyrics.playing
            source: mainLyrics.coverUrl || "qrc:/WanMusic/resources/app/rainbowMusicIcon.jpg"
        }
    }

    // 歌词内容。定位与逐字进度在此计算（320ms 定时器），模块随宿主不可见而整体卸载。
    Item {
        id: lyricContent
        x: mainLyrics.lyricType === 0 ? mainLyrics.width * 0.46 : mainLyrics.lyricType === 1 ? mainLyrics.width : mainLyrics.width * 0.2
        y: 60
        Behavior on x { enabled: mainLyrics.typeChangeXAnime; NumberAnimation { duration: 360; easing.type: Easing.BezierSpline; easing.bezierCurve: [ 0.30, 0.08, 0.00, 1.00, 1, 1 ] } }
        width: mainLyrics.lyricType === 2 ? mainLyrics.width * 0.6 : mainLyrics.width * 0.48
        height: parent.height - 120
        visible: mainLyrics.lyricType !== 1
        clip: !mainLyrics.shaderEffects
        layer.enabled: mainLyrics.shaderEffects
        layer.effect: ShaderEffect {
            property real fadeTop: 0.15
            property real fadeBottom: 0.3
            property real blurTop: 0.3
            property real blurBottom: 0.5
            property real blurRadius: Style.maskBlur ? 8 : 0
            property vector2d srcSize: Qt.vector2d(lyricContent.width * Screen.devicePixelRatio, lyricContent.height * Screen.devicePixelRatio)
            fragmentShader: "qrc:/shaders/shaders/lyricfade.frag.qsb"
        }

        transform: Rotation {
            origin.x: lyricContent.width / 2
            origin.y: lyricContent.height / 2
            axis { x: 0; y: 1; z: 0 }
            angle: -DefaultLyricConfig.lyricCardAngle
            Behavior on angle { NumberAnimation { duration: 320; easing.type: Easing.OutCubic } }
        }

        readonly property color lineColor: DefaultLyricConfig.lyricLineColor
        readonly property color sungColor: DefaultLyricConfig.lyricSungColor
        readonly property real idleAlpha: DefaultLyricConfig.lyricIdleAlpha
        readonly property real currentScale: DefaultLyricConfig.lyricCurrentScale
        property int currentPlayTime: mainLyrics.position + mainLyrics.lyricMove
        readonly property int lyricHeight: mainLyrics.standHeight / 2
        property real alignPos: 0.32        // 当前行停在视口高度比例
        readonly property real lineSpacing: mainLyrics.standHeight / 1.6 * DefaultLyricConfig.lyricSpacingScale
        property int currentLine: 0  // 布局对齐行。滚轮浏览期间高亮仍跟随 currentIndex
        property bool isUserScrolling: false// 滚轮
        property int scrollOffset: 0       // 用户手动滚动的额外偏移量
        property real fixedH: 0
        property real finalH: 0

        property list<int> heights: [] //高度缓存
        property list<int> prefixSum: [] //y缓存

        // 固定融合动画：画面外行直接绑到 fixedH / finalH。
        SpringAnimator {
            id: fixedHAnime
            target: lyricContent
            property: "fixedH"
            duration: 460
            bounce: 0.2 + Style.springValue * 0.05
            autoStart: false
        }
        SpringAnimator {
            id: finalHAnime
            target: lyricContent
            property: "finalH"
            // 逐行范围 (-3~7) 往下的延续：延迟对齐 index+7 行，时长取再下一行。
            delay: (7 + 4) ** 1.2 * 24
            duration: 460 + (8 + 4) * 32
            bounce: 0.2 + Style.springValue * 0.05
            autoStart: false
        }

        // 换源/换歌：重排歌词（放在子项内，避免创建期属性初始化提前触发）
        Connections {
            target: mainLyrics
            function onLyricsModelChanged(): void {
                scrollAnime.stop();
                lyricContent.isUserScrolling = false;
                lyricContent.heights = [];
                lyricContent.prefixSum = [];
                lyricContent.currentLine = 0;
                lyricContent.scrollOffset = 0;
                Qt.callLater(lyricContent.rebuild);
            }
        }

        // 宿主每 320ms 调用，idx 由宿主计算
        function tick(idx: int): void {
            const data = mainLyrics.lyricsModel;
            if (!data || data.length === 0 || idx < 0 || idx >= lyricRep.count) return;
            if (lyricContent.isUserScrolling || lyricContent.prefixSum.length !== lyricRep.count) return;
            if (lyricContent.scrollOffset !== 0 && !scrollAnime.running) {
                scrollAnime.to = 0;
                scrollAnime.start();
            }
            if (idx !== lyricContent.currentLine) {
                if (waitAnimeSection.visible) {
                    waitOpenAnime.running = false;
                    waitOutAnime.running = true;
                }
                const animeHeight = lyricContent.prefixSum[idx] - lyricContent.prefixSum[lyricContent.currentLine];
                lyricContent.currentLine = idx;
                fixedHAnime.running = false;
                finalHAnime.running = false;
                fixedHAnime.to = -animeHeight;
                finalHAnime.to = -animeHeight;
                const baseY = lyricContent.prefixSum[lyricContent.currentLine];
                const alignY = lyricContent.height * lyricContent.alignPos;
                for (let i = 0; i < lyricRep.count; i++) {
                    const it = lyricRep.itemAt(i);
                    if (it) it.animeTo(Math.floor(lyricContent.prefixSum[i] - baseY + alignY));
                }
                lyricContent.fixedH = 0;
                lyricContent.finalH = 0;
                fixedHAnime.running = true;
                finalHAnime.running = true;
            }
            checkWaitAnime(idx);
        }

        // 行间隔过长（>2.5s）时插入等待动画
        function checkWaitAnime(idx: int): void {
            const data = mainLyrics.lyricsModel;
            const line = data[idx];
            const info = line ? line.info : undefined;
            const next = data[idx + 1];
            if (!info || info.length === 0 || !next) return;
            const last = info[info.length - 1];
            if (!last || last.offset === undefined || last.duration === undefined
                || next.time === undefined || line.time === undefined) return;
            const endTime = line.time + last.offset + last.duration;
            if (next.time - endTime <= 2500) return;
            if (lyricContent.currentPlayTime <= endTime) {
                // 间奏中回拖或调整校准值，行号可能没变，仍须撤下等待占位。
                if (waitAnimeSection.visible && !waitOutAnime.running)
                    lyricContent.rebuild();
                return;
            }
            if (waitAnimeSection.visible) return;
            waitOpenAnime.running = false;
            waitOutAnime.running = false;
            waitOpenAnime.running = true;
            const baseY = lyricContent.prefixSum[lyricContent.currentLine + 1];
            const alignY = lyricContent.height * lyricContent.alignPos;
            for (let i = 0; i <= idx; i++) {
                const it = lyricRep.itemAt(i);
                if (it) it.animeTo(Math.floor(lyricContent.prefixSum[i] - baseY + alignY));
            }
            for (let i = idx + 1; i < lyricRep.count; i++) {
                const it = lyricRep.itemAt(i);
                if (it) it.animeTo(Math.floor(lyricContent.prefixSum[i] - baseY + alignY + mainLyrics.standHeight));
            }
        }

        function rebuild(): void {
            waitOpenAnime.stop();
            waitOutAnime.stop();
            waitAnimeSection.visible = false;
            fixedHAnime.running = false;
            finalHAnime.running = false;
            let sum = 0
            const arr = [];
            for (let i = 0; i < lyricRep.count; i++) {
                arr.push(sum);
                const it = lyricRep.itemAt(i);
                if (it) lyricRep.itemAt(i).stopAnime();
                const h = it ? it.height : 0;
                heights[i] = h;
                sum += h; // 累加下一行起点
            }
            prefixSum = arr;
            if (!isUserScrolling && mainLyrics.currentIndex >= 0 && mainLyrics.currentIndex < lyricRep.count)
                currentLine = mainLyrics.currentIndex;
            const basicIndexY = prefixSum[currentLine];
            for (let i = 0; i < lyricRep.count; i++) {
                const it = lyricRep.itemAt(i);
                if (it) it.standY = Math.floor(prefixSum[i] - basicIndexY + lyricContent.height * lyricContent.alignPos);
            }
        }

        Component.onCompleted: Qt.callLater(rebuild)
        onHeightChanged: Qt.callLater(rebuild)

        Repeater {
            id: lyricRep
            model: mainLyrics.lyricsModel ? mainLyrics.lyricsModel : [{time: 0, text: "纯音乐，请欣赏"}]

            delegate: Item {
                id: lyricItem
                x: 10
                width: lyricContent.width - 20
                height: lyricsText.implicitHeight + lyricContent.lineSpacing
                        + (lyricTransText.text.length ? lyricTransText.implicitHeight * 1.5 : 0)

                readonly property bool isCurrent: index === mainLyrics.currentIndex
                readonly property bool isFlowActive: mainLyrics.shaderEffects && modelData.info ? (index === mainLyrics.currentIndex || index === mainLyrics.currentIndex - 1) : false
                readonly property int nowPosition: isFlowActive ? lyricContent.currentPlayTime - modelData.time : 0
                property real opacityAnime: isCurrent && !waitAnimeSection.visible ? 1.0 : 0.0
                Behavior on opacityAnime { NumberAnimation { duration: 320 } }
                property real standY: 0.0
                required property int index
                required property var modelData
                y: standY + lyricContent.scrollOffset

                // 逐行动画：delay 承接 pauseMs，duration 承接 animeMs，to 承接 toY。
                SpringAnimator {
                    id: lyricAnime
                    target: lyricItem
                    property: "standY"
                    duration: 460
                    bounce: 0.2 + Style.springValue * 0.05
                    autoStart: false
                }

                function stopAnime(): void {
                    lyricAnime.running = false;
                }

                function animeTo(ty: real): void {
                    lyricAnime.running = false;
                    const d = index - lyricContent.currentLine;
                    let durationMs;
                    lyricItem.standY = lyricItem.standY;
                    // 不使用弹簧动画的外部区域（!index为-3至7)，使用融合动画：绑定至统一的动画值，提升性能喵~
                    if(d < -3) {
                        // 检测防止动画乱跑，检测稳定即融合
                        if(ty - lyricItem.standY - fixedHAnime.to === 0) {
                            const nowY = lyricItem.standY;
                            lyricItem.standY = Qt.binding(function(): real { return (lyricContent.fixedH + nowY) });
                            return;
                        } else {
                            durationMs = 0;
                        }
                    } else if(d > 7) {
                        if(ty - lyricItem.standY - fixedHAnime.to === 0) {
                            const nowY = lyricItem.standY;
                            lyricItem.standY = Qt.binding(function(): real { return (lyricContent.finalH + nowY) });
                            return;
                        } else {
                            durationMs = 460;
                        }
                    } else {
                        durationMs = (d + 4) ** 1.2 * 24;
                    }
                    lyricAnime.to = ty;
                    lyricAnime.delay = durationMs;
                    lyricAnime.duration = d < -3 ? 460 : 460 + (d + 4) * 32;
                    lyricAnime.running = true;
                }

                onHeightChanged: {
                    lyricContent.heights[index] = height;
                    Qt.callLater(lyricContent.rebuild);
                }
                Component.onCompleted: {
                    lyricContent.heights[index] = height;
                    Qt.callLater(lyricContent.rebuild);
                    if(Style.fontFamily) {
                        lyricsText.font.family = Style.fontFamily;
                        lyricTransText.font.family = Style.fontFamily;

                    }
                }

                Text {
                    z: 0
                    id: lyricsText
                    textFormat: Text.PlainText
                    width: lyricItem.width
                    text: lyricItem.modelData.text || ""
                    font.weight: Style.textWidth
                    font.pixelSize: lyricContent.lyricHeight
                    color: lyricContent.lineColor
                    transformOrigin: lyricItem.modelData.isOther ? Item.BottomRight : Item.BottomLeft
                    wrapMode: Text.Wrap
                    scale: lyricItem.isCurrent && !lyricItem.modelData.info ? lyricContent.currentScale : 1.00
                    opacity: mainLyrics.shaderEffects && lyricItem.modelData.info ? lyricContent.idleAlpha
                             : lyricContent.idleAlpha + lyricItem.opacityAnime * (1 - lyricContent.idleAlpha)
                    visible: lyricItem.modelData.info ? !lyricItem.isFlowActive : true
                    horizontalAlignment: lyricItem.modelData.isOther ? Text.AlignRight : Text.AlignLeft
                    Behavior on scale { NumberAnimation { duration: 640; easing.type: Easing.InOutCubic } }
                }

                Text {
                    id: lyricTransText
                    textFormat: Text.PlainText
                    anchors.top: lyricsText.bottom
                    transformOrigin: lyricItem.modelData.isOther ? Item.TopRight : Item.TopLeft
                    scale: lyricItem.isCurrent && !waitAnimeSection.visible ? lyricContent.currentScale : 1.00
                    visible: text !== ""
                    anchors.topMargin: implicitHeight * 0.25
                    text: mainLyrics.translateModel.length !== 0 && mainLyrics.openTranslate ? (mainLyrics.translateModel[lyricItem.index] || "") : ""
                    width: parent.width
                    horizontalAlignment: lyricItem.modelData.isOther ? Text.AlignRight : Text.AlignLeft
                    verticalAlignment: Text.AlignVCenter
                    font.weight: Style.textWidth
                    color: "#ffffff"
                    opacity: 0.30 + lyricItem.opacityAnime * 0.12
                    Behavior on scale { NumberAnimation { duration: 640; easing.type: Easing.InOutCubic } }
                    font.pixelSize: lyricContent.lyricHeight / 1.5
                }

                CustomFlow {
                    id: lyricFlow
                    width: lyricItem.width
                    height: lyricItem.height
                    alignment: lyricsText.horizontalAlignment === Text.AlignHCenter ? CustomFlow.AlignCenter
                               : lyricsText.horizontalAlignment === Text.AlignRight ? CustomFlow.AlignRight : CustomFlow.AlignLeft

                    transformOrigin: lyricItem.modelData.isOther ? Item.BottomRight : Item.BottomLeft
                    scale: lyricItem.isCurrent && !waitAnimeSection.visible ? lyricContent.currentScale : 1.00
                    x: 0
                    visible: lyricItem.isFlowActive
                    z: 1
                    Behavior on scale { NumberAnimation { duration: 640; easing.type: Easing.InOutCubic } }
                    Repeater {
                        model: lyricItem.isFlowActive ? (lyricItem.modelData.info || []) : []
                        delegate: ShaderEffect {
                            id: wordItem
                            required property int index
                            required property var modelData
                            width: lyricFlowText.implicitWidth
                            height: lyricFlowText.implicitHeight
                            property real countProgress: lyricItem.nowPosition > modelData.offset && lyricItem.isFlowActive ? width + 16 : 0
                            Behavior on countProgress { NumberAnimation { Component.onCompleted: duration = wordItem.modelData.duration / mainLyrics.playbackRate * (wordItem.width + 16) / wordItem.width } }

                            property var source: lyricFlowText

                            property real fillPx: countProgress * Screen.devicePixelRatio
                            property real itemWidthPx: width * Screen.devicePixelRatio
                            property real softnessPx: 16 * Screen.devicePixelRatio
                            property real progressOpacity: lyricItem.opacityAnime
                            property color progressColor: lyricContent.sungColor
                            property real unsungAlpha: lyricContent.idleAlpha
                                                       + lyricItem.opacityAnime * (0.40 - lyricContent.idleAlpha)
                            fragmentShader: "qrc:/shaders/shaders/lyricFill.frag.qsb"

                            transform: Translate { id: textTransform; y: 0 }

                            readonly property bool toTextAnimeValue: lyricItem.nowPosition > modelData.offset && lyricItem.isCurrent

                            Text {
                                id: lyricFlowText
                                text: wordItem.modelData.text
                                textFormat: Text.PlainText
                                font.weight: Style.textWidth
                                font.pixelSize: lyricContent.lyricHeight
                                font.family: lyricsText.font.family
                                color: lyricContent.lineColor
                                visible: false
                                layer.enabled: true
                                layer.smooth: true
                            }

                            onToTextAnimeValueChanged: {
                                if (toTextAnimeValue) {
                                    outFlowText.running = false;
                                    toFlowText.running = true;
                                } else {
                                    toFlowText.running = false;
                                    outFlowText.running = true;
                                }
                            }

                            ParallelAnimation {
                                id: toFlowText
                                NumberAnimation {
                                    target: textTransform; property: "y"; to: -3
                                    duration: 240 + wordItem.modelData.duration * 10
                                    easing.type: Easing.OutExpo
                                }
                            }
                            ParallelAnimation {
                                id: outFlowText
                                NumberAnimation {
                                    target: textTransform; property: "y"; to: 0
                                    duration: 640; easing.type: Easing.InOutCubic
                                }
                            }
                        }
                    }
                }
            }
        }

        Item {
            id: waitAnimeSection
            scale: 0.0
            transformOrigin: Popup.BottomLeft
            y: lyricContent.height * lyricContent.alignPos + lyricContent.lyricHeight * 0.2 + lyricContent.scrollOffset
            x: 10
            visible: false
            width: lyricContent.lyricHeight * 2
            height: lyricContent.lyricHeight * 0.5
            property int lightState: 0
            Rectangle {
                width: waitAnimeSection.height
                height: waitAnimeSection.height
                radius: waitAnimeSection.height / 2
                color: waitAnimeSection.lightState > 0 ? "#ffffffff" : "#99ffffff"
                Behavior on color { ColorAnimation { duration: 320; easing.type: Easing.OutCubic } }
            }
            Rectangle {
                x: waitAnimeSection.height * 1.5
                width: waitAnimeSection.height
                height: waitAnimeSection.height
                radius: waitAnimeSection.height / 2
                color: waitAnimeSection.lightState > 1 ? "#ffffffff" : "#99ffffff"
                Behavior on color { ColorAnimation { duration: 320; easing.type: Easing.OutCubic } }
            }
            Rectangle {
                x: waitAnimeSection.height * 3
                width: waitAnimeSection.height
                height: waitAnimeSection.height
                radius: waitAnimeSection.height / 2
                color: waitAnimeSection.lightState > 2 ? "#ffffffff" : "#99ffffff"
                Behavior on color { ColorAnimation { duration: 320; easing.type: Easing.OutCubic } }
            }
        }

        SequentialAnimation {
            id: waitOpenAnime
            property int lightDuration: 2500
            onStarted: {
                waitAnimeSection.visible = true;
                waitAnimeSection.lightState = 0;
                const line = mainLyrics.lyricsModel[lyricContent.currentLine];
                const next = mainLyrics.lyricsModel[lyricContent.currentLine + 1];
                if (line && next && line.info && line.info.length > 0
                    && (next.time !== undefined) && (line.time !== undefined)) {
                    const last = line.info[line.info.length - 1];
                    if (last && (last.offset !== undefined) && (last.duration !== undefined))
                        waitOpenAnime.lightDuration = next.time - line.time - last.offset - last.duration - 420;
                    else
                        waitOpenAnime.lightDuration = 2500;
                } else {
                    waitOpenAnime.lightDuration = 2500;
                }
            }
            PauseAnimation { duration: 100 }
            ParallelAnimation {
                NumberAnimation { target: waitAnimeSection; property: "opacity"; from: 0; to: 1; duration: 460; easing.type: Easing.OutCubic }
                NumberAnimation { target: waitAnimeSection; property: "scale"; from: 0; to: 1; duration: 460; easing.type: Easing.OutCubic }
            }
            NumberAnimation { target: waitAnimeSection; property: "lightState"; from: 0; to: 3; duration: waitOpenAnime.lightDuration / mainLyrics.playbackRate }
        }
        ParallelAnimation {
            id: waitOutAnime
            NumberAnimation { target: waitAnimeSection; property: "opacity"; from: 1; to: 0; duration: 320 }
            NumberAnimation { target: waitAnimeSection; property: "scale"; from: 1; to: 0; duration: 320 }
            onFinished: waitAnimeSection.visible = false
        }

        function browse(event): void {
            const delta = event.pixelDelta.y || event.angleDelta.y * Theme.wheelStep;
            if (!delta || lyricRep.count < 2 || prefixSum.length !== lyricRep.count) return;
            const from = isUserScrolling ? scrollAnime.to : scrollOffset;
            scrollAnime.stop();
            if (!isUserScrolling) {
                // 结束逐行弹簧和间奏占位，让浏览时的行坐标与实测行高表一致。
                rebuild();
                isUserScrolling = true;
            }
            const anchor = prefixSum[currentLine];
            scrollAnime.to = Math.max(anchor - prefixSum[lyricRep.count - 1], Math.min(from + delta, anchor));
            scrollAnime.start();
            event.accepted = true;
        }

        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: event => lyricContent.browse(event)
        }

        NumberAnimation {
            id: scrollAnime
            target: lyricContent
            property: "scrollOffset"
            duration: 640
            easing.type: Easing.OutExpo
        }
        Timer {
            interval: 2100
            running: lyricContent.isUserScrolling && !scrollAnime.running && !seekCue.hovered && !seekCue.pressed
            onTriggered: {
                lyricContent.isUserScrolling = false;
                lyricContent.tick(mainLyrics.currentIndex);
            }
        }
    }

    // 置于歌词遮罩外，固定在自动跟随时首行文字的中心高度。
    Button {
        id: seekCue
        objectName: "lyricSeekCue"
        z: 6
        x: Math.round(lyricContent.x - width - 6)
        y: Math.round(lyricContent.y + lyricContent.height * lyricContent.alignPos + (lineFont.height - height) / 2)
        width: Math.max(80, clockText.implicitWidth + 42)
        height: 32
        visible: targetMs >= 0
        hoverEnabled: true
        text: visible ? Playback.fmt(targetMs) : ""
        Accessible.name: "跳转到 " + text

        FontMetrics {
            id: lineFont
            font.pixelSize: Math.max(1, lyricContent.lyricHeight)
            font.weight: Style.textWidth
            font.family: Style.fontFamily || ""
        }
        readonly property bool timed: {
            const rows = mainLyrics.lyricsModel;
            return !!rows && rows.length > 1 && rows[rows.length - 1].time > 0;
        }
        // 换行和译文都计入所属歌词，行间留白从中点划分。查当前画面而非滚动终点。
        readonly property int line: {
            if (!lyricContent.isUserScrolling || !lyricContent.visible || !mainLyrics.mediaActive ||
                !timed || mainLyrics.lyricsModel.length !== lyricContent.prefixSum.length) return -1;
            const starts = lyricContent.prefixSum;
            const at = starts[lyricContent.currentLine] - lyricContent.scrollOffset +
                       (lineFont.height + lyricContent.lineSpacing) / 2;
            let lo = 0, hi = starts.length;
            while (lo + 1 < hi) {
                const mid = (lo + hi) >> 1;
                if (starts[mid] <= at) lo = mid;
                else hi = mid;
            }
            return lo;
        }
        readonly property real targetMs: {
            if (line < 0) return -1;
            const ms = mainLyrics.lyricsModel?.[line]?.time;
            if (!Number.isFinite(ms) || ms < 0) return -1;
            const target = Math.max(0, ms - mainLyrics.lyricMove);
            const duration = Playback.player.duration;
            return duration > 0 ? Math.min(duration, target) : target;
        }
        onClicked: {
            if (targetMs < 0) return;
            const ms = targetMs;
            scrollAnime.stop();
            lyricContent.currentLine = line;
            lyricContent.scrollOffset = 0;
            lyricContent.rebuild();
            lyricContent.isUserScrolling = false;
            Playback.player.position = ms;
        }

        HoverHandler { cursorShape: Qt.PointingHandCursor }
        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: event => lyricContent.browse(event)
        }
        background: Rectangle {
            radius: height / 2
            color: seekCue.down ? "#a0000000" : seekCue.hovered ? "#80000000" : "#55000000"
            border.width: seekCue.visualFocus ? 2 : 1
            border.color: seekCue.visualFocus ? "white" : "#42ffffff"
        }
        contentItem: Item {
            Row {
                anchors.centerIn: parent
                spacing: 7
                Shape {
                    preferredRendererType: Qt.platform.os === "windows" ? Shape.CurveRenderer : Shape.UnknownRenderer
                    width: 12
                    height: 14
                    anchors.verticalCenter: parent.verticalCenter
                    ShapePath {
                        strokeWidth: -1
                        fillColor: "white"
                        PathSvg { path: "M1 2 Q1 0 3 1 L11 5.8 Q13 7 11 8.2 L3 13 Q1 14 1 12 Z" }
                    }
                }
                Text {
                    id: clockText
                    text: seekCue.text
                    color: "white"
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    font.features: { "tnum": 1 }
                }
            }
        }
    }

    // ── 提供给宿主的“播放器样式”弹窗内容 ──
    // 共用项目仍经 requestStyle 写入宿主，默认界面的自有选项单独持久化。
    property Component styleOptions: Component {
        Column {
            width: parent ? parent.width : 0
            spacing: 16
            SettingItem {
                label: "封面模式"
                isBigItem: true
                width: parent.width
                height: 156
                QBigDrop {
                    x: 0
                    y: 36
                    width: parent.width
                    picModel: ["qrc:/WanMusic/resources/app/rainbowMusicIcon.jpg","qrc:/WanMusic/resources/app/cd.png"]
                    model: ["封面卡片","经典黑胶"]
                    choice: mainLyrics.basicCd ? 1 : 0
                    onTransformed: (choiced) => {
                        mainLyrics.request("basicCd", choiced === 1);
                    }
                }
            }
            SettingItem {
                label: "设置主题模式"
                isBigItem: true
                width: parent.width
                QWideDrop {
                    x: 0
                    y: 36
                    width: parent.width
                    model: ["默认","封面","歌词"]
                    choice: mainLyrics.lyricType
                    onTransformed: (choiced) => {
                        mainLyrics.request("lyricType", choiced);
                    }
                }
            }
            SettingItem {
                label: "高级逐行弹簧动画"
                width: parent.width
                QSwitch {
                    height: 36; width: 120
                    anchors.right: parent.right
                    switchTrue: Style.premiumLyricAnime
                    onToggled: mainLyrics.request("premiumLyricAnime", !Style.premiumLyricAnime)
                }
            }
            SettingItem {
                label: "显示音波效果"
                width: parent.width
                QSwitch {
                    height: 36; width: 120
                    anchors.right: parent.right
                    switchTrue: Style.waveDisplay
                    onToggled: mainLyrics.request("waveDisplay", !Style.waveDisplay)
                }
            }
            DefaultLyricOptions { width: parent.width }
        }
    }
}
