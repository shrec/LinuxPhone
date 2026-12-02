#include "camerautil.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStringList>
#include <algorithm>
#include <utility>

namespace CameraUtil {

static QString photoStem(const QDateTime &when)
{
    return QStringLiteral("IMG_") + when.toString(QStringLiteral("yyyyMMdd_hhmmss"));
}

QString photoFileName(const QDateTime &when)
{
    return photoStem(when) + QStringLiteral(".jpg");
}

QString uniquePhotoPath(const QDir &dir, const QDateTime &when)
{
    const QString stem = photoStem(when);
    QString path = dir.filePath(stem + QStringLiteral(".jpg"));
    for (int n = 1; QFileInfo::exists(path); ++n)
        path = dir.filePath(stem + QLatin1Char('_') + QString::number(n) + QStringLiteral(".jpg"));
    return path;
}

QString picturesDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    return dir.isEmpty() ? QDir::home().filePath(QStringLiteral("Pictures")) : dir;
}

// A sort key that puts "IMG_20261202_101500.jpg" before "IMG_20261202_101500_2.jpg" before "..._10.jpg":
// the stem, then the "_N" counter (0 when absent) padded to six digits.
static QString photoSortKey(const QString &fileName)
{
    QString stem = fileName.left(fileName.size() - 4);  // without ".jpg"
    // "IMG_" + date + "_" + time has two underscores; a third one starts the counter.
    const int second = stem.indexOf(QLatin1Char('_'), stem.indexOf(QLatin1Char('_')) + 1);
    const int third = second < 0 ? -1 : stem.indexOf(QLatin1Char('_'), second + 1);
    if (third < 0)
        return stem + QStringLiteral("_000000");
    return stem.left(third + 1) + stem.mid(third + 1).rightJustified(6, QLatin1Char('0'));
}

QString latestPhoto(const QDir &dir)
{
    const QStringList names = dir.entryList({QStringLiteral("IMG_*.jpg")}, QDir::Files, QDir::Name);
    QString best;
    QString bestKey;
    for (const QString &name : names) {
        const QString key = photoSortKey(name);
        if (best.isEmpty() || key > bestKey) {
            bestKey = key;
            best = name;
        }
    }
    return best.isEmpty() ? QString() : dir.filePath(best);
}

static bool hasLocation(const CameraInfo &c)
{
    return c.location == QLatin1String("back") || c.location == QLatin1String("front");
}

static int roleRank(const QString &role)
{
    if (role == QLatin1String("back"))
        return 0;
    if (role == QLatin1String("front"))
        return 1;
    return 2;
}

QList<CameraInfo> orderCameras(QList<CameraInfo> cameras)
{
    bool anyLocation = false;
    for (const CameraInfo &c : std::as_const(cameras))
        anyLocation = anyLocation || hasLocation(c);

    for (int i = 0; i < cameras.size(); ++i) {
        CameraInfo &c = cameras[i];
        if (anyLocation)
            c.role = hasLocation(c) ? c.location : QStringLiteral("other");
        else
            c.role = i == 0 ? QStringLiteral("back") : (i == 1 ? QStringLiteral("front") : QStringLiteral("other"));
    }
    std::stable_sort(cameras.begin(), cameras.end(), [](const CameraInfo &a, const CameraInfo &b) {
        if (roleRank(a.role) != roleRank(b.role))
            return roleRank(a.role) < roleRank(b.role);
        return a.index < b.index;
    });
    return cameras;
}

QString cameraLabel(const CameraInfo &camera, int position)
{
    if (camera.role == QLatin1String("back"))
        return QCoreApplication::translate("CameraUtil", "Back camera");
    if (camera.role == QLatin1String("front"))
        return QCoreApplication::translate("CameraUtil", "Front camera");
    if (!camera.name.trimmed().isEmpty())
        return camera.name.trimmed();
    return QCoreApplication::translate("CameraUtil", "Camera %1").arg(position + 1);
}

int nextCameraIndex(int current, int count)
{
    if (count <= 1)
        return 0;
    return (current + 1) % count;
}

int normalizeRotation(int degrees)
{
    const int d = ((degrees % 360) + 360) % 360;
    return d % 90 == 0 ? d : 0;
}

int viewRotation(int libcameraRotation)
{
    // libcamera's Rotation is counter-clockwise, QML's Item.rotation and the turn we need are clockwise.
    return (360 - normalizeRotation(libcameraRotation)) % 360;
}

int videoFlipMethod(int libcameraRotation)
{
    // GST_VIDEO_ORIENTATION_IDENTITY, _90R (clockwise), _180, _90L (counter-clockwise).
    switch (viewRotation(libcameraRotation)) {
    case 90:
        return 1;
    case 180:
        return 2;
    case 270:
        return 3;
    default:
        return 0;
    }
}

QString readableError(const QString &message, const QString &debug)
{
    const QString all = (message + QLatin1Char(' ') + debug).toLower();
    const auto has = [&all](const char *needle) { return all.contains(QLatin1String(needle)); };
    QString text;
    if (has("no element") || has("no such element") || has("missing plugin") || has("could not link")
        || has("no factory"))
        text = QCoreApplication::translate("CameraUtil",
            "A part of the camera pipeline is not installed (GStreamer plugin missing).");
    else if (has("not-negotiated") || has("not negotiated") || has("negotiat") || has("no more input formats"))
        text = QCoreApplication::translate("CameraUtil",
            "The camera and the viewfinder could not agree on a picture format.");
    else if (has("permission") || has("denied") || has("not allowed"))
        text = QCoreApplication::translate("CameraUtil", "The camera is not allowed to be used.");
    else if (has("busy") || has("in use"))
        text = QCoreApplication::translate("CameraUtil",
            "The camera is busy. Close the other app that uses it, then try again.");
    else if (has("no target") || has("not found") || has("no such") || has("disconnected")
             || has("removed"))
        text = QCoreApplication::translate("CameraUtil", "The camera is not available any more.");
    // The message only: the debug text names the pipewiresrc element in nearly every source error.
    else if (message.contains(QLatin1String("pipewire"), Qt::CaseInsensitive)
             || message.contains(QLatin1String("connection"), Qt::CaseInsensitive)
             || message.contains(QLatin1String("daemon"), Qt::CaseInsensitive))
        text = QCoreApplication::translate("CameraUtil",
            "Cannot reach PipeWire, the service that shares the camera.");
    else
        text = QCoreApplication::translate("CameraUtil", "The camera stopped working.");

    const QString detail = message.trimmed();
    if (detail.isEmpty())
        return text;
    return text + QLatin1Char('\n') + detail;
}

bool isFormatError(const QString &message, const QString &debug)
{
    const QString all = (message + QLatin1Char(' ') + debug).toLower();
    return all.contains(QLatin1String("negotiat")) || all.contains(QLatin1String("no more input formats"));
}

bool shouldRestartCameraService(const QString &message, const QString &debug, bool fixedSize,
                                bool alreadyRestarted)
{
    return !alreadyRestarted && !fixedSize && isFormatError(message, debug);
}

}  // namespace CameraUtil
