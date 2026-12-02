#pragma once
#include <QList>
#include <QString>
#include <QStringList>
#include "backend.h"

// A Bluetooth backend without a controller: for the unit tests (tst_bluetooth) and for machines without
// BlueZ (REVIVE_BLUETOOTH_BACKEND=fake, see createBluetoothBackend in bluezbackend.cpp). Header-only and
// Qt6::Core only, so it lives in revive_system_core. Every request is applied at once and the new state is
// pushed from inside the call; nothing is asynchronous, so a test needs no event loop (except for timers).
//
// The public members and the simulate* functions are the test hooks: they stand in for the controller and
// for the pairing agent.
class FakeBluetoothBackend : public BluetoothBackend {
public:
    QString id() const override { return QStringLiteral("fake"); }

    void start(const BluetoothHandlers &handlers) override
    {
        m_handlers = handlers;
        publish();
    }

    void setPowered(bool on) override
    {
        calls.append(QStringLiteral("setPowered:") + QString::number(on ? 1 : 0));
        if (!accepts(QStringLiteral("power")))
            return;
        m_powered = on;
        if (!on)
            m_discovering = false;  // BlueZ stops discovery when the adapter goes off
        publish();
    }

    void startDiscovery() override
    {
        calls.append(QStringLiteral("startDiscovery"));
        if (!accepts(QStringLiteral("startDiscovery")))
            return;
        if (!m_powered) {
            fail(QStringLiteral("startDiscovery: org.bluez.Error.NotReady"));
            return;
        }
        m_discovering = true;
        publish();
    }

    void stopDiscovery() override
    {
        calls.append(QStringLiteral("stopDiscovery"));
        m_discovering = false;
        publish();
    }

    void pair(const QString &address) override
    {
        calls.append(QStringLiteral("pair:") + address);
        if (!accepts(QStringLiteral("pair")))
            return;
        BluetoothDevice *d = find(address);
        if (!d) {
            fail(QStringLiteral("pair: unknown device"));
            return;
        }
        d->paired = true;
        d->trusted = true;  // what the BlueZ backend does after a successful Pair()
        publish();
    }

    void connectTo(const QString &address) override
    {
        calls.append(QStringLiteral("connectTo:") + address);
        if (!accepts(QStringLiteral("connect")))
            return;
        BluetoothDevice *d = find(address);
        if (!d) {
            fail(QStringLiteral("connect: unknown device"));
            return;
        }
        d->connected = true;
        publish();
    }

    void disconnectFrom(const QString &address) override
    {
        calls.append(QStringLiteral("disconnectFrom:") + address);
        if (!accepts(QStringLiteral("disconnect")))
            return;
        BluetoothDevice *d = find(address);
        if (!d) {
            fail(QStringLiteral("disconnect: unknown device"));
            return;
        }
        d->connected = false;
        publish();
    }

    void forget(const QString &address) override
    {
        calls.append(QStringLiteral("forget:") + address);
        if (!accepts(QStringLiteral("forget")))
            return;
        if (!find(address)) {
            fail(QStringLiteral("forget: unknown device"));
            return;
        }
        removeDevice(address);
    }

    void confirmPairing(const QString &address, bool accept) override
    {
        calls.append(QStringLiteral("confirmPairing:") + address + QLatin1Char(':') + QString::number(accept ? 1 : 0));
        lastConfirmAddress = address;
        lastConfirmAccepted = accept;
        ++confirmCount;
    }

    // ---- test hooks ----

    // Every request the front class made, in order, e.g. "pair:AA:BB:CC:DD:EE:01".
    QStringList calls;
    // The latest confirmPairing(): which device and what the user answered.
    QString lastConfirmAddress;
    bool lastConfirmAccepted = false;
    int confirmCount = 0;
    // When not empty, the next request that changes something fails with this text (and the text is cleared).
    QString failNextWith;

    // The controller appears or goes away (bluetoothd stops, the adapter is removed).
    void setAvailable(bool available)
    {
        m_available = available;
        if (!available) {
            m_powered = false;
            m_discovering = false;
        }
        publish();
    }
    // The controller changes by itself (rfkill, another client, discovery ended on its own).
    void simulatePowered(bool on)
    {
        m_powered = on;
        if (!on)
            m_discovering = false;
        publish();
    }
    void simulateDiscovering(bool on)
    {
        m_discovering = on;
        publish();
    }
    // A device is found or changes (matched by address).
    void upsertDevice(const BluetoothDevice &device)
    {
        if (BluetoothDevice *d = find(device.address))
            *d = device;
        else
            m_devices.append(device);
        publish();
    }
    void removeDevice(const QString &address)
    {
        for (qsizetype i = 0; i < m_devices.size(); ++i) {
            if (m_devices.at(i).address == address) {
                m_devices.removeAt(i);
                break;
            }
        }
        publish();
    }
    // The pairing agent asks the user (passkey -1: authorization).
    void simulateConfirmationRequest(const QString &address, const QString &name, int passkey)
    {
        if (m_handlers.onConfirmationRequested)
            m_handlers.onConfirmationRequested(address, name, passkey);
    }
    // BlueZ cancels the request, or it timed out.
    void simulateConfirmationCancel(const QString &address)
    {
        if (m_handlers.onConfirmationCancelled)
            m_handlers.onConfirmationCancelled(address);
    }
    // A powered controller with a few devices, for a machine without BlueZ.
    void populateSample()
    {
        m_available = true;
        m_powered = true;
        BluetoothDevice headset;
        headset.address = QStringLiteral("AA:BB:CC:00:00:01");
        headset.name = QStringLiteral("Sample headset");
        headset.icon = QStringLiteral("audio-headset");
        headset.paired = true;
        headset.trusted = true;
        BluetoothDevice keyboard;
        keyboard.address = QStringLiteral("AA:BB:CC:00:00:02");
        keyboard.name = QStringLiteral("Sample keyboard");
        keyboard.icon = QStringLiteral("input-keyboard");
        keyboard.rssi = -60;
        m_devices = {headset, keyboard};
        publish();
    }

private:
    BluetoothDevice *find(const QString &address)
    {
        for (BluetoothDevice &d : m_devices) {
            if (d.address == address)
                return &d;
        }
        return nullptr;
    }

    void fail(const QString &error)
    {
        if (m_handlers.onError)
            m_handlers.onError(error);
    }

    // False when the request must not go through: no controller, or a failure was queued with failNextWith.
    bool accepts(const QString &what)
    {
        if (!m_available) {
            fail(what + QStringLiteral(": bluetooth unavailable"));
            return false;
        }
        if (!failNextWith.isEmpty()) {
            const QString error = failNextWith;
            failNextWith.clear();
            fail(what + QStringLiteral(": ") + error);
            return false;
        }
        return true;
    }

    void publish()
    {
        if (!m_handlers.onState)
            return;
        BluetoothState state;
        state.available = m_available;
        state.powered = m_powered;
        state.discovering = m_discovering;
        if (m_available)
            state.devices = m_devices;
        m_handlers.onState(state);
    }

    BluetoothHandlers m_handlers;
    bool m_available = true;
    bool m_powered = false;
    bool m_discovering = false;
    QList<BluetoothDevice> m_devices;
};
