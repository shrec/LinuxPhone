import QtQuick
import Revive.Shell
import Revive.System

// Lock screen: time, date and battery on a themed page; swipe up anywhere to unlock. The content follows
// the finger upward and fades; on release it passes a quarter of the height or a fast upward flick,
// otherwise it springs back (the same settle logic as the shade in Main.qml). Without a PIN that
// unlocks. With a PIN (LockPin.hasPin) it reveals a PIN pad, and only the right PIN unlocks.
Item {
    id: page
    signal unlockRequested()

    readonly property bool landscape: width > height
    readonly property real unlockThreshold: 0.25
    readonly property real flickSpeed: 800  // px/s
    readonly property int minDigits: 4
    readonly property int maxDigits: 8
    property real offset: 0                 // how far the content has moved up, px (>= 0)
    property date now: new Date()
    readonly property string dateText: Qt.locale(LanguageModel.current).toString(page.now, "dddd, d MMMM")
    property bool pinMode: false            // the PIN pad is up
    property string entered: ""             // digits typed so far
    property bool wrong: false              // the last PIN was wrong
    property bool checking: false           // a PIN is being checked (off the UI thread)

    // Back to rest: called when the page is mapped again (each lock) and when it stops taking touches.
    // The pad goes away and what was typed is dropped.
    function reset() {
        settle.stop()
        shake.stop()
        pad.shakeX = 0
        offset = 0
        pinMode = false
        entered = ""
        wrong = false
        checking = false  // an answer still on its way is dropped (onVerified ignores it)
        now = new Date()
    }
    onEnabledChanged: reset()

    function showPad() {
        entered = ""
        wrong = false
        pinMode = true
    }

    function keyPressed(k) {
        if (checking || LockPin.lockoutSeconds > 0)
            return
        if (k === "back") {
            entered = entered.slice(0, -1)
        } else if (k === "ok") {
            submit()
        } else if (entered.length < maxDigits) {
            wrong = false
            entered += k
        }
    }

    // The derivation runs on a worker thread (about 0.2 s on the phone): the pad shows "Checking..." and
    // takes no keys until LockPin answers with verified().
    function submit() {
        if (entered.length < minDigits || LockPin.lockoutSeconds > 0 || checking || LockPin.busy)
            return
        const pin = entered
        entered = ""
        wrong = false
        checking = true
        LockPin.verifyAsync(pin)
    }

    Connections {
        target: LockPin
        function onVerified(ok) {
            // Not ours (the page was reset meanwhile, or the answer belongs to quick settings): ignore it.
            if (!page.checking)
                return
            page.checking = false
            if (ok) {
                page.wrong = false
                page.unlockRequested()
            } else {
                page.wrong = true
                shake.restart()
            }
        }
    }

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
        onFinished: {
            if (!page.enabled || page.offset < page.height || page.height <= 0)
                return
            // With a PIN the swipe only reveals the pad; the PIN decides.
            if (LockPin.hasPin)
                page.showPad()
            else
                page.unlockRequested()
        }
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
            text: LockPin.hasPin ? qsTr("Swipe up to enter PIN") : qsTr("Swipe up to unlock")
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 14 }
        }
    }

    DragHandler {
        id: drag
        enabled: !page.pinMode  // while the pad is up, taps on its keys must not start a swipe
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

    // One key of the PIN pad.
    component PinKey: Rectangle {
        id: key
        property string label
        signal activated()
        radius: 8
        color: tap.pressed ? Theme.accent : "transparent"
        border { width: 1; color: Theme.dim }
        opacity: enabled ? 1.0 : 0.35
        Text {
            anchors.centerIn: parent
            text: key.label
            color: tap.pressed ? Theme.background : Theme.text
            font { family: Theme.mono; pixelSize: 22; bold: true }
        }
        TapHandler {
            id: tap
            onTapped: key.activated()
        }
    }

    // PIN pad: revealed by the swipe when a PIN is set. Dots for the digits typed so far, then 1-9, backspace,
    // 0, OK. The keys are off during a lockout, which the status line counts down. Touch only: the lock
    // window never takes the keyboard.
    Item {
        id: pad
        anchors.fill: parent
        visible: page.pinMode
        property real shakeX: 0
        readonly property real keyH: Math.max(36, Math.min(60, (height - 110) / 4 - 8))
        readonly property real keyW: Math.max(56, Math.min(88, (width - 48) / 3))
        readonly property bool lockedOut: LockPin.lockoutSeconds > 0
        readonly property string countdown: Math.floor(LockPin.lockoutSeconds / 60) + ":"
                                            + ("0" + (LockPin.lockoutSeconds % 60)).slice(-2)

        SequentialAnimation {
            id: shake
            NumberAnimation { target: pad; property: "shakeX"; to: -14; duration: 40 }
            NumberAnimation { target: pad; property: "shakeX"; to: 14; duration: 80 }
            NumberAnimation { target: pad; property: "shakeX"; to: -8; duration: 80 }
            NumberAnimation { target: pad; property: "shakeX"; to: 0; duration: 40 }
        }

        Column {
            anchors.centerIn: parent
            spacing: 8

            Item {
                width: parent.width
                height: 20
                Row {
                    anchors.centerIn: parent
                    spacing: 12
                    transform: Translate { x: pad.shakeX }
                    Repeater {
                        model: page.entered.length
                        Rectangle { width: 14; height: 14; radius: 7; color: Theme.accent }
                    }
                }
            }

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                height: 18
                text: page.checking ? qsTr("Checking...")
                    : pad.lockedOut ? qsTr("Try again in %1").arg(pad.countdown)
                    : page.wrong ? qsTr("Wrong PIN")
                    : qsTr("Enter PIN")
                color: pad.lockedOut || page.wrong ? Theme.accent : Theme.dim
                font { family: Theme.mono; pixelSize: 14 }
            }

            Grid {
                anchors.horizontalCenter: parent.horizontalCenter
                columns: 3
                spacing: 8
                Repeater {
                    model: ["1", "2", "3", "4", "5", "6", "7", "8", "9", "back", "0", "ok"]
                    delegate: PinKey {
                        required property string modelData
                        width: pad.keyW; height: pad.keyH
                        label: modelData === "back" ? "<" : modelData === "ok" ? qsTr("OK") : modelData
                        enabled: !pad.lockedOut && !page.checking
                                 && (modelData === "back" ? page.entered.length > 0
                                     : modelData === "ok" ? page.entered.length >= page.minDigits
                                     : true)
                        onActivated: page.keyPressed(modelData)
                    }
                }
            }
        }
    }
}
