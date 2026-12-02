import QtQuick
import QtQuick.Window
import org.kde.layershell 1.0 as LayerShell
import Revive.Shell
import Revive.System

// Non-visual root: three layer-shell windows on phoc.
QtObject {
    id: root
    // Home = the launcher is shown above the apps. phoc ignores foreign-toplevel minimize requests
    // and layer-shell-qt does not apply a layer change to a mapped surface, so the launcher lives
    // in the top layer and is mapped only while home.
    property bool home: true
    // The system dashboard (Dashboard.qml) is open: a full-screen window above the launcher and the apps.
    // Opened from the status bar (CPU / RAM figures) and from Settings > System, closed by its back
    // control or the home gesture.
    property bool dashboardOpen: false
    // Settings (Settings.qml) is open: a full-screen window like the dashboard. Opened from the quick
    // settings gear or a tile label (openSettings), closed by its back control, the home gesture or locking.
    property bool settingsOpen: false
    // Hide the keyboard Settings may have left up (a passphrase or PIN was being typed).
    onSettingsOpenChanged: if (!settingsOpen) Osk.hide()
    // Opens Settings on `page` ("wifi", "bluetooth", ... or "" for the list) and closes the shade. Not while
    // locked. The dashboard is closed first, so Settings is mapped above it (map order decides stacking).
    function openSettings(page) {
        if (locked)
            return
        dashboardOpen = false
        settingsPanel.page = page
        settingsOpen = true
        settleShade(false)
    }
    // The Wi-Fi model scans and re-reads while the shade or Settings is on screen.
    property Binding wifiClaim: Binding {
        target: Wifi
        property: "active"
        value: root.shadeMapped || root.settingsOpen
    }
    // Going home: the app behind the launcher may keep keyboard focus (the home layer windows never
    // take it), so its on-screen keyboard would stay up over the launcher. Hide it; it comes back on
    // the next text-input focus.
    // Leaving home hides the launcher and its starting splash, so a launch still pending (a window of
    // another app came first, or the app's app_id matches no desktop entry) is over too.
    onHomeChanged: if (home) { Osk.hide(); dashboardOpen = false; settingsOpen = false } else { AppModel.clearLaunch() }
    // Locked = the lock screen (LockScreen.qml) covers everything below the status bar. The phone boots
    // locked and locks whenever the screen turns off; a swipe up unlocks, or asks for the PIN when one is set.
    property bool locked: true
    // Locking closes Settings: it must never stay open over the lock screen.
    onLockedChanged: if (locked) settingsOpen = false
    // The keyboard may still be up in the app behind the lock screen: hide it when locking. It comes back
    // on the next text-input focus.
    property Connections lockOnScreenOff: Connections {
        target: Display
        function onScreenOnChanged() { if (!Display.screenOn) { Osk.hide(); root.locked = true } }
    }
    // Quick settings shade: progress 0 (hidden) .. 1 (open). It follows the finger while dragged and
    // settles with an animation on release.
    property real shade: 0
    property bool shadeOpen: false       // the state the shade is heading to / resting in
    property bool shadeDragging: false
    property real shadeBase: 0           // progress when the current drag started
    readonly property bool shadeMapped: shade > 0 || shadeDragging || shadeAnim.running
    readonly property real openThreshold: 0.35
    readonly property real flickSpeed: 800  // px/s

    property Animation shadeAnim: NumberAnimation {
        target: root
        property: "shade"
        duration: 180
        easing.type: Easing.OutCubic
    }

    function dragShadeStart() {
        shadeAnim.stop()
        shadeBase = shade
        shadeDragging = true
    }

    function dragShadeMove(dy) {
        shade = Math.max(0, Math.min(1, shadeBase + dy / Math.max(1, quickSettings.panelHeight)))
    }

    // Release: a fast flick decides by its direction, otherwise the progress does.
    function dragShadeEnd(dy, vy) {
        dragShadeMove(dy)
        shadeDragging = false
        if (vy > flickSpeed)
            settleShade(true)
        else if (vy < -flickSpeed)
            settleShade(false)
        else
            settleShade(shade > openThreshold)
    }

    function settleShade(open) {
        shadeOpen = open
        shadeAnim.stop()
        shadeAnim.from = shade
        shadeAnim.to = open ? 1 : 0
        shadeAnim.restart()
    }

    // Top bar: layer top, anchored top, reserves 28 px.
    property Window statusWindow: Window {
        height: 28
        color: Theme.panel
        LayerShell.Window.layer: LayerShell.Window.LayerTop
        // The shell never takes text. With layer-shell-qt's default (on-demand) a shell surface keeps
        // the keyboard focus, so app windows (foot) never receive wl_keyboard.enter.
        LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone
        LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
        LayerShell.Window.exclusionZone: 28
        visible: true

        StatusBar {
            anchors.fill: parent
            onToggleRequested: root.settleShade(!root.shadeOpen)
            onDashboardRequested: root.dashboardOpen = !root.dashboardOpen
            onDragStarted: root.dragShadeStart()
            onDragMoved: (dy) => root.dragShadeMove(dy)
            onDragFinished: (dy, vy) => root.dragShadeEnd(dy, vy)
        }
    }

    // App grid: full screen, above the apps, shown only while home.
    property Window launcherWindow: Window {
        color: Theme.background
        LayerShell.Window.layer: LayerShell.Window.LayerTop
        LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone
        LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorBottom | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
        visible: root.home

        Launcher {
            anchors.fill: parent
            // Grid tiles and dock slots both arrive here (Launcher.requestLaunch). A running app's window
            // is raised at once. Otherwise the app is started and the launcher STAYS up: it shows the
            // starting splash until the app's window appears (onRowsInserted below), the home gesture
            // or 15 s. AppModel.launch refuses a repeat or a second concurrent launch.
            onLaunch: (appId) => {
                if (ToplevelModel.activate(appId)) {
                    root.home = false
                } else {
                    AppModel.launch(appId)
                }
            }
            onActivateWindow: (row) => {
                root.home = false  // same state change as a launcher tap; the window is already running
                ToplevelModel.activateAt(row)
            }
        }
    }

    // System dashboard: full screen like the launcher, in the same layer and mapped after it, so it covers
    // the launcher or the app behind it. The status bar (exclusion zone) and the home strip stay visible;
    // the home gesture or the back control closes it. Its sensors are only read while it is mapped.
    property Window dashboardWindow: Window {
        color: Theme.background
        LayerShell.Window.layer: LayerShell.Window.LayerTop
        LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone
        LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorBottom | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
        visible: root.dashboardOpen

        Dashboard {
            anchors.fill: parent
            active: root.dashboardOpen
            onCloseRequested: root.dashboardOpen = false
        }
    }

    // Settings: full screen like the dashboard, same layer and the same map-order rule: opening Settings
    // closes the dashboard first (openSettings), so Settings maps above it, and Settings > System then opens
    // the dashboard, which maps later and so covers Settings; closing the dashboard shows Settings again.
    // The status bar and the home strip stay visible; the back control closes it from the list, the home
    // gesture closes it from anywhere, and locking closes it (never open over the lock screen, which is an
    // overlay anyway). It takes the keyboard (on demand) only on the Wi-Fi and lock screen pages, where a
    // passphrase or a PIN is typed: mapped with on-demand keyboard it raised the on-screen keyboard over the
    // list (measured on the Mi A2), and layer-shell-qt applies the change to the mapped surface.
    property Window settingsWindow: Window {
        color: Theme.background
        LayerShell.Window.layer: LayerShell.Window.LayerTop
        LayerShell.Window.keyboardInteractivity: (settingsPanel.page === "wifi" || settingsPanel.page === "lock")
            ? LayerShell.Window.KeyboardInteractivityOnDemand : LayerShell.Window.KeyboardInteractivityNone
        LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorBottom | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
        visible: root.settingsOpen

        Settings {
            id: settingsPanel
            anchors.fill: parent
            active: root.settingsOpen
            locked: root.locked
            onCloseRequested: root.settingsOpen = false
            onDashboardRequested: root.dashboardOpen = true
        }
    }

    // Home strip: layer overlay, anchored bottom, 28 px. Swipe up goes home.
    property Window homeWindow: Window {
        height: 28
        color: "transparent"
        LayerShell.Window.layer: LayerShell.Window.LayerOverlay
        LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone
        LayerShell.Window.anchors: LayerShell.Window.AnchorBottom | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
        LayerShell.Window.exclusionZone: 28  // app windows end above the strip
        visible: true

        Rectangle {
            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 8 }
            width: 120; height: 4; radius: 2
            color: Theme.dim
        }
        DragHandler {
            target: null  // detect the gesture only; don't move the strip
            xAxis.enabled: false
            yAxis.enabled: true
            // activeTranslation is already reset when `active` turns false, so keep the last value.
            property real lastDy: 0
            onActiveTranslationChanged: lastDy = activeTranslation.y
            // The home gesture also closes the system dashboard and Settings, wherever they were opened from.
            // It also ends a pending launch (the starting splash), so a swipe home always frees the launcher.
            onActiveChanged: if (!active && lastDy < -60) { AppModel.clearLaunch(); root.dashboardOpen = false; root.settingsOpen = false; root.home = true }
        }
    }

    // Quick settings shade: a full-screen overlay below the bar, mapped while it is dragged, animating
    // or open. It only holds quick things (notifications, tiles, sliders, power buttons) and a gear that
    // opens Settings (Settings.qml, settingsWindow above); no text is typed in it. Its keyboard mode is
    // kept on demand like the Settings window's.
    property Window quickWindow: Window {
        color: "transparent"
        LayerShell.Window.layer: LayerShell.Window.LayerOverlay
        LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityOnDemand
        LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorBottom | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
        LayerShell.Window.margins.top: 28  // the status bar stays visible
        visible: root.shadeMapped

        QuickSettings {
            id: quickSettings
            anchors.fill: parent
            progress: root.shade
            open: root.shadeMapped
            locked: root.locked
            onCloseRequested: root.settleShade(false)
            onSettingsRequested: (page) => root.openSettings(page)
            onDragStarted: root.dragShadeStart()
            onDragMoved: (dy) => root.dragShadeMove(dy)
            onDragFinished: (dy, vy) => root.dragShadeEnd(dy, vy)
        }
    }

    // The last app window closed: nothing left to show but the launcher.
    // A new window appeared (incoming call, app started over SSH): leave home so it isn't hidden. Without
    // a PIN it also unlocks, so a call can be answered. With a PIN it must not: any app or notification
    // action could otherwise skip the PIN. The window then opens behind the lock screen (an overlay).
    // The starting splash ends when a window of the launching app appears: it is matched against the
    // desktop entry (AppModel.matches: desktop id or StartupWMClass), not just "some window".
    property Connections toplevels: Connections {
        target: ToplevelModel
        function onRowsRemoved() { if (ToplevelModel.rowCount() === 0) root.home = true }
        function onRowsInserted(parent, first, last) {
            if (AppModel.launchingAppId !== "") {
                for (let r = first; r <= last; ++r) {
                    // 257 = ToplevelModel::AppIdRole (Qt::UserRole + 1): the window's Wayland app_id
                    const windowAppId = ToplevelModel.data(ToplevelModel.index(r, 0), 257)
                    if (AppModel.matches(AppModel.launchingAppId, windowAppId)) {
                        AppModel.clearLaunch()
                        break
                    }
                }
            }
            root.dashboardOpen = false
            root.settingsOpen = false
            root.home = false
            if (!LockPin.hasPin)
                root.locked = false
        }
    }

    // Screen off: a black full-screen overlay that only swallows touches, so taps on a dark screen
    // reach no app. Mapped last, so it stacks above the other overlay windows. Never takes the keyboard.
    property Window screenOffWindow: Window {
        color: "black"
        LayerShell.Window.layer: LayerShell.Window.LayerOverlay
        LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone
        LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorBottom | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
        LayerShell.Window.exclusionZone: -1
        visible: !Display.screenOn

        MouseArea {
            anchors.fill: parent
            // Accepts and drops every touch; only the power key wakes the screen.
        }
    }

    // Lock screen: a full-screen overlay below the status bar (margin 28, so the bar stays visible and the
    // quick settings shade can still be pulled down over it), mapped while locked. It must cover the apps,
    // the launcher, the dashboard and the home strip; overlay surfaces stack in map order and phoc ignores
    // layer changes on a mapped surface, so it is mapped after the home strip: it remaps on each lock.
    // While the screen is off the page takes no touches (enabled), so screenOffWindow keeps swallowing every
    // touch on a dark screen whatever the map order. Never takes the keyboard.
    property Window lockWindow: Window {
        color: Theme.background
        LayerShell.Window.layer: LayerShell.Window.LayerOverlay
        LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone
        LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorBottom | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
        LayerShell.Window.exclusionZone: -1
        LayerShell.Window.margins.top: 28  // the status bar stays visible
        visible: root.locked
        onVisibleChanged: if (visible) lockScreen.reset()  // a fresh page on every lock

        LockScreen {
            id: lockScreen
            anchors.fill: parent
            enabled: Display.screenOn
            onUnlockRequested: root.locked = false
        }
    }

    // Volume bar: a small overlay near the top, mapped for 1.5 s after each volume step.
    property Window volumeWindow: Window {
        width: 240
        height: 36
        color: "transparent"
        LayerShell.Window.layer: LayerShell.Window.LayerOverlay
        LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone
        LayerShell.Window.anchors: LayerShell.Window.AnchorTop
        LayerShell.Window.exclusionZone: -1
        LayerShell.Window.margins.top: 40  // below the status bar
        visible: volumeOsd.shown

        VolumeOsd {
            id: volumeOsd
            anchors.fill: parent
        }
    }

    // Policy: what the hardware keys mean. HardwareKeys only reports them, Display and Audio do the work.
    // A short power press toggles the screen; a volume step changes the volume and, once the new level
    // is read back, shows the bar (also while the screen is off, where the volume still changes but the
    // screen stays dark).
    property Connections hwKeys: Connections {
        target: HardwareKeys
        function onPowerPressed() { Display.toggleScreen() }
        function onVolumeStep(direction) { Audio.stepVolume(direction) }
    }
    property Connections volumeEvents: Connections {
        target: Audio
        function onVolumeUpdated() { volumeOsd.show() }
    }

    // Notification banner: an overlay near the top, mapped only while a notification is shown (so a
    // hidden banner takes no input) and never while the screen is off. It sits below the status bar and
    // above the lock screen; on the lock screen it is shorter (app name and summary only).
    property Window bannerWindow: Window {
        height: root.locked ? 60 : 92
        color: "transparent"
        LayerShell.Window.layer: LayerShell.Window.LayerOverlay
        LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone
        LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
        LayerShell.Window.exclusionZone: -1
        LayerShell.Window.margins.top: 34  // below the status bar
        LayerShell.Window.margins.left: 8
        LayerShell.Window.margins.right: 8
        visible: notificationBanner.shown && Display.screenOn

        NotificationBanner {
            id: notificationBanner
            anchors.fill: parent
            locked: root.locked
        }
    }

    // Policy: every new or replaced notification pops the banner. Notifications (Revive.System) owns
    // org.freedesktop.Notifications on the session bus and holds the list; naming it here is what creates
    // the singleton at start-up, so the shell takes the bus name when it starts.
    property Connections notificationEvents: Connections {
        target: Notifications
        function onPosted(id) { notificationBanner.show(id) }
    }

    // Policy: auto-rotation. Orientation only reports how the phone is held and Display turns the
    // screen; this is what ties them together. Locked (the default, kept in QSettings by Orientation) the
    // screen stays portrait. Unlocked, the accelerometer is claimed (only then: it sleeps otherwise) and
    // the screen follows Orientation.rotation once the phone has been held still for 500 ms. A rotation
    // of -1 (unknown, or bottom-up, which is ignored) keeps the current one. The layer-shell windows are
    // anchored to the output edges, so they resize by themselves when the output turns.
    readonly property int wantedRotation: Orientation.locked ? 0 : Orientation.rotation
    onWantedRotationChanged: rotateDebounce.restart()
    property Binding rotationClaim: Binding {
        target: Orientation
        property: "active"
        value: !Orientation.locked
    }
    property Timer rotateDebounce: Timer {
        interval: 500
        onTriggered: if (root.wantedRotation >= 0 && root.wantedRotation !== Display.rotation) Display.setRotation(root.wantedRotation)
    }

    // Policy: automatic brightness. AmbientLight only reports the light; Display sets the backlight. The
    // user's choice (AmbientLight.autoBrightness, kept in QSettings) only counts on a device that has a
    // light sensor. While it is on and the screen is lit, the sensor is claimed (only then: it sleeps
    // otherwise) and the brightness follows brightnessForLux(lux). Off, or screen off: the sensor is released
    // and the brightness stays where it is. Moving the brightness slider by hand turns auto off
    // (QuickSettings.qml), like Android.
    // Smoothing: every 700 ms the target is compared with the current percent; the screen only moves when
    // it is more than 5 points away on two ticks in a row (so a hand or a shadow passing over the sensor
    // does nothing), and then glides there in one second. A real change shows within about two seconds.
    readonly property bool autoBrightnessOn: AmbientLight.available && AmbientLight.autoBrightness
    readonly property bool autoBrightnessActive: autoBrightnessOn && Display.screenOn
    property Binding lightClaim: Binding {
        target: AmbientLight
        property: "active"
        value: root.autoBrightnessActive
    }
    onAutoBrightnessActiveChanged: {
        if (brightnessGlide.running) {
            brightnessGlide.stop()  // stop() does not emit finished: keep the level it reached
            Display.commit()
        }
        pendingAutoTarget = -1
    }
    property int pendingAutoTarget: -1  // a target seen on the previous tick, waiting for confirmation
    property real glidePercent: 0       // animated; Display follows it while the glide runs
    onGlidePercentChanged: {
        if (!brightnessGlide.running)
            return
        const percent = Math.round(glidePercent)
        if (percent !== Display.percent)
            Display.setPercent(percent)
    }
    property Animation brightnessGlide: NumberAnimation {
        target: root
        property: "glidePercent"
        duration: 1000
        easing.type: Easing.InOutQuad
        onFinished: Display.commit()
    }
    property Timer brightnessTick: Timer {
        interval: 700
        repeat: true
        running: root.autoBrightnessActive
        onTriggered: {
            if (brightnessGlide.running || AmbientLight.lux < 0) {
                root.pendingAutoTarget = -1
                return
            }
            const target = AmbientLight.brightnessForLux(AmbientLight.lux)
            if (!AmbientLight.shouldChangeBrightness(Display.percent, target)) {
                root.pendingAutoTarget = -1
            } else if (root.pendingAutoTarget >= 0 && !AmbientLight.shouldChangeBrightness(root.pendingAutoTarget, target)) {
                root.pendingAutoTarget = -1
                brightnessGlide.from = Display.percent
                brightnessGlide.to = target
                brightnessGlide.restart()
            } else {
                root.pendingAutoTarget = target
            }
        }
    }
    // Start-up: the screen goes back to portrait, also when the compositor kept a transform from before
    // the shell restarted (Display.rotation starts at 0 and cannot know it). Unlocked, the first orientation
    // reading then turns it again if the phone is held sideways.
    Component.onCompleted: Display.setRotation(0)
}
