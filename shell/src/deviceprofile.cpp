#include "deviceprofile.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>

static QString stringKey(const QJsonObject &obj, const char *key)
{
    const QJsonValue v = obj.value(QLatin1String(key));
    return v.isString() ? v.toString().trimmed() : QString();
}

DeviceProfile parseDeviceProfile(const QByteArray &json, QString *error)
{
    if (error)
        error->clear();
    if (json.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("empty device profile");
        return DeviceProfile();
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error)
            *error = parseError.errorString();
        return DeviceProfile();
    }
    if (!doc.isObject()) {
        if (error)
            *error = QStringLiteral("device profile must be a JSON object");
        return DeviceProfile();
    }

    const QJsonObject root = doc.object();
    DeviceProfile p;
    const QJsonObject battery = root.value(QLatin1String("battery")).toObject();
    p.batteryBackend = stringKey(battery, "backend");
    p.batteryName = stringKey(battery, "name");
    const QJsonObject stats = root.value(QLatin1String("stats")).toObject();
    p.statsBackend = stringKey(stats, "backend");
    return p;
}

QString deviceProfilePath()
{
    const QString env = qEnvironmentVariable("REVIVE_DEVICE_PROFILE");
    return env.isEmpty() ? QStringLiteral("/etc/revive/device.json") : env;
}

DeviceProfile loadDeviceProfile(const QString &path, QString *error)
{
    if (error)
        error->clear();
    if (!QFileInfo::exists(path))
        return DeviceProfile();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("cannot read ") + path;
        return DeviceProfile();
    }
    return parseDeviceProfile(f.readAll(), error);
}
