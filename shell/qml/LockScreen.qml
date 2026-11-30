import QtQuick
import Revive.Shell
import Revive.System

// Lock screen: time, date and battery on a themed page; swipe up anywhere to unlock (no PIN yet). The
// content follows the finger upward and fades; on release it unlocks past a quarter of the height or
// on a fast upward flick, otherwise it springs back (the same settle logic as the shade in Main.qml).
Item {
    id: page
    signal unlockRequested()

    readonly property bool landscape: width > height
    readonly property real unlockThreshold: 0.25
    readonly property real flickSpeed: 800  // px/s
    property real offset: 0                 // how far the content has moved up, px (>= 0)
    property date now: new Date()
    readonly property string dateText: Qt.locale(LanguageModel.current).toString(page.now, "dddd, d MMMM")

    // Back to rest: called when the page is mapped again (each lock) and when it stops taking touches.
    function reset() {
        settle.stop()
        offset = 0
        now = new Date()
    }
    onEnabledChanged: reset()

    // The clock only ticks while the screen is lit.
    Timer {
        interval: 1000; repeat: true
        running: page.enabled
        onTriggered: page.now = new Date()
    }

    // Spring back (to 0) or finish the swipe (to the full height, then unlock).
    NumberAnimation {
        id: settle
        target: page
        property: "offset"
        duration: 180
        easing.type: Easing.OutCubic
        onFinished: if (page.enabled && page.offset >= page.height && page.height > 0) page.unlockRequested()
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.background
    }

    Item {
        id: content
        width: parent.width
        height: parent.height
        y: -page.offset
        opacity: page.height > 0 ? Math.max(0, 1 - page.offset / page.height) : 1

        Column {
            anchors.centerIn: parent
            spacing: 6
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(implicitWidth, page.width - 32)
                text: Qt.formatTime(page.now, "hh:mm")
                color: Theme.accent
                horizontalAlignment: Text.AlignHCenter
                fontSizeMode: Text.HorizontalFit
                font { family: Theme.mono; pixelSize: page.landscape ? 72 : 96; bold: true }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: page.dateText
                color: Theme.text
                font { family: Theme.mono; pixelSize: 18 }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                topPadding: 12
                visible: Battery.percent >= 0
                text: Battery.percent + "%" + (Battery.charging ? "  " + qsTr("charging") : "")
                color: Battery.charging ? Theme.accent : Theme.dim
                font { family: Theme.mono; pixelSize: 16 }
            }
        }

        Text {
            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 40 }
            text: qsTr("Swipe up to unlock")
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 14 }
        }
    }

    DragHandler {
        id: drag
        target: null  // detect the gesture only; the content is moved through `offset`
        xAxis.enabled: false
        yAxis.enabled: true
        // activeTranslation is already reset when `active` turns false, so keep the last values.
        property real lastDy: 0
        property real lastVy: 0
        onActiveTranslationChanged: {
            if (!active)
                return
            lastDy = activeTranslation.y
            lastVy = centroid.velocity.y
            page.offset = Math.max(0, Math.min(page.height, -lastDy))
        }
        onActiveChanged: {
            if (active) {
                settle.stop()
                lastDy = 0
                lastVy = 0
                return
            }
            // A drag cut short by the screen turning off (power key) never unlocks; reset() put the page back.
            if (!page.enabled)
                return
            // Release: a fast flick decides by its direction, otherwise the distance does.
            const up = page.offset > page.height * page.unlockThreshold || lastVy < -page.flickSpeed
            const down = lastVy > page.flickSpeed
            settle.from = page.offset
            settle.to = (up && !down) ? page.height : 0
            settle.restart()
        }
    }
}
