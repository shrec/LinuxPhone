#pragma once
#include <QAbstractItemModel>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class NotificationModel;
class NotificationsAdaptor;

// QML: `import Revive.System`, then Notifications.model (a list model, newest first; roles notifId,
// appName, summary, body, icon, actions, urgency, expireTimeout, hasDefault) and
// Notifications.invokeDefault(id) / dismiss(id) / clearAll(). The signal posted(id) fires for every new
// or replaced notification (the banner shows it), closed(id, reason) for every removal.
//
// This is the server side of org.freedesktop.Notifications (spec 1.2) on the session bus: the shell owns
// the name and /org/freedesktop/Notifications, so every Linux app's notifications end up here. The
// bookkeeping is NotificationModel (shell/src, unit-tested); this class is the D-Bus and QML face.
// When another process already owns the name the service logs one line and stays passive: the model
// stays empty and `serving` is false.
//
// The singleton is created on first use: the shell touches it at start-up (Main.qml) so the name is
// taken then.
class NotificationsService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Notifications)
    QML_SINGLETON
    Q_PROPERTY(QAbstractItemModel *model READ model CONSTANT)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(bool serving READ serving CONSTANT)  // the shell owns the bus name
public:
    explicit NotificationsService(QObject *parent = nullptr);
    ~NotificationsService() override;

    QAbstractItemModel *model() const;
    int count() const;
    bool serving() const { return m_serving; }

    // The tap: when the notification has a "default" action, sends ActionInvoked(id, "default") and
    // closes it (NotificationClosed, reason 2) and returns true; otherwise does nothing and returns false.
    Q_INVOKABLE bool invokeDefault(uint id);
    // The user dismissed it (swipe, cross): NotificationClosed with reason 2.
    Q_INVOKABLE void dismiss(uint id);
    // Dismisses every notification, each with reason 2.
    Q_INVOKABLE void clearAll();
    // One entry as a map (the role names as keys), empty when the id is gone.
    Q_INVOKABLE QVariantMap entry(uint id) const;
    // How long the banner shows a notification with that expire_timeout (ms); 0 = until dismissed.
    Q_INVOKABLE int bannerTimeoutMs(int expireTimeout) const;

    // The D-Bus methods, called by the adaptor (also usable from tests).
    uint notify(const QString &appName, uint replacesId, const QString &appIcon, const QString &summary,
                const QString &body, const QStringList &actions, const QVariantMap &hints, int expireTimeout);
    void closeNotification(uint id);

signals:
    void posted(uint id);
    void closed(uint id, uint reason);
    void countChanged();

private:
    void registerOnBus();

    NotificationModel *m_model = nullptr;
    NotificationsAdaptor *m_adaptor = nullptr;
    bool m_serving = false;
};
