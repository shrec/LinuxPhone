#pragma once

#include <QObject>
#include <QElapsedTimer>
#include <QPointer>
#include <QProcess>
#include <QQuickItem>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <gst/gst.h>

#include "camerautil.h"

// The camera: lists PipeWire's cameras, runs
//   pipewiresrc ! capsfilter ! videoconvert ! tee ! queue ! glupload ! qml6glsink
//                                                 \ queue ! valve ! videoflip ! videoconvert ! jpegenc ! fakesink
// and saves a still when the valve is opened for one frame. The viewfinder is rotated upright by the QML
// item (no per-frame CPU work), the still by videoflip. The QML only sees the properties below.
class CameraBackend : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY stateChanged)
    // True while WirePlumber is being restarted to free a wedged camera (the state is Starting then).
    Q_PROPERTY(bool restartingService READ restartingService NOTIFY stateChanged)
    Q_PROPERTY(int cameraCount READ cameraCount NOTIFY camerasChanged)
    Q_PROPERTY(int cameraIndex READ cameraIndex NOTIFY camerasChanged)
    Q_PROPERTY(QString cameraLabel READ cameraLabel NOTIFY camerasChanged)
    Q_PROPERTY(QUrl lastPhoto READ lastPhoto NOTIFY lastPhotoChanged)
    Q_PROPERTY(bool capturing READ capturing NOTIFY capturingChanged)
    // Clockwise degrees (0/90/180/270) to turn the viewfinder item by; from api.libcamera.rotation.
    Q_PROPERTY(int viewRotation READ viewRotation NOTIFY camerasChanged)
    // The GstGLQt6VideoItem the viewfinder is drawn into (set when the QML has loaded it).
    Q_PROPERTY(QQuickItem *videoItem READ videoItem WRITE setVideoItem NOTIFY videoItemChanged)
    // False while the window is hidden or the app is suspended: the pipeline is stopped then.
    Q_PROPERTY(bool foreground READ foreground WRITE setForeground NOTIFY foregroundChanged)

public:
    enum State { Idle, Starting, Running, Error };
    Q_ENUM(State)

    explicit CameraBackend(QObject *parent = nullptr);
    ~CameraBackend() override;

    State state() const { return m_state; }
    QString errorText() const { return m_errorText; }
    bool restartingService() const { return m_restartingService; }
    int cameraCount() const { return int(m_cameras.size()); }
    int cameraIndex() const { return m_cameraIndex; }
    QString cameraLabel() const;
    QUrl lastPhoto() const;
    bool capturing() const { return m_capturing; }
    // Degrees clockwise the viewfinder item is turned on screen so that the picture stands upright.
    int viewRotation() const
    {
        return m_cameraIndex >= 0 && m_cameraIndex < m_cameras.size()
            ? CameraUtil::viewRotation(m_cameras.at(m_cameraIndex).rotation) : 0;
    }
    QQuickItem *videoItem() const { return m_videoItem; }
    void setVideoItem(QQuickItem *item);
    bool foreground() const { return m_foreground; }
    void setForeground(bool foreground);

    Q_INVOKABLE void switchCamera();
    Q_INVOKABLE void retry();         // list the cameras again and restart
    Q_INVOKABLE void takePhoto();
    Q_INVOKABLE void openLastPhoto(); // xdg-open (the Image Viewer)
    // The video item could not be created (the qml6glsink QML type is missing): show this error.
    Q_INVOKABLE void reportFatal(const QString &message);

    // Called from GStreamer threads through the bus handler and pad probes (see the .cpp).
    void onBusError(quint64 generation, const QString &message, const QString &debug);
    void onFirstFrame(quint64 generation);
    void onStillEncoded(quint64 generation, const QByteArray &jpeg);  // empty jpeg = the still failed
    std::atomic<bool> &stillPending() { return m_stillPending; }
    quint64 generation() const { return m_generation.load(); }

signals:
    void stateChanged();
    void camerasChanged();
    void lastPhotoChanged();
    void capturingChanged();
    void videoItemChanged();
    void foregroundChanged();
    void photoSaved(const QString &path);
    void photoFailed(const QString &message);

private:
    void enumerateCameras();
    void startPipeline();
    bool buildPipeline(const CameraUtil::CameraInfo &camera, bool fixedSize, QString *error);
    void teardown();
    void fail(const QString &message);
    void restartCameraService();
    void pollCamerasAfterRestart();
    void setState(State state, const QString &errorText = QString());
    void setCapturing(bool capturing);
    void savePhoto(const QByteArray &jpeg);

    State m_state = Idle;
    QString m_errorText;
    QList<CameraUtil::CameraInfo> m_cameras;
    int m_cameraIndex = 0;
    bool m_foreground = true;
    bool m_fixedSize = true;  // ask for 1152x864 (4:3); falls back to whatever the camera offers
    bool m_capturing = false;
    QPointer<QQuickItem> m_videoItem;
    QString m_lastPhotoPath;
    GstElement *m_pipeline = nullptr;
    GstElement *m_valve = nullptr;  // GUI thread only; the streaming thread gets its own pointer
    // Bumped on every teardown: late messages and render jobs of an old pipeline are ignored. Atomic
    // because the streaming and render threads compare it.
    std::atomic<quint64> m_generation{0};
    std::atomic<bool> m_stillPending{false};
    QTimer m_startTimeout;
    QTimer m_stillTimeout;
    // Recovery from a wedged camera (see restartCameraService()): WirePlumber is restarted at most once per run.
    bool m_serviceRestarted = false;
    bool m_restartingService = false;
    QString m_recoveryRole;           // the camera that was selected, to select it again afterwards
    QProcess *m_restartProcess = nullptr;
    QTimer m_recoveryTimer;           // polls for the camera nodes after the restart
    QElapsedTimer m_recoveryClock;
};
