#pragma once
#include <limits>
#include <QByteArray>
#include <QList>
#include <QString>
#include "iio.h"

// Reading IIO devices from sysfs and /dev (Linux only). The pure parsing lives in shell/src/iio.*; this
// file is the file access around it. Used by SensorsService (sensorsservice.h) and only while the dashboard
// is open.

// One channel the dashboard shows.
struct IioChannelInfo {
    QString id;      // "in_accel_x"
    QString type;    // "accel"
    QString label;   // "x", "both", "voltage3", "proximity" ... or the device's own <id>_label
    QString unit;    // shown unit ("" for counts)
    double scale = 1.0;
    double offset = 0.0;
    double factor = 1.0;      // sysfs unit -> shown unit (iioDisplayFactor)
    bool processed = false;   // *_input: the kernel already scaled it
    QString rawPath;          // polled devices: the sysfs file to read; empty for buffered ones
};

struct IioDeviceInfo {
    int number = -1;               // iio:deviceN
    QString name;                  // the `name` attribute, e.g. "qcom-smgr-accel"
    QString dir;                   // /sys/bus/iio/devices/iio:deviceN
    QString kind;                  // iioKind(): "accel", "gyro", "magnetometer", "proximity", "light", ...
    bool buffered = false;         // only the buffer carries data: no *_raw / *_input attribute
    QList<IioChannelInfo> channels;        // what is shown (the timestamp is not a channel)
    QList<IioScanChannel> scanChannels;    // buffered devices: scan_elements in index order
    QString bufferDir;             // dir/buffer or dir/buffer0 ("" when there is none)
};

// Every iio:deviceN under `root`, in device number order. Missing or unreadable attributes only leave
// things out; nothing here needs permissions beyond reading sysfs.
QList<IioDeviceInfo> scanIioDevices(const QString &root = QStringLiteral("/sys/bus/iio/devices"));

// Reads one device. Polled devices read their *_raw / *_input files on every poll(). Buffered devices
// (all qcom-smgr-* on the Mi A2) are set up on start(): the channels and the buffer are enabled and
// /dev/iio:deviceN is opened; poll() drains the records and keeps the newest. stop() disables the buffer
// again and closes the node. A busy /dev node (iio-sensor-proxy has the sensor) gives InUse.
class IioDeviceReader {
public:
    enum State { NoData, Ok, InUse, NoPermission };

    explicit IioDeviceReader(const IioDeviceInfo &info, const QString &devRoot = QStringLiteral("/dev"));
    ~IioDeviceReader();
    IioDeviceReader(const IioDeviceReader &) = delete;
    IioDeviceReader &operator=(const IioDeviceReader &) = delete;

    const IioDeviceInfo &info() const { return m_info; }
    void start();
    void stop();
    // Reads what is new and returns the state: Ok once a value has been read since start().
    State poll();
    State state() const { return m_state; }
    // One value per info().channels entry, in the shown unit; NaN where there is none.
    QList<double> values() const { return m_values; }

private:
    void startBuffered();
    void pollBuffered();
    void pollPolled();
    void failWith(int err);

    IioDeviceInfo m_info;
    QString m_devRoot;
    State m_state = NoData;
    QList<double> m_values;
    int m_fd = -1;
    IioRecordLayout m_layout;
    QList<int> m_fieldOfChannel;  // per channel: its field in the record, -1 when it is not part of it
    QByteArray m_pending;         // bytes read but not yet a whole record
    bool m_gotData = false;
};
