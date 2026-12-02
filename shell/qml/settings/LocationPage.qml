import QtQuick
import Revive.Shell
import Revive.System

// Settings > Location, on the Revive.System Location service: the switch (off by default, the GNSS receiver
// only runs while it is on), then either "searching for satellites" or the position with its accuracy and the
// time of the last fix, and the satellites in use / in view.
Item {
    id: page

    // The time of the last fix as text, "" until there was one.
    readonly property string fixTimeText: Location.lastFixTime && !isNaN(Location.lastFixTime.getTime())
        ? Qt.formatDateTime(Location.lastFixTime, "yyyy-MM-dd hh:mm:ss") : ""

    function coordinate(value) {
        return isNaN(value) ? "-" : value.toFixed(5) + "°"
    }

    Item {
        id: controls
        anchors { top: parent.top; left: parent.left; right: parent.right }
        height: 52

        SettingsButton {
            anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
            text: Location.enabled ? qsTr("on") : qsTr("off")
            filled: Location.enabled
            enabled: Location.available || Location.enabled  // it can always be switched off
            onClicked: Location.setEnabled(!Location.enabled)
        }
    }

    Column {
        anchors { top: controls.bottom; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
        spacing: 4

        // State: unavailable, off, searching or found.
        Text {
            width: parent.width
            elide: Text.ElideRight
            color: Location.hasFix ? Theme.accent : Theme.text
            font { family: Theme.mono; pixelSize: 12 }
            text: !Location.available ? qsTr("location unavailable")
                : !Location.enabled ? qsTr("location off")
                : !Location.hasFix ? qsTr("searching for satellites...")
                : qsTr("position found")
        }

        // The position, only while it is current.
        Text {
            visible: Location.enabled && Location.hasFix
            width: parent.width
            elide: Text.ElideRight
            color: Theme.text
            font { family: Theme.mono; pixelSize: 14 }
            text: qsTr("latitude: %1").arg(page.coordinate(Location.latitude))
        }
        Text {
            visible: Location.enabled && Location.hasFix
            width: parent.width
            elide: Text.ElideRight
            color: Theme.text
            font { family: Theme.mono; pixelSize: 14 }
            text: qsTr("longitude: %1").arg(page.coordinate(Location.longitude))
        }
        Text {
            visible: Location.enabled && Location.hasFix && !isNaN(Location.altitude)
            width: parent.width
            elide: Text.ElideRight
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 12 }
            text: qsTr("altitude: %1 m").arg(Math.round(Location.altitude))
        }
        Text {
            visible: Location.enabled && Location.hasFix
            width: parent.width
            elide: Text.ElideRight
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 12 }
            text: Location.accuracy >= 0 ? qsTr("accuracy: %1 m").arg(Math.round(Location.accuracy)) : qsTr("accuracy unknown")
        }

        // The time of the last fix stays visible while searching again.
        Text {
            visible: Location.enabled && page.fixTimeText !== ""
            width: parent.width
            elide: Text.ElideRight
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 12 }
            text: qsTr("last fix: %1").arg(page.fixTimeText)
        }

        // Satellites, once the receiver says how many.
        Text {
            visible: Location.enabled && (Location.satellitesInUse >= 0 || Location.satellitesInView >= 0)
            width: parent.width
            elide: Text.ElideRight
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 12 }
            text: qsTr("satellites: %1 in use, %2 in view")
                .arg(Location.satellitesInUse >= 0 ? Location.satellitesInUse : "?")
                .arg(Location.satellitesInView >= 0 ? Location.satellitesInView : "?")
        }

        // The last error (e.g. ModemManager refusing the request).
        Text {
            visible: Location.lastError !== ""
            width: parent.width
            wrapMode: Text.WordWrap
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 12 }
            text: Location.lastError
        }
    }
}
