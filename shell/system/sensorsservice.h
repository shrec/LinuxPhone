#pragma once
#include <memory>
#include <vector>
#include <QAbstractListModel>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include "iioreader.h"

// QML: `import Revive.System`, then `ListView { model: Sensors }` with the roles name, kind, state, source
// and channels. Every IIO device of the phone (/sys/bus/iio/devices): accelerometer, gyroscope,
// magnetometer, proximity, light, the PMIC ADCs ...
//
//   name      the device's name, e.g. "qcom-smgr-accel"
//   kind      "accel", "gyro", "magnetometer", "proximity", "light", "voltage", "temperature", "other"
//   deviceState  (not "state": an Item delegate has that property already)
//             "ok" (values arrive), "nodata" (nothing read yet or the device gives nothing),
//             "inuse" (another process, iio-sensor-proxy, owns the device) or "noperm" (not allowed)
//   source    where the shown values come from: "sysfs", "buffer" or "proxy"
//   channels  list of maps: label, unit, value (number, 0 when there is none), valid (false: show "-"),
//             text (the shown value), isBool (value is 0 / 1: show yes / no)
//
// Sensors are only read while `active` is true (the dashboard is open), about five times a second; the
// list is read again every time it becomes active. A device that is "inuse" shows what iio-sensor-proxy
// reports for it (orientation, light level, proximity, compass heading) instead: the service then claims
// the sensor through the proxy on a connection of its own, and releases it when `active` turns false.
class SensorsService : public QAbstractListModel {
    Q_OBJECT
    QML_NAMED_ELEMENT(Sensors)
    QML_SINGLETON
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)               // devices listed
    Q_PROPERTY(int workingCount READ workingCount NOTIFY changed)       // devices that currently show values
public:
    enum Role { NameRole = Qt::UserRole + 1, KindRole, StateRole, SourceRole, ChannelsRole };

    explicit SensorsService(QObject *parent = nullptr);
    ~SensorsService() override;

    bool active() const { return m_active; }
    // True while the dashboard is open: lists the devices again, opens them and polls every 200 ms.
    // False: everything is closed and released.
    void setActive(bool active);
    int count() const { return int(m_entries.size()); }
    int workingCount() const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Lists and opens the devices again (only while active).
    Q_INVOKABLE void refresh();

signals:
    void activeChanged();
    void countChanged();
    void changed();

private:
    // What the model shows for one device.
    struct Shown {
        QString state;
        QString source;
        QVariantList channels;
        bool operator==(const Shown &o) const { return state == o.state && source == o.source && channels == o.channels; }
    };
    struct Entry {
        std::unique_ptr<IioDeviceReader> reader;
        Shown shown;
    };
    // What net.hadess.SensorProxy reports.
    struct ProxyState {
        bool present = false;
        bool hasAccel = false;
        QString orientation;
        bool hasLight = false;
        double lux = -1.0;
        QString lightUnit;
        bool hasProximity = false;
        bool near = false;
        bool hasCompass = false;
        double heading = -1.0;
    };

    void rescan();
    void tick();
    Shown shownFor(const Entry &entry) const;
    QVariantList proxyChannels(const QString &kind) const;
    void claimForKind(const QString &kind);
    void releaseClaims();
    void callProxy(const QString &method);
    void requestProxy();
    void applyProxy(const QVariantMap &props);

    std::vector<Entry> m_entries;
    QTimer m_timer;
    bool m_active = false;
    ProxyState m_proxy;
    bool m_proxyPending = false;
    QSet<QString> m_claimed;  // kinds claimed through the proxy
};
