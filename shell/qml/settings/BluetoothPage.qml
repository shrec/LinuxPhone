import QtQuick
import Revive.Shell
import Revive.System

// Settings > Bluetooth, on the Revive.System Bluetooth service: the adapter switch, a scan, the paired
// devices (connect, disconnect, forget) and the devices found by the scan (pair). The pairing question
// (yes / no) is asked by Settings.qml itself, over every page.
Item {
    id: page

    // The device a request was just sent for and which one it was ("pair", "connect" or "disconnect"):
    // its buttons show "..." until the list shows the result, an error comes back, or 15 s are over.
    property string busyAddress: ""
    property string busyAction: ""

    function request(action, address) {
        busyAddress = address
        busyAction = action
        busyTimer.restart()
        if (action === "pair") {
            Bluetooth.stopDiscovery()  // BlueZ pairs more reliably while no scan runs
            Bluetooth.pair(address)
        } else if (action === "connect") {
            Bluetooth.connectTo(address)
        } else {
            Bluetooth.disconnectFrom(address)
        }
    }

    Timer { id: busyTimer; interval: 15000; onTriggered: page.busyAddress = "" }
    Connections {
        target: Bluetooth
        function onLastErrorChanged() { if (Bluetooth.lastError !== "") page.busyAddress = "" }
    }
    // Leaving the page ends a scan that is still running (it would stop by itself after 30 s).
    Component.onDestruction: Bluetooth.stopDiscovery()

    Item {
        id: controls
        anchors { top: parent.top; left: parent.left; right: parent.right }
        height: 52

        SettingsButton {
            anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
            text: Bluetooth.powered ? qsTr("on") : qsTr("off")
            filled: Bluetooth.powered
            enabled: Bluetooth.available
            onClicked: Bluetooth.setPowered(!Bluetooth.powered)
        }
        SettingsButton {
            anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
            text: Bluetooth.discovering ? qsTr("stop") : qsTr("scan")
            enabled: Bluetooth.available && Bluetooth.powered
            onClicked: Bluetooth.discovering ? Bluetooth.stopDiscovery() : Bluetooth.startDiscovery()
        }
    }

    // Status line and the last error.
    Column {
        id: info
        anchors { top: controls.bottom; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
        spacing: 2
        Text {
            width: parent.width
            elide: Text.ElideRight
            color: Theme.text
            font { family: Theme.mono; pixelSize: 12 }
            text: !Bluetooth.available ? qsTr("bluetooth unavailable")
                : !Bluetooth.powered ? qsTr("bluetooth off")
                : Bluetooth.discovering ? qsTr("scanning...")
                : Bluetooth.connectedName !== "" ? qsTr("connected: %1").arg(Bluetooth.connectedName)
                : qsTr("not connected")
        }
        Text {
            visible: Bluetooth.lastError !== ""
            width: parent.width
            elide: Text.ElideRight
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 12 }
            text: Bluetooth.lastError
        }
        Item { width: 1; height: 6 }
    }

    ListView {
        id: list
        anchors { top: info.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: Bluetooth

        // The model lists the paired devices first: one heading for each group.
        section.property: "paired"
        section.criteria: ViewSection.FullString
        section.delegate: Item {
            required property string section
            width: ListView.view.width
            height: 28
            Text {
                anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
                text: parent.section === "true" ? qsTr("paired devices") : qsTr("found devices")
                color: Theme.accent
                font { family: Theme.mono; pixelSize: 12; bold: true }
            }
        }

        delegate: Item {
            id: row
            required property string address
            required property string name
            required property bool paired
            required property bool connected
            required property int rssi
            readonly property bool busy: page.busyAddress === address
                && (page.busyAction === "pair" ? !paired
                    : page.busyAction === "connect" ? !connected
                    : connected)

            width: ListView.view.width
            height: 56

            Rectangle {
                anchors.fill: parent
                color: row.connected ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.08) : "transparent"
            }

            Column {
                anchors { left: parent.left; leftMargin: 12; right: actions.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                spacing: 2
                Text {
                    width: parent.width
                    elide: Text.ElideRight
                    text: row.name
                    color: row.connected ? Theme.accent : Theme.text
                    font { family: Theme.mono; pixelSize: 14 }
                }
                Text {
                    width: parent.width
                    elide: Text.ElideRight
                    text: row.connected ? qsTr("connected")
                        : row.paired ? qsTr("paired")
                        : row.rssi !== 0 ? row.rssi + " dBm"
                        : row.address
                    color: Theme.dim
                    font { family: Theme.mono; pixelSize: 11 }
                }
            }

            Row {
                id: actions
                anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                spacing: 8
                SettingsButton {
                    visible: !row.paired
                    text: row.busy ? "..." : qsTr("pair")
                    enabled: !row.busy
                    onClicked: page.request("pair", row.address)
                }
                SettingsButton {
                    visible: row.paired
                    text: row.busy ? "..." : (row.connected ? qsTr("disconnect") : qsTr("connect"))
                    enabled: !row.busy
                    onClicked: page.request(row.connected ? "disconnect" : "connect", row.address)
                }
                SettingsButton {
                    visible: row.paired
                    text: qsTr("forget")
                    neutral: true
                    onClicked: Bluetooth.forget(row.address)
                }
            }

            Rectangle {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: 1; color: Theme.dim; opacity: 0.25
            }
        }
    }

    // Empty state: over the (empty) list.
    Text {
        visible: list.count === 0 && text !== ""
        anchors { top: list.top; left: parent.left; leftMargin: 12; topMargin: 8 }
        text: Bluetooth.available && Bluetooth.powered ? qsTr("no devices, try scan") : ""
        color: Theme.dim
        font { family: Theme.mono; pixelSize: 12 }
    }
}
