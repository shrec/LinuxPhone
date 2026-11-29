#include "sensorproxybackend.h"
#include "linuxbackends.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDebug>

static const int kCallTimeoutMs = 5000;

static const char kService[] = "net.hadess.SensorProxy";
static const char kPath[] = "/net/hadess/SensorProxy";
static const char kIface[] = "net.hadess.SensorProxy";
static const char kPropertiesIface[] = "org.freedesktop.DBus.Properties";

SensorProxyBackend::SensorProxyBackend(QObject *parent) : QObject(parent) {}

void SensorProxyBackend::start(std::function<void(const OrientationState &state)> onState)
{
    if (m_started)
        return;
    m_started = true;
    m_onState = std::move(onState);

    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        publish();  // no bus: no accelerometer
        return;
    }
    bus.connect(QString::fromLatin1(kService), QString::fromLatin1(kPath), QString::fromLatin1(kPropertiesIface),
                QStringLiteral("PropertiesChanged"), this,
                SLOT(onPropertiesChanged(QString,QVariantMap,QStringList)));

    // The proxy (re)started: read again and claim again, a claim does not survive its owner.
    auto *watcher = new QDBusServiceWatcher(QString::fromLatin1(kService), bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString &, const QString &, const QString &newOwner) {
                if (newOwner.isEmpty()) {
                    m_state = OrientationState();
                    publish();
                    return;
                }
                if (m_active)
                    callProxy(QStringLiteral("ClaimAccelerometer"), true);
                else
                    readAll();
            });

    // Calling the proxy also starts it (D-Bus activation).
    readAll();
    if (m_active)
        callProxy(QStringLiteral("ClaimAccelerometer"), true);
}

void SensorProxyBackend::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (!m_started)
        return;  // start() claims when it runs
    if (active)
        callProxy(QStringLiteral("ClaimAccelerometer"), true);
    else
        callProxy(QStringLiteral("ReleaseAccelerometer"), false);
}

void SensorProxyBackend::publish()
{
    if (m_onState)
        m_onState(m_state);
}

void SensorProxyBackend::readAll()
{
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        m_state = OrientationState();
        publish();
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kService), QString::fromLatin1(kPath),
                                                      QString::fromLatin1(kPropertiesIface), QStringLiteral("GetAll"));
    msg << QString::fromLatin1(kIface);
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<QVariantMap> reply = *w;
        if (reply.isError()) {
            // No proxy (not installed, or no sensor service): there is no accelerometer to follow.
            m_state = OrientationState();
            publish();
            return;
        }
        applyProperties(reply.value());
    });
}

void SensorProxyBackend::applyProperties(const QVariantMap &props)
{
    if (props.contains(QStringLiteral("HasAccelerometer")))
        m_state.available = props.value(QStringLiteral("HasAccelerometer")).toBool();
    if (props.contains(QStringLiteral("AccelerometerOrientation"))) {
        QString orientation = props.value(QStringLiteral("AccelerometerOrientation")).toString();
        if (orientation == QLatin1String("undefined"))
            orientation.clear();
        m_state.orientation = orientation;
    }
    if (!m_state.available)
        m_state.orientation.clear();
    publish();
}

void SensorProxyBackend::onPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated)
{
    if (interface != QLatin1String(kIface))
        return;
    if (!invalidated.isEmpty()) {
        readAll();
        return;
    }
    applyProperties(changed);
}

// Claims or releases the accelerometer. After a claim the current orientation is read once more, because
// the proxy only starts measuring now.
void SensorProxyBackend::callProxy(const QString &method, bool readAfter)
{
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected())
        return;
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kService), QString::fromLatin1(kPath),
                                                      QString::fromLatin1(kIface), method);
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, method, readAfter](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<> reply = *w;
        if (reply.isError()) {
            qWarning().noquote() << "orientation:" << method << "failed:" << reply.error().message();
            return;
        }
        if (readAfter)
            readAll();
    });
}

// ---- ambient light ----

SensorProxyLightBackend::SensorProxyLightBackend(QObject *parent) : QObject(parent) {}

