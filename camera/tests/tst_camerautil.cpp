#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include "camerautil.h"

using namespace CameraUtil;

namespace {
CameraInfo cam(const QString &name, const QString &location, int index)
{
    CameraInfo c;
    c.target = QString::number(100 + index);
    c.name = name;
    c.location = location;
    c.index = index;
    return c;
}

void touch(const QDir &dir, const QString &name)
{
    QFile f(dir.filePath(name));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("x");
}

QStringList roles(const QList<CameraInfo> &cameras)
{
    QStringList r;
    for (const CameraInfo &c : cameras)
        r << c.role;
    return r;
}

QList<int> indexes(const QList<CameraInfo> &cameras)
{
    QList<int> r;
    for (const CameraInfo &c : cameras)
        r << c.index;
    return r;
}
}  // namespace

class TstCameraUtil : public QObject
{
    Q_OBJECT
private slots:
    void photoFileNameFormat()
    {
        const QDateTime t(QDate(2026, 12, 2), QTime(9, 5, 7));
        QCOMPARE(photoFileName(t), QStringLiteral("IMG_20261202_090507.jpg"));
    }

    void uniquePhotoPathCountsUp()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QDir dir(tmp.path());
        const QDateTime t(QDate(2026, 12, 2), QTime(10, 15, 0));
        QCOMPARE(uniquePhotoPath(dir, t), dir.filePath(QStringLiteral("IMG_20261202_101500.jpg")));
        touch(dir, QStringLiteral("IMG_20261202_101500.jpg"));
        QCOMPARE(uniquePhotoPath(dir, t), dir.filePath(QStringLiteral("IMG_20261202_101500_1.jpg")));
        touch(dir, QStringLiteral("IMG_20261202_101500_1.jpg"));
        QCOMPARE(uniquePhotoPath(dir, t), dir.filePath(QStringLiteral("IMG_20261202_101500_2.jpg")));
    }

    void picturesDirIsNotEmpty()
    {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(!picturesDir().isEmpty());
    }

    void latestPhotoPicksTheNewest()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QDir dir(tmp.path());
        QVERIFY(latestPhoto(dir).isEmpty());
        touch(dir, QStringLiteral("holiday.jpg"));  // not ours
        touch(dir, QStringLiteral("IMG_20261202_101459.jpg"));
        QCOMPARE(latestPhoto(dir), dir.filePath(QStringLiteral("IMG_20261202_101459.jpg")));
        touch(dir, QStringLiteral("IMG_20261202_101500.jpg"));
        touch(dir, QStringLiteral("IMG_20261202_101500_2.jpg"));
        touch(dir, QStringLiteral("IMG_20261202_101500_10.jpg"));  // the tenth shot of that second
        QCOMPARE(latestPhoto(dir), dir.filePath(QStringLiteral("IMG_20261202_101500_10.jpg")));
        touch(dir, QStringLiteral("IMG_20261203_000001.jpg"));
        QCOMPARE(latestPhoto(dir), dir.filePath(QStringLiteral("IMG_20261203_000001.jpg")));
    }

    void locationDecidesBackAndFront()
    {
        const auto ordered = orderCameras({cam(QStringLiteral("a"), QStringLiteral("front"), 0),
                                           cam(QStringLiteral("b"), QStringLiteral("back"), 1),
                                           cam(QStringLiteral("c"), QStringLiteral("external"), 2)});
        QCOMPARE(roles(ordered), (QStringList{"back", "front", "other"}));
        QCOMPARE(indexes(ordered), (QList<int>{1, 0, 2}));
    }

    void withoutLocationsTheIndexDecides()
    {
        const auto ordered = orderCameras({cam(QStringLiteral("x"), QString(), 0),
                                           cam(QStringLiteral("y"), QString(), 1),
                                           cam(QStringLiteral("z"), QString(), 2)});
        QCOMPARE(roles(ordered), (QStringList{"back", "front", "other"}));
        QCOMPARE(indexes(ordered), (QList<int>{0, 1, 2}));
    }

    void otherCamerasKeepMonitorOrder()
    {
        const auto ordered = orderCameras({cam(QStringLiteral("usb2"), QStringLiteral("external"), 0),
                                           cam(QStringLiteral("rear"), QStringLiteral("back"), 1),
                                           cam(QStringLiteral("usb1"), QStringLiteral("external"), 2)});
        QCOMPARE(indexes(ordered), (QList<int>{1, 0, 2}));
    }

    void emptyAndSingleList()
    {
        QVERIFY(orderCameras({}).isEmpty());
        const auto one = orderCameras({cam(QStringLiteral("only"), QString(), 0)});
        QCOMPARE(one.size(), 1);
        QCOMPARE(one.first().role, QStringLiteral("back"));
    }

    void labels()
    {
        const auto ordered = orderCameras({cam(QStringLiteral("imx486"), QString(), 0),
                                           cam(QStringLiteral("imx376"), QString(), 1),
                                           cam(QStringLiteral("ov8856"), QString(), 2),
                                           cam(QString(), QString(), 3)});
        QCOMPARE(cameraLabel(ordered.at(0), 0), QStringLiteral("Back camera"));
        QCOMPARE(cameraLabel(ordered.at(1), 1), QStringLiteral("Front camera"));
        QCOMPARE(cameraLabel(ordered.at(2), 2), QStringLiteral("ov8856"));
        QCOMPARE(cameraLabel(ordered.at(3), 3), QStringLiteral("Camera 4"));
    }

    void nextCamera()
    {
        QCOMPARE(nextCameraIndex(0, 2), 1);
        QCOMPARE(nextCameraIndex(1, 2), 0);
        QCOMPARE(nextCameraIndex(2, 3), 0);
        QCOMPARE(nextCameraIndex(0, 1), 0);
        QCOMPARE(nextCameraIndex(0, 0), 0);
    }

    void rotationDirection()
    {
        // libcamera's Rotation is counter-clockwise; the picture is turned clockwise by 360 - Rotation.
        // The Mi A2 cameras report 270: a clockwise quarter turn (videoflip 90r), as on Android (orientation 90).
        QCOMPARE(viewRotation(270), 90);
        QCOMPARE(videoFlipMethod(270), 1);
        QCOMPARE(viewRotation(90), 270);
        QCOMPARE(videoFlipMethod(90), 3);
        QCOMPARE(viewRotation(180), 180);
        QCOMPARE(videoFlipMethod(180), 2);
        QCOMPARE(viewRotation(0), 0);
        QCOMPARE(videoFlipMethod(0), 0);
    }

    void rotationIsNormalized()
    {
        QCOMPARE(normalizeRotation(-90), 270);
        QCOMPARE(normalizeRotation(360), 0);
        QCOMPARE(normalizeRotation(630), 270);
        QCOMPARE(normalizeRotation(45), 0);  // not a quarter turn: ignored
        QCOMPARE(viewRotation(-90), 90);
        QCOMPARE(videoFlipMethod(45), 0);
        QCOMPARE(CameraInfo().rotation, 0);  // a camera without the property is not turned
    }

    void errorsAreReadable()
    {
        const QString missing = readableError(QStringLiteral("no element \"qml6glsink\""), QString());
        QVERIFY(missing.contains(QStringLiteral("not installed")));
        QVERIFY(missing.contains(QStringLiteral("qml6glsink")));  // the detail follows the sentence
        QVERIFY(readableError(QStringLiteral("Internal data stream error"), QStringLiteral("streaming stopped, reason not-negotiated (-4)"))
                    .contains(QStringLiteral("picture format")));
        // PipeWire's camera node says this when the requested size is not in its format list; it must read as a
        // format problem, not as "cannot reach PipeWire" even though the debug text names pipewire.
        const QString noFormats = readableError(QStringLiteral("stream error: no more input formats"),
                                                QStringLiteral("../src/pipewiresrc.c: pipewire stream error"));
        QVERIFY(noFormats.contains(QStringLiteral("picture format")));
        QVERIFY(!noFormats.contains(QStringLiteral("Cannot reach PipeWire")));
        // Any other source error names pipewiresrc in its debug text: that alone is not "cannot reach PipeWire".
        QVERIFY(readableError(QStringLiteral("Internal data stream error"),
                              QStringLiteral("../src/pipewiresrc.c: streaming stopped, reason error (-5)"))
                    .startsWith(QStringLiteral("The camera stopped working.")));
        QVERIFY(readableError(QStringLiteral("Failed to connect to PipeWire"), QString())
                    .contains(QStringLiteral("Cannot reach PipeWire")));
        QVERIFY(readableError(QStringLiteral("Device is busy"), QString()).contains(QStringLiteral("busy")));
        QVERIFY(readableError(QStringLiteral("node not found"), QString()).contains(QStringLiteral("not available")));
        // Whatever the text, the user gets a sentence, and an empty message adds no stray newline.
        QCOMPARE(readableError(QString(), QString()), QStringLiteral("The camera stopped working."));
        QVERIFY(readableError(QStringLiteral("boom"), QString()).endsWith(QStringLiteral("\nboom")));
    }

    void formatErrorsAreRecognised()
    {
        QVERIFY(isFormatError(QStringLiteral("Format negotiation failed"), QString()));
        QVERIFY(isFormatError(QStringLiteral("Internal data stream error"),
                              QStringLiteral("streaming stopped, reason not-negotiated (-4)")));
        QVERIFY(isFormatError(QStringLiteral("stream error"), QStringLiteral("pipewire: no more input formats")));
        QVERIFY(isFormatError(QStringLiteral("NO MORE INPUT FORMATS"), QString()));
        QVERIFY(!isFormatError(QStringLiteral("Device is busy"), QString()));
        QVERIFY(!isFormatError(QStringLiteral("node not found"), QStringLiteral("../src/pipewiresrc.c")));
        QVERIFY(!isFormatError(QString(), QString()));
    }

    void wirePlumberRestartDecision()
    {
        const QString negotiation = QStringLiteral("Format negotiation failed");
        const QString debug = QStringLiteral("streaming stopped, reason not-negotiated (-4)");
        // After the plain video/x-raw fallback, the first format error restarts WirePlumber...
        QVERIFY(shouldRestartCameraService(negotiation, QString(), false, false));
        QVERIFY(shouldRestartCameraService(QStringLiteral("Internal data stream error"), debug, false, false));
        QVERIFY(shouldRestartCameraService(QStringLiteral("stream error: no more input formats"), QString(), false,
                                           false));
        // ...but not before the fallback was tried (the fixed 1152x864 size is still requested)...
        QVERIFY(!shouldRestartCameraService(negotiation, debug, true, false));
        // ...and never a second time in the same run.
        QVERIFY(!shouldRestartCameraService(negotiation, debug, false, true));
        QVERIFY(!shouldRestartCameraService(negotiation, debug, true, true));
        // Other errors have other causes: no restart.
        QVERIFY(!shouldRestartCameraService(QStringLiteral("Device is busy"), QString(), false, false));
        QVERIFY(!shouldRestartCameraService(QStringLiteral("node not found"), QString(), false, false));
        QVERIFY(!shouldRestartCameraService(QStringLiteral("no element \"qml6glsink\""), QString(), false, false));
        QVERIFY(!shouldRestartCameraService(QString(), QString(), false, false));
    }
};

QTEST_GUILESS_MAIN(TstCameraUtil)
#include "tst_camerautil.moc"
