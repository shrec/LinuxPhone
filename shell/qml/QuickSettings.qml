import QtQuick
import Revive.Shell
import Revive.System

// Quick settings shade, Android style: this item fills the whole quick settings window. The panel
// hangs from the top edge and slides with `progress` (0 = hidden, 1 = fully open); the area below
// it is dimmed. The owner (Main.qml) drives `progress` from the drag gestures and the animation.
Item {
    id: shade

    // 0..1, how far the panel is pulled down.
    property real progress: 0
    // The window is mapped (dragging, animating or open): the model polls every 10 s meanwhile.
    property bool open: false
    // The lock screen is up (the shade can be pulled down over it): notifications show app name and
    // summary only and a tap does not run their default action.
    property bool locked: false
    // Network whose passphrase is being asked for (object path), and what was typed so far. They live
    // here, not in the delegate, so a rebuilt list does not lose them.
    property string askPath: ""
    property string passText: ""
    // Never taller than the window: in landscape the screen is only about 360 px high.
    readonly property int maxHeight: Math.min(520, Math.max(200, shade.height))
    readonly property real panelHeight: panel.height

    signal closeRequested()
    // A vertical drag on the panel or the dimmed area: start, moving (total dy in px), end (dy and the
    // release velocity in px/s).
    signal dragStarted()
    signal dragMoved(real dy)
    signal dragFinished(real dy, real vy)

    // Which power button waits for its confirming second tap: "", "reboot" or "poweroff". Resets after 3 s.
    property string armed: ""

    // Screen lock PIN row: what is being done ("", "set", "change" or "remove"), which PIN is asked
    // for ("current", "new" or "confirm"), the PINs typed so far and the last error.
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
            if (shade.pinWaiting !== "verify")
                return
            shade.pinWaiting = ""
            if (ok) {
                shade.pinCurrent = shade.pinPending
                shade.pinStep = "new"
            } else {
                shade.pinError = qsTr("Wrong PIN")
            }
            shade.pinPending = ""
        }
        function onPinCleared(ok) {
            if (shade.pinWaiting !== "clear")
                return
            shade.pinWaiting = ""
            shade.pinPending = ""
            if (ok)
                shade.pinCancel()
            else
                shade.pinError = qsTr("Wrong PIN")
        }
        function onPinSet(ok) {
            if (shade.pinWaiting !== "set")
                return
            shade.pinWaiting = ""
            if (ok)
                shade.pinCancel()
            else
                shade.pinError = qsTr("Could not save PIN")
        }
    }

    Binding { target: Wifi; property: "active"; value: shade.open }

    // The text of the read-only "mobile" line: operator and tech when registered, otherwise why not.
    function mobileText() {
        if (Modem.registered) {
            const text = [Modem.operatorName, Modem.accessTechLabel].filter(s => s !== "").join(" ")
            return text !== "" ? text : qsTr("connected")
        }
        if (Modem.failedReason === "sim-missing")
            return qsTr("no SIM")
        if (Modem.state === "locked")
            return qsTr("SIM locked")
        if (Modem.failedReason === "sim-error")
            return qsTr("SIM error")
        if (Modem.state === "searching" || Modem.state === "enabled" || Modem.state === "enabling" || Modem.state === "initializing")
            return qsTr("searching")
        return qsTr("modem off")
    }
    onOpenChanged: {
        if (open) {
            Display.refresh()
            Audio.refresh()  // the level may have changed elsewhere (another app, wpctl)
            ThemeModel.reload()  // picks up theme files dropped in since the last time
        } else {
            askPath = ""
            passText = ""
            armed = ""
            pinCancel()
            Power.clearError()
        }
    }

    Timer {
        id: armTimer
        interval: 3000
        onTriggered: shade.armed = ""
    }

    function powerTap(which) {
        if (armed === which) {
            armed = ""
            armTimer.stop()
            if (which === "reboot")
                Power.reboot()
            else
                Power.powerOff()
        } else {
            Power.clearError()
            armed = which
            armTimer.restart()
        }
    }

    // Dimmed area below the panel: tap closes, drag up follows the finger. The dim fills the whole
    // window, so a tap that lands on the panel (including parts that take no presses) must not close.
    Rectangle {
        id: dim
        anchors.fill: parent
        color: "black"
        opacity: 0.5 * shade.progress
        TapHandler {
            onTapped: (eventPoint) => {
                if (eventPoint.position.y > panel.y + panel.height)
                    shade.closeRequested()
            }
        }
        DragHandler {
            target: null
            xAxis.enabled: false
            yAxis.enabled: true
            property real lastDy: 0
            property real lastVy: 0
            onActiveTranslationChanged: if (active) { lastDy = activeTranslation.y; shade.dragMoved(lastDy) }
            onCentroidChanged: if (active) lastVy = centroid.velocity.y
            onActiveChanged: if (active) { lastDy = 0; lastVy = 0; shade.dragStarted() } else shade.dragFinished(lastDy, lastVy)
        }
    }

    Rectangle {
        id: panel
        anchors { left: parent.left; right: parent.right }
        height: Math.min(shade.maxHeight, content.height + closeRow.height)
        y: -height + shade.progress * height
        color: Theme.panel

        // Drag the panel up to close; off while the body is tall enough to scroll (the body flicks).
        DragHandler {
            target: null
            xAxis.enabled: false
            yAxis.enabled: true
            enabled: body.contentHeight <= body.height
            property real lastDy: 0
            property real lastVy: 0
            onActiveTranslationChanged: if (active) { lastDy = activeTranslation.y; shade.dragMoved(lastDy) }
            onCentroidChanged: if (active) lastVy = centroid.velocity.y
            onActiveChanged: if (active) { lastDy = 0; lastVy = 0; shade.dragStarted() } else shade.dragFinished(lastDy, lastVy)
        }

        // Everything above the close row scrolls vertically: in landscape the shade is only ~300 px high.
        // When it all fits (portrait) there is nothing to scroll. The rows below sit one level deeper
        // than their indentation shows: Flickable > content > rows.
        Flickable {
            id: body
            anchors { top: parent.top; left: parent.left; right: parent.right; bottom: closeRow.top }
            clip: true
            contentWidth: width
            contentHeight: content.height
            flickableDirection: Flickable.VerticalFlick  // horizontal drags stay with the brightness slider
            boundsBehavior: Flickable.StopAtBounds
            interactive: contentHeight > height  // fits (portrait): vertical drags go to the drag-to-close handler

            Item {
                id: content
                width: body.width
                height: notifBox.height + tilesBox.height + brightnessRow.height + volumeRow.height + chipRow.height + pinRow.height
                        + scanRow.height + info.height + list.height + powerBox.height

        // Notifications (the Notifications singleton), newest first, above the tiles; the section is
        // hidden while there are none. Tap = the notification's default action (not on the lock screen:
        // it must not open an app from a locked phone, and the body is hidden there too), cross = dismiss,
        // "clear all" dismisses everything.
        Item {
            id: notifBox
            anchors { top: parent.top; left: parent.left; right: parent.right }
            visible: Notifications.count > 0
            height: visible ? notifHeader.height + notifList.height + 6 : 0

            Item {
                id: notifHeader
                anchors { top: parent.top; left: parent.left; right: parent.right }
                height: 40

                Text {
                    anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
                    text: qsTr("notifications"); color: Theme.accent
                    font { family: Theme.mono; pixelSize: 14; bold: true }
                }

                Rectangle {
                    anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                    width: clearLabel.width + 24; height: 32
                    color: "transparent"
                    border { width: 1; color: Theme.accent }
                    Text {
                        id: clearLabel
                        anchors.centerIn: parent
                        text: qsTr("clear all"); color: Theme.accent
                        font { family: Theme.mono; pixelSize: 13 }
                    }
                    TapHandler { onTapped: Notifications.clearAll() }
                }
            }

            Column {
                id: notifList
                anchors { top: notifHeader.bottom; left: parent.left; right: parent.right }

                Repeater {
                    model: Notifications.model

                    delegate: Item {
                        id: nrow
                        required property int notifId
                        required property string appName
                        required property string summary
                        required property string body
                        required property bool hasDefault
                        required property int urgency

                        width: notifList.width
                        height: nText.implicitHeight + 16

                        Rectangle {
                            id: nTap
                            anchors { left: parent.left; right: nCross.left; top: parent.top; bottom: parent.bottom }
                            color: "transparent"
                            TapHandler {
                                onTapped: {
                                    if (!shade.locked && nrow.hasDefault && Notifications.invokeDefault(nrow.notifId))
                                        shade.closeRequested()
                                }
                            }
                        }

                        Column {
                            id: nText
                            anchors { left: parent.left; right: nCross.left; leftMargin: 12; rightMargin: 4; verticalCenter: parent.verticalCenter }
                            spacing: 2
                            Text {
                                width: parent.width
                                elide: Text.ElideRight
                                text: nrow.appName
                                color: nrow.urgency === 2 ? Theme.accent : Theme.dim
                                font { family: Theme.mono; pixelSize: 11 }
                            }
                            Text {
                                width: parent.width
                                elide: Text.ElideRight
                                maximumLineCount: 1
                                text: nrow.summary
                                color: Theme.text
                                font { family: Theme.mono; pixelSize: 13; bold: true }
                            }
                            Text {
                                visible: !shade.locked && nrow.body !== ""
                                width: parent.width
                                wrapMode: Text.WordWrap
                                maximumLineCount: 2
                                elide: Text.ElideRight
                                text: nrow.body
                                color: Theme.dim
                                font { family: Theme.mono; pixelSize: 12 }
                            }
                        }

                        Item {
                            id: nCross
                            anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
                            width: 44
                            Text {
                                anchors.centerIn: parent
                                text: "x"; color: Theme.dim
                                font { family: Theme.mono; pixelSize: 16 }
                            }
                            TapHandler { onTapped: Notifications.dismiss(nrow.notifId) }
                        }

                        Rectangle {
                            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                            height: 1; color: Theme.dim; opacity: 0.25
                        }
                    }
                }
            }
        }

        // Quick tiles. Only Wi-Fi for now; more tiles (brightness, Bluetooth, rotation) go next to it.
        // Under the tiles a read-only "mobile" line (Modem), shown while a modem exists.
        Item {
            id: tilesBox
            anchors { top: notifBox.bottom; left: parent.left; right: parent.right }
            height: 76 + (mobileLine.visible ? mobileLine.height + 4 : 0)

            Row {
                id: tiles
                anchors { top: parent.top; topMargin: 12; left: parent.left; leftMargin: 12 }
                spacing: 8
                readonly property real tileWidth: (shade.width - 24 - 2 * spacing) / 3

                Rectangle {
                    id: wifiTile
                    width: tiles.tileWidth; height: 64; radius: 10
                    color: Wifi.powered ? Theme.accent : Theme.background
                    border { width: 1; color: Wifi.powered ? Theme.accent : Theme.dim }
                    opacity: Wifi.available ? 1.0 : 0.4

                    Column {
                        anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: 10; rightMargin: 10 }
                        spacing: 4
                        Text {
                            width: parent.width
                            elide: Text.ElideRight
                            text: qsTr("wifi")
                            color: Wifi.powered ? Theme.background : Theme.text
                            font { family: Theme.mono; pixelSize: 14; bold: true }
                        }
                        Text {
                            width: parent.width
                            elide: Text.ElideRight
                            text: !Wifi.available ? qsTr("unavailable")
                                : !Wifi.powered ? qsTr("off")
                                : Wifi.connectedName !== "" ? Wifi.connectedName
                                : qsTr("not connected")
                            color: Wifi.powered ? Theme.background : Theme.dim
                            font { family: Theme.mono; pixelSize: 11 }
                        }
                    }
                    TapHandler {
                        enabled: Wifi.available
                        onTapped: Wifi.setPowered(!Wifi.powered)
                    }
                }
            }

            // Mobile network, read-only: operator and tech when registered, otherwise the reason.
            Row {
                id: mobileLine
                visible: Modem.available
                anchors { top: tiles.bottom; topMargin: 6; left: parent.left; leftMargin: 14 }
                spacing: 6
                Text {
                    text: qsTr("mobile")
                    color: Theme.accent
                    font { family: Theme.mono; pixelSize: 12; bold: true }
                }
                Text {
                    text: shade.mobileText()
                    color: Modem.registered ? Theme.text : Theme.dim
                    font { family: Theme.mono; pixelSize: 12 }
                }
            }
        }

        // Brightness slider: sun glyph, a track with a filled part and a round handle, all Rectangles.
        // The model throttles the writes; the last value is sent on release.
        Item {
            id: brightnessRow
            anchors { top: tilesBox.bottom; left: parent.left; right: parent.right }
            height: 48
            opacity: Display.available ? 1.0 : 0.4

            Text {
                id: sun
                anchors { left: parent.left; leftMargin: 14; verticalCenter: parent.verticalCenter }
                text: "*"; color: Theme.accent
                font { family: Theme.mono; pixelSize: 24; bold: true }
            }

            // Automatic brightness: tap toggles. On, the screen follows the light sensor; moving the slider
            // by hand turns it off. Hidden on a device without a light sensor.
            Rectangle {
                id: autoChip
                visible: AmbientLight.available
                anchors { left: sun.right; leftMargin: 10; verticalCenter: parent.verticalCenter }
                width: autoLabel.implicitWidth + 20; height: 28
                color: AmbientLight.autoBrightness ? Theme.accent : "transparent"
                border { width: 1; color: AmbientLight.autoBrightness ? Theme.accent : Theme.dim }
                Text {
                    id: autoLabel
                    anchors.centerIn: parent
                    text: qsTr("auto")
                    color: AmbientLight.autoBrightness ? Theme.background : Theme.text
                    font { family: Theme.mono; pixelSize: 12 }
                }
                TapHandler {
                    onTapped: AmbientLight.autoBrightness = !AmbientLight.autoBrightness
                }
            }

            Item {
                id: slider
                anchors { left: autoChip.visible ? autoChip.right : sun.right; leftMargin: 16; right: parent.right; rightMargin: 24; top: parent.top; bottom: parent.bottom }
                readonly property real fraction: Math.max(0, Math.min(100, Display.percent)) / 100

                Rectangle {
                    id: track
                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter }
                    height: 4; radius: 2
                    color: Theme.dim
                }
                Rectangle {
                    anchors { left: track.left; verticalCenter: track.verticalCenter }
                    width: track.width * slider.fraction
                    height: 4; radius: 2
                    color: Theme.accent
                }
                Rectangle {
                    id: handle
                    width: 22; height: 22; radius: 11
                    x: track.width * slider.fraction - width / 2
                    anchors.verticalCenter: track.verticalCenter
                    color: Theme.accent
                    border { width: 2; color: Theme.panel }
                }

                MouseArea {
                    anchors { fill: parent; leftMargin: -12; rightMargin: -12 }
                    enabled: Display.available
                    preventStealing: true
                    function apply(mouseX) {
                        const x = mouseX - 12
                        // A hand on the slider is the user's choice: automatic brightness steps aside.
                        if (AmbientLight.autoBrightness)
                            AmbientLight.autoBrightness = false
                        Display.setPercent(Math.round(Math.max(0, Math.min(1, x / track.width)) * 100))
                    }
                    onPressed: (mouse) => apply(mouse.x)
                    onPositionChanged: (mouse) => { if (pressed) apply(mouse.x) }
                    onReleased: Display.commit()
                    onCanceled: Display.commit()
                }
            }
        }

        // Volume slider under the brightness one, same look and handling. It binds to Audio.volume, so
        // hardware volume keys move it live; dragging sets the level.
        Item {
            id: volumeRow
            anchors { top: brightnessRow.bottom; left: parent.left; right: parent.right }
            height: 48

            LineIcon {
                id: speaker
                name: "speaker"
                width: 26; height: 26
                anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
            }

            Text {
                id: volumeLabel
                anchors { left: speaker.right; leftMargin: 10; verticalCenter: parent.verticalCenter }
                width: 44
                text: volumeSlider.level + "%"
                color: Theme.text
                font { family: Theme.mono; pixelSize: 12 }
            }

            Item {
                id: volumeSlider
                anchors { left: volumeLabel.right; leftMargin: 16; right: parent.right; rightMargin: 24; top: parent.top; bottom: parent.bottom }
                readonly property int level: Math.max(0, Math.min(100, Audio.volume))
                readonly property real fraction: level / 100

                Rectangle {
                    id: volumeTrack
                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter }
                    height: 4; radius: 2
                    color: Theme.dim
                }
                Rectangle {
                    anchors { left: volumeTrack.left; verticalCenter: volumeTrack.verticalCenter }
                    width: volumeTrack.width * volumeSlider.fraction
                    height: 4; radius: 2
                    color: Theme.accent
                }
                Rectangle {
                    width: 22; height: 22; radius: 11
                    x: volumeTrack.width * volumeSlider.fraction - width / 2
                    anchors.verticalCenter: volumeTrack.verticalCenter
                    color: Theme.accent
                    border { width: 2; color: Theme.panel }
                }

                MouseArea {
                    anchors { fill: parent; leftMargin: -12; rightMargin: -12 }
                    preventStealing: true
                    function apply(mouseX) {
                        const x = mouseX - 12
                        Audio.setVolume(Math.round(Math.max(0, Math.min(1, x / volumeTrack.width)) * 100))
                    }
                    onPressed: (mouse) => apply(mouse.x)
                    onPositionChanged: (mouse) => { if (pressed) apply(mouse.x) }
                }
            }
        }

        // Theme and language chips (each cycles to the next entry on tap) and the rotation lock chip.
        Item {
            id: chipRow
            anchors { top: volumeRow.bottom; left: parent.left; right: parent.right }
            height: 44

            Row {
                id: chips
                anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
                spacing: 8
                readonly property real rotateWidth: 112
                readonly property real chipWidth: Math.max(60, (shade.width - 24 - 2 * spacing - rotateWidth) / 2)

                Rectangle {
                    width: chips.chipWidth; height: 32
                    color: "transparent"
                    border { width: 1; color: Theme.dim }
                    Text {
                        anchors { fill: parent; leftMargin: 8; rightMargin: 8 }
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        text: qsTr("theme %1").arg(ThemeModel.currentName)
                        color: Theme.text
                        font { family: Theme.mono; pixelSize: 12 }
                    }
                    TapHandler {
                        onTapped: {
                            ThemeModel.reload()
                            const ids = ThemeModel.themes
                            ThemeModel.setTheme(ids[(ids.indexOf(ThemeModel.current) + 1) % ids.length])
                        }
                    }
                }

                Rectangle {
                    width: chips.chipWidth; height: 32
                    color: "transparent"
                    border { width: 1; color: Theme.dim }
                    Text {
                        anchors { fill: parent; leftMargin: 8; rightMargin: 8 }
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        text: qsTr("language %1").arg(LanguageModel.current)
                        color: Theme.text
                        font { family: Theme.mono; pixelSize: 12 }
                    }
                    TapHandler {
                        onTapped: {
                            const codes = LanguageModel.languages
                            LanguageModel.setLanguage(codes[(codes.indexOf(LanguageModel.current) + 1) % codes.length])
                        }
                    }
                }

                // Rotation lock: tap toggles. Locked (default) keeps the screen in portrait; auto follows
                // the accelerometer. Dimmed while the device reports no accelerometer.
                Rectangle {
                    width: chips.rotateWidth; height: 32
                    color: Orientation.locked ? "transparent" : Theme.accent
                    border { width: 1; color: Orientation.locked ? Theme.dim : Theme.accent }
                    opacity: Orientation.available ? 1.0 : 0.4
                    Text {
                        anchors { fill: parent; leftMargin: 8; rightMargin: 8 }
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        text: qsTr("rotate") + " " + (Orientation.locked ? qsTr("locked") : qsTr("auto"))
                        color: Orientation.locked ? Theme.text : Theme.background
                        font { family: Theme.mono; pixelSize: 12 }
                    }
                    TapHandler {
                        enabled: Orientation.available
                        onTapped: Orientation.locked = !Orientation.locked
                    }
                }
            }
        }

        // Screen lock PIN: set, change or remove. A PIN that is set must be typed first (change, remove);
        // the checks go through LockPin, so they count towards its lockout. Not offered while the phone is
        // locked (the shade can be pulled down over the lock screen), or the PIN could be changed without it.
        Item {
            id: pinRow
            anchors { top: chipRow.bottom; left: parent.left; right: parent.right }
            visible: !shade.locked
            height: visible ? pinHead.height + pinForm.height : 0

            Item {
                id: pinHead
                anchors { top: parent.top; left: parent.left; right: parent.right }
                height: 44

                Text {
                    anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
                    text: qsTr("Screen lock PIN"); color: Theme.accent
                    font { family: Theme.mono; pixelSize: 14; bold: true }
                }

                Row {
                    anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                    spacing: 8
                    Repeater {
                        model: LockPin.hasPin ? ["change", "remove"] : ["set"]
                        delegate: Rectangle {
                            id: pinChip
                            required property string modelData
                            readonly property bool current: shade.pinMode === modelData
                            width: pinChipLabel.width + 24; height: 32
                            color: current ? Theme.accent : "transparent"
                            border { width: 1; color: Theme.accent }
                            Text {
                                id: pinChipLabel
                                anchors.centerIn: parent
                                text: pinChip.modelData === "set" ? qsTr("set")
                                    : pinChip.modelData === "change" ? qsTr("change")
                                    : qsTr("remove")
                                color: pinChip.current ? Theme.background : Theme.accent
                                font { family: Theme.mono; pixelSize: 13 }
                            }
                            TapHandler { onTapped: shade.pinStart(pinChip.modelData) }
                        }
                    }
                }
            }

            Item {
                id: pinForm
                anchors { top: pinHead.bottom; left: parent.left; right: parent.right }
                visible: shade.pinMode !== ""
                height: visible ? 124 : 0

                Text {
                    id: pinPrompt
                    anchors { top: parent.top; left: parent.left; leftMargin: 12 }
                    text: shade.pinStep === "current" ? qsTr("current PIN")
                        : shade.pinStep === "new" ? qsTr("new PIN, 4-8 digits")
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
                        onAccepted: shade.pinSubmit()
                    }
                }

                Row {
                    id: pinButtons
                    anchors { top: pinField.bottom; topMargin: 8; left: parent.left; leftMargin: 12 }
                    spacing: 10
                    Rectangle {
                        width: 96; height: 32
                        color: "transparent"
                        border { width: 1; color: Theme.accent }
                        Text {
                            anchors.centerIn: parent
                            text: qsTr("OK"); color: Theme.accent
                            font { family: Theme.mono; pixelSize: 13 }
                        }
                        TapHandler { onTapped: shade.pinSubmit() }
                    }
                    Rectangle {
                        width: 96; height: 32
                        color: "transparent"
                        border { width: 1; color: Theme.dim }
                        Text {
                            anchors.centerIn: parent
                            text: qsTr("Cancel"); color: Theme.text
                            font { family: Theme.mono; pixelSize: 13 }
                        }
                        TapHandler { onTapped: shade.pinCancel() }
                    }
                }

                Text {
                    anchors { top: pinButtons.bottom; topMargin: 6; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
                    elide: Text.ElideRight
                    text: shade.pinStatus
                    color: Theme.accent
                    font { family: Theme.mono; pixelSize: 12 }
                }
            }
        }

        // Scan row.
        Item {
            id: scanRow
            anchors { top: pinRow.bottom; left: parent.left; right: parent.right }
            height: 44

            Text {
                anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
                text: qsTr("networks"); color: Theme.accent
                font { family: Theme.mono; pixelSize: 14; bold: true }
            }

            Rectangle {
                anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                width: scanLabel.width + 24; height: 32
                color: "transparent"
                border { width: 1; color: scanArea.enabled ? Theme.accent : Theme.dim }
                Text {
                    id: scanLabel
                    anchors.centerIn: parent
                    text: Wifi.scanning ? qsTr("scanning...") : qsTr("scan")
                    color: scanArea.enabled ? Theme.accent : Theme.dim
                    font { family: Theme.mono; pixelSize: 13 }
                }
                MouseArea {
                    id: scanArea
                    anchors.fill: parent
                    enabled: Wifi.available && Wifi.powered && !Wifi.scanning
                    onClicked: Wifi.scan()
                }
            }
        }

        // Status line and the last error.
        Column {
            id: info
            anchors { top: scanRow.bottom; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
            spacing: 2
            Text {
                width: parent.width
                elide: Text.ElideRight
                color: Theme.text
                font { family: Theme.mono; pixelSize: 12 }
                text: !Wifi.available ? qsTr("wifi unavailable")
                    : !Wifi.powered ? qsTr("wifi off")
                    : Wifi.connectingName !== "" ? qsTr("connecting to %1...").arg(Wifi.connectingName)
                    : Wifi.connectedName !== "" ? qsTr("connected: %1").arg(Wifi.connectedName)
                    : Wifi.state
            }
            Text {
                visible: Wifi.lastError !== ""
                width: parent.width
                elide: Text.ElideRight
                color: Theme.dim
                font { family: Theme.mono; pixelSize: 12 }
                text: Wifi.lastError
            }
            Item { width: 1; height: 6 }
        }

        ListView {
            id: list
            // The whole body scrolls (see `body`), so the list is as tall as its rows and does not flick itself.
            anchors { top: info.bottom; left: parent.left; right: parent.right }
            height: Math.max(contentHeight, 48)
            interactive: false
            model: Wifi

            delegate: Item {
                id: row
                required property int index
                required property string name
                required property string path
                required property int bars
                required property bool secured
                required property bool known
                required property bool connected
                readonly property bool asking: shade.askPath === path

                width: ListView.view.width
                height: 44 + (asking && formLoader.item ? formLoader.item.height : 0)

                Rectangle {
                    anchors { left: parent.left; right: parent.right; top: parent.top }
                    height: 44
                    color: row.connected ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.08) : "transparent"

                    // Signal strength, as in the status bar.
                    WifiIcon {
                        id: barRow
                        anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
                        bars: row.bars
                    }

                    Text {
                        anchors { left: barRow.right; leftMargin: 12; right: tags.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                        text: row.name
                        elide: Text.ElideRight
                        color: row.connected ? Theme.accent : Theme.text
                        font { family: Theme.mono; pixelSize: 14 }
                    }

                    Row {
                        id: tags
                        anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                        spacing: 8
                        Text {
                            visible: row.connected
                            text: qsTr("connected"); color: Theme.accent
                            font { family: Theme.mono; pixelSize: 11 }
                        }
                        Text {
                            visible: row.secured
                            text: "[*]"; color: Theme.dim
                            font { family: Theme.mono; pixelSize: 11 }
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (row.connected)
                                return
                            if (!row.secured || row.known) {
                                shade.askPath = ""
                                Wifi.connectTo(row.path, "")
                            } else if (row.asking) {
                                shade.askPath = ""
                            } else {
                                shade.passText = ""
                                shade.askPath = row.path
                            }
                        }
                        onPressAndHold: if (row.known) Wifi.forget(row.path)
                    }
                }

                // Passphrase prompt for an unknown secured network.
                Loader {
                    id: formLoader
                    active: row.asking
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                    sourceComponent: Item {
                        height: 92
                        Rectangle {
                            id: field
                            anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 12; rightMargin: 12; topMargin: 4 }
                            height: 36
                            color: Theme.background
                            border { width: 1; color: Theme.dim }
                            TextInput {
                                id: input
                                anchors { fill: parent; leftMargin: 8; rightMargin: 8 }
                                verticalAlignment: TextInput.AlignVCenter
                                echoMode: TextInput.Password
                                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                                color: Theme.text
                                selectionColor: Theme.accent
                                clip: true
                                font { family: Theme.mono; pixelSize: 14 }
                                Component.onCompleted: {
                                    text = shade.passText
                                    forceActiveFocus()
                                }
                                onTextChanged: shade.passText = text
                                onAccepted: if (text.length > 0) go.clicked()
                            }
                            Text {
                                visible: input.text.length === 0
                                anchors { left: parent.left; leftMargin: 8; verticalCenter: parent.verticalCenter }
                                text: qsTr("passphrase"); color: Theme.dim
                                font { family: Theme.mono; pixelSize: 14 }
                            }
                        }
                        Row {
                            anchors { left: parent.left; leftMargin: 12; top: field.bottom; topMargin: 8 }
                            spacing: 10
                            Rectangle {
                                width: 96; height: 32
                                color: "transparent"
                                border { width: 1; color: input.text.length > 0 ? Theme.accent : Theme.dim }
                                Text {
                                    anchors.centerIn: parent
                                    text: qsTr("Connect")
                                    color: input.text.length > 0 ? Theme.accent : Theme.dim
                                    font { family: Theme.mono; pixelSize: 13 }
                                }
                                MouseArea {
                                    id: go
                                    anchors.fill: parent
                                    enabled: input.text.length > 0
                                    onClicked: {
                                        // Read everything first: clearing askPath unloads this form (and this handler).
                                        const networkPath = row.path
                                        const pass = input.text
                                        Wifi.connectTo(networkPath, pass)
                                        shade.askPath = ""
                                        shade.passText = ""
                                    }
                                }
                            }
                            Rectangle {
                                width: 96; height: 32
                                color: "transparent"
                                border { width: 1; color: Theme.dim }
                                Text {
                                    anchors.centerIn: parent
                                    text: qsTr("Cancel"); color: Theme.text
                                    font { family: Theme.mono; pixelSize: 13 }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: { shade.askPath = ""; shade.passText = "" }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Empty state: outside the (clipped) list, in the list's own area, which is at least 48 px.
        Text {
            visible: list.count === 0 && text !== ""
            anchors { top: list.top; left: parent.left; leftMargin: 12; topMargin: 8 }
            text: Wifi.available && Wifi.powered ? qsTr("no networks, try scan") : ""
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 12 }
        }

        // Power row: restart / power off, each needs a second tap within 3 s. A failed call shows
        // the D-Bus error text under the buttons.
        Column {
            id: powerBox
            anchors { top: list.bottom; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
            topPadding: 6
            bottomPadding: 8
            spacing: 6

            Row {
                id: powerButtons
                spacing: 10
                readonly property real buttonWidth: (powerBox.width - spacing) / 2

                Rectangle {
                    width: powerButtons.buttonWidth; height: 36
                    color: shade.armed === "reboot" ? Theme.accent : "transparent"
                    border { width: 1; color: shade.armed === "reboot" ? Theme.accent : Theme.dim }
                    Text {
                        anchors.centerIn: parent
                        text: shade.armed === "reboot" ? qsTr("tap again") : qsTr("restart")
                        color: shade.armed === "reboot" ? Theme.background : Theme.text
                        font { family: Theme.mono; pixelSize: 13; bold: shade.armed === "reboot" }
                    }
                    TapHandler { onTapped: shade.powerTap("reboot") }
                }

                Rectangle {
                    width: powerButtons.buttonWidth; height: 36
                    color: shade.armed === "poweroff" ? Theme.accent : "transparent"
                    border { width: 1; color: shade.armed === "poweroff" ? Theme.accent : Theme.dim }
                    Text {
                        anchors.centerIn: parent
                        text: shade.armed === "poweroff" ? qsTr("tap again") : qsTr("power off")
                        color: shade.armed === "poweroff" ? Theme.background : Theme.text
                        font { family: Theme.mono; pixelSize: 13; bold: shade.armed === "poweroff" }
                    }
                    TapHandler { onTapped: shade.powerTap("poweroff") }
                }
            }

            Text {
                visible: Power.lastError !== ""
                width: parent.width
                wrapMode: Text.WordWrap
                text: Power.lastError
                color: Theme.dim
                font { family: Theme.mono; pixelSize: 12 }
            }
        }
        }  // end of content
        }  // end of body (Flickable)

        // Close row at the bottom; always draggable, also when the list scrolls.
        Rectangle {
            id: closeRow
            anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
            height: 36
            color: Theme.panel
            Rectangle {
                anchors { top: parent.top; left: parent.left; right: parent.right }
                height: 1; color: Theme.dim; opacity: 0.4
            }
            Text {
                anchors.centerIn: parent
                text: "^ " + qsTr("close"); color: Theme.dim
                font { family: Theme.mono; pixelSize: 12 }
            }
            TapHandler { onTapped: shade.closeRequested() }
            DragHandler {
                target: null
                xAxis.enabled: false
                yAxis.enabled: true
                property real lastDy: 0
                property real lastVy: 0
                onActiveTranslationChanged: if (active) { lastDy = activeTranslation.y; shade.dragMoved(lastDy) }
                onCentroidChanged: if (active) lastVy = centroid.velocity.y
                onActiveChanged: if (active) { lastDy = 0; lastVy = 0; shade.dragStarted() } else shade.dragFinished(lastDy, lastVy)
            }
        }
    }
}
