import QtQuick
import Revive.Shell
import Revive.System

Rectangle {
    id: bar
    height: 28
    color: Theme.panel
    property string now: Qt.formatTime(new Date(), "hh:mm")
    Timer { interval: 1000; running: true; repeat: true; onTriggered: bar.now = Qt.formatTime(new Date(), "hh:mm") }

    // Tap toggles the quick settings shade, except on the CPU / RAM figures: that opens the system dashboard.
    // A downward drag pulls the shade down with the finger: the touch
    // stays on this window while the finger moves over the screen, so the drag is reported as a
    // total dy (px) plus the release velocity (px/s).
    signal toggleRequested()
    signal dashboardRequested()
    signal dragStarted()
    signal dragMoved(real dy)
    signal dragFinished(real dy, real vy)
    TapHandler {
        onTapped: (eventPoint) => {
            // One handler decides, so a tap on the figures never also pulls the shade down. The bar is
            // only 28 px high: the figures get 12 px of slack at each side for a finger.
            const p = bar.mapToItem(load, eventPoint.position.x, eventPoint.position.y)
            if (p.x >= -12 && p.x <= load.width + 12)
                bar.dashboardRequested()
            else
                bar.toggleRequested()
        }
    }
    DragHandler {
        target: null  // detect the gesture only; don't move the bar
        xAxis.enabled: false
        yAxis.enabled: true
        // activeTranslation is reset when `active` turns false, so keep the last values while active.
        property real lastDy: 0
        property real lastVy: 0
        onActiveTranslationChanged: if (active) { lastDy = activeTranslation.y; bar.dragMoved(lastDy) }
        onCentroidChanged: if (active) lastVy = centroid.velocity.y
        onActiveChanged: if (active) { lastDy = 0; lastVy = 0; bar.dragStarted() } else bar.dragFinished(lastDy, lastVy)
    }

    Text {
        id: brand
        anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
        text: "revive"; color: Theme.accent
        font { family: Theme.mono; pixelSize: 13; bold: true }
    }

    // Compact load figures: [cpu icon] 12%  [ram icon] 41%. "--" until the first CPU interval has been measured.
    Row {
        id: load
        anchors { left: brand.right; leftMargin: 10; verticalCenter: parent.verticalCenter }
        spacing: 3
        // Never under the indicators on the right: with many of them (Bluetooth, location, charging) and a
        // three-digit CPU figure the row is cut instead of drawn over the signal icon.
        width: Math.min(implicitWidth, indicators.x - x - 8)
        clip: true
        LineIcon {
            anchors.verticalCenter: parent.verticalCenter
            width: 12; height: 12
            name: "cpu"; color: Theme.dim
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: SystemStats.cpuPercent >= 0 ? SystemStats.cpuPercent + "%" : "--"
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 11 }
        }
        Item { width: 5; height: 1 }
        LineIcon {
            anchors.verticalCenter: parent.verticalCenter
            width: 12; height: 12
            name: "ram"; color: Theme.dim
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: SystemStats.memUsedPercent >= 0 ? SystemStats.memUsedPercent + "%" : "--"
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 11 }
        }
    }

    Row {
        id: indicators
        anchors { right: clock.left; rightMargin: 12; verticalCenter: parent.verticalCenter }
        spacing: 6

        // Cellular: four rising bars, shown only while ModemManager has a modem. Bars when registered,
        // the access tech ("4G") next to them; dimmed with a slash when the modem failed (no SIM).
        Row {
            visible: Modem.available
            anchors.verticalCenter: parent.verticalCenter
            spacing: 3
            CellularIcon {
                anchors.verticalCenter: parent.verticalCenter
                bars: Modem.bars
                active: Modem.registered
                slashed: Modem.state === "failed" || Modem.failedReason !== ""
            }
            Text {
                visible: Modem.registered && Modem.accessTechLabel !== ""
                anchors.verticalCenter: parent.verticalCenter
                text: Modem.accessTechLabel; color: Theme.text
                font { family: Theme.mono; pixelSize: 11 }
            }
        }

        // Wi-Fi: dot and arcs fan; a dim "x" when not connected.
        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4
            WifiIcon {
                id: wifi
                anchors.verticalCenter: parent.verticalCenter
                bars: Wifi.bars
                active: Wifi.connected
            }
            Text {
                visible: !Wifi.connected
                anchors.verticalCenter: parent.verticalCenter
                text: "x"; color: Theme.dim
                font { family: Theme.mono; pixelSize: 11 }
            }
        }

        // Bluetooth: the rune, shown while the adapter is on; accent while a device is connected.
        BluetoothIcon {
            visible: Bluetooth.powered
            anchors.verticalCenter: parent.verticalCenter
            active: Bluetooth.connectedName !== ""
        }

        // Location: a pin, shown only while Location is on; outlined while searching, filled with a fix.
        LineIcon {
            visible: Location.enabled
            anchors.verticalCenter: parent.verticalCenter
            width: 12; height: 12
            name: "location"; color: Theme.text
            filled: Location.hasFix
            Accessible.role: Accessible.Indicator
            Accessible.name: qsTr("Location")
        }

        // Battery: an outline whose fill follows the percent (warning colour below 15%), a "+" while the
        // charger is connected, then the number. All values come from Revive.System.
        Row {
            id: battery
            visible: Battery.available
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4
            readonly property bool low: Battery.percent < 15
            readonly property color tone: low ? Theme.warn : Theme.text

            Text {
                visible: Battery.charging
                anchors.verticalCenter: parent.verticalCenter
                text: "+"; color: Theme.accent
                font { family: Theme.mono; pixelSize: 11; bold: true }
            }
            Item {
                anchors.verticalCenter: parent.verticalCenter
                width: 24
                height: 12
                Rectangle {
                    id: body
                    width: 21
                    height: 12
                    radius: 2
                    color: "transparent"
                    border.width: 1
                    border.color: battery.tone
                    Rectangle {
                        x: 2
                        y: 2
                        height: parent.height - 4
                        width: Math.round((parent.width - 4) * Math.max(0, Math.min(100, Battery.percent)) / 100)
                        radius: 1
                        color: battery.tone
                    }
                }
                Rectangle {
                    x: 21
                    y: 4
                    width: 2
                    height: 4
                    color: battery.tone
                }
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: Battery.percent + "%"; color: battery.tone
                font { family: Theme.mono; pixelSize: 13 }
            }
        }
    }

    Text {
        id: clock
        anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
        text: bar.now; color: Theme.text
        font { family: Theme.mono; pixelSize: 13 }
    }
}
