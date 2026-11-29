import QtQuick
import Revive.Shell

// Cellular signal: four rising bars. `bars` (0-4) lights that many from the left in the accent colour;
// unlit bars are the dim colour at 0.3 opacity. `active: false` (not registered on a network) leaves
// everything unlit, and `slashed: true` (no SIM, modem failed) adds a thin diagonal stroke over it.
Item {
    id: icon

    property int bars: 0
    property bool active: true
    property bool slashed: false
    readonly property int litBars: active ? bars : 0

    implicitWidth: 15
    implicitHeight: 12

    Repeater {
        model: 4
        Rectangle {
            required property int index
            x: index * 4
            width: 3
            height: 3 + index * 3
            y: icon.height - height
            radius: 0.5
            color: index < icon.litBars ? Theme.accent : Theme.dim
            opacity: index < icon.litBars ? 1.0 : 0.3
        }
    }

    Rectangle {
        visible: icon.slashed
        anchors.centerIn: parent
        width: 1.5
        height: Math.sqrt(icon.width * icon.width + icon.height * icon.height)
        rotation: 55
        color: Theme.dim
    }
}
