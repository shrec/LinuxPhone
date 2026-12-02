import QtQuick
import Revive.Shell
import Revive.System

// Settings > Sound: the output volume. It binds to Audio.volume, so the hardware volume keys move the
// slider live; dragging sets the level.
Item {
    id: page

    Component.onCompleted: Audio.refresh()  // the level may have changed elsewhere (another app, wpctl)

    Text {
        id: heading
        anchors { top: parent.top; left: parent.left; leftMargin: 12 }
        height: 36
        verticalAlignment: Text.AlignVCenter
        text: qsTr("volume"); color: Theme.accent
        font { family: Theme.mono; pixelSize: 14; bold: true }
    }

    Item {
        anchors { top: heading.bottom; left: parent.left; right: parent.right }
        height: 48

        LineIcon {
            id: speaker
            name: "speaker"
            width: 26; height: 26
            anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
        }
        Text {
            id: levelLabel
            anchors { left: speaker.right; leftMargin: 10; verticalCenter: parent.verticalCenter }
            width: 44
            text: Math.max(0, Math.min(100, Audio.volume)) + "%"
            color: Theme.text
            font { family: Theme.mono; pixelSize: 12 }
        }
        SettingsSlider {
            anchors { left: levelLabel.right; leftMargin: 16; right: parent.right; rightMargin: 24; top: parent.top; bottom: parent.bottom }
            fraction: Math.max(0, Math.min(100, Audio.volume)) / 100
            onMoved: (value) => Audio.setVolume(Math.round(value * 100))
        }
    }
}
