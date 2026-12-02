#pragma once

#include <QDateTime>
#include <QDir>
#include <QList>
#include <QString>

// The parts of the camera app that need neither GStreamer nor a window: file names, the order and
// naming of the cameras, and readable error texts. camera/tests/tst_camerautil.cpp covers them.
namespace CameraUtil {

struct CameraInfo {
    QString target;    // what pipewiresrc's target-object takes: the node's object.serial, else node.name
    QString name;      // the device's display name ("Back Camera", "imx486", ...)
    QString location;  // api.libcamera.location: "back", "front", "external", or empty
    int rotation = 0;  // api.libcamera.rotation (0/90/180/270, see viewRotation() below)
    int index = 0;     // the order the device monitor listed it in
    QString role;      // "back", "front" or "other"; filled in by orderCameras()
};

// IMG_yyyyMMdd_hhmmss.jpg
QString photoFileName(const QDateTime &when);
// dir/IMG_...jpg; if that exists (two shots in one second), IMG_..._1.jpg, _2.jpg, ...
QString uniquePhotoPath(const QDir &dir, const QDateTime &when);
// ~/Pictures (the XDG pictures folder, else $HOME/Pictures)
QString picturesDir();
// The newest IMG_*.jpg in dir (names sort by time; a "_N" suffix is a later shot), or an empty string.
QString latestPhoto(const QDir &dir);

// Back camera first, then front, then the rest, each group in monitor order. The role comes from the
// location property when any camera has one; without locations the first camera is the back one and
// the second the front one.
QList<CameraInfo> orderCameras(QList<CameraInfo> cameras);
// "Back camera", "Front camera", else the device name, else "Camera N" (position is 0-based).
QString cameraLabel(const CameraInfo &camera, int position);
// The camera after `current`, wrapping around; 0 when there is nothing to switch to.
int nextCameraIndex(int current, int count);

// Orientation. libcamera's Rotation property (api.libcamera.rotation) is the camera module's mounting
// rotation, counter-clockwise: the same number as Android's sensor orientation mirrored, so the
// picture has to be turned CLOCKWISE by (360 - Rotation) % 360 to stand upright. The Mi A2's cameras
// report 270, which makes the 4:3 landscape frame a clockwise quarter turn on the portrait screen.
// 0, 90, 180 or 270; anything else (missing property, garbage) is 0.
int normalizeRotation(int degrees);
// Degrees clockwise to turn the viewfinder item (QML Item.rotation turns clockwise) for a camera
// whose libcamera Rotation is `libcameraRotation`.
int viewRotation(int libcameraRotation);
// The same turn as a GstVideoOrientationMethod for videoflip's "video-direction" (still branch):
// 0 identity, 1 90r (clockwise 90), 2 180, 3 90l (clockwise 270 = counter-clockwise 90).
int videoFlipMethod(int libcameraRotation);

// A message from GStreamer (error text and debug text) as a sentence a person can act on.
QString readableError(const QString &message, const QString &debug);

// True when a GStreamer error is a format negotiation failure: "not negotiated", "Format negotiation
// failed", or PipeWire's camera node saying "no more input formats" (matched case-insensitively in the
// message and the debug text together).
bool isFormatError(const QString &message, const QString &debug);

// Whether a failed start should restart WirePlumber (once per app start). A camera client that was killed
// mid-stream leaves libcamera's CSI link busy and every later start fails with a format error until
// WirePlumber restarts. Only a format error counts, and only when the plain video/x-raw fallback was
// already tried (`fixedSize` is false) and the restart has not been done yet in this run.
bool shouldRestartCameraService(const QString &message, const QString &debug, bool fixedSize,
                                bool alreadyRestarted);

}  // namespace CameraUtil
