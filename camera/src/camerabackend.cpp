#include "camerabackend.h"

#include <QCoreApplication>
#include <QDir>
#include <QMetaObject>
#include <QProcess>
#include <QQuickWindow>
#include <QRunnable>
#include <QSaveFile>

using CameraUtil::CameraInfo;

namespace {

// What the GStreamer callbacks need: the backend, the pipeline generation they belong to, and the
// still branch's valve (an element of that pipeline, so the streaming thread never asks the backend).
struct CallbackData {
    CameraBackend *self;
    quint64 generation;
    GstElement *pipeline;  // only compared, never dereferenced
    GstElement *valve;     // not owned
};

QString propString(const GstStructure *s, const char *key)
{
    const GValue *v = gst_structure_get_value(s, key);
    if (!v)
        return QString();
    if (G_VALUE_HOLDS_STRING(v))
        return QString::fromUtf8(g_value_get_string(v));
    QString result;
    GValue str = G_VALUE_INIT;
    g_value_init(&str, G_TYPE_STRING);
    if (g_value_transform(v, &str) && g_value_get_string(&str))
        result = QString::fromUtf8(g_value_get_string(&str));
    g_value_unset(&str);
    return result;
}

GstBusSyncReply onBusMessage(GstBus *, GstMessage *msg, gpointer user)
{
    auto *d = static_cast<CallbackData *>(user);
    if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
        GError *err = nullptr;
        gchar *dbg = nullptr;
        gst_message_parse_error(msg, &err, &dbg);
        const QString message = QString::fromUtf8(err ? err->message : "");
        const QString debug = QString::fromUtf8(dbg ? dbg : "");
        g_clear_error(&err);
        g_free(dbg);
        QMetaObject::invokeMethod(d->self, [self = d->self, gen = d->generation, message, debug] {
            self->onBusError(gen, message, debug);
        }, Qt::QueuedConnection);
    } else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_EOS) {
        QMetaObject::invokeMethod(d->self, [self = d->self, gen = d->generation] {
            self->onBusError(gen, QStringLiteral("camera disconnected (end of stream)"), QString());
        }, Qt::QueuedConnection);
    }
    gst_message_unref(msg);
    return GST_BUS_DROP;
}

GstPadProbeReturn onFirstFrameProbe(GstPad *, GstPadProbeInfo *, gpointer user)
{
    auto *d = static_cast<CallbackData *>(user);
    QMetaObject::invokeMethod(d->self, [self = d->self, gen = d->generation] { self->onFirstFrame(gen); },
                              Qt::QueuedConnection);
    return GST_PAD_PROBE_REMOVE;
}

// After the valve is opened for a still: take the first encoded JPEG, close the valve again.
// Runs on a streaming thread: only the atomics of the backend and CallbackData are touched here.
GstPadProbeReturn onJpegProbe(GstPad *, GstPadProbeInfo *info, gpointer user)
{
    auto *d = static_cast<CallbackData *>(user);
    GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    if (!buffer || d->generation != d->self->generation() || !d->self->stillPending().exchange(false))
        return GST_PAD_PROBE_DROP;
    g_object_set(d->valve, "drop", TRUE, nullptr);
    QByteArray jpeg;  // stays empty when the buffer cannot be mapped: reported as a failed still
    GstMapInfo map;
    if (gst_buffer_map(buffer, &map, GST_MAP_READ)) {
        jpeg = QByteArray(reinterpret_cast<const char *>(map.data), qsizetype(map.size));
        gst_buffer_unmap(buffer, &map);
    }
    QMetaObject::invokeMethod(d->self, [self = d->self, gen = d->generation, jpeg] {
        self->onStillEncoded(gen, jpeg);
    }, Qt::QueuedConnection);
    return GST_PAD_PROBE_DROP;
}

// qml6glsink wants its state change on the Qt Quick render thread, where its GL context lives. The job
// can run after the pipeline was torn down (quick camera switch, retry, app in the background), so it
// carries the generation it was queued for and never brings an old pipeline back to PLAYING.
class SetPlaying : public QRunnable
{
public:
    SetPlaying(const CameraBackend *backend, GstElement *pipeline, quint64 generation)
        : m_backend(backend), m_pipeline(GST_ELEMENT(gst_object_ref(pipeline))), m_generation(generation)
    {
    }
    ~SetPlaying() override { gst_object_unref(m_pipeline); }
    void run() override
    {
        if (m_backend->generation() != m_generation)
            return;
        gst_element_set_state(m_pipeline, GST_STATE_PLAYING);
        // teardown() may have run while the state change was in progress: stop the pipeline again, so
        // the last reference (this job's) is never dropped on a PLAYING pipeline.
        if (m_backend->generation() != m_generation)
            gst_element_set_state(m_pipeline, GST_STATE_NULL);
    }

private:
    const CameraBackend *m_backend;  // render jobs are deleted with the window, before the backend
    GstElement *m_pipeline;
    quint64 m_generation;
};

}  // namespace

