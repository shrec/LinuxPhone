import QtQuick
import Revive.Shell

// Home-screen header: terminal-style prompt + large time, date below. `compact` (landscape) puts a
// smaller time and the date on one slim line.
Item {
    id: clock
    property bool compact: false
    height: compact ? 36 : 120
    property date now: new Date()
    Timer { interval: 1000; running: true; repeat: true; onTriggered: clock.now = new Date() }

    Row {
        id: timeRow
        anchors { horizontalCenter: parent.horizontalCenter; top: clock.compact ? undefined : parent.top; topMargin: 14
                  verticalCenter: clock.compact ? parent.verticalCenter : undefined }
        spacing: clock.compact ? 16 : 0
        Row {
            anchors.verticalCenter: parent.verticalCenter
            Text {
                text: "> "; color: Theme.dim
                font { family: Theme.mono; pixelSize: clock.compact ? 24 : 56 }
            }
            Text {
                text: Qt.formatTime(clock.now, "hh:mm"); color: Theme.accent
                font { family: Theme.mono; pixelSize: clock.compact ? 24 : 56; bold: true }
            }
        }
        // Compact: the date sits right of the time, on the same line.
        Text {
            visible: clock.compact
            anchors.verticalCenter: parent.verticalCenter
            text: Qt.locale(LanguageModel.current).toString(clock.now, "dddd, d MMMM"); color: Theme.dim
            font { family: Theme.mono; pixelSize: 14 }
        }
    }
    Text {
        visible: !clock.compact
        anchors { horizontalCenter: parent.horizontalCenter; top: timeRow.bottom; topMargin: 2 }
        text: Qt.locale(LanguageModel.current).toString(clock.now, "dddd, d MMMM"); color: Theme.dim
        font { family: Theme.mono; pixelSize: 14 }
    }
}
