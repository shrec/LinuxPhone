#include "notificationsservice.h"
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDebug>
#include "notificationmodel.h"

namespace {
const char kService[] = "org.freedesktop.Notifications";
const char kPath[] = "/org/freedesktop/Notifications";
}

// The D-Bus face: exactly the methods and signals of the spec, forwarding to the service. It is
// exported on the service object, so the QML singleton and the bus object are one thing.
class NotificationsAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")
public:
    explicit NotificationsAdaptor(NotificationsService *service) : QDBusAbstractAdaptor(service), m_service(service) {}

public slots:
    QStringList GetCapabilities()
    {
        // body: the text is shown; body-markup: markup is accepted (and shown stripped, as plain text);
        // actions: the default action on tap; persistence: the list keeps a notification until dismissed.
        return {QStringLiteral("body"), QStringLiteral("body-markup"), QStringLiteral("actions"),
                QStringLiteral("persistence")};
    }
    uint Notify(const QString &app_name, uint replaces_id, const QString &app_icon, const QString &summary,
                const QString &body, const QStringList &actions, const QVariantMap &hints, int expire_timeout)
    {
        return m_service->notify(app_name, replaces_id, app_icon, summary, body, actions, hints, expire_timeout);
    }
    void CloseNotification(uint id) { m_service->closeNotification(id); }
    // Returns the name; the others are the output arguments vendor, version, spec_version.
    QString GetServerInformation(QString &vendor, QString &version, QString &spec_version)
    {
        vendor = QStringLiteral("revive");
        version = QStringLiteral("0.1");
        spec_version = QStringLiteral("1.2");
        return QStringLiteral("revive-shell");
    }

signals:
    void NotificationClosed(uint id, uint reason);
    void ActionInvoked(uint id, const QString &action_key);

private:
    NotificationsService *m_service;
};

NotificationsService::NotificationsService(QObject *parent) : QObject(parent), m_model(new NotificationModel(this))
{
    connect(m_model, &NotificationModel::rowsInserted, this, &NotificationsService::countChanged);
    connect(m_model, &NotificationModel::rowsRemoved, this, &NotificationsService::countChanged);
    connect(m_model, &NotificationModel::modelReset, this, &NotificationsService::countChanged);
    connect(m_model, &NotificationModel::closed, this, [this](uint id, uint reason) {
        if (m_serving)
            emit m_adaptor->NotificationClosed(id, reason);
        emit closed(id, reason);
    });
    m_adaptor = new NotificationsAdaptor(this);
    registerOnBus();
}

NotificationsService::~NotificationsService()
{
    if (m_serving) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.unregisterService(QLatin1String(kService));
        bus.unregisterObject(QLatin1String(kPath));
    }
}

void NotificationsService::registerOnBus()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        qWarning() << "notifications: no session bus, notifications are not served";
        return;
    }
    // The object first, then the name: nobody can call before the object is there.
    if (!bus.registerObject(QLatin1String(kPath), this, QDBusConnection::ExportAdaptors)) {
        qWarning() << "notifications: cannot register" << kPath << ", notifications are not served";
        return;
    }
    // Without queueing: when another notification daemon owns the name, stay passive.
    if (!bus.registerService(QLatin1String(kService))) {
        qWarning() << "notifications:" << kService << "is already owned by another process, staying passive";
        bus.unregisterObject(QLatin1String(kPath));
        return;
    }
    m_serving = true;
}

QAbstractItemModel *NotificationsService::model() const { return m_model; }

int NotificationsService::count() const { return m_model->rowCount(); }

uint NotificationsService::notify(const QString &appName, uint replacesId, const QString &appIcon,
                                  const QString &summary, const QString &body, const QStringList &actions,
                                  const QVariantMap &hints, int expireTimeout)
{
    // urgency is a byte hint: 0 low, 1 normal, 2 critical.
    const QVariant urgency = hints.value(QStringLiteral("urgency"));
    QString icon = appIcon;
    if (icon.isEmpty())
        icon = hints.value(QStringLiteral("image-path")).toString();
    const uint id = m_model->notify(appName, replacesId, icon, summary, body, actions,
                                    urgency.isValid() ? urgency.toInt() : 1, expireTimeout);
    emit posted(id);
    return id;
}

void NotificationsService::closeNotification(uint id)
{
    // An unknown id is not an error: the notification may be gone already.
    m_model->close(id, NotificationModel::Closed);
}

bool NotificationsService::invokeDefault(uint id)
{
    if (!m_model->hasDefaultAction(id))
        return false;
    if (m_serving)
        emit m_adaptor->ActionInvoked(id, QStringLiteral("default"));
    m_model->close(id, NotificationModel::Dismissed);
    return true;
}

void NotificationsService::dismiss(uint id) { m_model->close(id, NotificationModel::Dismissed); }

void NotificationsService::clearAll() { m_model->clearAll(NotificationModel::Dismissed); }

QVariantMap NotificationsService::entry(uint id) const { return m_model->entry(id); }

int NotificationsService::bannerTimeoutMs(int expireTimeout) const
{
    return NotificationModel::bannerTimeoutMs(expireTimeout);
}

#include "notificationsservice.moc"
