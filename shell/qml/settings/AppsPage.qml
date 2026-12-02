import QtQuick
import Revive.Shell

// Settings > Apps: the apps of the launcher, each with its icon. Android apps (installed by revive-android) are
// marked as such. A tap opens the app's page (AppDetailPage): permissions and Remove for an Android app, a
// note for an app installed with Debian. The open app is owned by Settings.qml (appId), so its back control
// goes from the app to this list first.
Item {
    id: page

    // The open app (launcher app id), or "" for the list.
    property string appId: ""

    signal appRequested(string appId)

    ListView {
        id: list
        anchors.fill: parent
        visible: page.appId === ""
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: AppModel

        delegate: Item {
            id: row
            required property string name
            required property string icon
            required property string appId
            readonly property bool android: AndroidApps.isAndroid(appId)

            width: ListView.view.width
            height: 56

            Image {
                id: appIcon
                anchors { left: parent.left; leftMargin: 16; verticalCenter: parent.verticalCenter }
                width: 36; height: 36
                sourceSize { width: 72; height: 72 }
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                source: row.icon !== "" ? "image://icon/" + row.icon : ""
            }
            Text {
                anchors { left: appIcon.right; leftMargin: 12; right: tag.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                text: row.name
                elide: Text.ElideRight
                color: Theme.text
                font { family: Theme.mono; pixelSize: 15 }
            }
            Text {
                id: tag
                anchors { right: chevron.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                visible: row.android
                text: qsTr("Android")
                color: Theme.accent
                font { family: Theme.mono; pixelSize: 11 }
            }
            Text {
                id: chevron
                anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                text: "›"; color: Theme.accent
                font { family: Theme.mono; pixelSize: 24 }
            }
            Rectangle {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: 1; color: Theme.dim; opacity: 0.25
            }
            TapHandler { onTapped: page.appRequested(row.appId) }
        }
    }

    Text {
        visible: page.appId === "" && list.count === 0
        anchors { top: parent.top; left: parent.left; leftMargin: 16; topMargin: 8 }
        text: qsTr("no apps installed")
        color: Theme.dim
        font { family: Theme.mono; pixelSize: 12 }
    }

    // The open app. Loaded only while open, so its permissions are read afresh each time.
    Loader {
        anchors.fill: parent
        active: page.appId !== ""
        sourceComponent: AppDetailPage {
            appId: page.appId
            onDone: page.appRequested("")
        }
    }
}
