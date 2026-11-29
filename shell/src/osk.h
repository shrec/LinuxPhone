#pragma once
#include <QObject>
#include <QtQml/qqmlregistration.h>

// The on-screen keyboard (phosh-osk-stevia) on the session bus: sm.puri.OSK0 at /sm/puri/OSK0.
// The shell only ever hides it, when going home: the app behind the launcher may still hold a
// focused text field, so the keyboard would stay up over the launcher. Showing it again is left to
// the keyboard itself (it appears on the next text-input focus).
class Osk : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    explicit Osk(QObject *parent = nullptr) : QObject(parent) {}

    // Fire and forget: SetVisible(false). Nothing happens (and nothing is logged above debug) when
    // the keyboard service is not running.
    Q_INVOKABLE void hide();
};
