#include "osk.h"
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDebug>

void Osk::hide()
{
    static const QString service = QStringLiteral("sm.puri.OSK0");
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || !bus.interface() || !bus.interface()->isServiceRegistered(service)) {
        qDebug() << "osk: sm.puri.OSK0 not available, nothing to hide";
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(service, QStringLiteral("/sm/puri/OSK0"),
                                                      QStringLiteral("sm.puri.OSK0"), QStringLiteral("SetVisible"));
    msg << false;
    bus.asyncCall(msg);  // the reply is not needed
}
