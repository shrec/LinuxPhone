#include "sensorsservice.h"
#include <algorithm>
#include <cmath>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDebug>

static const int kPollIntervalMs = 200;  // ~5 Hz
static const int kCallTimeoutMs = 5000;

static const char kProxyService[] = "net.hadess.SensorProxy";
static const char kProxyPath[] = "/net/hadess/SensorProxy";
static const char kProxyIface[] = "net.hadess.SensorProxy";
static const char kPropertiesIface[] = "org.freedesktop.DBus.Properties";
// A connection of its own: the proxy keeps one claim per D-Bus client, and the claim of Orientation or
// AmbientLight (on the shell's main connection) must not be released when the dashboard closes.
static const char kProxyConnection[] = "revive-sensors-proxy";

static int kindRank(const QString &kind)
{
    static const QStringList order = {QStringLiteral("accel"), QStringLiteral("gyro"), QStringLiteral("magnetometer"),
                                      QStringLiteral("proximity"), QStringLiteral("light"), QStringLiteral("voltage"),
                                      QStringLiteral("temperature")};
    const int i = order.indexOf(kind);
    return i >= 0 ? i : order.size();
}

static QString stateName(IioDeviceReader::State s)
{
    switch (s) {
    case IioDeviceReader::Ok:
        return QStringLiteral("ok");
    case IioDeviceReader::InUse:
        return QStringLiteral("inuse");
    case IioDeviceReader::NoPermission:
        return QStringLiteral("noperm");
    case IioDeviceReader::NoData:
        break;
    }
    return QStringLiteral("nodata");
}

static QVariantMap channelMap(const QString &label, const QString &unit, double value, bool valid,
                              const QString &text = QString(), bool isBool = false)
{
    QVariantMap m;
    m.insert(QStringLiteral("label"), label);
    m.insert(QStringLiteral("unit"), unit);
    // NaN would never compare equal to itself and make every poll look like a change: 0 stands for "none".
    m.insert(QStringLiteral("value"), std::isnan(value) ? 0.0 : value);
    m.insert(QStringLiteral("valid"), valid);
    m.insert(QStringLiteral("text"), !valid ? QStringLiteral("-") : (text.isEmpty() ? formatIioValue(value) : text));
    m.insert(QStringLiteral("isBool"), isBool);
    return m;
}

SensorsService::SensorsService(QObject *parent) : QAbstractListModel(parent)
{
    m_timer.setInterval(kPollIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &SensorsService::tick);
}

SensorsService::~SensorsService()
{
    setActive(false);
    if (QDBusConnection(QString::fromLatin1(kProxyConnection)).isConnected())
        QDBusConnection::disconnectFromBus(QString::fromLatin1(kProxyConnection));
}

void SensorsService::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (active) {
        rescan();
        m_timer.start();
        tick();
    } else {
        m_timer.stop();
        releaseClaims();
        for (Entry &e : m_entries)
            e.reader->stop();  // buffers off, nodes closed: the sensors sleep again
        m_proxy = ProxyState();
        m_proxyPending = false;
    }
    emit activeChanged();
}

void SensorsService::refresh()
{
    if (!m_active)
        return;
    rescan();
    tick();
}

int SensorsService::workingCount() const
{
    int n = 0;
    for (const Entry &e : m_entries) {
        if (e.shown.state == QLatin1String("ok")) {
            ++n;
        } else if (e.shown.state == QLatin1String("inuse")) {
            for (const QVariant &c : e.shown.channels) {
                if (c.toMap().value(QStringLiteral("valid")).toBool()) {
                    ++n;
                    break;
                }
            }
        }
    }
    return n;
}

int SensorsService::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_entries.size());
}