CameraBackend::CameraBackend(QObject *parent)
    : QObject(parent)
{
    // Stop the stream while the window and the scene graph still exist: a quit from SIGTERM/SIGINT/SIGHUP
    // (see main.cpp) takes the same path as closing the window, instead of relying on the destructor, which
    // runs after the render thread is gone. A client that vanishes with the stream running wedges libcamera.
    if (QCoreApplication::instance())
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] { teardown(); });
    m_recoveryTimer.setSingleShot(true);
    m_recoveryTimer.setInterval(500);
    connect(&m_recoveryTimer, &QTimer::timeout, this, &CameraBackend::pollCamerasAfterRestart);
    m_startTimeout.setSingleShot(true);
    m_startTimeout.setInterval(10000);
    connect(&m_startTimeout, &QTimer::timeout, this, [this] {
        if (m_state == Starting)
            fail(tr("The camera did not deliver any pictures."));
    });
    m_stillTimeout.setSingleShot(true);
    m_stillTimeout.setInterval(4000);
    connect(&m_stillTimeout, &QTimer::timeout, this, [this] {
        // Whatever went wrong (no frame, an unmappable buffer), a still that is still wanted ends here:
        // the shutter must never stay disabled.
        if (m_capturing) {
            m_stillPending = false;
            if (m_valve)
                g_object_set(m_valve, "drop", TRUE, nullptr);
            setCapturing(false);
            emit photoFailed(tr("The picture could not be taken. Try again."));
        }
    });
    m_lastPhotoPath = CameraUtil::latestPhoto(QDir(CameraUtil::picturesDir()));
}

CameraBackend::~CameraBackend()
{
    teardown();
}

QString CameraBackend::cameraLabel() const
{
    if (m_cameraIndex < 0 || m_cameraIndex >= m_cameras.size())
        return QString();
    return CameraUtil::cameraLabel(m_cameras.at(m_cameraIndex), m_cameraIndex);
}

QUrl CameraBackend::lastPhoto() const
{
    return m_lastPhotoPath.isEmpty() ? QUrl() : QUrl::fromLocalFile(m_lastPhotoPath);
}

void CameraBackend::setVideoItem(QQuickItem *item)
{
    if (m_videoItem == item)
        return;
    m_videoItem = item;
    emit videoItemChanged();
    startPipeline();
}

void CameraBackend::setForeground(bool foreground)
{
    if (m_foreground == foreground)
        return;
    m_foreground = foreground;
    emit foregroundChanged();
    if (foreground) {
        startPipeline();
    } else {
        teardown();
        if (m_state != Error)
            setState(Idle);
    }
}

void CameraBackend::switchCamera()
{
    if (m_cameras.size() < 2)
        return;
    m_cameraIndex = CameraUtil::nextCameraIndex(m_cameraIndex, int(m_cameras.size()));
    m_fixedSize = true;
    emit camerasChanged();
    startPipeline();
}

void CameraBackend::retry()
{
    m_cameras.clear();
    m_fixedSize = true;
    startPipeline();
}

void CameraBackend::reportFatal(const QString &message)
{
    teardown();
    setState(Error, message);
}

void CameraBackend::enumerateCameras()
{
    m_cameras.clear();
    m_cameraIndex = 0;
    QList<CameraInfo> found;
    GstDeviceMonitor *monitor = gst_device_monitor_new();
    gst_device_monitor_add_filter(monitor, "Video/Source", nullptr);
    if (gst_device_monitor_start(monitor)) {
        GList *devices = gst_device_monitor_get_devices(monitor);
        int index = 0;
        for (GList *l = devices; l; l = l->next) {
            GstDevice *device = GST_DEVICE(l->data);
            GstStructure *props = gst_device_get_properties(device);
            if (!props)
                continue;
            CameraInfo info;
            // Only PipeWire nodes have these; the libcamera provider's devices are skipped.
            info.target = propString(props, "object.serial");
            if (info.target.isEmpty())
                info.target = propString(props, "node.name");
            info.location = propString(props, "api.libcamera.location");
            info.rotation = CameraUtil::normalizeRotation(propString(props, "api.libcamera.rotation").toInt());
            gst_structure_free(props);
            if (info.target.isEmpty())
                continue;
            gchar *display = gst_device_get_display_name(device);
            info.name = QString::fromUtf8(display ? display : "");
            g_free(display);
            info.index = index++;
            found.append(info);
        }
        g_list_free_full(devices, gst_object_unref);
        gst_device_monitor_stop(monitor);
    }
    gst_object_unref(monitor);
    m_cameras = CameraUtil::orderCameras(found);
    emit camerasChanged();
}

