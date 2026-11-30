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

class QThread;

// What one device gave on a poll: its state and one value per channel (NaN where there is none).
struct IioReading {
    IioDeviceReader::State state = IioDeviceReader::NoData;
    QList<double> values;
};

// Owns every IioDeviceReader and does all the IIO file access: listing, opening, the polled sysfs reads and
// the buffered /dev/iio reads, closing. It lives in one worker thread of SensorsService, so a slow read (a
// polled channel of the PMIC ADC blocks for a conversion) never stalls the GUI thread. Its slots are called
// through queued invocations and its results come back as queued signals; nothing here touches the GUI.
//
// One thread, polling the devices one after the other, on purpose: the sysfs reads of the one PMIC ADC
// serialize in the kernel anyway, so more threads would only queue up behind each other.
class IioPollWorker : public QObject {
    Q_OBJECT
public:
    explicit IioPollWorker(QObject *parent = nullptr);
    ~IioPollWorker() override;

    // Worker thread only (queued): lists and opens the devices, polls once, then polls every 200 ms.
    void begin(quint64 generation);
    // Lists and opens the devices again and polls once.
    void rescan(quint64 generation);
    // Stops the timer, closes every device and ends the thread's event loop.
    void shutdown();

signals:
    void scanned(quint64 generation, const QList<IioDeviceInfo> &devices, const QList<IioReading> &readings);
    void polled(quint64 generation, const QList<IioReading> &readings);

private:
    void poll();

    std::vector<std::unique_ptr<IioDeviceReader>> m_readers;
    QTimer *m_timer = nullptr;
    quint64 m_generation = 0;
};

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
        IioDeviceInfo info;  // what the worker found; the reader itself lives in the worker thread
        IioDeviceReader::State state = IioDeviceReader::NoData;
        QList<double> values;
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

    void startWorker();   // creates the thread and the worker and starts polling
    void stopWorker();    // asks the worker to close the devices and end; does not wait
    void retireThread();  // joins and deletes the thread of the last activation
    void onScanned(quint64 generation, const QList<IioDeviceInfo> &devices, const QList<IioReading> &readings);
    void onPolled(quint64 generation, const QList<IioReading> &readings);
    void applyReadings(const QList<IioReading> &readings);
    Shown shownFor(const Entry &entry) const;
    QVariantList proxyChannels(const QString &kind) const;
    void claimForKind(const QString &kind);
    void releaseClaims();
    void callProxy(const QString &method);
    void requestProxy();
    void applyProxy(const QVariantMap &props);

    std::vector<Entry> m_entries;
    QThread *m_thread = nullptr;        // runs m_worker; one thread per activation, joined in retireThread()
    IioPollWorker *m_worker = nullptr;  // lives in m_thread; null while inactive
    quint64 m_generation = 0;           // bumped on every (re)scan and stop: results of older ones are dropped
    bool m_active = false;
    ProxyState m_proxy;
    bool m_proxyPending = false;
    QSet<QString> m_claimed;  // kinds claimed through the proxy
};
