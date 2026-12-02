import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Page {
    id: page
    property var backend
    property string appId
    property string pubkey  // the author, hex
    signal back()
    background: Rectangle { color: Colors.background }

    readonly property var app: backend.app
    readonly property bool loaded: app.appId !== undefined
    // The loaded app is the one this page was opened for (not a leftover of another app), so a review that is
    // sent for appId/pubkey is a review of what the page shows.
    readonly property bool appReady: loaded && appId !== "" && pubkey !== ""
                                     && app.appId === appId && app.authorHex === pubkey
    // The install progress (log, error, "installing") is one state of the backend; it is this page's only when
    // it was started for this app. Another app's running install must not show here.
    readonly property bool mine: backend.installAppId === appId && appId !== ""
    readonly property bool otherInstallRunning: backend.installing && !mine
    // Whether the app this page shows is installed does not depend on any install that is running: the backend
    // tracks it for the loaded app alone. The permission lists likewise say which package they were read for.
    readonly property bool installedHere: loaded && app.appId === appId && backend.appInstalled
    readonly property bool permissionsReady: installedHere && backend.permissionsPackage === appId

    // The review being written: 1 to 5 stars, 0 while none is chosen. Like the install state, the state of a
    // review (running, sent, failed) belongs to the app it was started for.
    property int rating: 0
    readonly property bool reviewMine: backend.reviewAppId === appId && appId !== ""
    // The author of the app as an npub when the search listed one, else as hex.
    readonly property string authorKey: app.npub ? app.npub : (app.authorHex ? app.authorHex : pubkey)

    function isTrusted(key) {
        const keys = backend.trustKeys ?? []
        for (let i = 0; i < keys.length; i++)
            if (key !== "" && (keys[i].npub === key || keys[i].hex === key)) return true
        return false
    }
    // Your own key is always trusted and is not in the trust list: there is nothing to add or remove.
    function isOwn(key) { return backend.hasKey && key !== "" && key === backend.ownNpub }
    function toggleTrust(key) {
        if (isTrusted(key)) backend.trustRemove(key)
        else backend.trustAdd(key)
    }
    function shortNpub(npub) { return npub.length > 16 ? npub.substring(0, 16) + "…" : npub }
    function formatSize(n) {
        if (!n) return qsTr("size unknown")
        if (n >= 1048576) return (n / 1048576).toFixed(1) + " MB"
        if (n >= 1024) return Math.round(n / 1024) + " kB"
        return n + " B"
    }
    function groupLabel(g) {
        switch (g) {
        case "network": return qsTr("Network")
        case "camera": return qsTr("Camera")
        case "microphone":
        case "audio": return qsTr("Microphone")  // `audio` is the old name of `microphone`
        case "files": return qsTr("Files")
        }
        return g
    }

    // Permissions are asked for after the install: the app starts with none.
    Connections {
        target: page.backend
        function onInstallFinished(ok) { if (ok && page.mine) page.backend.permissions(page.appId) }
        // A sent review is no longer in the form; a failed one stays, to be sent again.
        function onReviewFinished(ok) {
            if (ok && page.reviewMine) {
                reviewText.clear()
                page.rating = 0
            }
        }
    }

    // Who is trusted and whether there is a key are asked for when the page opens; the buttons follow them.
    Component.onCompleted: {
        if (backend) {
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
            BusyIndicator {
                running: page.backend.busy && !page.backend.installing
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

            ColumnLayout {
                visible: page.loaded
                spacing: 12
                Layout.fillWidth: true

                Label {
                    text: page.app.name ?? ""
                    font.pixelSize: 26
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Label {
                        text: qsTr("by %1").arg(page.shortNpub(page.authorKey))
                        color: Colors.muted
                        Layout.fillWidth: true
                    }
                    Button {
                        visible: page.authorKey !== "" && !page.isOwn(page.authorKey)
                        text: page.isTrusted(page.authorKey) ? qsTr("Untrust") : qsTr("Trust")
                        enabled: !page.backend.busy
                        Layout.preferredHeight: Colors.touch
                        onClicked: page.toggleTrust(page.authorKey)
                    }
                }
                Label {
                    text: qsTr("Version %1 · %2").arg(page.app.version ?? "").arg(page.formatSize(page.app.size))
                    color: Colors.muted
                    Layout.fillWidth: true
                }
                Label {
                    visible: (page.app.summary ?? "") !== ""
                    text: page.app.summary ?? ""
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }

                // The personal trust score: reviews by people you trust. There is no global rating.
                Card {
                    Label {
                        text: qsTr("Your trust score")
                        color: Colors.muted
                        Layout.fillWidth: true
                    }
                    Label {
                        visible: page.app.hasScore === true
                        text: qsTr("%1 / 5").arg(page.app.hasScore ? page.app.score.toFixed(1) : "")
                        color: Colors.good
                        font.pixelSize: 28
                        Layout.fillWidth: true
                    }
                    Label {
                        visible: page.app.hasScore === true
                        text: qsTr("%1 reviews by people you trust, %2 by people they follow. %3 from everyone else are not counted.")
                            .arg(page.app.trusted ? page.app.trusted.count : 0)
                            .arg(page.app.second ? page.app.second.count : 0)
                            .arg(page.app.others ? page.app.others.count : 0)
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Label {
                        visible: page.app.hasScore !== true
                        text: qsTr("no score yet: nobody you trust has reviewed it")
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Repeater {
                        model: page.app.trustedReviews ?? []
                        delegate: ColumnLayout {
                            id: review
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: 0
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Label {
                                    text: qsTr("%1  ·  %2 / 5").arg(page.shortNpub(review.modelData.npub)).arg(review.modelData.rating)
                                    color: Colors.muted
                                    font.pixelSize: 12
                                    Layout.fillWidth: true
                                }
                                Button {
                                    visible: !page.isOwn(review.modelData.npub)
                                    text: page.isTrusted(review.modelData.npub) ? qsTr("Untrust") : qsTr("Trust")
                                    enabled: !page.backend.busy
                                    Layout.preferredHeight: Colors.touch
                                    onClicked: page.toggleTrust(review.modelData.npub)
                                }
                            }
                            Label {
                                visible: review.modelData.text !== ""
                                text: review.modelData.text
                                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                                Layout.fillWidth: true
                            }
                        }
                    }
                }

                // A review is signed by revive-market with your key and published to relays; nothing of that
                // happens in this app.
                Card {
                    Label {
                        text: qsTr("Write a review")
                        font.pixelSize: 18
                        Layout.fillWidth: true
                    }
                    Label {
                        text: qsTr("Your review is signed with your key and published to relays, where anyone can read it.")
                        color: Colors.muted
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    RowLayout {
                        spacing: 6
                        Layout.fillWidth: true
                        Repeater {
                            model: 5
                            delegate: Button {
                                id: star
                                required property int index
                                readonly property int value: index + 1
                                text: qsTr("%1 ★").arg(value)
                                highlighted: page.rating === value
                                enabled: !page.backend.reviewing
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                Layout.preferredHeight: Colors.touch
                                onClicked: page.rating = value
                            }
                        }
                    }
                    TextArea {
                        id: reviewText
                        placeholderText: qsTr("Say why (optional)")
                        wrapMode: TextEdit.Wrap
                        inputMethodHints: Qt.ImhNoPredictiveText
                        enabled: !page.backend.reviewing
                        Layout.fillWidth: true
                        Layout.minimumHeight: 96
                        Layout.preferredHeight: Math.max(96, implicitHeight)
                        background: Rectangle {
                            color: Colors.background
                            radius: 6
                        }
                    }
                    Label {
                        visible: !page.backend.hasKey && !page.backend.busy
                        text: qsTr("You have no key yet. A key signs your reviews; it is created on this phone and stays here.")
                        color: Colors.muted
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Button {
                        visible: !page.backend.hasKey && !page.backend.busy
                        text: qsTr("Create a key")
                        Layout.fillWidth: true
                        Layout.preferredHeight: Colors.touch
                        onClicked: page.backend.createKey()
                    }
                    // Why creating the key failed. It is the key's own error, not a review's.
                    Label {
                        visible: page.backend.keyError !== ""
                        text: page.backend.keyError
                        color: Colors.error
                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                        Layout.fillWidth: true
                    }
                    Button {
                        text: page.reviewMine && page.backend.reviewing ? qsTr("Sending…") : qsTr("Send review")
                        enabled: page.rating >= 1 && page.appReady && page.backend.hasKey && !page.backend.reviewing
                        Layout.fillWidth: true
                        Layout.preferredHeight: Colors.touch
                        onClicked: {
                            reviewText.focus = false
                            page.backend.hideKeyboard()
                            page.backend.review(page.appId, page.pubkey, page.rating, reviewText.text)
                        }
                    }
                    Label {
                        visible: page.reviewMine && page.backend.reviewError !== ""
                        text: page.backend.reviewError
                        color: Colors.error
                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                        Layout.fillWidth: true
                    }
                    Label {
                        visible: page.reviewMine && page.backend.reviewSent
                        text: qsTr("Your review was sent. The reviews above are reloaded.")
                        color: Colors.good
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Label {
                        visible: page.reviewMine && (page.backend.reviewing || page.backend.reviewLog !== "")
                        text: page.backend.reviewLog
                        font.family: "monospace"
                        font.pixelSize: 12
                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                        Layout.fillWidth: true
                    }
                }

                Label {
                    text: qsTr("Installing runs the app in a sandbox. It starts with no permissions; you can allow some after the install.")
                    color: Colors.muted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Label {
                    visible: page.otherInstallRunning
                    text: qsTr("Another app is being installed. Wait for it to finish.")
                    color: Colors.muted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Button {
                    text: page.installedHere ? qsTr("Installed")
                          : page.mine && page.backend.installing ? qsTr("Installing…") : qsTr("Install")
                    enabled: !page.backend.installing && !page.installedHere && !page.backend.busy
                    Layout.fillWidth: true
                    Layout.preferredHeight: Colors.touch
                    onClicked: page.backend.install(page.app.appId, page.app.authorHex)
                }
                Label {
                    visible: page.mine && page.backend.installError !== ""
                    text: page.backend.installError
                    color: Colors.error
                    wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                    Layout.fillWidth: true
                }
                Card {
                    visible: page.mine && (page.backend.installing || page.backend.installLog !== "")
                    Label {
                        text: page.backend.installLog
                        font.family: "monospace"
                        font.pixelSize: 12
                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                        Layout.fillWidth: true
                    }
                }

                Card {
                    visible: page.installedHere
                    Label {
                        text: qsTr("Permissions")
                        font.pixelSize: 18
                        Layout.fillWidth: true
                    }
                    Label {
                        text: qsTr("Apps can always play sound. Only the microphone permission lets an app record.")
                        color: Colors.muted
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Repeater {
                        model: page.permissionsReady ? page.backend.requestedGroups : []
                        delegate: RowLayout {
                            id: perm
                            required property string modelData
                            Layout.fillWidth: true
                            Label {
                                text: page.groupLabel(perm.modelData)
                                Layout.fillWidth: true
                            }
                            Switch {
                                id: sw
                                enabled: !page.backend.busy
                                checked: page.backend.grantedGroups.indexOf(perm.modelData) >= 0
                                Layout.preferredHeight: Colors.touch
                                onToggled: {
                                    if (checked) page.backend.grant(page.appId, perm.modelData)
                                    else page.backend.revoke(page.appId, perm.modelData)
                                    // The switch shows what revive-android says, not what was tapped.
                                    checked = Qt.binding(function () {
                                        return page.backend.grantedGroups.indexOf(perm.modelData) >= 0
                                    })
                                }
                            }
                        }
                    }
                    Label {
                        visible: !page.backend.busy && page.permissionsReady && page.backend.requestedGroups.length === 0
                                 && page.backend.unavailableGroups.length === 0
                        text: qsTr("This app asks for no permissions.")
                        color: Colors.muted
                        Layout.fillWidth: true
                    }
                    Label {
                        visible: page.permissionsReady && page.backend.unavailableGroups.length > 0
                        text: qsTr("Location and contacts are not available")
                        color: Colors.muted
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
            }
        }
    }
}
