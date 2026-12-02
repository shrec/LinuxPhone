import QtQuick
import Revive.Shell
import Revive.System

// Settings > Lock screen: set, change or remove the screen lock PIN. A PIN that is set must be typed first
// (change, remove); the checks go through LockPin, so they count towards its lockout. Moved here from the
// quick settings shade. Settings.qml never loads this page while the phone is locked, and `locked` drops
// whatever was typed the moment it locks: the PIN must not be changeable from a locked phone.
Item {
    id: page

    // The phone is locked (Main.qml): the form is cleared and takes no more entry.
    property bool locked: false

    // What is being done ("", "set", "change" or "remove"), which PIN is asked for ("current", "new" or
    // "confirm"), the PINs typed so far and the last error.
    property string pinMode: ""
    property string pinStep: "current"
    property string pinCurrent: ""
    property string pinNew: ""
    property string pinError: ""
    property string pinPending: ""   // the current PIN typed, until LockPin has judged it
    property string pinWaiting: ""   // "", "verify", "clear" or "set": an answer is awaited
    readonly property string pinStatus: pinWaiting !== "" ? qsTr("Checking...")
        : LockPin.lockoutSeconds > 0
        ? qsTr("Locked, try again in %1 s").arg(LockPin.lockoutSeconds) : pinError
    onLockedChanged: if (locked) pinCancel()
    enabled: !locked

    function pinStart(mode) {
        pinCancel()
        pinMode = mode
        pinStep = mode === "set" ? "new" : "current"
        pinInput.forceActiveFocus()
    }

    // Back to idle; the typed PINs are dropped.
    function pinCancel() {
        pinMode = ""
        pinStep = "current"
        pinCurrent = ""
        pinNew = ""
        pinPending = ""
        pinWaiting = ""  // an answer still on its way is dropped
        pinError = ""
        pinInput.text = ""
    }

    // The PIN checks run on a worker thread (LockPin.*Async): pinWaiting says which answer is awaited
    // ("verify", "clear" or "set"), and the form takes no further entry until it arrives.
    function pinSubmit() {
        if (pinMode === "" || pinWaiting !== "" || LockPin.busy)
            return
        const typed = pinInput.text
        pinInput.text = ""
        pinError = ""
        if (pinStep === "current") {
            // An empty or malformed entry never reaches LockPin: it would be no real try.
            if (!LockPin.validPin(typed)) {
                pinError = qsTr("4-8 digits")
                return
            }
            pinPending = typed
            if (pinMode === "remove") {
                pinWaiting = "clear"
                LockPin.clearPinAsync(typed)
            } else {
                pinWaiting = "verify"
                LockPin.verifyAsync(typed)
            }
        } else if (pinStep === "new") {
            if (!LockPin.validPin(typed)) {
                pinError = qsTr("4-8 digits")
                return
            }
            pinNew = typed
            pinStep = "confirm"
        } else if (typed !== pinNew) {
            pinNew = ""
            pinStep = "new"
            pinError = qsTr("PINs differ")
        } else {
            pinWaiting = "set"
            LockPin.setPinAsync(pinCurrent, pinNew)
        }
    }

    Connections {
        target: LockPin
        function onVerified(ok) {
            if (page.pinWaiting !== "verify")
                return
            page.pinWaiting = ""
            if (ok) {
                page.pinCurrent = page.pinPending
                page.pinStep = "new"
            } else {
                page.pinError = qsTr("Wrong PIN")
            }
            page.pinPending = ""
        }
        function onPinCleared(ok) {
            if (page.pinWaiting !== "clear")
                return
            page.pinWaiting = ""
            page.pinPending = ""
            if (ok)
                page.pinCancel()
            else
                page.pinError = qsTr("Wrong PIN")
        }
        function onPinSet(ok) {
            if (page.pinWaiting !== "set")
                return
            page.pinWaiting = ""
            if (ok)
                page.pinCancel()
            else
                page.pinError = qsTr("Could not save PIN")
        }
    }

    Flickable {
        id: scroller
        anchors.fill: parent
        clip: true
        contentWidth: width
        contentHeight: pinHead.height + pinForm.height + 12
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.VerticalFlick

        Item {
            id: pinHead
            anchors { top: parent.top; left: parent.left; right: parent.right }
            height: 52

            Text {
                anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
                text: LockPin.hasPin ? qsTr("PIN is set") : qsTr("no PIN set")
                color: Theme.accent
                font { family: Theme.mono; pixelSize: 14; bold: true }
            }

            Row {
                anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                spacing: 8
                Repeater {
                    model: LockPin.hasPin ? ["change", "remove"] : ["set"]
                    delegate: SettingsButton {
                        id: pinChip
                        required property string modelData
                        text: modelData === "set" ? qsTr("set")
                            : modelData === "change" ? qsTr("change")
                            : qsTr("remove")
                        filled: page.pinMode === modelData
                        onClicked: page.pinStart(modelData)
                    }
                }
            }
        }

        Item {
            id: pinForm
            anchors { top: pinHead.bottom; left: parent.left; right: parent.right }
            visible: page.pinMode !== ""
            height: visible ? 124 : 0

            Text {
                id: pinPrompt
                anchors { top: parent.top; left: parent.left; leftMargin: 12 }
                text: page.pinStep === "current" ? qsTr("current PIN")
                    : page.pinStep === "new" ? qsTr("new PIN, 4-8 digits")
                    : qsTr("repeat new PIN")
                color: Theme.dim
                font { family: Theme.mono; pixelSize: 12 }
            }

            Rectangle {
                id: pinField
                anchors { top: pinPrompt.bottom; topMargin: 4; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
                height: 36
                color: Theme.background
                border { width: 1; color: Theme.dim }
                TextInput {
                    id: pinInput
                    anchors { fill: parent; leftMargin: 8; rightMargin: 8 }
                    verticalAlignment: TextInput.AlignVCenter
                    echoMode: TextInput.Password
                    maximumLength: 8
                    validator: RegularExpressionValidator { regularExpression: /[0-9]*/ }
                    inputMethodHints: Qt.ImhDigitsOnly | Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                    color: Theme.text
                    selectionColor: Theme.accent
                    clip: true
                    font { family: Theme.mono; pixelSize: 14 }
                    onAccepted: page.pinSubmit()
                }
            }

            Row {
                id: pinButtons
                anchors { top: pinField.bottom; topMargin: 8; left: parent.left; leftMargin: 12 }
                spacing: 10
                SettingsButton {
                    width: 96
                    text: qsTr("OK")
                    onClicked: page.pinSubmit()
                }
                SettingsButton {
                    width: 96
                    text: qsTr("Cancel")
                    neutral: true
                    onClicked: page.pinCancel()
                }
            }

            Text {
                anchors { top: pinButtons.bottom; topMargin: 6; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
                elide: Text.ElideRight
                text: page.pinStatus
                color: Theme.accent
                font { family: Theme.mono; pixelSize: 12 }
            }
        }
    }
}
