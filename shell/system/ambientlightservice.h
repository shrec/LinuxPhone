#pragma once
#include <memory>
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then AmbientLight.available, AmbientLight.lux ... The stable API of the
// ambient light sensor: how bright it is around the phone. Where the number comes from is the backend's
// business (device profile, ambientLight.backend; the default is iio-sensor-proxy over the system D-Bus).
//
// The sensor is only claimed while `active` is true, so it sleeps when nobody listens. What the screen
// does with the light is policy and stays in the shell (Main.qml): it sets `active` while automatic
// brightness is on and the screen is lit, and follows brightnessForLux(lux).
class AmbientLightService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(AmbientLight)
    QML_SINGLETON
    Q_PROPERTY(bool available READ available NOTIFY changed)          // the device has a light sensor
    Q_PROPERTY(double lux READ lux NOTIFY changed)                    // illuminance in lux, -1 when unknown (also while not claimed)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)  // claim the light sensor
    Q_PROPERTY(bool autoBrightness READ autoBrightness WRITE setAutoBrightness NOTIFY autoBrightnessChanged)  // user preference, kept in QSettings
public:
    explicit AmbientLightService(QObject *parent = nullptr);
    ~AmbientLightService() override;

    bool available() const { return m_available; }
    double lux() const { return m_lux; }
    bool active() const { return m_active; }
    bool autoBrightness() const { return m_autoSet ? m_auto : m_available; }

    // Claims (true) or releases (false) the light sensor.
    void setActive(bool active);
    // Automatic brightness on or off. Saved in QSettings (revive/shell, autoBrightness). Until the user
    // chose, it follows `available` (on when the device has a light sensor). The service only stores it;
    // Main.qml applies it.
    void setAutoBrightness(bool on);

    // The pure mapping of autobrightness.h for QML: backlight percent (1-100) for a lux value, and
    // whether `target` is far enough from `current` to move the screen (the smoothing threshold).
    Q_INVOKABLE int brightnessForLux(double lux) const;
    Q_INVOKABLE bool shouldChangeBrightness(int currentPercent, int targetPercent) const;

signals:
    void changed();
    void activeChanged();
    void autoBrightnessChanged();

private:
    void onState(const AmbientLightState &state);

    std::unique_ptr<AmbientLightBackend> m_backend;
    bool m_available = false;
    double m_lux = -1.0;
    bool m_active = false;
    bool m_autoSet = false;  // the user has chosen (QSettings has the key)
    bool m_auto = false;
};
