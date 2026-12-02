import QtQuick
import QtQuick.Shapes
import Revive.Shell

// A line icon drawn as QtQuick.Shapes, by default in the theme's accent colour, so it follows the theme
// (readable in revive-dark and revive-light). The path data is a 24x24 design (stroke 1.75, round caps
// and joins) scaled to the item size. `name` is one of phone, messages, contacts, camera, cpu, ram, system,
// speaker, gear.
Item {
    id: icon
    property string name: ""
    property color color: Theme.accent
    // Fill the first path (the outline) with the icon colour instead of leaving it open.
    property bool filled: false
    readonly property var pathData: ({
        // location pin: a teardrop with a hole
        "location": ["M12 21s-6.5-6-6.5-11a6.5 6.5 0 0 1 13 0c0 5-6.5 11-6.5 11z M9.5 10a2.5 2.5 0 1 0 5 0a2.5 2.5 0 1 0-5 0z"],
        "phone": ["M6 3h3l1.5 4.5-2 1.5a11 11 0 0 0 5.5 5.5l1.5-2L20 14v3a2 2 0 0 1-2 2A15 15 0 0 1 4 5a2 2 0 0 1 2-2z"],
        "messages": ["M4 5h16a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1h-9l-5 4v-4H4a1 1 0 0 1-1-1V6a1 1 0 0 1 1-1z",
                     "M7.5 9.5h9M7.5 13h6"],
        "contacts": ["M8.5 8a3.5 3.5 0 1 0 7 0a3.5 3.5 0 1 0-7 0z",
                     "M5 20a7 7 0 0 1 14 0"],
        "camera": ["M4 8h3l1.5-2.5h7L17 8h3a1 1 0 0 1 1 1v9a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V9a1 1 0 0 1 1-1z",
                   "M8.5 13a3.5 3.5 0 1 0 7 0a3.5 3.5 0 1 0-7 0z"],
        // chip: rounded body with a smaller inner square, then three pins on each side
        "cpu": ["M7 5h10a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V7a2 2 0 0 1 2-2z M9.5 9.5h5v5h-5z",
                "M9 2v3M12 2v3M15 2v3M9 19v3M12 19v3M15 19v3M2 9h3M2 12h3M2 15h3M19 9h3M19 12h3M19 15h3"],
        // memory module: wide body with a notch in the bottom edge, four chips, contact lines below
        "ram": ["M4.5 6h15a1 1 0 0 1 1 1v10H14v-1.5h-4V17H3.5V7a1 1 0 0 1 1-1z M5 9h2.5v3H5z M8.5 9H11v3H8.5z M12 9h2.5v3H12z M15.5 9H18v3h-2.5z",
                "M5.5 17.5v2.5M8 17.5v2.5M16 17.5v2.5M18.5 17.5v2.5"],
        // system dashboard: a screen with a pulse line across it
        "system": ["M4 4h16a1 1 0 0 1 1 1v11a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V5a1 1 0 0 1 1-1z",
                   "M6 11h2.5l1.5-3.5 3 7 1.5-3.5H18M9 20.5h6M12 17v3.5"],
        // speaker: a cone with its box, and two sound waves
        "speaker": ["M4 9.5h3.5L12 5.5v13l-4.5-4H4z",
                    "M15.5 9a4 4 0 0 1 0 6M18.5 6.5a8 8 0 0 1 0 11"],
        // gear (Settings): a ring with a small hub, and eight teeth around it
        "gear": ["M6 12a6 6 0 1 0 12 0a6 6 0 1 0-12 0z M9.5 12a2.5 2.5 0 1 0 5 0a2.5 2.5 0 1 0-5 0z",
                 "M12 2.5V6M12 18v3.5M2.5 12H6M18 12h3.5M16.2 7.8l2.5-2.5M7.8 7.8L5.3 5.3M16.2 16.2l2.5 2.5M7.8 16.2l-2.5 2.5"]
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
            strokeColor: icon.color
            strokeWidth: 1.75
            fillColor: icon.filled ? icon.color : "transparent"
            fillRule: ShapePath.OddEvenFill
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: icon.paths.length > 0 ? icon.paths[0] : "" }
        }
        ShapePath {
            strokeColor: icon.paths.length > 1 ? icon.color : "transparent"
            strokeWidth: 1.75
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: icon.paths.length > 1 ? icon.paths[1] : "" }
        }
    }
}
