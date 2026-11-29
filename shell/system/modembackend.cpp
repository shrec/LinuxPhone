#include "modembackend.h"
#include "linuxbackends.h"
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>
#include <QDebug>
#include <QMap>
#include <QVariantMap>

static const int kBackstopIntervalMs = 30000;  // changes arrive as signals; this only catches a missed one
static const int kDebounceMs = 250;
static const int kCallTimeoutMs = 5000;

static const char kMmService[] = "org.freedesktop.ModemManager1";
static const char kMmRoot[] = "/org/freedesktop/ModemManager1";
static const char kModemIface[] = "org.freedesktop.ModemManager1.Modem";
static const char kModem3gppIface[] = "org.freedesktop.ModemManager1.Modem.Modem3gpp";
static const char kPropertiesIface[] = "org.freedesktop.DBus.Properties";
static const char kObjectManagerIface[] = "org.freedesktop.DBus.ObjectManager";

static bool isRealPath(const QString &path)
{
    return !path.isEmpty() && path != QLatin1String("/");
}

// SignalQuality is (ub): the percentage and whether it is recent. Only the percentage is used.
static int signalQualityPercent(const QVariant &value)
{
    if (!value.isValid())
        return -1;
    const QDBusArgument arg = qvariant_cast<QDBusArgument>(value);
    if (arg.currentType() != QDBusArgument::StructureType)
        return -1;
    uint percent = 0;
    bool recent = false;
    arg.beginStructure();
    arg >> percent >> recent;
    arg.endStructure();
    return percent > 100 ? 100 : static_cast<int>(percent);
}

ModemManagerBackend::ModemManagerBackend(QObject *parent) : QObject(parent)
{
    m_pollTimer.setInterval(kBackstopIntervalMs);
    connect(&m_pollTimer, &QTimer::timeout, this, &ModemManagerBackend::refresh);
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(kDebounceMs);
    connect(&m_debounce, &QTimer::timeout, this, &ModemManagerBackend::refresh);
}

void ModemManagerBackend::start(std::function<void(const ModemInfo &info)> onInfo)
{
    if (m_started)
        return;
    m_started = true;
    m_onInfo = std::move(onInfo);

    QDBusConnection bus = QDBusConnection::systemBus();
    if (bus.isConnected()) {
        bus.connect(QString::fromLatin1(kMmService), QString(), QString::fromLatin1(kPropertiesIface),
                    QStringLiteral("PropertiesChanged"), this, SLOT(onModemManagerSignal(QDBusMessage)));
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
    refresh();
}

void ModemManagerBackend::onModemManagerSignal(const QDBusMessage &)
{
    m_debounce.start();  // coalesce bursts of PropertiesChanged
}

void ModemManagerBackend::publish(const ModemInfo &info)
{
    if (m_onInfo)
        m_onInfo(info);
}

void ModemManagerBackend::refresh()
{
    if (!m_started)
        return;
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        publish(ModemInfo());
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
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kCallTimeoutMs), this);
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

void ModemManagerBackend::onManagedObjects(const QDBusMessage &reply)
{
    // ModemManager not running (or no bus): there is no modem to show.
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        publish(ModemInfo());
        return;
    }
    const QDBusArgument arg = reply.arguments().at(0).value<QDBusArgument>();
    if (arg.currentType() != QDBusArgument::MapType) {
        publish(ModemInfo());
        return;
    }

    QMap<QString, QVariantMap> modems;  // object path -> Modem properties
    QMap<QString, QVariantMap> threeGpp;  // object path -> Modem3gpp properties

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
            if (iface == QLatin1String(kModemIface))
                modems.insert(path.path(), props);
            else if (iface == QLatin1String(kModem3gppIface))
                threeGpp.insert(path.path(), props);
        }
        arg.endMap();
        arg.endMapEntry();
    }
    arg.endMap();

    ModemInfo info;
    if (modems.isEmpty()) {
        publish(info);
        return;
    }

    // One modem is enough for a phone: the first object by path.
    const QString path = modems.firstKey();
    const QVariantMap &props = modems.first();
    info.available = true;
    info.state = modemStateName(props.value("State").toInt());
    info.failedReason = info.state == QLatin1String("failed") ? modemFailedReasonName(props.value("StateFailedReason").toUInt())
                                                              : QString();
    info.simPresent = isRealPath(qvariant_cast<QDBusObjectPath>(props.value("Sim")).path());
    info.accessTech = accessTechName(props.value("AccessTechnologies").toUInt());
    if (modemStateRegistered(info.state)) {
        info.signalPercent = signalQualityPercent(props.value("SignalQuality"));
        info.operatorName = threeGpp.value(path).value("OperatorName").toString();
    } else {
        // Without a network the numbers are stale or zero: report "unknown", not "no signal".
        info.accessTech.clear();
    }
    publish(info);
}

// ---- factory ----

std::unique_ptr<ModemBackend> createModemBackend(const DeviceProfile &profile)
{
    if (!profile.modemBackend.isEmpty() && profile.modemBackend != QLatin1String("modemmanager"))
        qWarning() << "unknown modem backend" << profile.modemBackend << "- using modemmanager";
    return std::make_unique<ModemManagerBackend>();
}
