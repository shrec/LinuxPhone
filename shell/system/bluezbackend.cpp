#include "bluezbackend.h"
#include <memory>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDebug>
#include <QMap>
#include <QVariant>
#include "fakebluetoothbackend.h"
#include "linuxbackends.h"

static const int kCallTimeoutMs = 5000;
static const int kConnectTimeoutMs = 30000;
static const int kPairTimeoutMs = 120000;  // includes the user's confirmation
static const int kBackstopMs = 60000;

static const char kBluezService[] = "org.bluez";
static const char kBluezRoot[] = "/org/bluez";
static const char kAgentPath[] = "/revive/bluez_agent";
static const char kAgentCapability[] = "DisplayYesNo";  // NoInputNoOutput would make BlueZ use Just Works
static const char kAgentManagerIface[] = "org.bluez.AgentManager1";
static const char kAdapterIface[] = "org.bluez.Adapter1";
static const char kDeviceIface[] = "org.bluez.Device1";
static const char kPropertiesIface[] = "org.freedesktop.DBus.Properties";
static const char kObjectManagerIface[] = "org.freedesktop.DBus.ObjectManager";
static const char kRejectedError[] = "org.bluez.Error.Rejected";
static const char kCanceledError[] = "org.bluez.Error.Canceled";

// BlueZ is not running (yet), or the agent is already registered: not worth an error text.
static bool isBenign(const QString &errorName)
{
    const QString name = errorName.section('.', -1);
    return name == QLatin1String("ServiceUnknown") || name == QLatin1String("NameHasNoOwner")
           || name == QLatin1String("AlreadyExists");
}

// "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF" -> "AA:BB:CC:DD:EE:FF"; "" for any other path.
static QString addressFromPath(const QString &path)
{
    const QString leaf = path.section('/', -1);
    if (!leaf.startsWith(QLatin1String("dev_")))
        return QString();
    return leaf.mid(4).replace(QLatin1Char('_'), QLatin1Char(':'));
}

// Fills `d` from Device1 properties (all of them, or only the changed ones) and the invalidated names.
static void applyDeviceProps(BluetoothDevice &d, const QVariantMap &props, const QStringList &invalidated = QStringList())
{
    if (props.contains(QStringLiteral("Address")))
        d.address = props.value(QStringLiteral("Address")).toString();
    const QString alias = props.value(QStringLiteral("Alias")).toString();
    if (!alias.isEmpty())
        d.name = alias;
    else if (d.name.isEmpty() && props.contains(QStringLiteral("Name")))
        d.name = props.value(QStringLiteral("Name")).toString();
    if (props.contains(QStringLiteral("Icon")))
        d.icon = props.value(QStringLiteral("Icon")).toString();
    if (props.contains(QStringLiteral("Paired")))
        d.paired = props.value(QStringLiteral("Paired")).toBool();
    if (props.contains(QStringLiteral("Connected")))
        d.connected = props.value(QStringLiteral("Connected")).toBool();
    if (props.contains(QStringLiteral("Trusted")))
        d.trusted = props.value(QStringLiteral("Trusted")).toBool();
    if (props.contains(QStringLiteral("RSSI")))
        d.rssi = props.value(QStringLiteral("RSSI")).toInt();
    if (invalidated.contains(QStringLiteral("RSSI")))
        d.rssi = 0;  // BlueZ drops RSSI when the device is no longer seen
    if (invalidated.contains(QStringLiteral("Icon")))
        d.icon.clear();
    if (d.name.isEmpty())
        d.name = d.address;
}

// ---- agent ----

BluezAgent::BluezAgent(QObject *parent) : QObject(parent) {}

BluetoothDevice BluezAgent::lookup(const QString &path) const
{
    BluetoothDevice d = m_lookup ? m_lookup(path) : BluetoothDevice();
    if (d.address.isEmpty())
        d.address = addressFromPath(path);
    if (d.name.isEmpty())
        d.name = d.address;
    return d;
}

void BluezAgent::Release()
{
    // BlueZ unregisters the agent: nothing it asked can still be answered.
    dropAll();
}

QString BluezAgent::RequestPinCode(const QDBusObjectPath &)
{
    sendErrorReply(QString::fromLatin1(kRejectedError), QStringLiteral("PIN entry is not supported"));
    return QString();
}

