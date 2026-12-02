import QtQuick
import Revive.Shell

Item {
    id: root
    signal launch(string appId)
    signal systemRequested()  // the "System" tile: open the system dashboard
    signal activateWindow(int row)  // an "Open apps" entry: bring that window up

    // Bumped on every AppModel reload so entries read through it (names in a new language, icons) refresh.
    property int revision: 0
    property string failedText: ""  // "%1 did not open", shown briefly after a launch timed out

    // App names come from the .desktop files in the UI language: rescan when it changes.
    Connections {
        target: LanguageModel
        function onCurrentChanged() { AppModel.reload() }
    }
    Connections {
        target: AppModel
        function onModelReset() { root.revision++; root.fingersDown = 0; root.multiTouch = false }
    }

    // Touch policy for the tiles. fingersDown counts the fingers pressed on tiles; once a second one is
    // down the gesture is multi-touch (pinch, palm, two taps) and none of its taps launches anything,
    // until every finger is up again. The flag clears one event later (callLater) because a tile's
    // pressed handler may run before its own tapped handler on the final release.
    property int fingersDown: 0
    property bool multiTouch: false
    function fingerChanged(down) {
        fingersDown = Math.max(0, fingersDown + (down ? 1 : -1))
        if (fingersDown >= 2)
            multiTouch = true
        else if (fingersDown === 0)
            Qt.callLater(function() { if (root.fingersDown === 0) root.multiTouch = false })
    }
    // The one path every launch takes, grid tiles and dock alike. The splash covers the launcher while a
    // launch is pending, so this is a second line of defence; AppModel.launch() is the third.
    function requestLaunch(appId) {
        if (appId === "" || multiTouch || AppModel.launchingAppId !== "") return
        root.launch(appId)
    }
    function systemTapped() {
        if (multiTouch || AppModel.launchingAppId !== "") return
        root.systemRequested()
    }

    HomeClock {
        id: clock
        compact: root.width > root.height  // landscape: one slim line, so the grid gets the height
        anchors { top: parent.top; left: parent.left; right: parent.right }
    }

    // Dock taps go through requestLaunch() like the grid's, so Main's guarded activate-or-launch path serves
    // both (Dock.qml itself is unchanged). The dock sits below the starting splash (z 10), which blocks it too.
    // Centred and at most 480 px wide: in landscape it must not stretch over the whole screen.
    Dock {
        id: dock
        z: 1  // its toast rises over the grid's bottom rows
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 8 }  // the home strip's exclusion zone already keeps the launcher above it
        width: Math.min(parent.width - 24, 480)
        onLaunch: (appId) => root.requestLaunch(appId)
    }

    // Open apps: one entry per window in ToplevelModel (rows are windows, so two windows of one app stay
    // distinct). Only shown while a window exists; collapses to no height otherwise.
    Item {
        id: openApps
        readonly property bool shown: openList.count > 0
        anchors { top: clock.bottom; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 }
        height: shown ? 20 + 52 + 8 : 0
        visible: shown

        // Windows show the icon of the desktop entry their Wayland app_id belongs to (AppModel.iconFor);
        // each entry re-reads it through root.revision when the app list reloads.

        Text {
            id: openAppsTitle
            anchors { top: parent.top; left: parent.left }
            text: qsTr("Open apps"); color: Theme.dim
            font { family: Theme.mono; pixelSize: 11 }
        }
        ListView {
            id: openList
            anchors { top: openAppsTitle.bottom; topMargin: 4; left: parent.left; right: parent.right }
            height: 52
            orientation: ListView.Horizontal
            spacing: 8
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: ToplevelModel
            delegate: Rectangle {
                id: entry
                required property int index
                required property string appId
                required property string title
                readonly property string iconName: { root.revision; return AppModel.iconFor(appId) }
                width: 168; height: 52
                radius: 12; color: Theme.panel
                border { color: bodyTap.pressed ? Theme.accent : Theme.dim; width: 1 }

                Item {  // icon + title: a tap brings this window up
                    id: body
                    anchors { left: parent.left; top: parent.top; bottom: parent.bottom; right: closeButton.left }
                    Image {
                        id: entryImg
                        anchors { left: parent.left; leftMargin: 8; verticalCenter: parent.verticalCenter }
                        width: 28; height: 28
                        source: entry.iconName ? "image://icon/" + entry.iconName : ""
                        sourceSize: Qt.size(64, 64)
                        fillMode: Image.PreserveAspectFit
                        visible: status === Image.Ready
                    }
                    Text {  // no icon: terminal-style letter
                        anchors.centerIn: entryImg
                        visible: entryImg.status !== Image.Ready
                        text: (entry.title || entry.appId).charAt(0).toUpperCase()
                        color: Theme.accent
                        font { family: Theme.mono; pixelSize: 18; bold: true }
                    }
                    Text {
                        anchors { left: entryImg.right; leftMargin: 8; right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter }
                        elide: Text.ElideRight
                        text: entry.title || entry.appId; color: Theme.text
                        font { family: Theme.mono; pixelSize: 11 }
                    }
                    TapHandler { id: bodyTap; onTapped: root.activateWindow(entry.index) }
                }
                Item {
                    id: closeButton
                    anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
                    width: 40
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("close")
                    Text {
                        anchors.centerIn: parent
                        text: "×"; color: closeTap.pressed ? Theme.accent : Theme.text
                        font { family: Theme.mono; pixelSize: 22 }
                    }
                    TapHandler { id: closeTap; onTapped: ToplevelModel.closeAt(entry.index) }
                }
            }
        }
    }

    // Home pages: one horizontal page per swipe, cells in row-major order (A B C D on the first row). The
    // "System" tile is cell 0, then the apps in AppModel order; it is not part of AppModel, so the cell
    // index is shifted by one. As many rows as fit between the open-apps strip and the page dots, so no row
    // is ever clipped; the page size follows the orientation and the open-apps strip.
    ListView {
        id: pages
        anchors { top: openApps.bottom; bottom: dots.top; left: parent.left; right: parent.right
                  leftMargin: 12; rightMargin: 12 }
        clip: true
        orientation: ListView.Horizontal
        snapMode: ListView.SnapOneItem
        highlightRangeMode: ListView.StrictlyEnforceRange  // currentIndex follows the swipe; setting it animates
        highlightMoveDuration: 200
        boundsBehavior: Flickable.StopAtBounds
        interactive: pageCount > 1
        cacheBuffer: width  // keep the neighbouring page built so a swipe never shows an empty page

        // Four columns in portrait, eight in landscape (twice the width). The landscape tiles are capped
        // so that two rows fit between the compact clock and the dock on a 360 px high screen.
        readonly property bool landscape: root.width > root.height
        readonly property int columns: landscape ? 8 : 4
        readonly property real cellWidth: width / columns
        readonly property real tileSize: landscape ? Math.min(cellWidth - 16, 52) : cellWidth - 16
        readonly property real cellHeight: tileSize + 16 + 22
        readonly property int rows: Math.max(1, Math.floor(height / cellHeight))
        readonly property int perPage: columns * rows
        readonly property int total: AppModel.count + 1  // the System tile + the apps
        readonly property int pageCount: Math.max(1, Math.ceil(total / perPage))
        onPageCountChanged: if (currentIndex >= pageCount) currentIndex = pageCount - 1

        model: pageCount
        delegate: Item {
            id: page
            required property int index
            width: pages.width; height: pages.height

            Repeater {
                model: Math.max(0, Math.min(pages.perPage, pages.total - page.index * pages.perPage))
                delegate: Item {
                    id: cell
                    required property int index
                    readonly property int cellIndex: page.index * pages.perPage + index
                    readonly property bool isSystem: cellIndex === 0
                    // Reading root.revision re-reads the entry when the app list reloads (new language, new app).
                    readonly property var info: { root.revision; return isSystem ? ({}) : AppModel.get(cellIndex - 1) }
                    readonly property string appId: info.appId ?? ""
                    readonly property string icon: info.icon ?? ""
                    readonly property string label: isSystem ? qsTr("System") : (info.name ?? "")
                    x: (index % pages.columns) * pages.cellWidth
                    y: Math.floor(index / pages.columns) * pages.cellHeight
                    width: pages.cellWidth; height: pages.cellHeight

                    Rectangle {
                        id: tile
                        width: pages.tileSize; height: width
                        anchors.horizontalCenter: parent.horizontalCenter
                        radius: 14; color: Theme.panel
                        border { color: tap.pressed ? Theme.accent : Theme.dim; width: 1 }
                        LineIcon {  // System dashboard: CPU, memory, battery, sensors, radios ... (Dashboard.qml)
                            visible: cell.isSystem
                            anchors.centerIn: parent
                            width: Math.round(parent.width * 0.55); height: width
                            name: "system"
                        }
                        Image {
                            id: img
                            anchors { fill: parent; margins: 10 }
                            source: !cell.isSystem && cell.icon ? "image://icon/" + cell.icon : ""
                            sourceSize: Qt.size(64, 64)
                            fillMode: Image.PreserveAspectFit
                            visible: status === Image.Ready
                        }
                        Text {  // no icon: terminal-style letter tile
                            anchors.centerIn: parent
                            visible: !cell.isSystem && img.status !== Image.Ready
                            text: cell.label.charAt(0).toUpperCase()
                            color: Theme.accent
                            font { family: Theme.mono; pixelSize: 26; bold: true }
                        }
                    }
                    Text {
                        anchors { top: tile.bottom; topMargin: 4; horizontalCenter: parent.horizontalCenter }
                        width: parent.width - 4
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        text: cell.label; color: Theme.text
                        font { family: Theme.mono; pixelSize: 11 }
                    }
                    // Launches only on a release inside the tile: a finger that slid off, or turned into a
                    // swipe, does nothing (a swipe takes the grab from this passive handler).
                    TapHandler {
                        id: tap
                        gesturePolicy: TapHandler.ReleaseWithinBounds
                        onPressedChanged: root.fingerChanged(pressed)
                        onTapped: cell.isSystem ? root.systemTapped() : root.requestLaunch(cell.appId)
                    }
                }
            }
        }
    }

    // Page indicator dots above the dock; a tap goes to that page.
    Row {
        id: dots
        anchors { horizontalCenter: parent.horizontalCenter; bottom: dock.top; bottomMargin: 8 }
        height: 20
        spacing: 0
        Repeater {
            model: pages.pageCount
            delegate: Item {
                id: dot
                required property int index
                width: 28; height: dots.height
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Page %1").arg(index + 1)
                Rectangle {
                    anchors.centerIn: parent
                    width: 8; height: 8; radius: 4
                    color: dot.index === pages.currentIndex ? Theme.accent : Theme.dim
                }
                TapHandler { onTapped: pages.currentIndex = dot.index }
            }
        }
    }

    // A launch that did not end in a window: shown for a few seconds above the dots.
    Rectangle {
        visible: root.failedText !== ""
        z: 5
        anchors { horizontalCenter: parent.horizontalCenter; bottom: dots.top; bottomMargin: 8 }
        width: failedLabel.implicitWidth + 24; height: failedLabel.implicitHeight + 12
        radius: 10; color: Theme.panel
        border { color: Theme.dim; width: 1 }
        Text {
            id: failedLabel
            anchors.centerIn: parent
            text: root.failedText; color: Theme.text
            font { family: Theme.mono; pixelSize: 12 }
        }
    }
    Timer { id: failedTimer; interval: 3000; onTriggered: root.failedText = "" }

    // Starting splash: a launch that started a new process keeps the launcher up under this full-window
    // overlay (app icon, name, busy animation). It takes every touch, so nothing else can be tapped and no
    // second app can start. It ends when AppModel.launchingAppId clears: the app's window appeared (Main),
    // the home gesture (Main), or the 15 s timeout below.
    Item {
        id: splash
        readonly property string appId: AppModel.launchingAppId
        readonly property var info: { root.revision; return appId === "" ? ({}) : AppModel.entryFor(appId) }
        readonly property string name: info.name ?? appId
        readonly property string icon: info.icon ?? ""
        anchors.fill: parent
        z: 10
        visible: appId !== ""

        Rectangle { anchors.fill: parent; color: Theme.background }
        MultiPointTouchArea { anchors.fill: parent }  // takes every touch point (and the mouse), not just the first

        Column {
            anchors.centerIn: parent
            spacing: 16
            Item {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 96; height: 96
                Image {
                    id: splashImg
                    anchors.fill: parent
                    source: splash.icon ? "image://icon/" + splash.icon : ""
                    sourceSize: Qt.size(192, 192)
                    fillMode: Image.PreserveAspectFit
                    visible: status === Image.Ready
                }
                Text {  // no icon: terminal-style letter
                    anchors.centerIn: parent
                    visible: splashImg.status !== Image.Ready
                    text: splash.name.charAt(0).toUpperCase()
                    color: Theme.accent
                    font { family: Theme.mono; pixelSize: 64; bold: true }
                }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(implicitWidth, splash.width - 48)
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: splash.name; color: Theme.text
                font { family: Theme.mono; pixelSize: 16 }
            }
            Row {  // busy animation: three dots that pulse in turn
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 10
                Repeater {
                    model: 3
                    delegate: Rectangle {
                        id: busyDot
                        required property int index
                        width: 10; height: 10; radius: 5
                        color: Theme.accent
                        opacity: 0.25
                        SequentialAnimation on opacity {
                            running: splash.visible
                            loops: Animation.Infinite
                            PauseAnimation { duration: busyDot.index * 160 }
                            NumberAnimation { to: 1.0; duration: 240 }
                            NumberAnimation { to: 0.25; duration: 240 }
                            PauseAnimation { duration: (2 - busyDot.index) * 160 }
                        }
                    }
                }
            }
        }

        // 15 s without that app's window: give up, free the guard and say so.
        Timer {
            interval: 15000
            running: splash.visible
            onTriggered: {
                root.failedText = qsTr("%1 did not open").arg(splash.name)
                failedTimer.restart()
                AppModel.clearLaunch()
            }
        }
    }
}
