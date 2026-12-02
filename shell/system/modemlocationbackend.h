#pragma once
#include <functional>
#include <memory>
#include <QDBusMessage>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantMap>
#include "backend.h"

// The location backend "modemmanager": the GNSS receiver of the modem through ModemManager on the system D-Bus
// (org.freedesktop.ModemManager1.Modem.Location). Linux only, part of revive_system_linux. Every call is an
// asynchronous QDBusPendingCall; nothing waits for a reply.
//
// - Reading: one GetManagedObjects finds the first modem with a Location interface (Capabilities, Enabled,
//   SignalsLocation, Location); after that PropertiesChanged of that interface updates the cache live (the
//   modem emits it once a second while it signals locations). InterfacesAdded / InterfacesRemoved and the
//   service owner changing read everything again (debounced); a 30 s timer only catches a missed signal.
// - Switching: setEnabled(true) calls Location.Setup(enabled sources | gps-raw | gps-nmea, signal_location =
//   true), setEnabled(false) the same without the two GPS bits. Other sources (3gpp-lac-ci ...) stay as
//   they are. A refused Setup (polkit, modem busy) is reported once through onError and not retried until the
//   next setEnabled or until the modem comes back. The "on" wish is applied whenever the modem is seen without
//   the GPS sources; "off" is only sent after an explicit setEnabled(false), so a shell that never turned
//   location on never touches the receiver (another client such as geoclue may be using it).
// - Data: the gps-raw dictionary (latitude, longitude, altitude, utc-time) and the gps-nmea sentences are
//   parsed by locationparse.h and merged; nothing is reported while the wish is off.
class ModemLocationBackend : public QObject, public LocationBackend {
    Q_OBJECT
public:
    explicit ModemLocationBackend(QObject *parent = nullptr);
    QString id() const override { return QStringLiteral("modemmanager"); }
    void start(std::function<void(const LocationState &state)> onState, std::function<void(const QString &error)> onError) override;
    void setEnabled(bool on) override;

private slots:
    void onModemManagerSignal(const QDBusMessage &message);
    void onPropertiesChanged(const QDBusMessage &message);

private:
    void refresh();
    void onManagedObjects(const QDBusMessage &reply);
    void applyProperties(const QVariantMap &props);
    void clearModem();
    void reconcile();
    void sendSetup(quint32 sources, bool signalLocation);
    void publish();
    void reportError(const QString &error);

    std::function<void(const LocationState &)> m_onState;
    std::function<void(const QString &)> m_onError;
    QTimer m_pollTimer;
    QTimer m_debounce;
    bool m_started = false;
    bool m_busy = false;       // a GetManagedObjects is in flight
    bool m_again = false;

    QString m_modemPath;       // "" without a modem that has the Location interface
    quint32 m_capabilities = 0;
    quint32 m_enabledSources = 0;
    bool m_signalsLocation = false;
    LocationFix m_raw;         // the latest gps-raw fix (valid == false without one)
    QString m_nmea;            // the latest gps-nmea sentences

    bool m_wanted = false;         // the user's wish
    bool m_disablePending = false; // an explicit "off" is still to be sent
    bool m_setupInFlight = false;
    bool m_setupFailed = false;    // the last Setup was refused: wait for a new wish or a new modem
    bool m_setupSent = false;      // Setup went through for the current wish: only a change by somebody else repeats it
};

// $REVIVE_LOCATION_BACKEND: "" or "modemmanager" (ModemManager over the system bus; modemlocationbackend.cpp),
// or "fake" (a canned receiver for machines without ModemManager). There is no device.json key for it yet.
std::unique_ptr<LocationBackend> createLocationBackend();
