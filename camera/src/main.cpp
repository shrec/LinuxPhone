#include <QGuiApplication>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTranslator>
#include <gst/gst.h>

#ifdef Q_OS_UNIX
#include <QSocketNotifier>

#include <csignal>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace {

int g_signalPipe[2] = {-1, -1};  // self-pipe: the handler writes, a QSocketNotifier reads in the event loop

// Async-signal-safe: saves errno and does one write() on a non-blocking pipe, nothing else.
void onSignal(int signalNumber)
{
    const int savedErrno = errno;
    const char byte = static_cast<char>(signalNumber);
    const ssize_t written = write(g_signalPipe[1], &byte, 1);
    (void)written;  // a full pipe means a quit is already pending
    errno = savedErrno;
}

bool setUpSignalPipe()
{
    if (pipe(g_signalPipe) != 0)
        return false;
    for (const int fd : g_signalPipe) {
        fcntl(fd, F_SETFD, fcntl(fd, F_GETFD) | FD_CLOEXEC);  // systemctl and friends must not inherit it
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    }
    return true;
}

void installSignalHandlers()
{
    if (g_signalPipe[1] < 0)
        return;
    struct sigaction action;
    sigemptyset(&action.sa_mask);
    action.sa_handler = onSignal;
    action.sa_flags = SA_RESTART | SA_RESETHAND;  // a second signal kills a quit that hangs
    for (const int signalNumber : {SIGTERM, SIGINT, SIGHUP})
        sigaction(signalNumber, &action, nullptr);
}

}  // namespace
#endif

int main(int argc, char *argv[])
{
    // qml6glsink hands its frames to Qt Quick as GL textures: the scene graph must run on OpenGL.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("revive-camera"));
    QGuiApplication::setDesktopFileName(QStringLiteral("revive-camera"));
    gst_init(nullptr, nullptr);

#ifdef Q_OS_UNIX
    // SIGTERM, SIGINT and SIGHUP quit through the event loop, so CameraBackend stops the pipeline (aboutToQuit,
    // then its destructor). A camera client that dies with the stream running leaves libcamera's CSI link busy
    // until WirePlumber restarts. The notifier exists before the handlers are installed.
    if (setUpSignalPipe())
        QObject::connect(new QSocketNotifier(g_signalPipe[0], QSocketNotifier::Read, &app),
                         &QSocketNotifier::activated, &app, [] {
                             char buffer[16];
                             while (read(g_signalPipe[0], buffer, sizeof buffer) > 0) {
                             }
                             QCoreApplication::quit();
                         });
    installSignalHandlers();
#endif

    // Loading the plugin registers the GstGLQt6VideoItem QML type (module org.freedesktop.gstreamer.Qt6GLVideoItem)
    // that VideoSurface.qml imports. If the plugin is missing the QML still loads, and Main.qml shows the
    // error with a Retry button.
    if (GstElement *probe = gst_element_factory_make("qml6glsink", nullptr))
        gst_object_unref(probe);

    // The Georgian texts come from i18n/revive-camera_ka.ts (compiled into the executable).
    QTranslator translator;
    if (translator.load(QLocale(), QStringLiteral("revive-camera"), QStringLiteral("_"), QStringLiteral(":/i18n")))
        app.installTranslator(&translator);

    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("Revive.Camera", "Main");
    const int code = app.exec();
    return code;
}
