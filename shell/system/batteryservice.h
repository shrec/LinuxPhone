#pragma once
#include <memory>
#include <QObject>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then Battery.percent etc. The stable API of the battery capability;
// where the numbers come from is the backend's business (device profile, battery.backend).
//
// The full state is polled every 10 s, and at once when the charger is plugged or unplugged (the
// charger's online flag is polled every 2 s, which is cheap).
class BatteryService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Battery)
    QML_SINGLETON
    Q_PROPERTY(bool available READ available NOTIFY changed)            // a readable battery exists
    Q_PROPERTY(int percent READ percent NOTIFY changed)                 // 0-100, -1 when unknown
    Q_PROPERTY(bool charging READ charging NOTIFY changed)              // charger connected (charging or full on power)
    Q_PROPERTY(bool full READ full NOTIFY changed)                      // the battery reports "Full"
    Q_PROPERTY(bool present READ present NOTIFY changed)                // a battery is inserted
    Q_PROPERTY(double temperatureC READ temperatureC NOTIFY changed)    // degrees Celsius, NaN when unknown
public:
    explicit BatteryService(QObject *parent = nullptr);
    ~BatteryService() override;

    bool available() const { return m_percent >= 0; }
    int percent() const { return m_percent; }
    bool charging() const { return m_charging; }
    bool full() const { return m_full; }
    bool present() const { return m_present; }
    double temperatureC() const { return m_temperatureC; }

signals:
    void changed();

private:
    void pollBattery();
    void pollCharger();

    std::unique_ptr<BatteryBackend> m_backend;
    int m_percent = -1;
    bool m_charging = false;
    bool m_full = false;
    bool m_present = false;
    double m_temperatureC;
    bool m_chargerOnline = false;
    QTimer m_batteryTimer;
    QTimer m_chargerTimer;
};
