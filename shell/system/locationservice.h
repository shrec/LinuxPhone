#pragma once
#include <limits>
#include <memory>
#include <QDateTime>
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then Location.enabled, Location.hasFix, Location.latitude, Location.setEnabled(true) ...
// The stable API of the Location capability; where the position comes from is the backend's business
// (the GNSS receiver of the modem through ModemManager on the system D-Bus by default).
//
// Location is OFF by default (the receiver only runs while the user has it on) and the choice is remembered
// in QSettings (revive/shell, locationEnabled). The wish is handed to the backend when the service is created,
// so a modem that appears later is switched on then. While it is off nothing is kept: no coordinates, no time.
//
// Every request is asynchronous; a failure (e.g. polkit refusing ModemManager's Setup) ends up in lastError and
// never blocks.
class LocationService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Location)
    QML_SINGLETON
    Q_PROPERTY(bool available READ available NOTIFY changed)  // a modem with GPS capability exists
    Q_PROPERTY(bool enabled READ enabled NOTIFY changed)      // the user's switch (kept across restarts)
    Q_PROPERTY(bool hasFix READ hasFix NOTIFY changed)        // the position below is current
    Q_PROPERTY(double latitude READ latitude NOTIFY changed)    // degrees, NaN without a fix
    Q_PROPERTY(double longitude READ longitude NOTIFY changed)  // degrees, NaN without a fix
    Q_PROPERTY(double altitude READ altitude NOTIFY changed)    // metres, NaN when unknown
    Q_PROPERTY(double accuracy READ accuracy NOTIFY changed)    // metres (horizontal), -1 when unknown
    Q_PROPERTY(int satellitesInUse READ satellitesInUse NOTIFY changed)    // -1 when unknown
    Q_PROPERTY(int satellitesInView READ satellitesInView NOTIFY changed)  // -1 when unknown
    Q_PROPERTY(QDateTime lastFixTime READ lastFixTime NOTIFY changed)      // invalid date until the first fix
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)   // "" when the last request went through
public:
    // The backend the environment selects (createLocationBackend).
    explicit LocationService(QObject *parent = nullptr);
    // A given backend, for tests.
    explicit LocationService(std::unique_ptr<LocationBackend> backend, QObject *parent = nullptr);

    bool available() const { return m_available; }
    bool enabled() const { return m_enabled; }
    bool hasFix() const { return m_hasFix; }
    double latitude() const { return m_latitude; }
    double longitude() const { return m_longitude; }
    double altitude() const { return m_altitude; }
    double accuracy() const { return m_accuracy; }
    int satellitesInUse() const { return m_satellitesInUse; }
    int satellitesInView() const { return m_satellitesInView; }
    QDateTime lastFixTime() const { return m_lastFixTime; }
    QString lastError() const { return m_lastError; }

    // Turns location on or off and remembers it. Off drops the position at once.
    Q_INVOKABLE void setEnabled(bool on);

signals:
    void changed();
    void lastErrorChanged();

private:
    void onState(const LocationState &state);
    void setLastError(const QString &error);

    std::unique_ptr<LocationBackend> m_backend;
    bool m_available = false;
    bool m_enabled = false;
    bool m_hasFix = false;
    double m_latitude = std::numeric_limits<double>::quiet_NaN();
    double m_longitude = std::numeric_limits<double>::quiet_NaN();
    double m_altitude = std::numeric_limits<double>::quiet_NaN();
    double m_accuracy = -1.0;
    int m_satellitesInUse = -1;
    int m_satellitesInView = -1;
    QDateTime m_lastFixTime;
    QString m_lastError;
};