void BluezAgent::DisplayPinCode(const QDBusObjectPath &, const QString &)
{
    sendErrorReply(QString::fromLatin1(kRejectedError), QStringLiteral("PIN pairing is not supported"));
}

uint BluezAgent::RequestPasskey(const QDBusObjectPath &)
{
    sendErrorReply(QString::fromLatin1(kRejectedError), QStringLiteral("passkey entry is not supported"));
    return 0;
}

void BluezAgent::DisplayPasskey(const QDBusObjectPath &, uint, ushort)
{
    sendErrorReply(QString::fromLatin1(kRejectedError), QStringLiteral("passkey pairing is not supported"));
}

void BluezAgent::RequestConfirmation(const QDBusObjectPath &device, uint passkey)
{
    request(device.path(), static_cast<int>(passkey));
}

void BluezAgent::RequestAuthorization(const QDBusObjectPath &device)
{
    request(device.path(), -1);
}

void BluezAgent::AuthorizeService(const QDBusObjectPath &device, const QString &)
{
    const BluetoothDevice d = lookup(device.path());
    if (d.paired && d.trusted)
        return;  // empty reply: allowed
    sendErrorReply(QString::fromLatin1(kRejectedError), QStringLiteral("device is not paired and trusted"));
}

// BlueZ gives up on what it asked (the other side went away, pairing was cancelled): void every waiting request.
void BluezAgent::Cancel()
{
    const QStringList addresses = m_pending.keys();
    for (const QString &address : addresses) {
        finish(address, false, QString::fromLatin1(kCanceledError), QStringLiteral("cancelled by BlueZ"));
        emit confirmationCancelled(address);
    }
}

// The reply is delayed: setDelayedReply keeps QtDBus from answering when the slot returns, the stored
// message is answered by finish() once the user (answer), BlueZ (Cancel) or the timeout decides.
void BluezAgent::request(const QString &path, int passkey)
{
    const BluetoothDevice d = lookup(path);
    if (d.address.isEmpty()) {
        sendErrorReply(QString::fromLatin1(kRejectedError), QStringLiteral("unknown device"));
        return;
    }
    setDelayedReply(true);
    if (m_pending.contains(d.address))
        finish(d.address, false, QString::fromLatin1(kRejectedError), QStringLiteral("superseded by a new request"));

    Pending p;
    p.message = message();
    p.timer = new QTimer(this);
    p.timer->setSingleShot(true);
    p.timer->setInterval(m_timeoutMs);
    const QString address = d.address;
    connect(p.timer, &QTimer::timeout, this, [this, address]() {
        finish(address, false, QString::fromLatin1(kRejectedError), QStringLiteral("timed out"));
        emit confirmationCancelled(address);
    });
    m_pending.insert(address, p);
    p.timer->start();
    emit confirmationRequested(address, d.name, passkey);
}

void BluezAgent::finish(const QString &address, bool accept, const QString &errorName, const QString &errorText)
{
    const auto it = m_pending.find(address);
    if (it == m_pending.end())
        return;
    const Pending p = it.value();
    m_pending.erase(it);
    p.timer->stop();
    p.timer->deleteLater();
    const QDBusMessage reply = accept ? p.message.createReply() : p.message.createErrorReply(errorName, errorText);
    QDBusConnection::systemBus().send(reply);
}

bool BluezAgent::answer(const QString &address, bool accept)
{
    if (!m_pending.contains(address))
        return false;
    if (accept)
        emit accepted(address);
    finish(address, accept, QString::fromLatin1(kRejectedError), QStringLiteral("rejected by the user"));
    return true;
}

void BluezAgent::dropAll()
{
    const QStringList addresses = m_pending.keys();
    for (const QString &address : addresses) {
        const Pending p = m_pending.take(address);
        p.timer->stop();
        p.timer->deleteLater();
        emit confirmationCancelled(address);
    }
}

// ---- backend ----