QVariant SensorsService::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= int(m_entries.size()))
        return QVariant();
    const Entry &e = m_entries[size_t(index.row())];
    switch (role) {
    case NameRole:
        return e.reader->info().name;
    case KindRole:
        return e.reader->info().kind;
    case StateRole:
        return e.shown.state;
    case SourceRole:
        return e.shown.source;
    case ChannelsRole:
        return e.shown.channels;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> SensorsService::roleNames() const
{
    // "deviceState", not "state": a delegate that is an Item already has a `state` property.
    return {{NameRole, "name"}, {KindRole, "kind"}, {StateRole, "deviceState"}, {SourceRole, "source"}, {ChannelsRole, "channels"}};
}

// Lists the devices again and opens them: the ones that need it are set up here, the rest is read on tick().
void SensorsService::rescan()
{
    QList<IioDeviceInfo> devices = scanIioDevices();
    std::stable_sort(devices.begin(), devices.end(), [](const IioDeviceInfo &a, const IioDeviceInfo &b) {
        const int ra = kindRank(a.kind);
        const int rb = kindRank(b.kind);
        return ra != rb ? ra < rb : a.name < b.name;
    });

    beginResetModel();
    m_entries.clear();  // closes the readers
    for (const IioDeviceInfo &d : std::as_const(devices)) {
        Entry e;
        e.reader = std::make_unique<IioDeviceReader>(d);
        e.reader->start();
        e.shown = shownFor(e);
        m_entries.push_back(std::move(e));
    }
    endResetModel();
    emit countChanged();
    emit changed();
}

void SensorsService::tick()
{
    bool needProxy = false;
    for (Entry &e : m_entries) {
        e.reader->poll();
        if (e.reader->state() == IioDeviceReader::InUse) {
            needProxy = true;
            claimForKind(e.reader->info().kind);
        }
    }
    if (needProxy)
        requestProxy();

    bool any = false;
    for (size_t i = 0; i < m_entries.size(); ++i) {
        Entry &e = m_entries[i];
        const Shown now = shownFor(e);
        if (now == e.shown)
            continue;
        e.shown = now;
        const QModelIndex idx = index(int(i));
        emit dataChanged(idx, idx);
        any = true;
    }
    if (any)
        emit changed();
}

SensorsService::Shown SensorsService::shownFor(const Entry &entry) const
{
    const IioDeviceInfo &info = entry.reader->info();
    const IioDeviceReader::State st = entry.reader->state();
    Shown s;
    s.state = stateName(st);
    s.source = info.buffered ? QStringLiteral("buffer") : QStringLiteral("sysfs");
    if (st == IioDeviceReader::InUse) {
        // Somebody else owns the device: show what that somebody reports.
        s.source = QStringLiteral("proxy");
        s.channels = proxyChannels(info.kind);
        return s;
    }
    const QList<double> values = entry.reader->values();
    for (int i = 0; i < info.channels.size(); ++i) {
        const IioChannelInfo &ch = info.channels.at(i);
        const double v = i < values.size() ? values.at(i) : std::numeric_limits<double>::quiet_NaN();
        const bool valid = st == IioDeviceReader::Ok && !std::isnan(v);
        s.channels.append(channelMap(ch.label, ch.unit, v, valid));
    }
    return s;
}

QVariantList SensorsService::proxyChannels(const QString &kind) const
{
    QVariantList out;
    if (!m_proxy.present)
        return out;
    if (kind == QLatin1String("accel")) {
        if (m_proxy.hasAccel && !m_proxy.orientation.isEmpty())
            out.append(channelMap(QStringLiteral("orientation"), QString(), std::numeric_limits<double>::quiet_NaN(), true, m_proxy.orientation));
    } else if (kind == QLatin1String("light")) {
        if (m_proxy.hasLight && m_proxy.lux >= 0.0) {
            const QString unit = m_proxy.lightUnit == QLatin1String("lux") ? QStringLiteral("lx") : QString();
            out.append(channelMap(QStringLiteral("light"), unit, m_proxy.lux, true));
        }
    } else if (kind == QLatin1String("proximity")) {
        if (m_proxy.hasProximity)
            out.append(channelMap(QStringLiteral("near"), QString(), m_proxy.near ? 1.0 : 0.0, true, QString(), true));
    } else if (kind == QLatin1String("magnetometer")) {
        if (m_proxy.hasCompass && m_proxy.heading >= 0.0)
            out.append(channelMap(QStringLiteral("heading"), QStringLiteral("°"), m_proxy.heading, true));
    }
    return out;
}

// ---- iio-sensor-proxy ----

void SensorsService::claimForKind(const QString &kind)
{
    QString method;
    if (kind == QLatin1String("accel"))
        method = QStringLiteral("ClaimAccelerometer");
    else if (kind == QLatin1String("light"))
        method = QStringLiteral("ClaimLight");
    else if (kind == QLatin1String("proximity"))
        method = QStringLiteral("ClaimProximity");
    else if (kind == QLatin1String("magnetometer"))
        method = QStringLiteral("ClaimCompass");
    else
        return;
    if (m_claimed.contains(kind))
        return;
    m_claimed.insert(kind);
    callProxy(method);
}

void SensorsService::releaseClaims()
{
    for (const QString &kind : std::as_const(m_claimed)) {
        if (kind == QLatin1String("accel"))
            callProxy(QStringLiteral("ReleaseAccelerometer"));
        else if (kind == QLatin1String("light"))
            callProxy(QStringLiteral("ReleaseLight"));
        else if (kind == QLatin1String("proximity"))
            callProxy(QStringLiteral("ReleaseProximity"));
        else if (kind == QLatin1String("magnetometer"))
            callProxy(QStringLiteral("ReleaseCompass"));
    }
    m_claimed.clear();
}

static QDBusConnection proxyBus()
{
    const QString name = QString::fromLatin1(kProxyConnection);
    QDBusConnection bus(name);
    if (!bus.isConnected())
        bus = QDBusConnection::connectToBus(QDBusConnection::SystemBus, name);
    return bus;
}

// Claim or release: a claim is followed by a read, because the proxy only starts measuring now.
void SensorsService::callProxy(const QString &method)
{
    QDBusConnection bus = proxyBus();
    if (!bus.isConnected())
        return;
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kProxyService), QString::fromLatin1(kProxyPath),
                                                      QString::fromLatin1(kProxyIface), method);
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, method](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<> reply = *w;
        if (reply.isError()) {
            qWarning().noquote() << "sensors:" << method << "failed:" << reply.error().message();
            return;
        }
        if (method.startsWith(QLatin1String("Claim")) && m_active)
            requestProxy();
    });
}

