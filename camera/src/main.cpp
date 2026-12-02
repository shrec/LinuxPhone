#include <QGuiApplication>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTranslator>
#include <gst/gst.h>

int main(int argc, char *argv[])
{
    // qml6glsink hands its frames to Qt Quick as GL textures: the scene graph must run on OpenGL.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("revive-camera"));
    QGuiApplication::setDesktopFileName(QStringLiteral("revive-camera"));
    gst_init(nullptr, nullptr);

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