BluezBluetoothBackend::BluezBluetoothBackend(QObject *parent) : QObject(parent)
{
    m_backstop.setInterval(kBackstopMs);
    connect(&m_backstop, &QTimer::timeout, this, &BluezBluetoothBackend::refresh);
    m_agent = new BluezAgent(this);
    m_agent->setLookup([this](const QString &path) { return m_devices.value(path); });
    connect(m_agent, &BluezAgent::confirmationRequested, this,
            [this](const QString &address, const QString &name, int passkey) {
                if (m_handlers.onConfirmationRequested)
                    m_handlers.onConfirmationRequested(address, name, passkey);
            });
    connect(m_agent, &BluezAgent::confirmationCancelled, this, [this](const QString &address) {
        if (m_handlers.onConfirmationCancelled)
            m_handlers.onConfirmationCancelled(address);
    });
    // The pairing ends seconds after the user's yes; if it fails, the address must not stay marked for trust.
    connect(m_agent, &BluezAgent::accepted, this, [this](const QString &address) {
        m_trustAfterPair.insert(address);
        QTimer::singleShot(60000, this, [this, address] { m_trustAfterPair.remove(address); });
    });
}

void BluezBluetoothBackend::start(const BluetoothHandlers &handlers)
{
    if (m_started)
        return;
    m_started = true;
    m_handlers = handlers;

    QDBusConnection bus = QDBusConnection::systemBus();
    if (bus.isConnected()) {
        bus.registerObject(QString::fromLatin1(kAgentPath), m_agent, QDBusConnection::ExportAllSlots);
        bus.connect(QString::fromLatin1(kBluezService), QString(), QString::fromLatin1(kPropertiesIface),
                    QStringLiteral("PropertiesChanged"), this, SLOT(onBluezSignal(QDBusMessage)));
        bus.connect(QString::fromLatin1(kBluezService), QString(), QString::fromLatin1(kObjectManagerIface),
                    QStringLiteral("InterfacesAdded"), this, SLOT(onBluezSignal(QDBusMessage)));
        bus.connect(QString::fromLatin1(kBluezService), QString(), QString::fromLatin1(kObjectManagerIface),
                    QStringLiteral("InterfacesRemoved"), this, SLOT(onBluezSignal(QDBusMessage)));

        // bluetoothd (re)appears on the bus: its agent registration is gone, register again.
        m_watcher = new QDBusServiceWatcher(QString::fromLatin1(kBluezService), bus,
                                            QDBusServiceWatcher::WatchForOwnerChange, this);
        connect(m_watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
                [this](const QString &, const QString &, const QString &newOwner) {
                    if (newOwner.isEmpty()) {
                        clearState();
                        return;
                    }
                    registerAgent();
                    refresh();
                });
    }
    m_backstop.start();
    registerAgent();
    refresh();
}

void BluezBluetoothBackend::setError(const QString &error)
{
    if (m_handlers.onError)
        m_handlers.onError(error);
}

// One asynchronous call; a failure goes to the error handler as "what: org.bluez.Error.Name" (nothing is
// reported for a `quiet` call), then done(ok) runs either way.
void BluezBluetoothBackend::asyncCall(const QDBusMessage &message, int timeoutMs, const QString &what, bool quiet,
                                      std::function<void(bool ok)> done)
{
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        if (!quiet)
            setError(what + QStringLiteral(": no system bus"));
        if (done)
            done(false);
        return;
    }
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(message, timeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, what, quiet, done](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusMessage reply = w->reply();
        const bool ok = reply.type() == QDBusMessage::ReplyMessage;
        if (!ok && !quiet)
            setError(what + QStringLiteral(": ") + reply.errorName());
        if (done)
            done(ok);
    });
}

void BluezBluetoothBackend::registerAgent()
{
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kBluezService), QString::fromLatin1(kBluezRoot),
                                                      QString::fromLatin1(kAgentManagerIface),
                                                      QStringLiteral("RegisterAgent"));
    msg << QVariant::fromValue(QDBusObjectPath(QString::fromLatin1(kAgentPath))) << QString::fromLatin1(kAgentCapability);
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected())
        return;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusMessage reply = w->reply();
        const bool ok = reply.type() == QDBusMessage::ReplyMessage;
        if (!ok && !isBenign(reply.errorName())) {
            setError(QStringLiteral("agent: ") + reply.errorName());
            return;
        }
        if (!ok && reply.errorName().section('.', -1) != QLatin1String("AlreadyExists"))
            return;  // BlueZ is not there: the owner change registers again
        QDBusMessage def = QDBusMessage::createMethodCall(QString::fromLatin1(kBluezService),
                                                          QString::fromLatin1(kBluezRoot),
                                                          QString::fromLatin1(kAgentManagerIface),
                                                          QStringLiteral("RequestDefaultAgent"));
        def << QVariant::fromValue(QDBusObjectPath(QString::fromLatin1(kAgentPath)));
        asyncCall(def, kCallTimeoutMs, QStringLiteral("agent"), false, nullptr);
    });
}

