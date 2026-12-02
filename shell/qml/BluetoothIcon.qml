import QtQuick
import Revive.Shell

// Bluetooth rune for the status bar: the classic bound-rune shape, drawn on a Canvas in an 8x12 design
// scaled to the item. Accent colour while `active` (a device is connected), dim otherwise.
Item {
    id: icon

    property bool active: false

    implicitWidth: 9
    implicitHeight: 12

    onActiveChanged: canvas.requestPaint()

    Canvas {
        id: canvas
        anchors.fill: parent
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            const u = Math.min(width / 8, height / 12)
            const ox = (width - 8 * u) / 2
            const oy = (height - 12 * u) / 2
            ctx.lineWidth = 1.4 * u
            ctx.lineCap = "round"
            ctx.lineJoin = "round"
            ctx.globalAlpha = icon.active ? 1.0 : 0.6
            ctx.strokeStyle = icon.active ? Theme.accent : Theme.dim
            ctx.beginPath()
            ctx.moveTo(ox + 1 * u, oy + 3.5 * u)
            ctx.lineTo(ox + 7 * u, oy + 8.5 * u)
            ctx.lineTo(ox + 4 * u, oy + 11 * u)
            ctx.lineTo(ox + 4 * u, oy + 1 * u)
            ctx.lineTo(ox + 7 * u, oy + 3.5 * u)
            ctx.lineTo(ox + 1 * u, oy + 8.5 * u)
            ctx.stroke()
        }
    }
}
