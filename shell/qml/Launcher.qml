import QtQuick
import Revive.Shell

Item {
    id: root
    signal launch(string appId)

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

    GridView {
        id: grid
        anchors { top: clock.bottom; bottom: dock.top; left: parent.left; right: parent.right
                  leftMargin: 12; rightMargin: 12; bottomMargin: 8 }
        clip: true
        // Four columns in portrait, eight in landscape (twice the width). The landscape tiles are capped
        // so that two rows fit between the compact clock and the dock on a 360 px high screen.
        readonly property bool landscape: root.width > root.height
        readonly property int columns: landscape ? 8 : 4
        readonly property real tileSize: landscape ? Math.min(cellWidth - 16, 52) : cellWidth - 16
        cellWidth: width / columns
        cellHeight: tileSize + 16 + 22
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
