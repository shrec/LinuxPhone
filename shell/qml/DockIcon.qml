import QtQuick
import QtQuick.Shapes
import Revive.Shell

// A dock line icon drawn as QtQuick.Shapes in the theme's accent colour, so it follows the theme
// (readable in revive-dark and revive-light). The path data is a 24x24 design (stroke 1.75, round caps
// and joins) scaled to the item size. `name` is one of phone, messages, contacts, camera.
Item {
    id: icon
    property string name: ""
    readonly property var pathData: ({
        "phone": ["M6 3h3l1.5 4.5-2 1.5a11 11 0 0 0 5.5 5.5l1.5-2L20 14v3a2 2 0 0 1-2 2A15 15 0 0 1 4 5a2 2 0 0 1 2-2z"],
        "messages": ["M4 5h16a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1h-9l-5 4v-4H4a1 1 0 0 1-1-1V6a1 1 0 0 1 1-1z",
                     "M7.5 9.5h9M7.5 13h6"],
        "contacts": ["M8.5 8a3.5 3.5 0 1 0 7 0a3.5 3.5 0 1 0-7 0z",
                     "M5 20a7 7 0 0 1 14 0"],
        "camera": ["M4 8h3l1.5-2.5h7L17 8h3a1 1 0 0 1 1 1v9a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V9a1 1 0 0 1 1-1z",
                   "M8.5 13a3.5 3.5 0 1 0 7 0a3.5 3.5 0 1 0-7 0z"]
    })
    readonly property var paths: pathData[name] !== undefined ? pathData[name] : []

    implicitWidth: 32
    implicitHeight: 32
    // Rendered at the item's size (multisampled), then the 24x24 design is scaled inside it.
    layer.enabled: true
    layer.samples: 4

    Shape {
        width: 24; height: 24
        scale: icon.width / 24
        transformOrigin: Item.TopLeft

        ShapePath {
            strokeColor: Theme.accent
            strokeWidth: 1.75
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: icon.paths.length > 0 ? icon.paths[0] : "" }
        }
        ShapePath {
            strokeColor: icon.paths.length > 1 ? Theme.accent : "transparent"
            strokeWidth: 1.75
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: icon.paths.length > 1 ? icon.paths[1] : "" }
        }
    }
}
