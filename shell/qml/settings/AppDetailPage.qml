import QtQuick
import Revive.Shell

// Settings > Apps > one app. A Debian app shows its name and where it came from, nothing to do. An Android app
// (installed by revive-android) shows the permission groups it asks for, each with a switch (granted or not;
// a change takes effect at the app's next start), the groups the sandbox cannot give greyed out, and Remove,
// which asks for a second tap. Everything goes through AndroidApps, which runs revive-android in the
// background: the page never waits, it only disables the switches while a call is running. A failed call
// shows revive-android's own message here.
Item {
    id: page

    // The launcher app id of the app shown.
    required property string appId

    // The app was removed: Settings goes back to the list.
    signal done()

    readonly property string packageName: AndroidApps.packageFor(appId)
    readonly property bool android: packageName !== ""
    readonly property var entry: AppModel.entryFor(appId)
    // Remove was tapped once; the second tap within a few seconds removes.
    property bool confirmRemove: false

    function groupLabel(group) {
        switch (group) {
        case "network": return qsTr("Network")
        case "camera": return qsTr("Camera")
        case "microphone": return qsTr("Microphone")
        case "files": return qsTr("Files")
        case "location": return qsTr("Location")
        case "contacts": return qsTr("Contacts")
        }
        return group
    }

    Component.onCompleted: if (android) AndroidApps.load(packageName)
    // Leaving the page drops what was shown and any error.
    Component.onDestruction: AndroidApps.clear()

    Connections {
        target: AndroidApps
        function onRemoved(removedPackage) {
            if (removedPackage === page.packageName)
                page.done()
        }
    }

    Timer {
        id: confirmTimer
        interval: 4000
        onTriggered: page.confirmRemove = false
    }

    Flickable {
        anchors.fill: parent
        contentHeight: content.height + 24
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: content
            anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 16; rightMargin: 16; topMargin: 8 }
            spacing: 10

            // Icon, name and origin.
            Item {
                width: parent.width
                height: 56
                Item {
                    id: appIcon
                    anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                    width: 48; height: 48
                    Image {
                        id: appImg
                        anchors.fill: parent
                        source: page.entry.icon ? "image://icon/" + page.entry.icon : ""
                        sourceSize: Qt.size(64, 64)
                        fillMode: Image.PreserveAspectFit
                        visible: status === Image.Ready
                    }
                    Text {  // no icon: terminal-style letter
                        anchors.centerIn: parent
                        visible: appImg.status !== Image.Ready
                        text: (page.entry.name ? page.entry.name : page.appId).charAt(0).toUpperCase()
                        color: Theme.accent
                        font { family: Theme.mono; pixelSize: 26; bold: true }
                    }
                }
                Column {
                    anchors { left: appIcon.right; leftMargin: 12; right: parent.right; verticalCenter: parent.verticalCenter }
                    spacing: 2
                    Text {
                        width: parent.width
                        elide: Text.ElideRight
                        text: page.entry.name ? page.entry.name : page.appId
                        color: Theme.text
                        font { family: Theme.mono; pixelSize: 16; bold: true }
                    }
                    Text {
                        width: parent.width
                        elide: Text.ElideRight
                        text: page.android ? page.packageName : qsTr("installed with Debian (apt)")
                        color: Theme.dim
                        font { family: Theme.mono; pixelSize: 11 }
                    }
                }
            }

            // The last error of revive-android.
            Rectangle {
                visible: page.android && AndroidApps.error !== ""
                width: parent.width
                height: errorText.implicitHeight + 16
                color: "transparent"
                border { width: 1; color: Theme.accent }
                Text {
                    id: errorText
                    anchors { fill: parent; margins: 8 }
                    wrapMode: Text.Wrap
                    text: AndroidApps.error
                    color: Theme.text
                    font { family: Theme.mono; pixelSize: 12 }
                }
            }

            Text {
                visible: page.android
                text: qsTr("Permissions")
                color: Theme.accent
                font { family: Theme.mono; pixelSize: 12; bold: true }
            }
            Text {
                visible: page.android && !AndroidApps.loaded && AndroidApps.error === ""
                text: qsTr("loading...")
                color: Theme.dim
                font { family: Theme.mono; pixelSize: 12 }
            }
            Text {
                visible: page.android && AndroidApps.loaded && AndroidApps.requested.length === 0
                         && AndroidApps.unavailable.length === 0
                width: parent.width
                wrapMode: Text.Wrap
                text: qsTr("This app asks for nothing that needs a grant.")
                color: Theme.dim
                font { family: Theme.mono; pixelSize: 12 }
            }

            // One switch per group the app asks for and the sandbox can give.
            Repeater {
                model: page.android ? AndroidApps.requested : []
                delegate: Item {
                    id: perm
                    required property string modelData
                    readonly property bool on: AndroidApps.granted.indexOf(modelData) >= 0
                    width: content.width
                    height: 44
                    Text {
                        anchors { left: parent.left; right: toggle.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                        elide: Text.ElideRight
                        text: page.groupLabel(perm.modelData)
                        color: Theme.text
                        font { family: Theme.mono; pixelSize: 14 }
                    }
                    Rectangle {
                        id: toggle
                        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        width: 48; height: 26; radius: 13
                        opacity: AndroidApps.busy ? 0.5 : 1
                        color: perm.on ? Theme.accent : "transparent"
                        border { width: 1; color: perm.on ? Theme.accent : Theme.dim }
                        Rectangle {
                            width: 18; height: 18; radius: 9
                            anchors.verticalCenter: parent.verticalCenter
                            x: perm.on ? parent.width - width - 4 : 4
                            color: perm.on ? Theme.background : Theme.dim
                        }
                    }
                    // The whole row is the target; no taps while a call runs, so calls never overlap.
                    TapHandler {
                        enabled: !AndroidApps.busy
                        onTapped: {
                            if (perm.on)
                                AndroidApps.revoke(page.packageName, perm.modelData)
                            else
                                AndroidApps.grant(page.packageName, perm.modelData)
                        }
                    }
                    Rectangle {
                        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                        height: 1; color: Theme.dim; opacity: 0.25
                    }
                }
            }

            // Groups the sandbox cannot give: shown, greyed, no switch to turn.
            Repeater {
                model: page.android ? AndroidApps.unavailable : []
                delegate: Item {
                    id: missing
                    required property string modelData
                    width: content.width
                    height: 44
                    opacity: 0.4
                    Text {
                        anchors { left: parent.left; right: note.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                        elide: Text.ElideRight
                        text: page.groupLabel(missing.modelData)
                        color: Theme.dim
                        font { family: Theme.mono; pixelSize: 14 }
                    }
                    Text {
                        id: note
                        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        text: qsTr("not available")
                        color: Theme.dim
                        font { family: Theme.mono; pixelSize: 11 }
                    }
                    Rectangle {
                        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                        height: 1; color: Theme.dim; opacity: 0.25
                    }
                }
            }

            Text {
                visible: page.android && AndroidApps.requested.length > 0
                width: parent.width
                wrapMode: Text.Wrap
                text: qsTr("A change takes effect the next time the app starts.")
                color: Theme.dim
                font { family: Theme.mono; pixelSize: 11 }
            }

            Item { width: 1; height: 6 }

            SettingsButton {
                visible: page.android
                width: Math.max(160, implicitWidth)
                text: page.confirmRemove ? qsTr("Tap again to remove") : qsTr("Remove")
                filled: page.confirmRemove
                enabled: !AndroidApps.busy
                onClicked: {
                    if (!page.confirmRemove) {
                        page.confirmRemove = true
                        confirmTimer.restart()
                    } else {
                        page.confirmRemove = false
                        confirmTimer.stop()
                        AndroidApps.remove(page.packageName)
                    }
                }
            }
        }
    }
}
