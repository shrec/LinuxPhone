import QtQuick
import Revive.Shell
import Revive.System

// Settings > Display: the brightness slider with its "auto" switch, the rotation lock and the theme. Moved
// here from the quick settings shade (the shade keeps its own brightness slider and rotation chip).
Item {
    id: page

    Component.onCompleted: {
        Display.refresh()
        ThemeModel.reload()  // picks up theme files dropped in since the last time
    }

    Flickable {
        id: scroller
        anchors.fill: parent
        clip: true
        contentWidth: width
        contentHeight: column.height + 12
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.VerticalFlick

        Column {
            id: column
            width: scroller.width

            Text {
                x: 12; height: 36
                verticalAlignment: Text.AlignVCenter
                text: qsTr("brightness"); color: Theme.accent
                font { family: Theme.mono; pixelSize: 14; bold: true }
            }

            // Brightness: sun glyph, "auto" (on a device with a light sensor) and the slider. The model
            // throttles the writes; the last value is sent on release. A hand on the slider turns
            // automatic brightness off, like Android.
            Item {
                width: column.width
                height: 48
                opacity: Display.available ? 1.0 : 0.4

                Text {
                    id: sun
                    anchors { left: parent.left; leftMargin: 14; verticalCenter: parent.verticalCenter }
                    text: "*"; color: Theme.accent
                    font { family: Theme.mono; pixelSize: 24; bold: true }
                }
                SettingsButton {
                    id: autoChip
                    visible: AmbientLight.available
                    anchors { left: sun.right; leftMargin: 10; verticalCenter: parent.verticalCenter }
                    text: qsTr("auto")
                    filled: AmbientLight.autoBrightness
                    onClicked: AmbientLight.autoBrightness = !AmbientLight.autoBrightness
                }
                SettingsSlider {
                    anchors { left: autoChip.visible ? autoChip.right : sun.right; leftMargin: 16; right: parent.right; rightMargin: 24; top: parent.top; bottom: parent.bottom }
                    enabled: Display.available
                    fraction: Math.max(0, Math.min(100, Display.percent)) / 100
                    onMoved: (value) => {
                        if (AmbientLight.autoBrightness)
                            AmbientLight.autoBrightness = false
                        Display.setPercent(Math.round(value * 100))
                    }
                    onReleased: Display.commit()
                }
            }

            Text {
                x: 12; height: 36
                verticalAlignment: Text.AlignVCenter
                text: qsTr("rotation"); color: Theme.accent
                font { family: Theme.mono; pixelSize: 14; bold: true }
            }

            // Rotation lock: locked (default) keeps the screen in portrait; auto follows the accelerometer.
            // Dimmed while the device reports no accelerometer.
            Item {
                width: column.width
                height: 44
                Text {
                    anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
                    text: qsTr("rotate"); color: Theme.text
                    font { family: Theme.mono; pixelSize: 13 }
                }
                SettingsButton {
                    anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                    text: Orientation.locked ? qsTr("locked") : qsTr("auto")
                    filled: !Orientation.locked
                    enabled: Orientation.available
                    onClicked: Orientation.locked = !Orientation.locked
                }
            }

            Text {
                x: 12; height: 36
                verticalAlignment: Text.AlignVCenter
                text: qsTr("theme"); color: Theme.accent
                font { family: Theme.mono; pixelSize: 14; bold: true }
            }

            // One button per theme file (its id); the current one is filled.
            Flow {
                x: 12
                width: column.width - 24
                spacing: 8
                bottomPadding: 8
                Repeater {
                    model: ThemeModel.themes
                    delegate: SettingsButton {
                        required property string modelData
                        text: modelData
                        filled: ThemeModel.current === modelData
                        onClicked: ThemeModel.setTheme(modelData)
                    }
                }
            }
        }
    }
}
