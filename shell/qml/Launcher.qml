import QtQuick
import Revive.Shell

Item {
    id: root
    signal launch(string appId)
    signal systemRequested()  // the "System" tile: open the system dashboard
    signal activateWindow(int row)  // an "Open apps" entry: bring that window up

    // App names come from the .desktop files in the UI language: rescan when it changes.
    Connections {
        target: LanguageModel
        function onCurrentChanged() { AppModel.reload() }
    }

    HomeClock {
        id: clock
        compact: root.width > root.height  // landscape: one slim line, so the grid gets the height
        anchors { top: parent.top; left: parent.left; right: parent.right }
    }

    // Dock taps reuse the grid's launch signal, so Main's activate-or-launch path serves both.
    // Centred and at most 480 px wide: in landscape it must not stretch over the whole screen.
    Dock {
        id: dock
        z: 1  // its toast rises over the grid's bottom rows
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 8 }  // the home strip's exclusion zone already keeps the launcher above it
        width: Math.min(parent.width - 24, 480)
        onLaunch: (appId) => root.launch(appId)
    }

    // Open apps: one entry per window in ToplevelModel (rows are windows, so two windows of one app stay
    // distinct). Only shown while a window exists; collapses to no height otherwise.
    Item {
        id: openApps
        readonly property bool shown: openList.count > 0
        anchors { top: clock.bottom; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
        height: shown ? 20 + 52 + 8 : 0
        visible: shown

        // Desktop icon name for a window's Wayland app_id: the grid's own cell for the matching desktop
        // entry. Reading appRepeater.count re-resolves it when the app list reloads.
        function iconFor(waylandAppId) {
            for (let i = 0; i < appRepeater.count; ++i) {
                const cell = appRepeater.itemAt(i)
                if (cell && AppModel.matches(cell.appId, waylandAppId))
                    return cell.icon
            }
            return ""
        }

        Text {
            id: openAppsTitle
            anchors { top: parent.top; left: parent.left }
            text: qsTr("Open apps"); color: Theme.dim
            font { family: Theme.mono; pixelSize: 11 }
        }
        ListView {
            id: openList
            anchors { top: openAppsTitle.bottom; topMargin: 4; left: parent.left; right: parent.right }
            height: 52
            orientation: ListView.Horizontal
            spacing: 8
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: ToplevelModel
            delegate: Rectangle {
                id: entry
                required property int index
                required property string appId
                required property string title
                readonly property string iconName: { appRepeater.count; return openApps.iconFor(appId) }
                width: 168; height: 52
                radius: 12; color: Theme.panel
                border { color: bodyTap.pressed ? Theme.accent : Theme.dim; width: 1 }

                Item {  // icon + title: a tap brings this window up
                    id: body
                    anchors { left: parent.left; top: parent.top; bottom: parent.bottom; right: closeButton.left }
                    Image {
                        id: entryImg
                        anchors { left: parent.left; leftMargin: 8; verticalCenter: parent.verticalCenter }
                        width: 28; height: 28
                        source: entry.iconName ? "image://icon/" + entry.iconName : ""
                        sourceSize: Qt.size(64, 64)
                        fillMode: Image.PreserveAspectFit
                        visible: status === Image.Ready
                    }
                    Text {  // no icon: terminal-style letter
                        anchors.centerIn: entryImg
                        visible: entryImg.status !== Image.Ready
                        text: (entry.title || entry.appId).charAt(0).toUpperCase()
                        color: Theme.accent
                        font { family: Theme.mono; pixelSize: 18; bold: true }
                    }
                    Text {
                        anchors { left: entryImg.right; leftMargin: 8; right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter }
                        elide: Text.ElideRight
                        text: entry.title || entry.appId; color: Theme.text
                        font { family: Theme.mono; pixelSize: 11 }
                    }
                    TapHandler { id: bodyTap; onTapped: root.activateWindow(entry.index) }
                }
                Item {
                    id: closeButton
                    anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
                    width: 40
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("close")
                    Text {
                        anchors.centerIn: parent
                        text: "×"; color: closeTap.pressed ? Theme.accent : Theme.text
                        font { family: Theme.mono; pixelSize: 22 }
                    }
                    TapHandler { id: closeTap; onTapped: ToplevelModel.closeAt(entry.index) }
                }
            }
        }
    }

    // The "System" tile comes first, then the apps. A Flow in a Flickable instead of a GridView: the tile is
    // not part of AppModel, and a Flow lays it out as one more cell in front of the Repeater's.
    Flickable {
        id: grid
        anchors { top: openApps.bottom; bottom: dock.top; left: parent.left; right: parent.right
                  leftMargin: 12; rightMargin: 12; bottomMargin: 8 }
        clip: true
        contentWidth: width
        contentHeight: flow.height
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.VerticalFlick
        // Four columns in portrait, eight in landscape (twice the width). The landscape tiles are capped
        // so that two rows fit between the compact clock and the dock on a 360 px high screen.
        readonly property bool landscape: root.width > root.height
        readonly property int columns: landscape ? 8 : 4
        readonly property real cellWidth: width / columns
        readonly property real tileSize: landscape ? Math.min(cellWidth - 16, 52) : cellWidth - 16
        readonly property real cellHeight: tileSize + 16 + 22

        Flow {
            id: flow
            width: grid.width

            // System dashboard: CPU, memory, battery, sensors, radios ... (Dashboard.qml)
            Item {
                width: grid.cellWidth; height: grid.cellHeight
                Rectangle {
                    id: systemTile
                    width: grid.tileSize; height: width
                    anchors.horizontalCenter: parent.horizontalCenter
                    radius: 14; color: Theme.panel
                    border { color: systemTap.pressed ? Theme.accent : Theme.dim; width: 1 }
                    LineIcon {
                        anchors.centerIn: parent
                        width: Math.round(parent.width * 0.55); height: width
                        name: "system"
                    }
                }
                Text {
                    anchors { top: systemTile.bottom; topMargin: 4; horizontalCenter: parent.horizontalCenter }
                    width: parent.width - 4
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    text: qsTr("System"); color: Theme.text
                    font { family: Theme.mono; pixelSize: 11 }
                }
                TapHandler { id: systemTap; onTapped: root.systemRequested() }
            }

            Repeater {
                id: appRepeater
                model: AppModel
                delegate: Item {
                    id: cell
                    required property string name
                    required property string icon
                    required property string appId
                    width: grid.cellWidth; height: grid.cellHeight

                    Rectangle {
                        id: tile
                        width: grid.tileSize; height: width
                        anchors.horizontalCenter: parent.horizontalCenter
                        radius: 14; color: Theme.panel
                        border { color: tap.pressed ? Theme.accent : Theme.dim; width: 1 }
                        Image {
                            id: img
                            anchors { fill: parent; margins: 10 }
                            source: cell.icon ? "image://icon/" + cell.icon : ""
                            sourceSize: Qt.size(64, 64)
                            fillMode: Image.PreserveAspectFit
                            visible: status === Image.Ready
                        }
                        Text {  // no icon: terminal-style letter tile
                            anchors.centerIn: parent
                            visible: img.status !== Image.Ready
                            text: cell.name.charAt(0).toUpperCase()
                            color: Theme.accent
                            font { family: Theme.mono; pixelSize: 26; bold: true }
                        }
                    }
                    Text {
                        anchors { top: tile.bottom; topMargin: 4; horizontalCenter: parent.horizontalCenter }
                        width: parent.width - 4
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        text: cell.name; color: Theme.text
                        font { family: Theme.mono; pixelSize: 11 }
                    }
                    TapHandler { id: tap; onTapped: root.launch(cell.appId) }
                }
            }
        }
    }
}
