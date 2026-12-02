#include "modemlocationbackend.h"
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QDebug>
#include <QMap>
#include <QVariantMap>
#include "fakelocationbackend.h"

static const int kBackstopIntervalMs = 30000;  // changes arrive as signals; this only catches a missed one
static const int kDebounceMs = 250;
static const int kCallTimeoutMs = 10000;

static const char kMmService[] = "org.freedesktop.ModemManager1";
static const char kMmRoot[] = "/org/freedesktop/ModemManager1";
static const char kLocationIface[] = "org.freedesktop.ModemManager1.Modem.Location";
static const char kPropertiesIface[] = "org.freedesktop.DBus.Properties";
static const char kObjectManagerIface[] = "org.freedesktop.DBus.ObjectManager";

// MMModemLocationSource bits.
static const quint32 kSourceGpsRaw = 2;
static const quint32 kSourceGpsNmea = 4;
static const quint32 kGpsSources = kSourceGpsRaw | kSourceGpsNmea;

ModemLocationBackend::ModemLocationBackend(QObject *parent) : QObject(parent)
{
    m_pollTimer.setInterval(kBackstopIntervalMs);
    connect(&m_pollTimer, &QTimer::timeout, this, &ModemLocationBackend::refresh);
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(kDebounceMs);
    connect(&m_debounce, &QTimer::timeout, this, &ModemLocationBackend::refresh);
}

void ModemLocationBackend::start(std::function<void(const LocationState &state)> onState,
                                 std::function<void(const QString &error)> onError)
{
    if (m_started)
        return;
    m_started = true;
    m_onState = std::move(onState);
    m_onError = std::move(onError);

    QDBusConnection bus = QDBusConnection::systemBus();
    if (bus.isConnected()) {
        bus.connect(QString::fromLatin1(kMmService), QString(), QString::fromLatin1(kPropertiesIface),
                    QStringLiteral("PropertiesChanged"), this, SLOT(onPropertiesChanged(QDBusMessage)));
        bus.connect(QString::fromLatin1(kMmService), QString(), QString::fromLatin1(kObjectManagerIface),
                    QStringLiteral("InterfacesAdded"), this, SLOT(onModemManagerSignal(QDBusMessage)));
        bus.connect(QString::fromLatin1(kMmService), QString(), QString::fromLatin1(kObjectManagerIface),
                    QStringLiteral("InterfacesRemoved"), this, SLOT(onModemManagerSignal(QDBusMessage)));

        // ModemManager started or stopped: read again at once.
        auto *watcher = new QDBusServiceWatcher(QString::fromLatin1(kMmService), bus,
                                                QDBusServiceWatcher::WatchForOwnerChange, this);
        connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
                [this](const QString &, const QString &, const QString &) { m_debounce.start(); });
    }
    m_pollTimer.start();
    publish();
    refresh();
}

void ModemLocationBackend::onModemManagerSignal(const QDBusMessage &)
{
    m_debounce.start();
}

void ModemLocationBackend::reportError(const QString &error)
{
    qWarning().noquote() << "location:" << error;
    if (m_onError)
        m_onError(error);
}

void ModemLocationBackend::publish()
{
    if (!m_onState)
        return;
    LocationState state;
    state.available = !m_modemPath.isEmpty() && (m_capabilities & kGpsSources) != 0;
    // Nothing is shown while the user has location off, whatever another client keeps the receiver doing.
    if (state.available && m_wanted && (m_enabledSources & kGpsSources) != 0)
        state.reading = mergeLocation(m_raw, parseNmea(m_nmea));
    m_onState(state);
}

void ModemLocationBackend::refresh()
{
    if (!m_started)
        return;
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        clearModem();
        publish();
        return;
    }
    if (m_busy) {
        m_again = true;
        return;
    }
    m_busy = true;
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kMmService), QString::fromLatin1(kMmRoot),
                                                      QString::fromLatin1(kObjectManagerIface),
                                                      QStringLiteral("GetManagedObjects"));
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, 5000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        onManagedObjects(w->reply());
        m_busy = false;
        if (m_again) {
            m_again = false;
            m_debounce.start();
        }
    });
}

void ModemLocationBackend::clearModem()
{
    m_modemPath.clear();
    m_capabilities = 0;
    m_enabledSources = 0;
    m_signalsLocation = false;
    m_raw = LocationFix();
    m_nmea.clear();
    m_setupFailed = false;  // a modem that comes back gets a fresh try
    m_setupSent = false;
}

// Takes the Location interface properties (all of them, or only the changed ones).
void ModemLocationBackend::applyProperties(const QVariantMap &props)
{
    if (props.contains(QStringLiteral("Capabilities")))
        m_capabilities = props.value(QStringLiteral("Capabilities")).toUInt();
    if (props.contains(QStringLiteral("Enabled")))
        m_enabledSources = props.value(QStringLiteral("Enabled")).toUInt();
    if (props.contains(QStringLiteral("SignalsLocation")))
        m_signalsLocation = props.value(QStringLiteral("SignalsLocation")).toBool();
    if (!props.contains(QStringLiteral("Location")))
        return;
    // a{uv}: source bit -> gps-raw: a{sv}, gps-nmea: s
    m_raw = LocationFix();
    m_nmea.clear();
    const QDBusArgument arg = qvariant_cast<QDBusArgument>(props.value(QStringLiteral("Location")));
    if (arg.currentType() != QDBusArgument::MapType)
        return;
    arg.beginMap();
    while (!arg.atEnd()) {
        quint32 source = 0;
        QDBusVariant value;
        arg.beginMapEntry();
        arg >> source >> value;
        arg.endMapEntry();
        if (source == kSourceGpsRaw)
            m_raw = parseGpsRaw(qdbus_cast<QVariantMap>(value.variant()));
        else if (source == kSourceGpsNmea)
            m_nmea = value.variant().toString();
    }
    arg.endMap();
}

