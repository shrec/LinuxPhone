import QtQuick
import QtQuick.Layouts

// A rounded panel; children go into a column inside it.
Rectangle {
    default property alias content: inner.data
    Layout.fillWidth: true
    implicitHeight: inner.implicitHeight + 24
    color: Colors.card
    radius: 8

    ColumnLayout {
        id: inner
        x: 12
        y: 12
        width: parent.width - 24
        spacing: 6
    }
}