bool CameraBackend::buildPipeline(const CameraInfo &camera, bool fixedSize, QString *error)
{
    const auto make = [error](const char *factory) -> GstElement * {
        GstElement *e = gst_element_factory_make(factory, nullptr);
        if (!e && error->isEmpty())
            *error = QStringLiteral("no element \"%1\": a GStreamer plugin is not installed "
                                    "(gstreamer1.0-pipewire, -plugins-base, -plugins-good, -qt6)")
                     .arg(QLatin1String(factory));
        return e;
    };
    GstElement *pipeline = gst_pipeline_new("camera");
    GstElement *src = make("pipewiresrc");
    GstElement *capsfilter = make("capsfilter");
    GstElement *convert = make("videoconvert");
    GstElement *tee = make("tee");
    GstElement *viewQueue = make("queue");
    GstElement *upload = make("glupload");
    GstElement *sink = make("qml6glsink");
    GstElement *stillQueue = make("queue");
    GstElement *valve = make("valve");
    GstElement *stillFlip = make("videoflip");
    GstElement *stillConvert = make("videoconvert");
    GstElement *jpegenc = make("jpegenc");
    GstElement *fake = make("fakesink");
    const QList<GstElement *> all = {src, capsfilter, convert, tee, viewQueue, upload, sink, stillQueue,
                                     valve, stillFlip, stillConvert, jpegenc, fake};
    for (GstElement *e : all) {
        if (!e) {
            for (GstElement *created : all)
                if (created)
                    gst_object_unref(created);
            gst_object_unref(pipeline);
            return false;
        }
    }

    // pipewiresrc takes the camera's object.serial or node.name as target-object (older versions: path).
    const char *targetProperty =
        g_object_class_find_property(G_OBJECT_GET_CLASS(src), "target-object") ? "target-object" : "path";
    g_object_set(src, targetProperty, camera.target.toUtf8().constData(), nullptr);
    // 4:3 at 1152x864, a mode PipeWire's camera node really offers (1280x960 is not in its EnumFormat list);
    // measured 29.9 fps on the Mi A2. It fills a portrait screen better than 16:9. Do not go higher: 1600x1200
    // once left the CSI link busy until WirePlumber restarted.
    GstCaps *caps = gst_caps_from_string(fixedSize ? "video/x-raw,width=1152,height=864" : "video/x-raw");
    g_object_set(capsfilter, "caps", caps, nullptr);
    gst_caps_unref(caps);
    // The viewfinder never holds back the camera: a slow frame is dropped, not queued.
    g_object_set(viewQueue, "max-size-buffers", 2, "max-size-bytes", 0, "max-size-time", G_GUINT64_CONSTANT(0),
                 "leaky", 2, nullptr);
    g_object_set(stillQueue, "max-size-buffers", 1, "max-size-bytes", 0, "max-size-time", G_GUINT64_CONSTANT(0),
                 "leaky", 2, nullptr);
    g_object_set(valve, "drop", TRUE, nullptr);
    g_object_set(stillFlip, "video-direction", CameraUtil::videoFlipMethod(camera.rotation), nullptr);
    g_object_set(jpegenc, "quality", 92, nullptr);
    g_object_set(fake, "sync", FALSE, "async", FALSE, nullptr);
    g_object_set(sink, "widget", m_videoItem.data(), nullptr);

    for (GstElement *e : all)
        gst_bin_add(GST_BIN(pipeline), e);  // the pipeline owns them now
    // The viewfinder is rotated by the QML item (GPU); the still is rotated here, after the valve, so the
    // CPU only pays for it once per photo.
    const bool linked = gst_element_link_many(src, capsfilter, convert, tee, nullptr)
        && gst_element_link_many(tee, viewQueue, upload, sink, nullptr)
        && gst_element_link_many(tee, stillQueue, valve, stillFlip, stillConvert, jpegenc, fake, nullptr);
    if (!linked) {
        *error = QStringLiteral("could not link the camera pipeline elements");
        gst_object_unref(pipeline);
        return false;
    }

    m_pipeline = pipeline;
    m_valve = valve;
    // These callbacks live as long as the pipeline: freed with the bus handler and the probes. They run on
    // GStreamer's threads, so they get everything they need here and never read the backend's members
    // (except the atomics): the valve is an element inside this pipeline, which outlives its own probes.
    const auto data = [this, valve] { return new CallbackData{this, m_generation, m_pipeline, valve}; };
    GstBus *bus = gst_element_get_bus(pipeline);
    gst_bus_set_sync_handler(bus, onBusMessage, data(), [](gpointer p) { delete static_cast<CallbackData *>(p); });
    gst_object_unref(bus);
    GstPad *convertSrc = gst_element_get_static_pad(convert, "src");
    gst_pad_add_probe(convertSrc, GST_PAD_PROBE_TYPE_BUFFER, onFirstFrameProbe, data(),
                      [](gpointer p) { delete static_cast<CallbackData *>(p); });
    gst_object_unref(convertSrc);
    GstPad *jpegSrc = gst_element_get_static_pad(jpegenc, "src");
    gst_pad_add_probe(jpegSrc, GST_PAD_PROBE_TYPE_BUFFER, onJpegProbe, data(),
                      [](gpointer p) { delete static_cast<CallbackData *>(p); });
    gst_object_unref(jpegSrc);
    return true;
}

