pragma Singleton
import QtQuick

// Dark colours and the touch size, the same as the Market app's. (Not called Palette: QtQuick has a Palette type.)
QtObject {
    readonly property color background: "#14161a"
    readonly property color card: "#1f2329"
    readonly property color text: "#e8eaed"
    readonly property color muted: "#9aa0a6"
    readonly property color accent: "#4f8cff"
    readonly property color error: "#ff7b7b"
    readonly property color good: "#5fd38d"
    readonly property color scrim: "#a0000000"  // the translucent bar under the shutter
    readonly property int touch: 48  // minimum height of anything you tap
}
