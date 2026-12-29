// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.
pragma ComponentBehavior: Bound
import QtQuick
import QtMultimedia
import WanMusic 1.0

// Instantiating one background at a time also releases the video decoder on switch.
Loader {
    id: background
    required property color mainColor
    required property color secondColor
    required property color thirdColor
    required property string coverUrl

    sourceComponent: {
        switch (DefaultLyricConfig.bgStyle) {
        case 1: return picture
        case 2: if (DefaultLyricConfig.bgVideo.length) return movie
                break
        case 3: return GraphicsInfo.api === GraphicsInfo.Software ? staticStars : stars
        }
        return Style.flowStyle === 2 ? gradient : fluid
    }

    Component {
        id: fluid
        MeshGradientItem {
            coverUrl: Playback.player.urlStr || "qrc:/WanMusic/resources/app/rainbowMusicIcon.jpg"
            color1: background.mainColor
            color2: background.secondColor
            color3: background.thirdColor
            algorithm: Style.flowStyle
            animating: background.visible
            clip: true
        }
    }
    Component {
        id: gradient
        Rectangle {
            gradient: Gradient {
                GradientStop { position: 0.0; color: background.mainColor }
                GradientStop { position: 1.0; color: background.secondColor }
            }
        }
    }
    Component {
        id: picture
        Image {
            objectName: "lyricBackgroundImage"
            source: DefaultLyricConfig.bgImage.length ? DefaultLyricConfig.bgImage : background.coverUrl
            fillMode: Image.PreserveAspectCrop
            asynchronous: true
            Rectangle { anchors.fill: parent; color: "#66000000" }
        }
    }
    Component {
        id: movie
        Video {
            objectName: "lyricBackgroundVideo"
            source: DefaultLyricConfig.bgVideo
            fillMode: VideoOutput.PreserveAspectCrop
            loops: MediaPlayer.Infinite
            muted: true
            autoPlay: true
            Rectangle { anchors.fill: parent; color: "#66000000" }
        }
    }
    // ShaderEffect cannot render on the Qt Quick software backend. Keep a
    // single painted star field there, without a per-frame JavaScript timer.
    Component {
        id: staticStars
        Canvas {
            objectName: "lyricBackgroundStars"
            onPaint: {
                const ctx = getContext("2d")
                const sky = ctx.createLinearGradient(0, 0, width, height)
                sky.addColorStop(0, "#0b1023")
                sky.addColorStop(0.6, "#253556")
                sky.addColorStop(1, "#131631")
                ctx.fillStyle = sky
                ctx.fillRect(0, 0, width, height)
                ctx.fillStyle = "white"
                for (let n = 1; n <= 320; ++n) {
                    const size = n % 11 === 0 ? 2 : 1
                    ctx.globalAlpha = 0.2 + (n * 0.371) % 0.7
                    ctx.fillRect((n * 0.754877666 % 1) * width, (n * 0.569840291 % 1) * height, size, size)
                }
                ctx.globalAlpha = 1
            }
        }
    }
    Component {
        id: stars
        ShaderEffect {
            objectName: "lyricBackgroundStars"
            property color uColor: background.mainColor
            property color uColor2: background.secondColor
            property vector2d uResolution: Qt.vector2d(width, height)
            // 用循环动画合成一个"假相机"，在画面里缓慢游走（李萨如路径，不会跳变）
            property real uCamTheta: Math.sin(uTime * 0.55) / 3.0
            property real uCamPhi: 0.30 - Math.cos(uTime * 0.37) * 0.10
            property real uCamRadius: 9.0
            property real uFocal: 1.9
            property real uTime: 0
            property real uLow: 0
            property real uMid: 0
            property real uHigh: 0
            property real uAir: 0
            property real uLevel: 0
            property real uBright: 1.0
            property real uSaturate: 1.45
            property real uAudio: 1.0
            property real uField: 1.0
            property real uCamTargetY: 0.30
            NumberAnimation on uTime {
                from: 0; to: 1000; duration: 1000000
                loops: Animation.Infinite
                running: background.visible
            }
            fragmentShader: "qrc:/shaders/shaders/bg_stars.frag.qsb"
        }
    }
}
