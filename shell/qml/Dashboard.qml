import QtQuick
import Revive.Shell
import Revive.System

// The system dashboard: what works on this phone, what does not, and the live values each part gives. One
// card per part (CPU, memory, battery, display, every IIO sensor, Wi-Fi, modem, Bluetooth, audio), each with
// a badge: works / no data / not available. It reads only Revive.System, never sysfs. Full screen like the
// launcher; Main.qml owns the window, opens it from the status bar and the launcher and closes it with the
// home gesture. The sensors and the per-core CPU figures are only read while `active` is true.
Item {
    id: root

    // The dashboard is on screen.
    property bool active: false
    signal closeRequested()

    Binding { target: Sensors; property: "active"; value: root.active }
    Binding { target: SystemStats; property: "active"; value: root.active }
    onActiveChanged: if (active) Display.refresh()

    // ---- building blocks ----

    // One line: a dim label at the left, the value at the right.
    component Line: Item {
        property string label: ""
        property string value: ""
        property color valueColor: Theme.text
        width: parent ? parent.width : 0
        height: Math.max(labelText.implicitHeight, valueText.implicitHeight)
        Text {
            id: labelText
            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
            text: parent.label; color: Theme.dim
            font { family: Theme.mono; pixelSize: 11 }
        }
        Text {
            id: valueText
            anchors { left: labelText.right; leftMargin: 8; right: parent.right; verticalCenter: parent.verticalCenter }
            horizontalAlignment: Text.AlignRight
            elide: Text.ElideLeft
            text: parent.value; color: parent.valueColor
            font { family: Theme.mono; pixelSize: 11 }
        }
    }

    // A thin horizontal bar, `fraction` 0..1.
    component Bar: Item {
        property real fraction: 0
        property color barColor: Theme.accent
        width: parent ? parent.width : 0
        height: 5
        Rectangle {
            anchors.fill: parent
            radius: 2; color: Theme.background
            border { color: Theme.dim; width: 1 }
        }
        Rectangle {
            width: Math.max(0, Math.min(1, parent.fraction)) * parent.width
            height: parent.height
            radius: 2; color: parent.barColor
        }
    }

    // A card with a title, a status badge and a column for the content that is put inside it.
    // status: "ok" works, "inuse" works through another process, "nodata", "noperm", "na" not available.
    component Card: Rectangle {
        id: card
        property string title: ""
        property string subtitle: ""
        property string status: "na"
        default property alias content: body.data
        readonly property color statusColor: (status === "ok" || status === "inuse") ? Theme.accent
                                              : (status === "na" ? Theme.dim : Theme.warn)
        readonly property string statusText: status === "ok" ? qsTr("works")
                                              : status === "inuse" ? qsTr("in use")
                                              : status === "nodata" ? qsTr("no data")
                                              : status === "noperm" ? qsTr("no permission")
                                              : qsTr("not available")
        color: Theme.panel
        radius: 10
        border { color: Theme.dim; width: 1 }
        height: 12 + head.height + 8 + body.height + 12

        Item {
            id: head
            anchors { top: parent.top; topMargin: 12; left: parent.left; leftMargin: 12; right: parent.right; rightMargin: 12 }
            height: Math.max(titleText.implicitHeight + (subText.visible ? subText.implicitHeight : 0), badge.height)
            Text {
                id: titleText
                anchors { left: parent.left; right: badge.left; rightMargin: 8; top: parent.top }
                elide: Text.ElideRight
                text: card.title; color: Theme.accent
                font { family: Theme.mono; pixelSize: 13; bold: true }
            }
            Text {
                id: subText
                visible: card.subtitle !== ""
                anchors { left: parent.left; right: badge.left; rightMargin: 8; top: titleText.bottom }
                elide: Text.ElideRight
                text: card.subtitle; color: Theme.dim
                font { family: Theme.mono; pixelSize: 10 }
            }
            Rectangle {
                id: badge
                anchors { right: parent.right; top: parent.top }
                width: badgeText.implicitWidth + 14; height: 18; radius: 9
                color: "transparent"
                border { color: card.statusColor; width: 1 }
                Text {
                    id: badgeText
                    anchors.centerIn: parent
                    text: card.statusText; color: card.statusColor
                    font { family: Theme.mono; pixelSize: 10 }
                }
            }
        }
        Column {
            id: body
            anchors { top: head.bottom; topMargin: 8; left: parent.left; leftMargin: 12; right: parent.right; rightMargin: 12 }
            spacing: 4
        }
    }

    // ---- helpers ----

    function temp(t) { return isNaN(t) ? "-" : t.toFixed(1) + " °C" }

    function kindName(kind) {
        switch (kind) {
        case "accel": return qsTr("accelerometer")
        case "gyro": return qsTr("gyroscope")
        case "magnetometer": return qsTr("magnetometer")
        case "proximity": return qsTr("proximity")
        case "light": return qsTr("light")
        case "voltage": return qsTr("voltage")
        case "temperature": return qsTr("temperature")
        }
        return qsTr("other")
    }

    // ---- layout ----

    Item {
        id: header
        anchors { top: parent.top; left: parent.left; right: parent.right }
        height: 44

        Item {
            id: backButton
            anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
            width: backRow.implicitWidth + 24
            Row {
                id: backRow
                anchors.centerIn: parent
                spacing: 6
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "‹"; color: Theme.accent
                    font { family: Theme.mono; pixelSize: 26 }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("back"); color: Theme.accent
                    font { family: Theme.mono; pixelSize: 13 }
                }
            }
            TapHandler { onTapped: root.closeRequested() }
        }
        Text {
            anchors.centerIn: parent
            text: qsTr("System"); color: Theme.text
            font { family: Theme.mono; pixelSize: 16; bold: true }
        }
    }

    Flickable {
        id: scroller
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        contentWidth: width
        contentHeight: flow.height + 24
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.VerticalFlick

        Flow {
            id: flow
            x: 12; y: 4
            width: scroller.width - 24
            spacing: 10
            // Two columns of cards in landscape, one in portrait.
            readonly property int columns: root.width > root.height ? 2 : 1
            readonly property real cardWidth: (width - (columns - 1) * spacing) / columns

            // CPU: load of all cores, then per core load and frequency, then the thermal zones.
            Card {
                width: flow.cardWidth
                title: qsTr("CPU")
                status: SystemStats.cpuPercent >= 0 ? "ok" : (SystemStats.coreCount > 0 ? "nodata" : "na")
                Line {
                    label: qsTr("%1 cores, load").arg(SystemStats.coreCount)
                    value: SystemStats.cpuPercent >= 0 ? SystemStats.cpuPercent + "%" : "--"
                }
                Bar { fraction: SystemStats.cpuPercent / 100 }
                Repeater {
                    model: SystemStats.cores
                    delegate: Item {
                        id: coreRow
                        required property var modelData
                        width: parent ? parent.width : 0
                        height: 16
                        Text {
                            id: coreName
                            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                            width: 40
                            text: "cpu" + coreRow.modelData.id; color: Theme.dim
                            font { family: Theme.mono; pixelSize: 11 }
                        }
                        Bar {
                            x: 44
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - 44 - 138  // between the name and the figures
                            visible: coreRow.modelData.online
                            fraction: Math.max(0, coreRow.modelData.percent) / 100
                        }
                        Text {
                            id: coreValue
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            width: 130
                            horizontalAlignment: Text.AlignRight
                            text: !coreRow.modelData.online ? qsTr("offline")
                                  : (coreRow.modelData.percent >= 0 ? coreRow.modelData.percent + "%" : "--") + "  "
                                    + (coreRow.modelData.freqMHz >= 0 ? coreRow.modelData.freqMHz + " MHz" : "-")
                            color: coreRow.modelData.online ? Theme.text : Theme.dim
                            font { family: Theme.mono; pixelSize: 11 }
                        }
                    }
                }
                Text {
                    visible: SystemStats.thermalZones.length > 0
                    topPadding: 4
                    text: qsTr("temperatures"); color: Theme.dim
                    font { family: Theme.mono; pixelSize: 11; bold: true }
                }
                Repeater {
                    model: SystemStats.thermalZones
                    delegate: Line {
                        required property var modelData
                        label: modelData.name
                        value: root.temp(modelData.tempC)
                    }
                }
            }

            // Memory: the same figures as `free -m` (used = total - available).
            Card {
                width: flow.cardWidth
                title: qsTr("Memory")
                status: SystemStats.memTotalMiB > 0 ? "ok" : "na"
                Line {
                    label: qsTr("used")
                    value: SystemStats.memTotalMiB > 0
                           ? SystemStats.memUsedMiB + " / " + SystemStats.memTotalMiB + " MiB (" + SystemStats.memUsedPercent + "%)"
                           : "-"
                }
                Bar { fraction: SystemStats.memUsedPercent / 100 }
                Line {
                    visible: SystemStats.memAvailableMiB >= 0
                    label: qsTr("available"); value: SystemStats.memAvailableMiB + " MiB"
                }
                Line {
                    visible: SystemStats.swapTotalMiB >= 0
                    label: qsTr("swap")
                    value: SystemStats.swapTotalMiB > 0 ? SystemStats.swapUsedMiB + " / " + SystemStats.swapTotalMiB + " MiB" : qsTr("no swap")
                }
            }

            // Battery: the percentage and state from Battery, voltage and current when the supply has them.
            Card {
                width: flow.cardWidth
                title: qsTr("Battery")
                status: Battery.available ? "ok" : "na"
                Line { label: qsTr("level"); value: Battery.available ? Battery.percent + "%" : "-" }
                Bar { fraction: Battery.percent / 100; barColor: Battery.percent < 15 ? Theme.warn : Theme.accent }
                Line {
                    label: qsTr("state")
                    value: !Battery.available ? "-" : (Battery.full ? qsTr("full") : (Battery.charging ? qsTr("charging") : qsTr("discharging")))
                }
                Line {
                    visible: !isNaN(SystemStats.batteryVoltageV)
                    label: qsTr("voltage"); value: SystemStats.batteryVoltageV.toFixed(2) + " V"
                }
                Line {
                    visible: !isNaN(SystemStats.batteryCurrentMA)
                    label: qsTr("current"); value: Math.round(SystemStats.batteryCurrentMA) + " mA"
                }
                Line {
                    visible: !isNaN(Battery.temperatureC)
                    label: qsTr("temperature"); value: root.temp(Battery.temperatureC)
                }
            }

            // Display: brightness, how the screen is turned and how the phone is held.
            Card {
                width: flow.cardWidth
                title: qsTr("Display")
                status: Display.available ? "ok" : "na"
                Line { label: qsTr("brightness"); value: Display.available ? Display.percent + "%" : "-" }
                Line { label: qsTr("rotation"); value: Display.rotation + "°" }
                Line {
                    label: qsTr("orientation")
                    value: !Orientation.available ? "-" : (Orientation.orientation !== "" ? Orientation.orientation : "-")
                }
                Line { label: qsTr("auto-rotate"); value: Orientation.locked ? qsTr("locked") : qsTr("on") }
            }

            // Sensors: a summary, then one card per IIO device with its live values.
            Card {
                width: flow.cardWidth
                title: qsTr("Sensors")
                status: Sensors.count === 0 ? "na" : (Sensors.workingCount > 0 ? "ok" : "nodata")
                Text {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: Sensors.count === 0 ? qsTr("no sensors found")
                                              : qsTr("%1 of %2 sensors give values").arg(Sensors.workingCount).arg(Sensors.count)
                    color: Theme.text
                    font { family: Theme.mono; pixelSize: 11 }
                }
            }
            Repeater {
                model: Sensors
                delegate: Card {
                    id: sensorCard
                    required property string name
                    required property string kind
                    required property string deviceState
                    required property string source
                    required property var channels
                    // accelerometer, gyroscope and magnetometer give x / y / z: one row of three
                    readonly property bool isXyz: channels.length === 3 && (kind === "accel" || kind === "gyro" || kind === "magnetometer")
                                                  && source !== "proxy"
                    width: flow.cardWidth
                    title: name
                    subtitle: root.kindName(kind)
                    status: deviceState

                    Text {
                        visible: sensorCard.channels.length === 0
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: sensorCard.deviceState === "inuse" ? qsTr("held by iio-sensor-proxy")
                              : sensorCard.deviceState === "noperm" ? qsTr("not allowed to read this sensor")
                              : qsTr("nothing read yet")
                        color: Theme.dim
                        font { family: Theme.mono; pixelSize: 11 }
                    }
                    Row {
                        visible: sensorCard.isXyz
                        spacing: 14
                        Repeater {
                            model: sensorCard.isXyz ? sensorCard.channels : []
                            delegate: Text {
                                required property var modelData
                                text: modelData.label + " " + modelData.text
                                color: modelData.valid ? Theme.text : Theme.dim
                                font { family: Theme.mono; pixelSize: 12 }
                            }
                        }
                    }
                    Text {
                        visible: sensorCard.isXyz && sensorCard.channels.length === 3 && sensorCard.channels[0].unit !== ""
                        text: sensorCard.channels.length > 0 ? sensorCard.channels[0].unit : ""
                        color: Theme.dim
                        font { family: Theme.mono; pixelSize: 10 }
                    }
                    Repeater {
                        model: sensorCard.isXyz ? [] : sensorCard.channels
                        delegate: Line {
                            required property var modelData
                            label: modelData.label
                            value: modelData.isBool ? (modelData.value > 0 ? qsTr("yes") : qsTr("no"))
                                                    : (modelData.unit !== "" ? modelData.text + " " + modelData.unit : modelData.text)
                            valueColor: modelData.valid ? Theme.text : Theme.dim
                        }
                    }
                    Text {
                        visible: sensorCard.source === "proxy" && sensorCard.channels.length > 0
                        text: qsTr("via iio-sensor-proxy"); color: Theme.dim
                        font { family: Theme.mono; pixelSize: 10 }
                    }
                }
            }

            // Radios.
            Card {
                width: flow.cardWidth
                title: qsTr("Wi-Fi")
                status: !Wifi.available ? "na" : (Wifi.connected ? "ok" : "nodata")
                Line {
                    label: qsTr("network")
                    value: !Wifi.available ? "-" : (!Wifi.powered ? qsTr("off") : (Wifi.connected ? Wifi.connectedName : qsTr("not connected")))
                }
                Line { visible: Wifi.connected; label: qsTr("signal"); value: Wifi.bars + " / 4" }
            }
            Card {
                width: flow.cardWidth
                title: qsTr("Modem")
                status: !Modem.available ? "na" : (Modem.registered ? "ok" : "nodata")
                Line { label: qsTr("state"); value: Modem.available ? Modem.state : "-" }
                Line { visible: Modem.failedReason !== ""; label: qsTr("reason"); value: Modem.failedReason }
                Line { visible: Modem.operatorName !== ""; label: qsTr("operator"); value: Modem.operatorName + (Modem.accessTechLabel !== "" ? " " + Modem.accessTechLabel : "") }
                Line { visible: Modem.registered && Modem.signalPercent >= 0; label: qsTr("signal"); value: Modem.signalPercent + "%" }
                Line { visible: Modem.available; label: qsTr("SIM"); value: Modem.simPresent ? qsTr("yes") : qsTr("no") }
            }
            Card {
                width: flow.cardWidth
                title: qsTr("Bluetooth")
                status: SystemStats.bluetoothPresent ? "ok" : "na"
                Line { label: qsTr("controller"); value: SystemStats.bluetoothPresent ? qsTr("present") : qsTr("none") }
            }

            // Audio.
            Card {
                width: flow.cardWidth
                title: qsTr("Audio")
                status: "ok"
                Line { label: qsTr("output"); value: qsTr("default") }
                Line { label: qsTr("volume"); value: Audio.volume + "%" }
                Bar { fraction: Audio.volume / 100 }
            }
        }
    }
}
