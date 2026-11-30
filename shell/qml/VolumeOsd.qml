import QtQuick
import Revive.Shell
import Revive.System

// Volume bar near the top of the screen: shown for 1.5 s after each volume step.
Rectangle {
    id: osd
    property bool shown: false
    readonly property int level: Math.max(0, Math.min(100, Audio.volume))

    color: Theme.panel
    border.color: Theme.dim
    border.width: 1
    radius: 6

    function show() {
        // Appearing: the level may be stale (changed elsewhere); read it again, without a bar.
        if (!shown)
            Audio.refresh()
        shown = true
        hideTimer.restart()
    }

    Timer {
        id: hideTimer
        interval: 1500
        // A finger on the bar keeps it up; the release restarts the timer.
        onTriggered: if (!touch.pressed) osd.shown = false
    }

    LineIcon {
        id: label
        name: "speaker"
        width: 22; height: 22
        anchors { left: parent.left; leftMargin: 10; verticalCenter: parent.verticalCenter }
    }

    Rectangle {
        id: track
        anchors { left: label.right; leftMargin: 10; right: value.left; rightMargin: 10; verticalCenter: parent.verticalCenter }
        height: 6
        radius: 3
        color: Theme.background

        Rectangle {
            width: parent.width * osd.level / 100
            height: parent.height
            radius: 3
            color: Theme.accent
        }
    }

    // Touch: a tap or a drag along the bar sets the level, the same call as the quick-settings slider.
    // While a finger is down the bar stays up; the hide timer restarts on release. The window is only
    // mapped while shown (Main.qml), so a hidden bar takes no input. The area reaches a little beyond the
    // thin track so a finger can hit it.
    MouseArea {
        id: touch
        anchors { fill: track; leftMargin: -10; rightMargin: -10; topMargin: -14; bottomMargin: -14 }
        preventStealing: true
        function apply(mouse) {
            const x = mapToItem(track, mouse.x, 0).x
            Audio.setVolume(Math.round(Math.max(0, Math.min(1, x / track.width)) * 100))
        }
        onPressed: (mouse) => { hideTimer.stop(); apply(mouse) }
        onPositionChanged: (mouse) => { if (pressed) apply(mouse) }
        onReleased: hideTimer.restart()
        onCanceled: hideTimer.restart()
    }

    Text {
        id: value
        anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
        width: 36
        horizontalAlignment: Text.AlignRight
        text: osd.level + "%"
        color: Theme.text
        font { family: Theme.mono; pixelSize: 13 }
    }
}
