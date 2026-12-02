#pragma once
#include <functional>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusServiceWatcher>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include "backend.h"

// The Bluetooth backend "bluez": BlueZ on the system D-Bus (org.bluez). Linux only, part of
// revive_system_linux. Every D-Bus call is asynchronous (QDBusPendingCallWatcher, never a QDBusInterface);
// a failure goes to the error handler and never blocks or crashes. A missing BlueZ or adapter is
// available == false, and an adapter that shows up later (bluetoothd restart) is picked up.

// The pairing agent (org.bluez.Agent1), exported on the system bus and registered as the default agent
// with capability DisplayYesNo. A RequestConfirmation / RequestAuthorization reply is delayed until
// answer() is called; Cancel(), a 30 s timeout or the user rejecting end it with an error reply. PIN and
// passkey entry are rejected (there is no UI for them), services are authorized only for paired and
// trusted devices.
class BluezAgent : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.bluez.Agent1")
public:
    explicit BluezAgent(QObject *parent = nullptr);

    // How the agent finds a device by object path (the backend's cache).
    void setLookup(std::function<BluetoothDevice(const QString &path)> lookup) { m_lookup = std::move(lookup); }
    // The user's answer: accept = empty reply, else org.bluez.Error.Rejected. False when nothing waits for
    // this device.
    bool answer(const QString &address, bool accept);
    // BlueZ went away: forget every waiting request (nobody is left to reply to).
    void dropAll();
    // 30 s unless a test needs less.
    void setTimeoutMs(int ms) { m_timeoutMs = ms; }

signals:
    void confirmationRequested(const QString &address, const QString &name, int passkey);
    void confirmationCancelled(const QString &address);
    // The user said yes to this device (the backend marks it trusted once it is paired).
    void accepted(const QString &address);

public slots:  // exported on D-Bus (QDBusConnection::ExportAllSlots): only the Agent1 methods go here
    void Release();
    QString RequestPinCode(const QDBusObjectPath &device);
    void DisplayPinCode(const QDBusObjectPath &device, const QString &pincode);
    uint RequestPasskey(const QDBusObjectPath &device);
    void DisplayPasskey(const QDBusObjectPath &device, uint passkey, ushort entered);
    void RequestConfirmation(const QDBusObjectPath &device, uint passkey);
    void RequestAuthorization(const QDBusObjectPath &device);
    void AuthorizeService(const QDBusObjectPath &device, const QString &uuid);
    void Cancel();

private:
    struct Pending {
        QDBusMessage message;
        QTimer *timer = nullptr;
    };
    void request(const QString &path, int passkey);
    void finish(const QString &address, bool accept, const QString &errorName, const QString &errorText);
    BluetoothDevice lookup(const QString &path) const;

    std::function<BluetoothDevice(const QString &)> m_lookup;
    QHash<QString, Pending> m_pending;  // device address -> the delayed call
    int m_timeoutMs = 30000;
};

class BluezBluetoothBackend : public QObject, public BluetoothBackend {
    Q_OBJECT
public:
    explicit BluezBluetoothBackend(QObject *parent = nullptr);
    QString id() const override { return QStringLiteral("bluez"); }
    void start(const BluetoothHandlers &handlers) override;
    void setPowered(bool on) override;
    void startDiscovery() override;
    void stopDiscovery() override;
    void pair(const QString &address) override;
    void connectTo(const QString &address) override;
    void disconnectFrom(const QString &address) override;
    void forget(const QString &address) override;
    void confirmPairing(const QString &address, bool accept) override;

private slots:
    void onBluezSignal(const QDBusMessage &message);

private:
    void refresh();
    void onManagedObjects(const QDBusMessage &reply);
    void asyncCall(const QDBusMessage &message, int timeoutMs, const QString &what, bool quiet,
                   std::function<void(bool ok)> done);
    void registerAgent();
    void trust(const QString &path);
    void maybeTrust(const QString &path);
    void clearState();
    void publish();
    void setError(const QString &error);
    QString devicePath(const QString &address) const;
    bool underAdapter(const QString &path) const;
    QDBusMessage deviceCall(const QString &path, const char *method) const;

    BluetoothHandlers m_handlers;
    BluezAgent *m_agent = nullptr;
    QDBusServiceWatcher *m_watcher = nullptr;
    QTimer m_backstop;  // a slow re-read that catches a missed signal
    bool m_started = false;
    bool m_busy = false;
    bool m_again = false;

    QString m_adapterPath;  // "" = no adapter
    bool m_powered = false;
    bool m_discovering = false;
    QHash<QString, BluetoothDevice> m_devices;  // object path -> device
    QSet<QString> m_trustAfterPair;             // addresses the user accepted: mark trusted once paired
};
