import QtQuick
import Revive.Shell
import Revive.System

// The Settings window: everything settings-related in one place, Android style. A list of sections (Wi-Fi,
// Bluetooth, Display, Sound, Lock screen, Language, System); a tap opens that section's page (settings/*.qml),
// the back control goes back from a page to the list and, from the list, closes Settings. Full screen like the
// dashboard; Main.qml owns the window, opens it from the quick settings gear (and the Wi-Fi / Bluetooth tile
// labels) and closes it with the home gesture or when the phone locks.
Item {
    id: root

    // Settings is on screen.
    property bool active: false
    // The phone is locked: Settings is closed by Main.qml then; this also keeps the PIN page from loading.
    property bool locked: false
    // The open page: "" (the list), "wifi", "bluetooth", "location", "display", "sound", "apps", "lock", "language"
    // or "system".
    property string page: ""
    // Settings > Apps: the app whose page is open (launcher app id), "" for the list of apps. A page change
    // goes back to the list; the back control goes from the app to the list first.
    property string appId: ""
    onPageChanged: appId = ""

    signal closeRequested()
    signal dashboardRequested()  // Settings > System: open the system dashboard

    // The pairing question of the Bluetooth agent (Bluetooth.confirmationRequested). It lives here, not in
    // the Bluetooth page, so it is answered whichever page is open, and a request that comes in is not lost
    // when the page is unloaded. btPasskey -1 means only permission is asked (no code to compare).
    property bool btAsking: false
    property string btAddress: ""
    property string btName: ""
    property int btPasskey: -1

    function btClear() {
        btAsking = false
        btAddress = ""
        btName = ""
        btPasskey = -1
    }

    function btAnswer(accept) {
        if (!btAsking)
            return
        const address = btAddress
        btClear()
        Bluetooth.confirmPairing(address, accept)
    }

    Connections {
        target: Bluetooth
        function onConfirmationRequested(address, name, passkey) {
            // Nobody can answer while Settings is closed or the phone is locked: refuse at once instead of
            // leaving BlueZ waiting. Pairing is done from the open Bluetooth page.
            if (!root.active || root.locked) {
                Bluetooth.confirmPairing(address, false)
                return
            }
            // A second device asking while one is still unanswered: the first one is refused.
            if (root.btAsking && root.btAddress !== address)
                Bluetooth.confirmPairing(root.btAddress, false)
            root.btAddress = address
            root.btName = name
            root.btPasskey = passkey
            root.btAsking = true
        }
        // BlueZ cancelled the request, or the 30 s ran out: the question goes away.
        function onConfirmationCancelled(address) {
            if (address === root.btAddress)
                root.btClear()
        }
    }

    // Closing or locking drops the open page (the list is shown next time) and refuses a pending pairing.
    onActiveChanged: if (!active) { page = ""; btAnswer(false) }
    onLockedChanged: if (locked) { page = ""; btAnswer(false) }

    readonly property var sectionIds: ["wifi", "bluetooth", "location", "display", "sound", "apps", "lock", "language", "system"]

    // Reading Location here creates the singleton when Settings is created (not when its page is first
    // opened), so a switch that was left on is applied to the modem right after the shell starts.
    readonly property bool locationOn: Location.enabled

    function title(section) {
        switch (section) {
        case "wifi": return qsTr("Wi-Fi")
        case "bluetooth": return qsTr("Bluetooth")
        case "location": return qsTr("Location")
        case "display": return qsTr("Display")
        case "sound": return qsTr("Sound")
        case "apps": return qsTr("Apps")
        case "lock": return qsTr("Lock screen")
        case "language": return qsTr("Language")
        case "system": return qsTr("System")
        }
        return qsTr("Settings")
    }

    // The dim second line of a section in the list: its state in a few words.
    function summary(section) {
        switch (section) {
        case "wifi":
            return !Wifi.available ? qsTr("unavailable")
                : !Wifi.powered ? qsTr("off")
                : Wifi.connectedName !== "" ? Wifi.connectedName
                : qsTr("not connected")
        case "bluetooth":
            return !Bluetooth.available ? qsTr("unavailable")
                : !Bluetooth.powered ? qsTr("off")
                : Bluetooth.connectedName !== "" ? Bluetooth.connectedName
                : qsTr("not connected")
        case "location":
            return !Location.available ? qsTr("unavailable")
                : !Location.enabled ? qsTr("off")
                : Location.hasFix ? qsTr("position found")
                : qsTr("searching...")
        case "display":
            return Display.available ? Display.percent + "%" : qsTr("unavailable")
        case "sound":
            return Math.max(0, Math.min(100, Audio.volume)) + "%"
        case "apps":
            return qsTr("%1 apps").arg(AppModel.count)
        case "lock":
            return LockPin.hasPin ? qsTr("PIN is set") : qsTr("no PIN set")
        case "language":
            return LanguageModel.current === "ka" ? "ქართული" : (LanguageModel.current === "en" ? "English" : LanguageModel.current)
        }
        return ""
    }

    function back() {
        if (page === "apps" && appId !== "")
            appId = ""  // from an app back to the list of apps
        else if (page !== "")
            page = ""
        else
            closeRequested()
    }

    Item {
        id: header
        anchors { top: parent.top; left: parent.left; right: parent.right }
        height: 44

        Item {
            id: backButton
            anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
            width: backRow.implicitWidth + 24
            Row {
                id: backRow
                anchors.centerIn: parent
                spacing: 6
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "‹"; color: Theme.accent
                    font { family: Theme.mono; pixelSize: 26 }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("back"); color: Theme.accent
                    font { family: Theme.mono; pixelSize: 13 }
                }
            }
            TapHandler { onTapped: root.back() }
        }
        Text {
            anchors.centerIn: parent
            text: root.page === "" ? qsTr("Settings")
                : root.page === "apps" && root.appId !== "" ? (AppModel.entryFor(root.appId).name || root.appId)
                : root.title(root.page)
            color: Theme.text
            font { family: Theme.mono; pixelSize: 16; bold: true }
        }
    }

    // The list of sections.
    ListView {
        id: sections
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        visible: root.page === ""
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: root.sectionIds

        delegate: Item {
            id: entry
            required property string modelData

            width: ListView.view.width
            height: 60

            Column {
                anchors { left: parent.left; leftMargin: 16; right: chevron.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                spacing: 2
                Text {
                    width: parent.width
                    elide: Text.ElideRight
                    text: root.title(entry.modelData)
                    color: Theme.text
                    font { family: Theme.mono; pixelSize: 15 }
                }
                Text {
                    width: parent.width
                    elide: Text.ElideRight
                    text: root.summary(entry.modelData)
                    color: Theme.dim
                    font { family: Theme.mono; pixelSize: 11 }
                }
            }
            Text {
                id: chevron
                anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                text: "›"; color: Theme.accent
                font { family: Theme.mono; pixelSize: 24 }
            }
            Rectangle {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: 1; color: Theme.dim; opacity: 0.25
            }
            TapHandler { onTapped: root.page = entry.modelData }
        }
    }

    // The open page. Loaded only while open, so a page starts fresh each time and stops what it started
    // (a Bluetooth scan, a half-typed PIN or passphrase) when it is left.
    Loader {
        id: pageLoader
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        active: root.page !== "" && !(root.page === "lock" && root.locked)
        sourceComponent: root.page === "wifi" ? wifiPage
            : root.page === "bluetooth" ? bluetoothPage
            : root.page === "location" ? locationPage
            : root.page === "display" ? displayPage
            : root.page === "sound" ? soundPage
            : root.page === "apps" ? appsPage
            : root.page === "lock" ? lockPage
            : root.page === "language" ? languagePage
            : root.page === "system" ? systemPage
            : null
    }

    Component { id: wifiPage; WifiPage {} }
    Component { id: bluetoothPage; BluetoothPage {} }
    Component { id: locationPage; LocationPage {} }
    Component { id: displayPage; DisplayPage {} }
    Component { id: soundPage; SoundPage {} }
    Component { id: appsPage; AppsPage { appId: root.appId; onAppRequested: (selected) => root.appId = selected } }
    Component { id: lockPage; LockPage { locked: root.locked } }
    Component { id: languagePage; LanguagePage {} }
    Component { id: systemPage; SystemPage { onDashboardRequested: root.dashboardRequested() } }

    // The pairing question: over every page, takes every touch while it is up. The code is shown with
    // six digits, as BlueZ means it; both screens must show the same one.
    Rectangle {
        id: pairDialog
        anchors.fill: parent
        z: 100
        visible: root.btAsking
        color: Qt.rgba(0, 0, 0, 0.6)

        MouseArea { anchors.fill: parent }  // swallows touches outside the card

        Rectangle {
            anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: 20; rightMargin: 20 }
            height: pairColumn.height + 32
            radius: 10
            color: Theme.panel
            border { width: 1; color: Theme.accent }

            Column {
                id: pairColumn
                anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 16; rightMargin: 16; topMargin: 16 }
                spacing: 10

                Text {
                    width: parent.width
                    text: qsTr("Pairing request"); color: Theme.accent
                    font { family: Theme.mono; pixelSize: 14; bold: true }
                }
                Text {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: root.btPasskey >= 0 ? qsTr("Pair with %1? Check that both screens show this code:").arg(root.btName)
                        : qsTr("Pair with %1?").arg(root.btName)
                    color: Theme.text
                    font { family: Theme.mono; pixelSize: 13 }
                }
                Text {
                    visible: root.btPasskey >= 0
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: ("000000" + root.btPasskey).slice(-6)
                    color: Theme.accent
                    font { family: Theme.mono; pixelSize: 30; bold: true }
                }
                Row {
                    spacing: 10
                    SettingsButton {
                        width: 96
                        text: qsTr("Yes")
                        filled: true
                        onClicked: root.btAnswer(true)
                    }
                    SettingsButton {
                        width: 96
                        text: qsTr("No")
                        neutral: true
                        onClicked: root.btAnswer(false)
                    }
                }
            }
        }
    }
}
