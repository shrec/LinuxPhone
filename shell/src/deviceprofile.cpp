#include "deviceprofile.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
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
    const QJsonObject display = root.value(QLatin1String("display")).toObject();
    p.displayBackend = stringKey(display, "backend");
    p.displayBacklight = stringKey(display, "backlight");
    p.displayOutput = stringKey(display, "output");
    const QJsonObject power = root.value(QLatin1String("power")).toObject();
    p.powerBackend = stringKey(power, "backend");
    const QJsonObject audio = root.value(QLatin1String("audio")).toObject();
    p.audioBackend = stringKey(audio, "backend");
    const QJsonObject wifi = root.value(QLatin1String("wifi")).toObject();
    p.wifiBackend = stringKey(wifi, "backend");
    const QJsonObject modem = root.value(QLatin1String("modem")).toObject();
    p.modemBackend = stringKey(modem, "backend");
    const QJsonObject orientation = root.value(QLatin1String("orientation")).toObject();
    p.orientationBackend = stringKey(orientation, "backend");
    const QJsonValue bottomUp = orientation.value(QLatin1String("bottom_up"));
    p.orientationBottomUp = bottomUp.isBool() && bottomUp.toBool();
    const QJsonObject ambientLight = root.value(QLatin1String("ambientLight")).toObject();
    p.ambientLightBackend = stringKey(ambientLight, "backend");
    // "keys" is a list of device names; entries that are not non-empty strings are skipped.
    const QJsonArray keys = root.value(QLatin1String("keys")).toArray();
    for (const QJsonValue &v : keys) {
        const QString name = v.isString() ? v.toString().trimmed() : QString();
        if (!name.isEmpty())
            p.keysDevices.append(name);
    }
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
