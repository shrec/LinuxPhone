import org.freedesktop.gstreamer.Qt6GLVideoItem 1.0

// The item qml6glsink draws into (GstGLQt6VideoItem; GstGLVideoItem is the Qt 5 qmlglsink name). Kept out of
// the app's QML module and loaded by a Loader in Main.qml: when the plugin (gstreamer1.0-qt6) is missing this
// import fails, and Main.qml shows that as an error message. It letterboxes by itself (force-aspect-ratio),
// so a picture of another shape than its box gets black bars.
GstGLQt6VideoItem {
}
