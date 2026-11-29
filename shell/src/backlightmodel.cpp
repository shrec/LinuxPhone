#include "backlightmodel.h"
#include "backlight.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QDebug>
#include <QVariantList>

static const int kThrottleMs = 50;
static const int kCallTimeoutMs = 5000;
static const char kBacklightRoot[] = "/sys/class/backlight";

// A sysfs attribute as a number; -1 when missing or malformed.
static int readInt(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return -1;
    bool ok = false;
    const int value = f.readAll().trimmed().toInt(&ok);
    return ok ? value : -1;
}

BacklightModel::BacklightModel(QObject *parent) : QObject(parent) {
    m_throttle.setSingleShot(true);
    m_throttle.setInterval(kThrottleMs);
    connect(&m_throttle, &QTimer::timeout, this, &BacklightModel::onThrottleTimeout);

    // First device with a usable max_brightness, in name order.
    const QDir root(QString::fromLatin1(kBacklightRoot));
    const QStringList names = root.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : names) {
        const QString dir = root.filePath(name);
        const int max = readInt(dir + QStringLiteral("/max_brightness"));
        if (max <= 0)
            continue;
        m_name = name;
        m_dir = dir;
        m_max = max;
        break;
    }
    if (m_max > 0) {
        const int b = readInt(m_dir + QStringLiteral("/brightness"));
        m_brightness = b < 0 ? m_max : b;
        m_percent = percentFromBrightness(m_brightness, m_max);
    }
}

void BacklightModel::refresh() {
    if (m_max <= 0 || m_hasPending || m_throttle.isActive())
        return;
    const int b = readInt(m_dir + QStringLiteral("/brightness"));
    if (b < 0)
        return;
    m_brightness = b;
    const int percent = percentFromBrightness(b, m_max);
    if (percent != m_percent) {
        m_percent = percent;
        emit percentChanged();
    }
}

void BacklightModel::setPercent(int percent) {
    if (m_max <= 0)
        return;
    const int value = brightnessFromPercent(percent, m_max);
    m_brightness = value;
    const int shown = percentFromBrightness(value, m_max);
    if (shown != m_percent) {
        m_percent = shown;
        emit percentChanged();
    }
    if (m_throttle.isActive()) {
        m_pending = value;
        m_hasPending = true;
        return;
    }
    send(value);
    m_throttle.start();
}

void BacklightModel::commit() {
    if (!m_hasPending)
        return;
    m_hasPending = false;
    m_throttle.stop();
    send(m_pending);
    m_throttle.start();
}

void BacklightModel::onThrottleTimeout() {
    if (!m_hasPending)
        return;
    m_hasPending = false;
    send(m_pending);
    m_throttle.start();
}

void BacklightModel::send(int value) {
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.login1"), QStringLiteral("/org/freedesktop/login1/session/auto"),
        QStringLiteral("org.freedesktop.login1.Session"), QStringLiteral("SetBrightness"));
    msg << QStringLiteral("backlight") << m_name << QVariant::fromValue(static_cast<quint32>(value));
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [watcher](QDBusPendingCallWatcher *w) {
        const QDBusPendingReply<> reply = *w;
        if (reply.isError())
            qWarning().noquote() << "backlight: SetBrightness failed:" << reply.error().message();
        watcher->deleteLater();
    });
}
