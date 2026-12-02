import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The people you trust: `revive-market trust list`. Their reviews (and those of the people they follow) make up
// the score of an app; your own key always counts and is not in the list.
Page {
    id: page
    property var backend
    signal back()
    background: Rectangle { color: Colors.background }

    // Set by Add, so that only a finished add (not a remove) empties the field.
    property bool adding: false

    function add() {
        const key = field.text.trim()
        if (key === "") return
        adding = true
        field.focus = false
        page.backend.hideKeyboard()
        page.backend.trustAdd(key)
    }

    Connections {
        target: page.backend
        function onTrustEditFinished(ok) {
            if (ok && page.adding) field.clear()
            page.adding = false
        }
    }

    Component.onCompleted: {
        if (backend) {
            backend.clearError()
            backend.trustList()
            backend.checkKey()
        }
    }

    Flickable {
        id: flick
        anchors.fill: parent
        contentWidth: width
        contentHeight: col.implicitHeight + 24
        clip: true
        ScrollBar.vertical: ScrollBar {}

        ColumnLayout {
            id: col
            x: 12
            y: 12
            width: flick.width - 24
            spacing: 12

            Button {
                text: qsTr("‹ Back")
                Layout.preferredHeight: Colors.touch
                onClicked: page.back()
            }
            Label {
                text: qsTr("People you trust")
                font.pixelSize: 26
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("Reviews by these people, and by the people they follow, make up the trust score of an app. Reviews by anyone else are not counted.")
                color: Colors.muted
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            BusyIndicator {
                running: page.backend.busy
                visible: running
                Layout.alignment: Qt.AlignHCenter
            }
            Label {
                visible: page.backend.error !== ""
                text: page.backend.error
                color: Colors.error
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                Layout.fillWidth: true
            }

            RowLayout {
                spacing: 8
                Layout.fillWidth: true
                TextField {
                    id: field
                    placeholderText: qsTr("npub1… of someone you trust")
                    inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                    Layout.fillWidth: true
                    Layout.preferredHeight: Colors.touch
                    onAccepted: page.add()
                }
                Button {
                    text: qsTr("Add")
                    enabled: field.text.trim() !== "" && !page.backend.busy
                    Layout.preferredHeight: Colors.touch
                    onClicked: page.add()
                }
            }

            // Without a key you cannot review; creating one is offered here as well. Its failure is the key's own
            // error, shown even when no key could be made.
            Card {
                visible: !page.backend.hasKey && (!page.backend.busy || page.backend.keyError !== "")
                Label {
                    text: qsTr("You have no key yet. A key signs your reviews; it is created on this phone and stays here.")
                    color: Colors.muted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Button {
                    text: qsTr("Create a key")
                    enabled: !page.backend.busy
                    Layout.fillWidth: true
                    Layout.preferredHeight: Colors.touch
                    onClicked: page.backend.createKey()
                }
                Label {
                    visible: page.backend.keyError !== ""
                    text: page.backend.keyError
                    color: Colors.error
                    wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                    Layout.fillWidth: true
                }
            }

            Card {
                visible: page.backend.hasKey
                Label {
                    text: qsTr("Your own key always counts")
                    color: Colors.muted
                    Layout.fillWidth: true
                }
                Label {
                    text: page.backend.ownNpub
                    font.pixelSize: 12
                    wrapMode: Text.WrapAnywhere
                    Layout.fillWidth: true
                }
            }

            Repeater {
                model: page.backend.trustKeys
                delegate: Card {
                    id: person
                    required property var modelData
                    RowLayout {
                        spacing: 8
                        Layout.fillWidth: true
                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true
                            Label {
                                text: person.modelData.npub
                                font.pixelSize: 12
                                wrapMode: Text.WrapAnywhere
                                Layout.fillWidth: true
                            }
                            Label {
                                visible: person.modelData.note !== ""
                                text: person.modelData.note
                                color: Colors.muted
                                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                                Layout.fillWidth: true
                            }
                        }
                        Button {
                            text: qsTr("Remove")
                            enabled: !page.backend.busy
                            Layout.preferredHeight: Colors.touch
                            onClicked: page.backend.trustRemove(person.modelData.hex !== "" ? person.modelData.hex : person.modelData.npub)
                        }
                    }
                }
            }
            Label {
                visible: page.backend.trustKeys.length === 0 && !page.backend.busy && page.backend.error === ""
                text: qsTr("You trust nobody yet. Add the npub of someone whose reviews you want to count.")
                color: Colors.muted
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
    }
}