void BluezBluetoothBackend::refresh()
{
    if (!m_started)
        return;
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        clearState();
        return;
    }
    if (m_busy) {
        m_again = true;
        return;
    }
    m_busy = true;
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kBluezService), QStringLiteral("/"),
                                                      QString::fromLatin1(kObjectManagerIface),
                                                      QStringLiteral("GetManagedObjects"));
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        onManagedObjects(w->reply());
        m_busy = false;
        if (m_again) {
            m_again = false;
            refresh();
        }
    });
}

// The whole picture in one reply: the first adapter (by path) and the devices below it.
void BluezBluetoothBackend::onManagedObjects(const QDBusMessage &reply)
{
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        // A failed read (a NoReply while bluetoothd is busy pairing) keeps the last picture and any pending
        // pairing question; only bluetoothd leaving the bus (the service watcher) clears everything.
        if (reply.type() == QDBusMessage::ErrorMessage && !isBenign(reply.errorName()))
            setError(QStringLiteral("bluetooth: ") + reply.errorName());
        return;
    }
    const QDBusArgument arg = reply.arguments().at(0).value<QDBusArgument>();
    if (arg.currentType() != QDBusArgument::MapType) {
        clearState();
        return;
    }

    QMap<QString, QVariantMap> adapters;  // adapter path -> properties
    QMap<QString, QVariantMap> devices;   // device path -> properties
    arg.beginMap();
    while (!arg.atEnd()) {
        QDBusObjectPath path;
        arg.beginMapEntry();
        arg >> path;
        arg.beginMap();
        while (!arg.atEnd()) {
            QString iface;
            QVariantMap props;
            arg.beginMapEntry();
            arg >> iface >> props;
            arg.endMapEntry();
            if (iface == QLatin1String(kAdapterIface))
                adapters.insert(path.path(), props);
            else if (iface == QLatin1String(kDeviceIface))
                devices.insert(path.path(), props);
        }
        arg.endMap();
        arg.endMapEntry();
    }
    arg.endMap();

    m_devices.clear();
    if (adapters.isEmpty()) {
        m_adapterPath.clear();
        m_powered = false;
        m_discovering = false;
        publish();
        return;
    }
    m_adapterPath = adapters.firstKey();
    m_powered = adapters.first().value(QStringLiteral("Powered")).toBool();
    m_discovering = adapters.first().value(QStringLiteral("Discovering")).toBool();
    for (auto it = devices.constBegin(); it != devices.constEnd(); ++it) {
        if (!underAdapter(it.key()))
            continue;
        BluetoothDevice d;
        applyDeviceProps(d, it.value());
        if (d.address.isEmpty())
            d.address = addressFromPath(it.key());
        if (d.name.isEmpty())
            d.name = d.address;
        m_devices.insert(it.key(), d);
    }
    publish();
    const QStringList paths = m_devices.keys();
    for (const QString &path : paths)
        maybeTrust(path);
}

bool BluezBluetoothBackend::underAdapter(const QString &path) const
{
    return !m_adapterPath.isEmpty() && path.startsWith(m_adapterPath + QLatin1Char('/'));
}

