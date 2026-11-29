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
        shown = true
        hideTimer.restart()
    }

    Timer {
        id: hideTimer
        interval: 1500
        onTriggered: osd.shown = false
    }

    Text {
        id: label
        anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
        text: qsTr("vol")
        color: Theme.accent
        font { family: Theme.mono; pixelSize: 13; bold: true }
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
