#include "sensorsservice.h"
#include <algorithm>
#include <cmath>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDebug>
#include <QMetaObject>
#include <QThread>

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

// ---- IioPollWorker: runs in the worker thread ----

IioPollWorker::IioPollWorker(QObject *parent) : QObject(parent)
{
    // Created here, started in begin(): both then run in the thread the worker was moved to.
    m_timer = new QTimer(this);
    m_timer->setInterval(kPollIntervalMs);
    connect(m_timer, &QTimer::timeout, this, &IioPollWorker::poll);
}

IioPollWorker::~IioPollWorker() = default;  // the readers close their devices

void IioPollWorker::begin(quint64 generation)
{
    rescan(generation);
    m_timer->start();
}

void IioPollWorker::rescan(quint64 generation)
{
    m_generation = generation;
    QList<IioDeviceInfo> devices = scanIioDevices();
    std::stable_sort(devices.begin(), devices.end(), [](const IioDeviceInfo &a, const IioDeviceInfo &b) {
        const int ra = kindRank(a.kind);
        const int rb = kindRank(b.kind);
        return ra != rb ? ra < rb : a.name < b.name;
    });

    m_readers.clear();  // closes the old readers before the new ones open the same nodes
    QList<IioReading> readings;
    for (const IioDeviceInfo &d : std::as_const(devices)) {
        auto reader = std::make_unique<IioDeviceReader>(d);
        reader->start();
        readings.append(IioReading{reader->state(), reader->values()});
        m_readers.push_back(std::move(reader));
    }
    emit scanned(generation, devices, readings);
    poll();
}

void IioPollWorker::poll()
{
    if (m_readers.empty())
        return;
    QList<IioReading> readings;
    readings.reserve(qsizetype(m_readers.size()));
    for (const std::unique_ptr<IioDeviceReader> &r : m_readers) {
        r->poll();
        readings.append(IioReading{r->state(), r->values()});
    }
    emit polled(m_generation, readings);
}

void IioPollWorker::shutdown()
{
    m_timer->stop();
    m_readers.clear();  // buffers off, nodes closed: the sensors sleep again
    thread()->quit();
}

// ---- SensorsService: GUI thread ----

SensorsService::SensorsService(QObject *parent) : QAbstractListModel(parent) {}

SensorsService::~SensorsService()
{
    setActive(false);
    retireThread();  // joins: the worker has closed the devices when this returns
    if (QDBusConnection(QString::fromLatin1(kProxyConnection)).isConnected())
        QDBusConnection::disconnectFromBus(QString::fromLatin1(kProxyConnection));
}

void SensorsService::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (active) {
        ++m_generation;
        startWorker();
        QMetaObject::invokeMethod(m_worker, [w = m_worker, gen = m_generation] { w->begin(gen); }, Qt::QueuedConnection);
    } else {
        stopWorker();
        releaseClaims();
        m_proxy = ProxyState();
        m_proxyPending = false;
    }
    emit activeChanged();
}

void SensorsService::refresh()
{
    if (!m_active || !m_worker)
        return;
    ++m_generation;
    QMetaObject::invokeMethod(m_worker, [w = m_worker, gen = m_generation] { w->rescan(gen); }, Qt::QueuedConnection);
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
        return e.info.name;
    case KindRole:
        return e.info.kind;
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

void SensorsService::startWorker()
{
    retireThread();
    m_thread = new QThread(this);
    m_thread->setObjectName(QStringLiteral("revive-sensors-iio"));
    m_worker = new IioPollWorker;  // no parent: it moves to the thread and is deleted there
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &IioPollWorker::scanned, this, &SensorsService::onScanned, Qt::QueuedConnection);
    connect(m_worker, &IioPollWorker::polled, this, &SensorsService::onPolled, Qt::QueuedConnection);
    m_thread->start();
}

void SensorsService::stopWorker()
{
    ++m_generation;  // whatever the worker still has in flight is dropped on arrival
    if (!m_worker)
        return;
    // The worker closes the devices in its own thread, then ends the thread; the GUI thread does not wait
    // (the join happens in retireThread(), on the next activation or in the destructor).
    QMetaObject::invokeMethod(m_worker, [w = m_worker] { w->shutdown(); }, Qt::QueuedConnection);
    m_worker = nullptr;
}

void SensorsService::retireThread()
{
    if (!m_thread)
        return;
    m_thread->quit();
    m_thread->wait();
    delete m_thread;
    m_thread = nullptr;
}

// The devices were listed and opened in the worker thread: the model is rebuilt from what it found.
void SensorsService::onScanned(quint64 generation, const QList<IioDeviceInfo> &devices, const QList<IioReading> &readings)
{
    if (!m_active || generation != m_generation)
        return;
    beginResetModel();
    m_entries.clear();
    for (int i = 0; i < devices.size(); ++i) {
        Entry e;
        e.info = devices.at(i);
        if (i < readings.size()) {
            e.state = readings.at(i).state;
            e.values = readings.at(i).values;
        }
        e.shown = shownFor(e);
        m_entries.push_back(std::move(e));
    }
    endResetModel();
    emit countChanged();
    emit changed();
}

void SensorsService::onPolled(quint64 generation, const QList<IioReading> &readings)
{
    if (!m_active || generation != m_generation || readings.size() != int(m_entries.size()))
        return;
    applyReadings(readings);
}

// What tick() did after polling: take the new readings, claim sensors another process has through the
// proxy, and tell the view about the devices whose shown values changed.
void SensorsService::applyReadings(const QList<IioReading> &readings)
{
    bool needProxy = false;
    for (size_t i = 0; i < m_entries.size(); ++i) {
        Entry &e = m_entries[i];
        e.state = readings.at(int(i)).state;
        e.values = readings.at(int(i)).values;
        if (e.state == IioDeviceReader::InUse) {
            needProxy = true;
            claimForKind(e.info.kind);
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
    const IioDeviceInfo &info = entry.info;
    const IioDeviceReader::State st = entry.state;
    Shown s;
    s.state = stateName(st);
    s.source = info.buffered ? QStringLiteral("buffer") : QStringLiteral("sysfs");
    if (st == IioDeviceReader::InUse) {
        // Somebody else owns the device: show what that somebody reports.
        s.source = QStringLiteral("proxy");
        s.channels = proxyChannels(info.kind);
        return s;
    }
    const QList<double> &values = entry.values;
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
