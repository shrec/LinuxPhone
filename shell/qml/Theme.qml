pragma Singleton
import QtQuick
import Revive.Shell

// Every QML file reads its colours from here; the values come from ThemeModel (theme JSON files).
QtObject {
    readonly property color background: ThemeModel.background
    readonly property color panel: ThemeModel.panel
    readonly property color accent: ThemeModel.accent
    readonly property color text: ThemeModel.text
    readonly property color dim: ThemeModel.dim
    readonly property color warn: ThemeModel.warn
    readonly property string mono: ThemeModel.mono
}
