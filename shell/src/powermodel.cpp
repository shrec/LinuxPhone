#include "powermodel.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>

static const int kCallTimeoutMs = 10000;

PowerModel::PowerModel(QObject *parent) : QObject(parent) {}

void PowerModel::reboot() {
    call(QStringLiteral("Reboot"));
}

void PowerModel::powerOff() {
    call(QStringLiteral("PowerOff"));
}

void PowerModel::clearError() {
    setLastError(QString());
}

void PowerModel::setLastError(const QString &error) {
    if (m_lastError == error)
        return;
    m_lastError = error;
    emit lastErrorChanged();
}

void PowerModel::call(const QString &method) {
    setLastError(QString());
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.login1"), QStringLiteral("/org/freedesktop/login1"),
        QStringLiteral("org.freedesktop.login1.Manager"), method);
    msg << false;  // interactive: do not ask polkit for a password prompt
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher](QDBusPendingCallWatcher *w) {
        const QDBusPendingReply<> reply = *w;
        if (reply.isError()) {
            const QString text = reply.error().message();
            setLastError(text.isEmpty() ? reply.error().name() : text);
        }
        watcher->deleteLater();
    });
}
