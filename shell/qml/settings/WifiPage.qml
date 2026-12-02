import QtQuick
import Revive.Shell
import Revive.System

// Settings > Wi-Fi: the radio switch, a scan, the visible networks and the passphrase entry for an unknown
// secured one. Moved here from the quick settings shade. A tap on a network connects (a saved or open one
// at once, an unknown secured one asks for the passphrase first); a saved network has a "forget" button.
Item {
    id: page

    // Network whose passphrase is being asked for (object path), and what was typed so far. They live
    // here, not in the delegate, so a rebuilt list does not lose them.
    property string askPath: ""
    property string passText: ""

    Item {
        id: controls
        anchors { top: parent.top; left: parent.left; right: parent.right }
        height: 52

        SettingsButton {
            anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
            text: Wifi.powered ? qsTr("on") : qsTr("off")
            filled: Wifi.powered
            enabled: Wifi.available
            onClicked: Wifi.setPowered(!Wifi.powered)
        }
        SettingsButton {
            anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
            text: Wifi.scanning ? qsTr("scanning...") : qsTr("scan")
            enabled: Wifi.available && Wifi.powered && !Wifi.scanning
            onClicked: Wifi.scan()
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
        anchors { top: info.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        boundsBehavior: Flickable.StopAtBounds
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
            readonly property bool asking: page.askPath === path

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

                // The tap area stops at the tags, so a tap on "forget" never also connects.
                Item {
                    anchors { left: parent.left; right: tags.left; top: parent.top; bottom: parent.bottom }
                    TapHandler {
                        onTapped: {
                            if (row.connected)
                                return
                            if (!row.secured || row.known) {
                                page.askPath = ""
                                Wifi.connectTo(row.path, "")
                            } else if (row.asking) {
                                page.askPath = ""
                            } else {
                                page.passText = ""
                                page.askPath = row.path
                            }
                        }
                    }
                }

                Row {
                    id: tags
                    anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                    spacing: 8
                    Text {
                        visible: row.connected
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("connected"); color: Theme.accent
                        font { family: Theme.mono; pixelSize: 11 }
                    }
                    Text {
                        visible: row.secured
                        anchors.verticalCenter: parent.verticalCenter
                        text: "[*]"; color: Theme.dim
                        font { family: Theme.mono; pixelSize: 11 }
                    }
                    SettingsButton {
                        visible: row.known
                        anchors.verticalCenter: parent.verticalCenter
                        height: 28
                        text: qsTr("forget")
                        neutral: true
                        onClicked: Wifi.forget(row.path)
                    }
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
                                text = page.passText
                                forceActiveFocus()
                            }
                            onTextChanged: page.passText = text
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
                        SettingsButton {
                            id: go
                            width: 96
                            text: qsTr("Connect")
                            enabled: input.text.length > 0
                            onClicked: {
                                // Read everything first: clearing askPath unloads this form (and this handler).
                                const networkPath = row.path
                                const pass = input.text
                                Wifi.connectTo(networkPath, pass)
                                page.askPath = ""
                                page.passText = ""
                            }
                        }
                        SettingsButton {
                            width: 96
                            text: qsTr("Cancel")
                            neutral: true
                            onClicked: { page.askPath = ""; page.passText = "" }
                        }
                    }
                }
            }
        }
    }

    // Empty state: over the (empty) list.
    Text {
        visible: list.count === 0 && text !== ""
        anchors { top: list.top; left: parent.left; leftMargin: 12; topMargin: 8 }
        text: Wifi.available && Wifi.powered ? qsTr("no networks, try scan") : ""
        color: Theme.dim
        font { family: Theme.mono; pixelSize: 12 }
    }
}
