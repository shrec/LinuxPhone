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
    readonly property string dateText: Qt.locale(LanguageModel.current).toString(clock.now, "dddd, d MMMM")

    // Row positions its children horizontally only; their y is set here (no vertical anchors on Row
    // children: the Row's height comes from them, so anchoring to it is a loop).
    Row {
        id: timeRow
        anchors.horizontalCenter: parent.horizontalCenter
        y: clock.compact ? (clock.height - time.height) / 2 : 14
        Text {
            text: "> "; color: Theme.dim
            font { family: Theme.mono; pixelSize: clock.compact ? 24 : 56 }
        }
        Text {
            id: time
            text: Qt.formatTime(clock.now, "hh:mm"); color: Theme.accent
            font { family: Theme.mono; pixelSize: clock.compact ? 24 : 56; bold: true }
        }
        Text {  // compact: the date right of the time, on the same line
            visible: clock.compact
            leftPadding: 16
            y: (time.height - height) / 2
            text: clock.dateText; color: Theme.dim
            font { family: Theme.mono; pixelSize: 14 }
        }
    }
    Text {
        visible: !clock.compact
        anchors { horizontalCenter: parent.horizontalCenter; top: timeRow.bottom; topMargin: 2 }
        text: clock.dateText; color: Theme.dim
        font { family: Theme.mono; pixelSize: 14 }
    }
}