void SensorsService::requestProxy()
{
    if (m_proxyPending)
        return;
    QDBusConnection bus = proxyBus();
    if (!bus.isConnected())
        return;
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kProxyService), QString::fromLatin1(kProxyPath),
                                                      QString::fromLatin1(kPropertiesIface), QStringLiteral("GetAll"));
    msg << QString::fromLatin1(kProxyIface);
    m_proxyPending = true;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        m_proxyPending = false;
        if (!m_active)
            return;
        const QDBusPendingReply<QVariantMap> reply = *w;
        if (reply.isError())
            m_proxy = ProxyState();  // no proxy: an "in use" device has nothing to show
        else
            applyProxy(reply.value());
    });
}

void SensorsService::applyProxy(const QVariantMap &p)
{
    ProxyState s;
    s.present = true;
    s.hasAccel = p.value(QStringLiteral("HasAccelerometer")).toBool();
    s.orientation = p.value(QStringLiteral("AccelerometerOrientation")).toString();
    if (s.orientation == QLatin1String("undefined"))
        s.orientation.clear();
    s.hasLight = p.value(QStringLiteral("HasAmbientLight")).toBool();
    bool ok = false;
    const double lux = p.value(QStringLiteral("LightLevel")).toDouble(&ok);
    s.lux = ok ? lux : -1.0;
    s.lightUnit = p.value(QStringLiteral("LightLevelUnit")).toString();
    s.hasProximity = p.value(QStringLiteral("HasProximity")).toBool();
    s.near = p.value(QStringLiteral("ProximityNear")).toBool();
    s.hasCompass = p.value(QStringLiteral("HasCompass")).toBool();
    ok = false;
    const double heading = p.value(QStringLiteral("CompassHeading")).toDouble(&ok);
    s.heading = ok ? heading : -1.0;
    m_proxy = s;
}
