#include "wifiservice.h"
#include "backends.h"
#include "linuxbackends.h"

template <typename T>
static bool assign(T &field, const T &value)
{
    if (field == value)
        return false;
    field = value;
    return true;
}

static bool sameNetwork(const Network &a, const Network &b)
{
    return a.path == b.path && a.name == b.name && a.type == b.type && a.signal100dBm == b.signal100dBm
           && a.known == b.known && a.connected == b.connected;
}

WifiService::WifiService(QObject *parent) : QAbstractListModel(parent), m_backend(createWifiBackend(systemDeviceProfile()))
{
    m_backend->start([this](const WifiState &state) { onState(state); },
                     [this](const QString &error) { setLastError(error); });
}

WifiService::~WifiService() = default;

int WifiService::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_networks.size());
}

QVariant WifiService::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_networks.size())
        return QVariant();
    const Network &n = m_networks.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case NameRole: return n.name;
    case PathRole: return n.path;
    case BarsRole: return signalBars(n.signal100dBm / 100);
    case StrengthRole: return n.signal100dBm / 100;  // dBm
    case SecuredRole: return isSecured(n.type);
    case KnownRole: return n.known;
    case ConnectedRole: return n.connected;
    default: return QVariant();
    }
}

QHash<int, QByteArray> WifiService::roleNames() const
{
    return {{NameRole, "name"},
            {PathRole, "path"},
            {BarsRole, "bars"},
            {StrengthRole, "strength"},
            {SecuredRole, "secured"},
            {KnownRole, "known"},
            {ConnectedRole, "connected"}};
}

void WifiService::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (active)
        m_backend->refresh();
    emit activeChanged();
}

void WifiService::setLastError(const QString &error)
{
    if (assign(m_lastError, error))
        emit lastErrorChanged();
}

void WifiService::onState(const WifiState &state)
{
    bool diff = false;
    diff |= assign(m_available, state.available);
    diff |= assign(m_powered, state.powered);
    diff |= assign(m_scanning, state.scanning);
    diff |= assign(m_connected, state.connected);
    diff |= assign(m_state, state.state);
    diff |= assign(m_connectedName, state.connectedName);
    diff |= assign(m_bars, state.bars);
    setNetworks(state.networks);
    if (diff)
        emit changed();
}

// A new or vanished network, a change of the connected one, or a different sorted order rebuilds the
// list. When the order is the same only the row values change, so the list does not jump while the
// user is tapping or typing a passphrase.
void WifiService::setNetworks(const QList<Network> &networks)
{
    bool sameOrder = m_networks.size() == networks.size();
    for (qsizetype i = 0; sameOrder && i < networks.size(); ++i) {
        if (m_networks.at(i).path != networks.at(i).path || m_networks.at(i).connected != networks.at(i).connected)
            sameOrder = false;
    }

    if (!sameOrder) {
        beginResetModel();
        m_networks = networks;
        endResetModel();
        return;
    }

    // Same rows in the same order: the new list is already index-aligned with the old one.
    bool differs = false;
    for (qsizetype i = 0; i < networks.size(); ++i) {
        if (!sameNetwork(m_networks.at(i), networks.at(i))) {
            differs = true;
            break;
        }
    }
    if (differs) {
        m_networks = networks;
        emit dataChanged(index(0), index(static_cast<int>(m_networks.size()) - 1));
    }
}

void WifiService::refresh()
{
    m_backend->refresh();
}

void WifiService::scan()
{
    setLastError(QString());
    m_backend->scan();
}

void WifiService::setPowered(bool on)
{
    setLastError(QString());
    m_backend->setPowered(on);
}

void WifiService::connectTo(const QString &path, const QString &passphrase)
{
    QString name;
    for (const Network &n : std::as_const(m_networks)) {
        if (n.path == path) {
            name = n.name;
            break;
        }
    }
    if (name.isEmpty()) {
        setLastError(QStringLiteral("connect: unknown network"));
        return;
    }
    if (!m_connectingName.isEmpty()) {
        setLastError(QStringLiteral("connect: busy"));
        return;
    }
    setLastError(QString());
    if (assign(m_connectingName, name))
        emit connectingNameChanged();
    m_backend->connectTo(path, passphrase, [this]() {
        if (assign(m_connectingName, QString()))
            emit connectingNameChanged();
    });
}

void WifiService::forget(const QString &path)
{
    setLastError(QString());
    m_backend->forget(path);
}
