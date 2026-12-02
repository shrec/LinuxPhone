import QtQuick
import QtQuick.Window

Window {
    id: win
    visible: true
    width: 360  // a phone is about 360 logical px wide; everything below lays out to that
    height: 720
    title: qsTr("Camera")
    color: "black"

    readonly property bool failed: camera.state === CameraBackend.Error

    // Everything the camera does goes through this: the PipeWire cameras, the pipeline, the shutter.
    CameraBackend {
        id: camera
        // Hidden or minimised windows and a suspended app release the camera; it restarts when shown again.
        foreground: win.visibility !== Window.Hidden && win.visibility !== Window.Minimized
                    && Qt.application.state !== Qt.ApplicationSuspended
                    && Qt.application.state !== Qt.ApplicationHidden
        onPhotoSaved: path => {
            flash.restart()
            toast.show(qsTr("Saved %1").arg(path.split("/").pop()), Colors.text)
        }
        onPhotoFailed: message => toast.show(message, Colors.error)
    }

    // The viewfinder (a GstGLQt6VideoItem). Loaded from a plain resource: without the qml6glsink plugin this
    // fails and the error shows. The camera delivers its sensor's landscape picture; the item is turned
    // upright by the camera's api.libcamera.rotation (a GPU transform, no per-frame CPU work). For a
    // quarter turn its box is the window's size with width and height swapped, so after the turn it fills
    // the window; the item letterboxes the picture inside that box.
    Loader {
        id: viewfinder
        readonly property bool sideways: camera.viewRotation % 180 !== 0
        width: sideways ? parent.height : parent.width
        height: sideways ? parent.width : parent.height
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        rotation: camera.viewRotation
        source: "qrc:/camera/VideoSurface.qml"
        onLoaded: camera.videoItem = item
        onStatusChanged: {
            if (status === Loader.Error)
                camera.reportFatal(qsTr("The viewfinder is not available: GStreamer's Qt 6 plugin (gstreamer1.0-qt6) is missing."))
        }
    }

    Text {
        anchors.centerIn: parent
        visible: camera.state === CameraBackend.Starting
        text: camera.restartingService ? qsTr("Restarting the camera service…") : qsTr("Starting camera…")
        color: Colors.muted
        font.pixelSize: 16
    }

    // Camera switch, top right (only when there is more than one camera).
    Rectangle {
        id: switchButton
        visible: camera.cameraCount > 1 && !win.failed
        anchors { top: parent.top; right: parent.right; margins: 12 }
        height: Colors.touch
        width: switchRow.implicitWidth + 24
        radius: height / 2
        color: Colors.scrim
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Switch camera")

        Row {
            id: switchRow
            anchors.centerIn: parent
            spacing: 8
            Canvas {
                width: 24; height: 24
                anchors.verticalCenter: parent.verticalCenter
                onPaint: {
                    var c = getContext("2d")
                    c.clearRect(0, 0, width, height)
                    c.strokeStyle = "white"
                    c.fillStyle = "white"
                    c.lineWidth = 2.2
                    var a = Math.PI * 1.8
                    c.beginPath()
                    c.arc(12, 12, 8, Math.PI * 0.3, a, false)
                    c.stroke()
                    var ex = 12 + 8 * Math.cos(a), ey = 12 + 8 * Math.sin(a)
                    var nx = Math.cos(a), ny = Math.sin(a), tx = -Math.sin(a), ty = Math.cos(a)
                    c.beginPath()
                    c.moveTo(ex + nx * 4, ey + ny * 4)
                    c.lineTo(ex - nx * 4, ey - ny * 4)
                    c.lineTo(ex + tx * 6, ey + ty * 6)
                    c.closePath()
                    c.fill()
                }
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: camera.cameraLabel
                color: "white"
                font.pixelSize: 14
            }
        }
        TapHandler {
            enabled: !camera.capturing
            onTapped: camera.switchCamera()
        }
    }

    // Bottom bar: the last photo, the shutter.
    Rectangle {
        id: bar
        visible: !win.failed
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: 128
        color: Colors.scrim

        Rectangle {
            id: thumbnail
            visible: camera.lastPhoto.toString() !== ""
            anchors { left: parent.left; leftMargin: 32; verticalCenter: parent.verticalCenter }
            width: 56; height: 56
            radius: 12
            color: Colors.card
            border { color: thumbTap.pressed ? Colors.accent : "white"; width: 2 }
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Open the last photo")
            Image {
                anchors { fill: parent; margins: 2 }
                source: camera.lastPhoto
                sourceSize: Qt.size(112, 112)
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                cache: false  // the same name never repeats, and thumbnails should not pile up in memory
            }
            TapHandler {
                id: thumbTap
                onTapped: camera.openLastPhoto()
            }
        }

        Rectangle {
            id: shutter
            anchors.centerIn: parent
            width: 76; height: 76
            radius: width / 2
            color: "transparent"
            border { color: "white"; width: 4 }
            opacity: camera.state === CameraBackend.Running && !camera.capturing ? 1.0 : 0.4
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Take photo")
            Rectangle {
                anchors.centerIn: parent
                width: shutterTap.pressed ? 52 : 60; height: width
                radius: width / 2
                color: "white"
            }
            TapHandler {
                id: shutterTap
                enabled: camera.state === CameraBackend.Running && !camera.capturing
                onTapped: camera.takePhoto()
            }
        }
    }

    // White flash when a photo has been saved.
    Rectangle {
        id: flashLayer
        anchors.fill: parent
        color: "white"
        opacity: 0
        visible: opacity > 0
    }
    SequentialAnimation {
        id: flash
        NumberAnimation { target: flashLayer; property: "opacity"; from: 0.8; to: 0; duration: 250 }
    }

    // A short message above the bar: "Saved IMG_...jpg", or why a photo failed.
    Rectangle {
        id: toast
        property alias message: toastLabel.text
        function show(text, textColor) {
            toastLabel.text = text
            toastLabel.color = textColor
            opacity = 1
            toastTimer.restart()
        }
        opacity: 0
        visible: opacity > 0
        anchors { horizontalCenter: parent.horizontalCenter; bottom: bar.top; bottomMargin: 12 }
        width: Math.min(toastLabel.implicitWidth + 24, win.width - 24)
        height: toastLabel.implicitHeight + 16
        radius: 12
        color: Colors.card
        Behavior on opacity { NumberAnimation { duration: 150 } }
        Text {
            id: toastLabel
            anchors.centerIn: parent
            width: parent.width - 24
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: 14
        }
        Timer { id: toastTimer; interval: 2500; onTriggered: toast.opacity = 0 }
    }

    // Never a black screen without text: when the camera fails, this covers everything.
    Rectangle {
        id: errorPage
        anchors.fill: parent
        visible: win.failed
        color: Colors.background
        MouseArea { anchors.fill: parent }  // nothing underneath may be tapped
        Column {
            anchors.centerIn: parent
            width: parent.width - 48
            spacing: 16
            Text {
                width: parent.width
                text: qsTr("Camera not available")
                color: Colors.text
                font { pixelSize: 20; bold: true }
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }
            Text {
                width: parent.width
                text: camera.errorText
                color: Colors.error
                font.pixelSize: 15
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
            }
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 160; height: Colors.touch
                radius: 12
                color: retryTap.pressed ? Qt.darker(Colors.accent, 1.3) : Colors.accent
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Retry")
                Text {
                    anchors.centerIn: parent
                    text: qsTr("Retry")
                    color: "white"
                    font { pixelSize: 16; bold: true }
                }
                TapHandler {
                    id: retryTap
                    onTapped: {
                        // A viewfinder that failed to load (plugin missing) is loaded again too.
                        if (viewfinder.status === Loader.Error) {
                            viewfinder.active = false
                            viewfinder.active = true
                        }
                        camera.retry()
                    }
                }
            }
        }
    }
}
