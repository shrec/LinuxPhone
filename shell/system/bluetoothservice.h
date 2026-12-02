#pragma once
#include <memory>
#include <QAbstractListModel>
#include <QList>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then Bluetooth.powered, Bluetooth.startDiscovery() ... The stable API of the
// Bluetooth capability; where the state comes from is the backend's business (BlueZ over the system D-Bus by
// default). The singleton is also the list model of the known and found devices, with the roles address, name,
// icon, paired, connected, trusted and rssi: `ListView { model: Bluetooth }`. Paired devices come first, then
// the others, each group by name.
//
// Every request is asynchronous; a failure ends up in lastError and never blocks. Pairing needs the user: the
// pairing agent asks through confirmationRequested and waits for confirmPairing.
class BluetoothService : public QAbstractListModel {
    Q_OBJECT
    QML_NAMED_ELEMENT(Bluetooth)
    QML_SINGLETON
    Q_PROPERTY(bool available READ available NOTIFY changed)              // a controller exists (also while off)
    Q_PROPERTY(bool powered READ powered NOTIFY changed)
    Q_PROPERTY(bool discovering READ discovering NOTIFY changed)
    Q_PROPERTY(QString connectedName READ connectedName NOTIFY changed)  // first connected device, "" when none
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)  // "" when the last request went through
public:
    enum Role { AddressRole = Qt::UserRole + 1, NameRole, IconRole, PairedRole, ConnectedRole, TrustedRole, RssiRole };

    // The backend the device profile / environment selects (createBluetoothBackend).
    explicit BluetoothService(QObject *parent = nullptr);
    // A given backend, for tests.
    explicit BluetoothService(std::unique_ptr<BluetoothBackend> backend, QObject *parent = nullptr);
    ~BluetoothService() override;

    bool available() const { return m_available; }
    bool powered() const { return m_powered; }
    bool discovering() const { return m_discovering; }
    QString connectedName() const { return m_connectedName; }
    QString lastError() const { return m_lastError; }

    // How long startDiscovery() scans before it stops itself; 30 s unless a test sets it shorter.
    int discoveryTimeoutMs() const { return m_discoveryTimer.interval(); }
    void setDiscoveryTimeoutMs(int ms) { m_discoveryTimer.setInterval(ms); }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void setPowered(bool on);
    // Scans for devices; stops itself after discoveryTimeoutMs() (30 s). Calling it again restarts that time.
    Q_INVOKABLE void startDiscovery();
    Q_INVOKABLE void stopDiscovery();
    // All of them take the device address (the "address" role).
    Q_INVOKABLE void pair(const QString &address);
    Q_INVOKABLE void connectTo(const QString &address);
    Q_INVOKABLE void disconnectFrom(const QString &address);
    Q_INVOKABLE void forget(const QString &address);
    // The user's answer to confirmationRequested: true = "yes, the numbers match" / allow.
    Q_INVOKABLE void confirmPairing(const QString &address, bool accept);

signals:
    void changed();
    void lastErrorChanged();
    // The pairing agent asks the user: passkey >= 0 is the number to compare with the other device, -1 asks
    // only for permission. Answer with confirmPairing(address, accept); it is void after 30 s.
    void confirmationRequested(const QString &address, const QString &name, int passkey);
    // The request for this device is void (BlueZ cancelled it, or it timed out): close the dialog.
    void confirmationCancelled(const QString &address);

private:
    void onState(const BluetoothState &state);
    void setDevices(const QList<BluetoothDevice> &devices);
    void setLastError(const QString &error);

    std::unique_ptr<BluetoothBackend> m_backend;
    bool m_available = false;
    bool m_powered = false;
    bool m_discovering = false;
    QString m_connectedName;
    QString m_lastError;
    QList<BluetoothDevice> m_devices;  // sorted
    QTimer m_discoveryTimer;
};