void SensorProxyLightBackend::start(std::function<void(const AmbientLightState &state)> onState)
{
    if (m_started)
        return;
    m_started = true;
    m_onState = std::move(onState);

    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        publish();  // no bus: no light sensor
        return;
    }
    bus.connect(QString::fromLatin1(kService), QString::fromLatin1(kPath), QString::fromLatin1(kPropertiesIface),
                QStringLiteral("PropertiesChanged"), this,
                SLOT(onPropertiesChanged(QString,QVariantMap,QStringList)));

    // The proxy (re)started: read again and claim again, a claim does not survive its owner.
    auto *watcher = new QDBusServiceWatcher(QString::fromLatin1(kService), bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString &, const QString &, const QString &newOwner) {
                if (newOwner.isEmpty()) {
                    m_state = AmbientLightState();
                    publish();
                    return;
                }
                if (m_active)
                    callProxy(QStringLiteral("ClaimLight"), true);
                else
                    readAll();
            });

    // Calling the proxy also starts it (D-Bus activation).
    readAll();
    if (m_active)
        callProxy(QStringLiteral("ClaimLight"), true);
}

void SensorProxyLightBackend::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (!active) {
        // Released: the last reading is stale from now on.
        m_state.lux = -1.0;
        publish();
    }
    if (!m_started)
        return;  // start() claims when it runs
    if (active)
        callProxy(QStringLiteral("ClaimLight"), true);
    else
        callProxy(QStringLiteral("ReleaseLight"), false);
}

void SensorProxyLightBackend::publish()
{
    if (m_onState)
        m_onState(m_state);
}

void SensorProxyLightBackend::readAll()
{
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        m_state = AmbientLightState();
        publish();
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kService), QString::fromLatin1(kPath),
                                                      QString::fromLatin1(kPropertiesIface), QStringLiteral("GetAll"));
    msg << QString::fromLatin1(kIface);
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<QVariantMap> reply = *w;
        if (reply.isError()) {
            // No proxy (not installed, or no sensor service): there is no light sensor to follow.
            m_state = AmbientLightState();
            publish();
            return;
        }
        applyProperties(reply.value());
    });
}

void SensorProxyLightBackend::applyProperties(const QVariantMap &props)
{
    if (props.contains(QStringLiteral("HasAmbientLight")))
        m_state.available = props.value(QStringLiteral("HasAmbientLight")).toBool();
    if (props.contains(QStringLiteral("LightLevel"))) {
        bool ok = false;
        const double level = props.value(QStringLiteral("LightLevel")).toDouble(&ok);
        m_state.lux = ok && level >= 0.0 ? level : -1.0;
    }
    // Readings only count while the sensor is claimed, and only when there is a sensor.
    if (!m_state.available || !m_active)
        m_state.lux = -1.0;
    publish();
}

void SensorProxyLightBackend::onPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated)
{
    if (interface != QLatin1String(kIface))
        return;
    if (!invalidated.isEmpty()) {
        readAll();
        return;
    }
    applyProperties(changed);
}

// Claims or releases the light sensor. After a claim the level is read once more, because the proxy only
// starts measuring now.
void SensorProxyLightBackend::callProxy(const QString &method, bool readAfter)
{
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected())
        return;
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kService), QString::fromLatin1(kPath),
                                                      QString::fromLatin1(kIface), method);
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, method, readAfter](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<> reply = *w;
        if (reply.isError()) {
            qWarning().noquote() << "ambient light:" << method << "failed:" << reply.error().message();
            return;
        }
        if (readAfter)
            readAll();
    });
}

// ---- factory ----

std::unique_ptr<OrientationBackend> createOrientationBackend(const DeviceProfile &profile)
{
    if (!profile.orientationBackend.isEmpty() && profile.orientationBackend != QLatin1String("iio-sensor-proxy"))
        qWarning() << "unknown orientation backend" << profile.orientationBackend << "- using iio-sensor-proxy";
    return std::make_unique<SensorProxyBackend>();
}

std::unique_ptr<AmbientLightBackend> createAmbientLightBackend(const DeviceProfile &profile)
{
    if (!profile.ambientLightBackend.isEmpty() && profile.ambientLightBackend != QLatin1String("iio-sensor-proxy"))
        qWarning() << "unknown ambient light backend" << profile.ambientLightBackend << "- using iio-sensor-proxy";
    return std::make_unique<SensorProxyLightBackend>();
}
