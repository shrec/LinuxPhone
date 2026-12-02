import QtQuick
import Revive.Shell

// A horizontal slider: a track with a filled part and a round handle, all Rectangles. `fraction` (0..1) is
// what is shown; the owner decides what a drag means: `moved` carries the new fraction while the finger
// is down, `released` fires when it lifts or the touch is cancelled.
Item {
    id: slider

    property real fraction: 0
    signal moved(real fraction)
    signal released()

    implicitHeight: 48
    opacity: enabled ? 1.0 : 0.4

    Rectangle {
        id: track
        anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter }
        height: 4; radius: 2
        color: Theme.dim
    }
    Rectangle {
        anchors { left: track.left; verticalCenter: track.verticalCenter }
        width: track.width * Math.max(0, Math.min(1, slider.fraction))
        height: 4; radius: 2
        color: Theme.accent
    }
    Rectangle {
        width: 22; height: 22; radius: 11
        x: track.width * Math.max(0, Math.min(1, slider.fraction)) - width / 2
        anchors.verticalCenter: track.verticalCenter
        color: Theme.accent
        border { width: 2; color: Theme.background }
    }

    MouseArea {
        anchors { fill: parent; leftMargin: -12; rightMargin: -12 }
        enabled: slider.enabled
        preventStealing: true
        function apply(mouseX) {
            const x = mouseX - 12
            slider.moved(Math.max(0, Math.min(1, x / track.width)))
        }
        onPressed: (mouse) => apply(mouse.x)
        onPositionChanged: (mouse) => { if (pressed) apply(mouse.x) }
        onReleased: slider.released()
        onCanceled: slider.released()
    }
}