void ModemLocationBackend::onPropertiesChanged(const QDBusMessage &message)
{
    const QList<QVariant> args = message.arguments();
    if (args.size() < 2 || m_modemPath.isEmpty() || message.path() != m_modemPath)
        return;
    if (args.at(0).toString() != QLatin1String(kLocationIface))
        return;
    QVariantMap changed;
    qvariant_cast<QDBusArgument>(args.at(1)) >> changed;
    const quint32 before = m_enabledSources;
    applyProperties(changed);
    publish();
    if (m_enabledSources != before) {  // somebody else (or our own Setup) switched the receiver
        m_setupSent = false;
        reconcile();
    }
}

void ModemLocationBackend::onManagedObjects(const QDBusMessage &reply)
{
    // ModemManager not running (or no bus): there is no receiver.
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        clearModem();
        publish();
        return;
    }
    const QDBusArgument arg = reply.arguments().at(0).value<QDBusArgument>();
    if (arg.currentType() != QDBusArgument::MapType) {
        clearModem();
        publish();
        return;
    }

    QMap<QString, QVariantMap> modems;  // object path -> Location properties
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
            if (iface == QLatin1String(kLocationIface))
                modems.insert(path.path(), props);
        }
        arg.endMap();
        arg.endMapEntry();
    }
    arg.endMap();

    if (modems.isEmpty()) {
        clearModem();
        publish();
        return;
    }
    // One modem is enough for a phone: the first object by path.
    if (modems.firstKey() != m_modemPath) {
        clearModem();
        m_modemPath = modems.firstKey();
    }
    applyProperties(modems.first());
    publish();
    reconcile();
}

void ModemLocationBackend::setEnabled(bool on)
{
    m_wanted = on;
    m_disablePending = !on;
    m_setupFailed = false;
    m_setupSent = false;
    publish();
    reconcile();
}

// Brings the receiver in line with the wish; see the class comment.
void ModemLocationBackend::reconcile()
{
    if (m_setupInFlight || m_modemPath.isEmpty() || m_setupFailed || m_setupSent)
        return;  // m_setupFailed / m_setupSent: no second try until the wish or the receiver changes
    if (m_wanted) {
        const quint32 gps = m_capabilities & kGpsSources;
        if (gps == 0)
            return;  // no receiver to switch on
        if ((m_enabledSources & gps) == gps && m_signalsLocation)
            return;  // already running and reporting
        sendSetup(m_enabledSources | gps, true);
    } else if (m_disablePending) {
        if ((m_enabledSources & kGpsSources) == 0) {
            m_disablePending = false;
            return;
        }
        const quint32 rest = m_enabledSources & ~kGpsSources;
        sendSetup(rest, rest != 0 && m_signalsLocation);
    }
}

void ModemLocationBackend::sendSetup(quint32 sources, bool signalLocation)
{
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kMmService), m_modemPath,
                                                      QString::fromLatin1(kLocationIface), QStringLiteral("Setup"));
    msg << QVariant::fromValue(sources) << signalLocation;
    m_setupInFlight = true;
    const bool wish = m_wanted;
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, wish](QDBusPendingCallWatcher *w) {
        const QDBusPendingReply<> reply = *w;
        w->deleteLater();
        m_setupInFlight = false;
        if (reply.isError()) {
            if (wish != m_wanted) {  // the wish changed meanwhile: this error is about the old one
                refresh();
                return;
            }
            m_setupFailed = true;
            QString text = reply.error().message();
            const QString name = reply.error().name().section(QLatin1Char('.'), -1);
            if (!name.isEmpty())
                text += (text.isEmpty() ? QString() : QStringLiteral(" ")) + QLatin1Char('(') + name + QLatin1Char(')');
            reportError(QStringLiteral("setup: ") + text);  // e.g. "Unauthorized (Unauthorized)" from polkit
        } else if (wish == m_wanted) {
            m_setupSent = true;  // done for this wish: only a change by somebody else sends it again
            m_disablePending = false;
            if (wish) {
                // ModemManager reports a GPS location only every 30 s by default: ask for one per second.
                // Best effort; a refusal leaves the default rate.
                QDBusMessage rate = QDBusMessage::createMethodCall(QString::fromLatin1(kMmService), m_modemPath,
                                                                   QString::fromLatin1(kLocationIface),
                                                                   QStringLiteral("SetGpsRefreshRate"));
                rate << QVariant::fromValue(quint32(1));
                QDBusConnection::systemBus().asyncCall(rate, kCallTimeoutMs);
            }
        }
        refresh();  // read Enabled back; a wish that changed meanwhile is applied by that read
    });
}

// ---- factory ----

std::unique_ptr<LocationBackend> createLocationBackend()
{
    const QString id = qEnvironmentVariable("REVIVE_LOCATION_BACKEND");
    if (id == QLatin1String("fake")) {
        auto fake = std::make_unique<FakeLocationBackend>();
        fake->populateSample();
        return fake;
    }
    if (!id.isEmpty() && id != QLatin1String("modemmanager"))
        qWarning() << "unknown location backend" << id << "- using modemmanager";
    return std::make_unique<ModemLocationBackend>();
}