void CameraBackend::startPipeline()
{
    // WirePlumber is restarting: pollCamerasAfterRestart() starts the pipeline when the cameras are back.
    if (m_restartingService)
        return;
    teardown();
    if (!m_foreground || !m_videoItem) {
        if (m_state != Error)
            setState(Idle);
        return;
    }
    setState(Starting);
    if (m_cameras.isEmpty())
        enumerateCameras();
    if (m_cameras.isEmpty()) {
        fail(tr("No camera found. Check that PipeWire is running and the camera is connected."));
        return;
    }
    QQuickWindow *window = m_videoItem->window();
    if (!window) {
        fail(tr("The viewfinder has no window to draw in."));
        return;
    }
    QString error;
    if (!buildPipeline(m_cameras.at(m_cameraIndex), m_fixedSize, &error)) {
        fail(CameraUtil::readableError(error, QString()));
        return;
    }
    m_startTimeout.start();
    window->scheduleRenderJob(new SetPlaying(this, m_pipeline, m_generation), QQuickWindow::BeforeSynchronizingStage);
    window->update();
}

void CameraBackend::teardown()
{
    m_startTimeout.stop();
    m_stillTimeout.stop();
    ++m_generation;
    m_stillPending = false;
    setCapturing(false);
    if (!m_pipeline)
        return;
    GstElement *pipeline = m_pipeline;
    m_pipeline = nullptr;
    m_valve = nullptr;
    GstBus *bus = gst_element_get_bus(pipeline);
    gst_bus_set_sync_handler(bus, nullptr, nullptr, nullptr);
    gst_object_unref(bus);
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
}

void CameraBackend::fail(const QString &message)
{
    teardown();
    setState(Error, message);
}

// A camera client that vanished without stopping its stream (SIGKILL, a crash) leaves libcamera's CSI link
// busy, and every later start fails with a format error until WirePlumber is restarted. Restart it, wait
// for the camera nodes to come back, then start again. Only ever once per app start: m_serviceRestarted is
// set here and never cleared, so a second failure ends in the error page with Retry.
void CameraBackend::restartCameraService()
{
    m_serviceRestarted = true;
    teardown();
    m_recoveryRole = m_cameraIndex >= 0 && m_cameraIndex < m_cameras.size() ? m_cameras.at(m_cameraIndex).role
                                                                             : QString();
    // The restarted WirePlumber gives the camera nodes new object.serials: the old targets are stale.
    m_cameras.clear();
    m_cameraIndex = 0;
    m_restartingService = true;
    emit camerasChanged();
    emit stateChanged();  // restartingService changed; the state stays Starting
    qWarning("revive-camera: format negotiation failed twice, restarting WirePlumber");

    auto *process = new QProcess(this);
    process->setProcessChannelMode(QProcess::MergedChannels);
    m_restartProcess = process;
    // Called once, from finished or from a failed start (a crash emits both, a failed start only the error).
    const auto done = [this, process] {
        if (m_restartProcess != process)
            return;
        m_restartProcess = nullptr;
        const QByteArray output = process->readAll().trimmed();
        if (process->error() == QProcess::FailedToStart || process->exitStatus() != QProcess::NormalExit
            || process->exitCode() != 0)
            qWarning("revive-camera: restarting WirePlumber failed (exit code %d, %s): %s", process->exitCode(),
                     qPrintable(process->errorString()), output.constData());
        process->deleteLater();
        // Whether it worked or not, look for the cameras and try once more: the worst case is the error page.
        m_recoveryClock.start();
        m_recoveryTimer.start();
    };
    connect(process, &QProcess::finished, this, done);
    connect(process, &QProcess::errorOccurred, this, [done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            done();
    });
    // A systemctl that hangs must not leave "Restarting..." on the screen for ever.
    QTimer::singleShot(15000, process, [process] {
        if (process->state() != QProcess::NotRunning)
            process->kill();
    });
    process->start(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("restart"),
                                                 QStringLiteral("wireplumber")});
}

