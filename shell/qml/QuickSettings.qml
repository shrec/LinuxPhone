import QtQuick
import Revive.Shell
import Revive.System

// Quick settings shade, Android style: this item fills the whole quick settings window. The panel
// hangs from the top edge and slides with `progress` (0 = hidden, 1 = fully open); the area below
// it is dimmed. The owner (Main.qml) drives `progress` from the drag gestures and the animation.
// Only quick things live here: notifications, the Wi-Fi and Bluetooth tiles, the sliders, the rotation chip
// and the power buttons, plus a gear that opens Settings (Settings.qml), where the rest lives.
Item {
    id: shade

    // 0..1, how far the panel is pulled down.
    property real progress: 0
    // The window is mapped (dragging, animating or open): the model polls every 10 s meanwhile.
    property bool open: false
    // The lock screen is up (the shade can be pulled down over it): notifications show app name and
    // summary only and a tap does not run their default action. Settings cannot be opened then: the gear
    // is hidden and the tile labels do nothing.
    property bool locked: false
    // Never taller than the window: in landscape the screen is only about 360 px high.
    readonly property int maxHeight: Math.min(520, Math.max(200, shade.height))
    readonly property real panelHeight: panel.height

    signal closeRequested()
    // Open Settings: on `page` ("wifi", "bluetooth", ...), or on its list when `page` is "". Main.qml closes
    // the shade and refuses while the phone is locked.
    signal settingsRequested(string page)
    // A vertical drag on the panel or the dimmed area: start, moving (total dy in px), end (dy and the
    // release velocity in px/s).
    signal dragStarted()
    signal dragMoved(real dy)
    signal dragFinished(real dy, real vy)

    // Which power button waits for its confirming second tap: "", "reboot" or "poweroff". Resets after 3 s.
    property string armed: ""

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
        } else {
            armed = ""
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

    // A quick tile: the title part (top) toggles the radio, the label part (bottom, the connected network or
    // device) opens that Settings page. Sizes and the signals' meaning come from the use site, so this
    // does not reach into the file's ids.
    component Tile: Rectangle {
        id: tile
        property string title: ""
        property string label: ""
        property bool lit: false           // the radio is on: accent fill
        property bool usable: true         // the hardware exists: the title part toggles
        property bool labelEnabled: true   // the label part opens Settings
        signal toggled()
        signal labelTapped()

        height: 64; radius: 10
        color: lit ? Theme.accent : Theme.background
        border { width: 1; color: lit ? Theme.accent : Theme.dim }
        opacity: usable ? 1.0 : 0.4

        Item {
            anchors { top: parent.top; left: parent.left; right: parent.right }
            height: 34
            Text {
                anchors { left: parent.left; right: parent.right; leftMargin: 10; rightMargin: 10; bottom: parent.bottom; bottomMargin: 2 }
                elide: Text.ElideRight
                text: tile.title
                color: tile.lit ? Theme.background : Theme.text
                font { family: Theme.mono; pixelSize: 14; bold: true }
            }
            TapHandler {
                enabled: tile.usable
                onTapped: tile.toggled()
            }
        }
        Item {
            anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
            height: 30
            Text {
                anchors { left: parent.left; right: parent.right; leftMargin: 10; rightMargin: 10; top: parent.top; topMargin: 2 }
                elide: Text.ElideRight
                text: tile.label
                color: tile.lit ? Theme.background : Theme.dim
                font { family: Theme.mono; pixelSize: 11 }
            }
            TapHandler {
                enabled: tile.labelEnabled
                onTapped: tile.labelTapped()
            }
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
                height: notifBox.height + tilesBox.height + brightnessRow.height + volumeRow.height + chipRow.height + powerBox.height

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

                // Quick tiles: Wi-Fi and Bluetooth (the title part switches the radio on and off, the label
                // part names the connected network or device and opens that Settings page), and the gear
                // that opens Settings (hidden while locked). Under the tiles a read-only "mobile" line
                // (Modem), shown while a modem exists.
                Item {
                    id: tilesBox
                    anchors { top: notifBox.bottom; left: parent.left; right: parent.right }
                    height: 76 + (mobileLine.visible ? mobileLine.height + 4 : 0)

                    Row {
                        id: tiles
                        anchors { top: parent.top; topMargin: 12; left: parent.left; leftMargin: 12 }
                        spacing: 8
                        readonly property real tileWidth: (shade.width - 24 - 2 * spacing) / 3

                        Tile {
                            width: tiles.tileWidth
                            title: qsTr("wifi")
                            label: !Wifi.available ? qsTr("unavailable")
                                : !Wifi.powered ? qsTr("off")
                                : Wifi.connectedName !== "" ? Wifi.connectedName
                                : qsTr("not connected")
                            lit: Wifi.powered
                            usable: Wifi.available
                            labelEnabled: !shade.locked
                            onToggled: Wifi.setPowered(!Wifi.powered)
                            onLabelTapped: shade.settingsRequested("wifi")
                        }

                        Tile {
                            width: tiles.tileWidth
                            title: qsTr("bluetooth")
                            label: !Bluetooth.available ? qsTr("unavailable")
                                : !Bluetooth.powered ? qsTr("off")
                                : Bluetooth.connectedName !== "" ? Bluetooth.connectedName
                                : qsTr("not connected")
                            lit: Bluetooth.powered
                            usable: Bluetooth.available
                            labelEnabled: !shade.locked
                            onToggled: Bluetooth.setPowered(!Bluetooth.powered)
                            onLabelTapped: shade.settingsRequested("bluetooth")
                        }

                        // Settings: not offered while the phone is locked (the shade can be pulled down
                        // over the lock screen).
                        Rectangle {
                            visible: !shade.locked
                            width: tiles.tileWidth; height: 64; radius: 10
                            color: Theme.background
                            border { width: 1; color: Theme.dim }
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("settings")
                            LineIcon {
                                anchors.centerIn: parent
                                width: 30; height: 30
                                name: "gear"
                            }
                            TapHandler { onTapped: shade.settingsRequested("") }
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

                // Rotation lock chip: tap toggles. Locked (default) keeps the screen in portrait; auto follows
                // the accelerometer. Dimmed while the device reports no accelerometer. (Theme and language
                // moved to Settings.)
                Item {
                    id: chipRow
                    anchors { top: volumeRow.bottom; left: parent.left; right: parent.right }
                    height: 44

                    Rectangle {
                        anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
                        width: 150; height: 32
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

                // Power row: restart / power off, each needs a second tap within 3 s. A failed call shows
                // the D-Bus error text under the buttons.
                Column {
                    id: powerBox
                    anchors { top: chipRow.bottom; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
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
