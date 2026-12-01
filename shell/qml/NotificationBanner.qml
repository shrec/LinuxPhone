import QtQuick
import Revive.Shell
import Revive.System

// Notification banner near the top of the screen: app name, summary and body (2 lines). Main.qml maps
// its window only while `shown`, so a hidden banner takes no input. show(id) is called for every new or
// replaced notification; it hides by itself after the expiry (expire_timeout, -1 = 5 s, 0 = stays until
// dismissed). Hiding the banner does not remove the notification: the list in quick settings keeps it.
//
// Tap: the "default" action (ActionInvoked) and the banner goes away. Swipe up: the notification is
// dismissed (NotificationClosed, reason 2). On the lock screen (`locked`) only app name and summary are
// shown, and a tap just hides the banner: it must not open an app (or unlock) from a locked phone.
Rectangle {
    id: banner
    property bool shown: false
    property bool locked: false
    property int notifId: 0
    property string appName: ""
    property string summary: ""
    property string body: ""
    property int urgency: 1
    readonly property real swipeDistance: 40  // px upwards that count as a dismissing swipe

    color: Theme.panel
    border.color: banner.urgency === 2 ? Theme.accent : Theme.dim
    border.width: 1
    radius: 8

    function show(id) {
        const e = Notifications.entry(id)
        if (e.notifId === undefined)
            return  // already gone
        notifId = id
        appName = e.appName
        summary = e.summary
        body = e.body
        urgency = e.urgency
        shown = true
        const ms = Notifications.bannerTimeoutMs(e.expireTimeout)
        if (ms > 0) {
            hideTimer.interval = ms
            hideTimer.restart()
        } else {
            hideTimer.stop()
        }
    }

    function hide() {
        hideTimer.stop()
        shown = false
    }

    Timer {
        id: hideTimer
        // A finger on the banner keeps it up: check again later (a long press is no tap, so no release
        // handler would hide it).
        onTriggered: if (tap.pressed || swipe.active) restart(); else banner.hide()
    }

    // The notification went away elsewhere (the app closed it, cleared in the list): nothing to show.
    Connections {
        target: Notifications
        function onClosed(id, reason) { if (id === banner.notifId) banner.hide() }
    }

    Column {
        id: content
        anchors {
            left: parent.left; right: parent.right; top: parent.top
            leftMargin: 10; rightMargin: 10
            topMargin: swipe.active ? 10 + Math.min(0, swipe.activeTranslation.y) : 10
        }
        spacing: 2
        // The top margin below follows the finger while swiping up.

        Text {
            width: parent.width
            elide: Text.ElideRight
            text: banner.appName
            color: Theme.accent
            font { family: Theme.mono; pixelSize: 11 }
        }
        Text {
            width: parent.width
            elide: Text.ElideRight
            maximumLineCount: 1
            text: banner.summary
            color: Theme.text
            font { family: Theme.mono; pixelSize: 14; bold: true }
        }
        Text {
            visible: !banner.locked && banner.body !== ""
            width: parent.width
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            elide: Text.ElideRight
            text: banner.body
            color: Theme.dim
            font { family: Theme.mono; pixelSize: 12 }
        }
    }

    TapHandler {
        id: tap
        onTapped: {
            const id = banner.notifId
            banner.hide()
            if (!banner.locked)
                Notifications.invokeDefault(id)
        }
    }

    DragHandler {
        id: swipe
        target: null
        xAxis.enabled: false
        yAxis.enabled: true
        // activeTranslation is already reset when `active` turns false, so keep the last value.
        property real lastDy: 0
        onActiveTranslationChanged: if (active) lastDy = activeTranslation.y
        onActiveChanged: {
            if (active) {
                lastDy = 0
                hideTimer.stop()
            } else if (lastDy < -banner.swipeDistance) {
                const id = banner.notifId
                banner.hide()
                Notifications.dismiss(id)
            } else if (banner.shown) {
                hideTimer.restart()  // not far enough: stays, the timer starts over
            }
        }
    }
}
