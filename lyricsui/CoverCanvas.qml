// SPDX-License-Identifier: Apache-2.0
pragma ComponentBehavior: Bound
import QtQuick

// Repaint only when the cover or geometry changes. The parent
// handles playback scale and layout animations without redrawing the reflection.
Canvas {
    id: artwork
    required property bool reflected
    objectName: reflected ? "lyricCoverReflection" : "lyricSoftwareCover"
    required property Image cover

    // Wait for the main Image's cache entry. Release the previous URL on
    // track changes instead of accumulating one Canvas image per song.
    property url imageUrl
    function refresh(): void {
        const next = cover.status === Image.Ready ? cover.source : ""
        if (next.toString() === imageUrl.toString())
            return
        if (imageUrl.toString())
            unloadImage(imageUrl)
        imageUrl = next
        if (imageUrl.toString())
            loadImage(imageUrl, cover.sourceSize)
        requestPaint()
    }
    Component.onCompleted: refresh()
    onImageLoaded: requestPaint()
    Connections {
        target: artwork.cover
        function onStatusChanged(): void { Qt.callLater(artwork.refresh) }
        function onSourceChanged(): void { Qt.callLater(artwork.refresh) }
    }

    onPaint: {
        const ctx = getContext("2d")
        ctx.reset()
        if (!isImageLoaded(imageUrl) || width <= 0 || height <= 0)
            return

        // Match the cover's centered PreserveAspectCrop and its bottom corners.
        const w = cover.paintedWidth
        const h = cover.paintedHeight
        ctx.save()
        if (reflected) {
            ctx.scale(1, -1)
            ctx.translate(0, -width)
        }
        ctx.beginPath()
        ctx.roundedRect(0, 0, width, width, 24, 24)
        ctx.clip()
        ctx.drawImage(imageUrl, (width - w) / 2, (width - h) / 2, w, h)
        ctx.restore()
        if (!reflected)
            return

        const fade = ctx.createLinearGradient(0, 0, 0, height)
        fade.addColorStop(0, "rgba(0,0,0,0.33)")
        fade.addColorStop(0.45, "rgba(0,0,0,0.10)")
        fade.addColorStop(1, "rgba(0,0,0,0)")
        ctx.globalCompositeOperation = "destination-in"
        ctx.fillStyle = fade
        ctx.fillRect(0, 0, width, height)
    }
}
