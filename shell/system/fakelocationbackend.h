#pragma once
#include <QString>
#include <QStringList>
#include "backend.h"

// A Location backend without a receiver: for the unit tests (tst_location) and for machines without
// ModemManager (REVIVE_LOCATION_BACKEND=fake, see createLocationBackend in modemlocationbackend.cpp).
// Header-only and Qt6::Core only, so it lives in revive_system_core. Every request is applied at once and the
// new state is pushed from inside the call; nothing is asynchronous, so a test needs no event loop.
//
// Like the real thing it reports no fix while the GNSS engine is off, and it keeps the wish across the
// modem going away and coming back.
class FakeLocationBackend : public LocationBackend {
public:
    QString id() const override { return QStringLiteral("fake"); }

    void start(std::function<void(const LocationState &state)> onState, std::function<void(const QString &error)> onError) override
    {
        m_onState = std::move(onState);
        m_onError = std::move(onError);
        publish();
    }

    void setEnabled(bool on) override
    {
        calls.append(QStringLiteral("setEnabled:") + QString::number(on ? 1 : 0));
        m_wanted = on;
        m_failed = false;
        if (on && m_available && !failNextWith.isEmpty()) {
            const QString error = failNextWith;
            failNextWith.clear();
            m_failed = true;
            if (m_onError)
                m_onError(QStringLiteral("setup: ") + error);
        }
        publish();
    }

    // ---- test hooks ----

    // Every request the front class made, in order, e.g. "setEnabled:1".
    QStringList calls;
    // When not empty, the next request that turns the receiver on fails with this text (and the text is cleared).
    QString failNextWith;

    // The GNSS engine as the "modem" has it: on only while it is there, wanted and not refused.
    bool gnssOn() const { return m_available && m_wanted && !m_failed; }
    // The modem appears (a wanted engine is switched on at once) or goes away.
    void setAvailable(bool available)
    {
        m_available = available;
        m_failed = false;
        publish();
    }
    // The receiver reports a position, or none (`fix.valid == false`); it only reaches the front class while on.
    void simulateReading(const LocationReading &reading)
    {
        m_reading = reading;
        publish();
    }
    // A canned open-sky reading, for a machine without ModemManager.
    void populateSample()
    {
        LocationReading r;
        r.fix.valid = true;
        r.fix.latitude = 41.7151;
        r.fix.longitude = 44.8271;
        r.fix.altitude = 450.0;
        r.fix.accuracy = 8.0;
        r.fix.time = QDateTime::currentDateTimeUtc();
        r.satellitesInUse = 9;
        r.satellitesInView = 14;
        m_reading = r;
        publish();
    }

private:
    void publish()
    {
        if (!m_onState)
            return;
        LocationState state;
        state.available = m_available;
        if (gnssOn())
            state.reading = m_reading;
        m_onState(state);
    }

    std::function<void(const LocationState &)> m_onState;
    std::function<void(const QString &)> m_onError;
    bool m_available = true;
    bool m_wanted = false;
    bool m_failed = false;
    LocationReading m_reading;
};