// Live updates: only the changed property or object is applied; an adapter that appears or goes away is
// handled by reading everything again.
void BluezBluetoothBackend::onBluezSignal(const QDBusMessage &message)
{
    const QString member = message.member();
    const QList<QVariant> args = message.arguments();
    const QString path = message.path();

    if (member == QLatin1String("PropertiesChanged") && args.size() >= 2) {
        const QString iface = args.at(0).toString();
        const QVariantMap changed = qdbus_cast<QVariantMap>(args.at(1));
        const QStringList invalidated = args.size() > 2 ? qdbus_cast<QStringList>(args.at(2)) : QStringList();
        if (iface == QLatin1String(kAdapterIface)) {
            if (m_adapterPath.isEmpty()) {
                refresh();
            } else if (path == m_adapterPath) {
                if (changed.contains(QStringLiteral("Powered")))
                    m_powered = changed.value(QStringLiteral("Powered")).toBool();
                if (changed.contains(QStringLiteral("Discovering")))
                    m_discovering = changed.value(QStringLiteral("Discovering")).toBool();
                publish();
            }
        } else if (iface == QLatin1String(kDeviceIface) && underAdapter(path)) {
            auto it = m_devices.find(path);
            if (it == m_devices.end()) {
                refresh();  // a device we have not been told about
                return;
            }
            applyDeviceProps(it.value(), changed, invalidated);
            publish();
            maybeTrust(path);
        }
    } else if (member == QLatin1String("InterfacesAdded") && args.size() >= 2) {
        const QString added = qdbus_cast<QDBusObjectPath>(args.at(0)).path();
        const QDBusArgument arg = args.at(1).value<QDBusArgument>();
        bool adapterAdded = false;
        bool deviceAdded = false;
        QVariantMap deviceProps;
        if (arg.currentType() == QDBusArgument::MapType) {
            arg.beginMap();
            while (!arg.atEnd()) {
                QString iface;
                QVariantMap props;
                arg.beginMapEntry();
                arg >> iface >> props;
                arg.endMapEntry();
                if (iface == QLatin1String(kAdapterIface)) {
                    adapterAdded = true;
                } else if (iface == QLatin1String(kDeviceIface)) {
                    deviceAdded = true;
                    deviceProps = props;
                }
            }
            arg.endMap();
        }
        if (adapterAdded) {
            refresh();
        } else if (deviceAdded && underAdapter(added)) {
            BluetoothDevice d;
            applyDeviceProps(d, deviceProps);
            if (d.address.isEmpty())
                d.address = addressFromPath(added);
            if (d.name.isEmpty())
                d.name = d.address;
            m_devices.insert(added, d);
            publish();
            maybeTrust(added);
        }
    } else if (member == QLatin1String("InterfacesRemoved") && args.size() >= 2) {
        const QString removed = qdbus_cast<QDBusObjectPath>(args.at(0)).path();
        const QStringList ifaces = qdbus_cast<QStringList>(args.at(1));
        if (ifaces.contains(QLatin1String(kAdapterIface)) && removed == m_adapterPath) {
            refresh();  // another adapter may be there, or none
        } else if (ifaces.contains(QLatin1String(kDeviceIface)) && m_devices.remove(removed) > 0) {
            publish();
        }
    }
}

void BluezBluetoothBackend::clearState()
{
    m_agent->dropAll();
    m_adapterPath.clear();
    m_powered = false;
    m_discovering = false;
    m_devices.clear();
    publish();
}

void BluezBluetoothBackend::publish()
{
    if (!m_handlers.onState)
        return;
    BluetoothState state;
    state.available = !m_adapterPath.isEmpty();
    state.powered = m_powered;
    state.discovering = m_discovering;
    state.devices = m_devices.values();
    m_handlers.onState(state);
}

QString BluezBluetoothBackend::devicePath(const QString &address) const
{
    for (auto it = m_devices.constBegin(); it != m_devices.constEnd(); ++it) {
        if (it.value().address == address)
            return it.key();
    }
    return QString();
}

QDBusMessage BluezBluetoothBackend::deviceCall(const QString &path, const char *method) const
{
    return QDBusMessage::createMethodCall(QString::fromLatin1(kBluezService), path, QString::fromLatin1(kDeviceIface),
                                          QString::fromLatin1(method));
}

// After a pairing the user accepted (here or from the other device) the device becomes trusted, so it may
// connect again and use its services without asking.
void BluezBluetoothBackend::maybeTrust(const QString &path)
{
    const auto it = m_devices.constFind(path);
    if (it == m_devices.constEnd() || !it->paired || it->trusted || !m_trustAfterPair.contains(it->address))
        return;
    m_trustAfterPair.remove(it->address);
    trust(path);
}

void BluezBluetoothBackend::trust(const QString &path)
{
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kBluezService), path,
                                                      QString::fromLatin1(kPropertiesIface), QStringLiteral("Set"));
    msg << QString::fromLatin1(kDeviceIface) << QStringLiteral("Trusted") << QVariant::fromValue(QDBusVariant(true));
    asyncCall(msg, kCallTimeoutMs, QStringLiteral("trust"), false, nullptr);
}

