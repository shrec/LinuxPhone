#pragma once
#include <memory>
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then Orientation.orientation, Orientation.rotation ... The stable API of
// the accelerometer: how the device is held, and the screen rotation that follows from it. Where the
// numbers come from is the backend's business (device profile, orientation.backend; the default is
// iio-sensor-proxy over the system D-Bus).
//
// The sensor is only claimed while `active` is true, so it sleeps when nobody listens. What the screen
// does with the orientation is policy and stays in the shell (Main.qml): it sets `active` while rotation
// is unlocked and passes `rotation` to Display.setRotation().
class OrientationService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Orientation)
    QML_SINGLETON
    Q_PROPERTY(bool available READ available NOTIFY changed)          // the device has an accelerometer
    Q_PROPERTY(QString orientation READ orientation NOTIFY changed)   // "normal", "left-up", "right-up", "bottom-up", "" unknown
    Q_PROPERTY(int rotation READ rotation NOTIFY changed)             // screen rotation 0/90/180/270 for it, -1 = keep the current one
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)  // claim the accelerometer
    Q_PROPERTY(bool locked READ locked WRITE setLocked NOTIFY lockedChanged)  // user preference, kept in QSettings; default true
public:
    explicit OrientationService(QObject *parent = nullptr);
    ~OrientationService() override;

    bool available() const { return m_available; }
    QString orientation() const { return m_orientation; }
    int rotation() const { return m_rotation; }
    bool active() const { return m_active; }
    bool locked() const { return m_locked; }

    // Claims (true) or releases (false) the accelerometer.
    void setActive(bool active);
    // Rotation lock: true (the default) keeps the screen in portrait. Saved in QSettings (revive/shell,
    // rotationLocked). The service only stores it; Main.qml applies it.
    void setLocked(bool locked);

signals:
    void changed();
    void activeChanged();
    void lockedChanged();

private:
    void onState(const OrientationState &state);

    std::unique_ptr<OrientationBackend> m_backend;
    bool m_allowBottomUp = false;
    bool m_available = false;
    QString m_orientation;
    int m_rotation = -1;
    bool m_active = false;
    bool m_locked = true;
};
