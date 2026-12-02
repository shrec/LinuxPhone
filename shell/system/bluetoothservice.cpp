#include "bluetoothservice.h"
#include <algorithm>
#include "backends.h"
#include "linuxbackends.h"

static const int kDiscoveryTimeoutMs = 30000;

template <typename T>
static bool assign(T &field, const T &value)
{
    if (field == value)
        return false;
    field = value;
    return true;
}

// Paired devices first, then the others; inside a group by name (case-insensitive), the address breaks ties.
static bool deviceLess(const BluetoothDevice &a, const BluetoothDevice &b)
{
    if (a.paired != b.paired)
        return a.paired;
    const int byName = QString::compare(a.name, b.name, Qt::CaseInsensitive);
    if (byName != 0)
        return byName < 0;
    return a.address < b.address;
}

BluetoothService::BluetoothService(QObject *parent) : BluetoothService(createBluetoothBackend(), parent) {}

BluetoothService::BluetoothService(std::unique_ptr<BluetoothBackend> backend, QObject *parent)
    : QAbstractListModel(parent), m_backend(std::move(backend))
{
    m_discoveryTimer.setSingleShot(true);
    m_discoveryTimer.setInterval(kDiscoveryTimeoutMs);
    connect(&m_discoveryTimer, &QTimer::timeout, this, [this]() { m_backend->stopDiscovery(); });

    BluetoothHandlers handlers;
    handlers.onState = [this](const BluetoothState &state) { onState(state); };
    handlers.onError = [this](const QString &error) { setLastError(error); };
    handlers.onConfirmationRequested = [this](const QString &address, const QString &name, int passkey) {
        emit confirmationRequested(address, name, passkey);
    };
    handlers.onConfirmationCancelled = [this](const QString &address) { emit confirmationCancelled(address); };
    m_backend->start(handlers);
}

BluetoothService::~BluetoothService()
{
    if (m_discoveryTimer.isActive())
        m_backend->stopDiscovery();  // do not leave the radio scanning
}

int BluetoothService::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_devices.size());
}

QVariant BluetoothService::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_devices.size())
        return QVariant();
    const BluetoothDevice &d = m_devices.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case NameRole: return d.name;
    case AddressRole: return d.address;
    case IconRole: return d.icon;
    case PairedRole: return d.paired;
    case ConnectedRole: return d.connected;
    case TrustedRole: return d.trusted;
    case RssiRole: return d.rssi;
    default: return QVariant();
    }
}

QHash<int, QByteArray> BluetoothService::roleNames() const
{
    return {{AddressRole, "address"},
            {NameRole, "name"},
            {IconRole, "icon"},
            {PairedRole, "paired"},
            {ConnectedRole, "connected"},
            {TrustedRole, "trusted"},
            {RssiRole, "rssi"}};
}

void BluetoothService::setLastError(const QString &error)
{
    if (assign(m_lastError, error))
        emit lastErrorChanged();
}

void BluetoothService::onState(const BluetoothState &state)
{
    bool diff = false;
    diff |= assign(m_available, state.available);
    diff |= assign(m_powered, state.powered);
    const bool wasDiscovering = m_discovering;
    diff |= assign(m_discovering, state.discovering);
    if (wasDiscovering && !state.discovering)
        m_discoveryTimer.stop();  // it ended by itself, nothing left to stop

    QList<BluetoothDevice> devices = state.devices;
    std::sort(devices.begin(), devices.end(), deviceLess);
    QString connectedName;
    for (const BluetoothDevice &d : std::as_const(devices)) {
        if (d.connected) {
            connectedName = d.name;
            break;
        }
    }
    diff |= assign(m_connectedName, connectedName);
    setDevices(devices);
    if (diff)
        emit changed();
}

// A new or vanished device, or a different sorted order, rebuilds the list. With the same devices in the
// same order only the row values change (a signal strength moving must not make the list jump).
void BluetoothService::setDevices(const QList<BluetoothDevice> &devices)
{
    bool sameOrder = m_devices.size() == devices.size();
    for (qsizetype i = 0; sameOrder && i < devices.size(); ++i) {
        if (m_devices.at(i).address != devices.at(i).address)
            sameOrder = false;
    }

    if (!sameOrder) {
        beginResetModel();
        m_devices = devices;
        endResetModel();
        return;
    }
    if (m_devices != devices) {
        m_devices = devices;
        emit dataChanged(index(0), index(static_cast<int>(m_devices.size()) - 1));
    }
}

void BluetoothService::setPowered(bool on)
{
    setLastError(QString());
    m_backend->setPowered(on);
}

void BluetoothService::startDiscovery()
{
    setLastError(QString());
    if (!m_available) {
        setLastError(QStringLiteral("discovery: bluetooth unavailable"));
        return;
    }
    m_discoveryTimer.start();  // restarts a running countdown
    if (!m_discovering)  // BlueZ answers InProgress to a second StartDiscovery from the same client
        m_backend->startDiscovery();
}

void BluetoothService::stopDiscovery()
{
    m_discoveryTimer.stop();
    m_backend->stopDiscovery();
}

void BluetoothService::pair(const QString &address)
{
    setLastError(QString());
    m_backend->pair(address);
}

void BluetoothService::connectTo(const QString &address)
{
    setLastError(QString());
    m_backend->connectTo(address);
}

void BluetoothService::disconnectFrom(const QString &address)
{
    setLastError(QString());
    m_backend->disconnectFrom(address);
}

void BluetoothService::forget(const QString &address)
{
    setLastError(QString());
    m_backend->forget(address);
}

void BluetoothService::confirmPairing(const QString &address, bool accept)
{
    m_backend->confirmPairing(address, accept);
}
