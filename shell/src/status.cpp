#include "status.h"
#include <QDir>
#include <QFile>

static QString readTrimmed(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    return QString::fromUtf8(f.readAll()).trimmed();
}

static Battery readSupplyDir(const QString &dir) {
    Battery b;
    bool ok = false;
    const int capacity = readTrimmed(dir + "/capacity").toInt(&ok);
    if (!ok || capacity < 0 || capacity > 100)
        return b;
    const QString status = readTrimmed(dir + "/status");
    b.percent = capacity;
    b.charging = status == "Charging";
    b.full = status == "Full";
    b.present = readTrimmed(dir + "/present") != "0";
    bool tempOk = false;
    const int tenths = readTrimmed(dir + "/temp").toInt(&tempOk);
    if (tempOk) {
        b.hasTemperature = true;
        b.temperatureC = tenths / 10.0;
    }
    return b;
}

Battery readBattery(const QString &powerSupplyRoot, const QString &name) {
    const QDir root(powerSupplyRoot);
    if (!name.isEmpty() && !name.contains('/') && !name.contains('\\') && name != "." && name != "..") {
        const QString dir = root.filePath(name);
        if (readTrimmed(dir + "/type") == "Battery")
            return readSupplyDir(dir);
    }
    const QStringList entries = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &entry : entries) {
        const QString dir = root.filePath(entry);
        if (readTrimmed(dir + "/type") == "Battery")
            return readSupplyDir(dir);
    }
    return Battery();
}

bool externalPowerOnline(const QString &powerSupplyRoot) {
    const QDir root(powerSupplyRoot);
    const QStringList entries = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &entry : entries) {
        const QString dir = root.filePath(entry);
        const QString type = readTrimmed(dir + "/type");
        if (type.isEmpty() || type == "Battery")
            continue;
        if (readTrimmed(dir + "/online") == "1")
            return true;
    }
    return false;
}

int signalBars(int dBm) {
    if (dBm >= -55) return 4;
    if (dBm >= -66) return 3;
    if (dBm >= -77) return 2;
    if (dBm >= -88) return 1;
    return 0;
}
