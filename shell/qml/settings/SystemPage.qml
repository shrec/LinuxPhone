import QtQuick
import Revive.Shell
import Revive.System

// Settings > System: opens the system dashboard (Dashboard.qml: CPU, memory, battery, sensors, radios).
// The device API (Revive.System) has no device name, kernel or revive version yet, so none is shown.
Item {
    id: page

    signal dashboardRequested()

    Text {
        id: blurb
        anchors { top: parent.top; topMargin: 12; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
        wrapMode: Text.WordWrap
        text: qsTr("What works on this phone, and the live values of each part.")
        color: Theme.dim
        font { family: Theme.mono; pixelSize: 12 }
    }

    SettingsButton {
        anchors { top: blurb.bottom; topMargin: 12; left: parent.left; leftMargin: 12 }
        height: 36
        text: qsTr("open system dashboard")
        onClicked: page.dashboardRequested()
    }
}