// Every 500 ms after the restart (up to 10 s): are the camera nodes back? Then start the viewfinder again.
void CameraBackend::pollCamerasAfterRestart()
{
    if (!m_restartingService)
        return;
    enumerateCameras();
    if (m_cameras.isEmpty() && m_recoveryClock.elapsed() < 10000) {
        m_recoveryTimer.start();
        return;
    }
    // Back to the camera the user had selected (enumerateCameras() starts at 0).
    for (qsizetype i = 0; i < m_cameras.size(); ++i) {
        if (m_cameras.at(i).role == m_recoveryRole)
            m_cameraIndex = int(i);
    }
    m_restartingService = false;
    m_fixedSize = true;  // the 4:3 mode again; the plain fallback is still there if it is refused
    emit camerasChanged();
    emit stateChanged();
    startPipeline();  // no cameras after 10 s: "No camera found", with Retry
}

void CameraBackend::setState(State state, const QString &errorText)
{
    if (m_state == state && m_errorText == errorText)
        return;
    m_state = state;
    m_errorText = state == Error ? errorText : QString();
    emit stateChanged();
}

void CameraBackend::setCapturing(bool capturing)
{
    if (m_capturing == capturing)
        return;
    m_capturing = capturing;
    emit capturingChanged();
}

void CameraBackend::onBusError(quint64 generation, const QString &message, const QString &debug)
{
    if (generation != m_generation)
        return;
    // Asked for 1152x864 and the camera cannot do it: once more with whatever it offers. PipeWire's camera
    // node reports that as "no more input formats" rather than "not negotiated".
    if (m_fixedSize && CameraUtil::isFormatError(message, debug)) {
        m_fixedSize = false;
        startPipeline();
        return;
    }
    // Still a format error with the plain fallback: a camera client that was killed mid-stream can leave the
    // CSI link busy, which only a WirePlumber restart clears. Once per app start.
    if (CameraUtil::shouldRestartCameraService(message, debug, m_fixedSize, m_serviceRestarted)) {
        restartCameraService();
        return;
    }
    fail(CameraUtil::readableError(message, debug));
}

void CameraBackend::onFirstFrame(quint64 generation)
{
    if (generation != m_generation)
        return;
    m_startTimeout.stop();
    setState(Running);
}

void CameraBackend::takePhoto()
{
    if (m_state != Running || !m_valve || m_capturing)
        return;
    setCapturing(true);
    m_stillPending = true;
    m_stillTimeout.start();
    g_object_set(m_valve, "drop", FALSE, nullptr);
}

void CameraBackend::onStillEncoded(quint64 generation, const QByteArray &jpeg)
{
    if (generation != m_generation)
        return;
    // The 4 s timeout already reported a failure and cleared m_capturing: a JPEG that shows up late is dropped,
    // so the user never sees "failed" followed by "saved".
    if (!m_capturing)
        return;
    m_stillTimeout.stop();
    setCapturing(false);
    if (jpeg.isEmpty()) {  // the probe could not map the encoded buffer
        emit photoFailed(tr("The picture could not be taken. Try again."));
        return;
    }
    savePhoto(jpeg);
}

void CameraBackend::savePhoto(const QByteArray &jpeg)
{
    QDir dir(CameraUtil::picturesDir());
    if (!dir.mkpath(QStringLiteral("."))) {
        emit photoFailed(tr("Cannot create the folder %1.").arg(dir.path()));
        return;
    }
    const QString path = CameraUtil::uniquePhotoPath(dir, QDateTime::currentDateTime());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(jpeg) != jpeg.size() || !file.commit()) {
        emit photoFailed(tr("Could not save the picture: %1").arg(file.errorString()));
        return;
    }
    m_lastPhotoPath = path;
    emit lastPhotoChanged();
    emit photoSaved(path);
}

void CameraBackend::openLastPhoto()
{
    if (!m_lastPhotoPath.isEmpty())
        QProcess::startDetached(QStringLiteral("xdg-open"), {m_lastPhotoPath});
}
