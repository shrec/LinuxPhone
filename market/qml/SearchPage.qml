import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Page {
    id: page
    property var backend
    signal openApp(string appId, string pubkey)
    signal openTrust()
    background: Rectangle { color: Colors.background }

    function shortNpub(npub) { return npub.length > 16 ? npub.substring(0, 16) + "…" : npub }

    // Drop the search field's focus and close the on-screen keyboard; tapping the field opens it again.
    function dismissKeyboard() {
        field.focus = false
        page.forceActiveFocus()
        Qt.inputMethod.hide()
        // phosh-osk-stevia ignores Qt's request: ask it directly over D-Bus
        if (page.backend) page.backend.hideKeyboard()
    }
    function submitSearch(query) {
        page.backend.search(query)
        dismissKeyboard()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 10

        RowLayout {
            spacing: 8
            Layout.fillWidth: true
            Label {
                text: qsTr("Market")
                font.pixelSize: 26
                Layout.fillWidth: true
            }
            Button {
                text: qsTr("People you trust")
                Layout.preferredHeight: Colors.touch
                onClicked: {
                    page.dismissKeyboard()
                    page.openTrust()
                }
            }
        }
        Label {
            text: qsTr("Installing an app runs it in a sandbox: it only gets what you allow.")
            color: Colors.muted
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        RowLayout {
            spacing: 8
            Layout.fillWidth: true
            TextField {
                id: field
                placeholderText: qsTr("Search apps")
                inputMethodHints: Qt.ImhNoPredictiveText
                Layout.fillWidth: true
                Layout.preferredHeight: Colors.touch
                onAccepted: page.submitSearch(text)
            }
            Button {
                text: qsTr("Search")
                Layout.preferredHeight: Colors.touch
                onClicked: page.submitSearch(field.text)
            }
        }
        Label {
            visible: page.backend.error !== ""
            text: page.backend.error
            color: Colors.error
            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            Layout.fillWidth: true
        }
        BusyIndicator {
            running: page.backend.busy
            visible: running
            Layout.alignment: Qt.AlignHCenter
        }
        ListView {
            id: list
            model: page.backend.apps
            clip: true
            spacing: 8
            Layout.fillWidth: true
            Layout.fillHeight: true
            ScrollBar.vertical: ScrollBar {}
            delegate: ItemDelegate {
                id: row
                required property string appId
                required property string name
                required property string summary
                required property string npub
                required property string pubkey
                required property bool trusted
                width: ListView.view.width
                implicitHeight: Math.max(Colors.touch, rowCol.implicitHeight + 20)
                background: Rectangle {
                    color: row.down ? Colors.accent : Colors.card
                    radius: 8
                }
                contentItem: ColumnLayout {
                    id: rowCol
                    spacing: 2
                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            text: row.name
                            font.pixelSize: 17
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        Label {
                            visible: row.trusted
                            text: qsTr("trusted author")
                            color: Colors.good
                            font.pixelSize: 12
                        }
                    }
                    Label {
                        visible: row.summary !== ""
                        text: row.summary
                        color: Colors.muted
                        elide: Text.ElideRight
                        maximumLineCount: 2
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Label {
                        text: qsTr("by %1").arg(page.shortNpub(row.npub))
                        color: Colors.muted
                        font.pixelSize: 12
                        Layout.fillWidth: true
                    }
                }
                onClicked: {
                    page.dismissKeyboard()
                    page.openApp(row.appId, row.pubkey)
                }
            }
            Label {
                anchors.centerIn: parent
                width: parent.width - 24
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                visible: list.count === 0 && !page.backend.busy && page.backend.error === ""
                color: Colors.muted
                text: qsTr("No apps found.")
            }
        }
    }

    Component.onCompleted: page.backend.search("")
}