void BluezBluetoothBackend::setPowered(bool on)
{
    if (m_adapterPath.isEmpty()) {
        setError(QStringLiteral("power: bluetooth unavailable"));
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kBluezService), m_adapterPath,
                                                      QString::fromLatin1(kPropertiesIface), QStringLiteral("Set"));
    msg << QString::fromLatin1(kAdapterIface) << QStringLiteral("Powered") << QVariant::fromValue(QDBusVariant(on));
    asyncCall(msg, kCallTimeoutMs, QStringLiteral("power"), false, nullptr);
}

void BluezBluetoothBackend::startDiscovery()
{
    if (m_adapterPath.isEmpty()) {
        setError(QStringLiteral("discovery: bluetooth unavailable"));
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kBluezService), m_adapterPath,
                                                      QString::fromLatin1(kAdapterIface), QStringLiteral("StartDiscovery"));
    asyncCall(msg, kCallTimeoutMs, QStringLiteral("discovery"), false, nullptr);
}

void BluezBluetoothBackend::stopDiscovery()
{
    if (m_adapterPath.isEmpty())
        return;
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kBluezService), m_adapterPath,
                                                      QString::fromLatin1(kAdapterIface), QStringLiteral("StopDiscovery"));
    // "No discovery started" is what the 30 s timer gets when the scan already ended: not an error.
    asyncCall(msg, kCallTimeoutMs, QStringLiteral("discovery"), true, nullptr);
}

void BluezBluetoothBackend::pair(const QString &address)
{
    const QString path = devicePath(address);
    if (path.isEmpty()) {
        setError(QStringLiteral("pair: unknown device"));
        return;
    }
    asyncCall(deviceCall(path, "Pair"), kPairTimeoutMs, QStringLiteral("pair"), false, [this, path](bool ok) {
        if (ok)
            trust(path);
    });
}

void BluezBluetoothBackend::connectTo(const QString &address)
{
    const QString path = devicePath(address);
    if (path.isEmpty()) {
        setError(QStringLiteral("connect: unknown device"));
        return;
    }
    asyncCall(deviceCall(path, "Connect"), kConnectTimeoutMs, QStringLiteral("connect"), false, nullptr);
}

void BluezBluetoothBackend::disconnectFrom(const QString &address)
{
    const QString path = devicePath(address);
    if (path.isEmpty()) {
        setError(QStringLiteral("disconnect: unknown device"));
        return;
    }
    asyncCall(deviceCall(path, "Disconnect"), kCallTimeoutMs, QStringLiteral("disconnect"), false, nullptr);
}

void BluezBluetoothBackend::forget(const QString &address)
{
    const QString path = devicePath(address);
    if (path.isEmpty() || m_adapterPath.isEmpty()) {
        setError(QStringLiteral("forget: unknown device"));
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kBluezService), m_adapterPath,
                                                      QString::fromLatin1(kAdapterIface), QStringLiteral("RemoveDevice"));
    msg << QVariant::fromValue(QDBusObjectPath(path));
    asyncCall(msg, kCallTimeoutMs, QStringLiteral("forget"), false, nullptr);
}

void BluezBluetoothBackend::confirmPairing(const QString &address, bool accept)
{
    if (!m_agent->answer(address, accept))
        setError(QStringLiteral("confirm: no pairing request for this device"));
}

// ---- factory ----

// The Bluetooth backend is picked by $REVIVE_BLUETOOTH_BACKEND ("bluez", the default, or "fake": a canned
// controller for machines without BlueZ). It has no device.json key yet.
std::unique_ptr<BluetoothBackend> createBluetoothBackend()
{
    const QString id = qEnvironmentVariable("REVIVE_BLUETOOTH_BACKEND");
    if (id == QLatin1String("fake")) {
        auto fake = std::make_unique<FakeBluetoothBackend>();
        fake->populateSample();
        return fake;
    }
    if (!id.isEmpty() && id != QLatin1String("bluez"))
        qWarning() << "unknown bluetooth backend" << id << "- using bluez";
    return std::make_unique<BluezBluetoothBackend>();
}
