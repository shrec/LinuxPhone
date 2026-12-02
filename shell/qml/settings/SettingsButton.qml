import QtQuick
import Revive.Shell

// A bordered text button in the shell's style, used by every Settings page. `filled` is the on state
// (accent fill), `neutral` a dim button such as Cancel, a disabled one is dimmed and takes no taps. The
// text comes from the page, so this file has nothing to translate.
Rectangle {
    id: button

    property string text: ""
    property bool filled: false
    property bool neutral: false
    signal clicked()

    readonly property color tone: !enabled || neutral ? Theme.dim : Theme.accent

    implicitWidth: Math.max(64, label.implicitWidth + 24)
    implicitHeight: 32
    color: filled && enabled ? Theme.accent : "transparent"
    border { width: 1; color: button.tone }

    Text {
        id: label
        anchors.centerIn: parent
        text: button.text
        color: button.filled && button.enabled ? Theme.background : (button.neutral && button.enabled ? Theme.text : button.tone)
        font { family: Theme.mono; pixelSize: 13 }
    }
    TapHandler {
        enabled: button.enabled
        onTapped: button.clicked()
    }
}
