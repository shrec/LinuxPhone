#pragma once
#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>
#include <QtGlobal>

// Pure helpers for Linux IIO (industrial I/O) devices under /sys/bus/iio/devices: channel file names,
// buffer scan_type strings, buffer record decoding, kind detection and units. Qt6::Core only, no file
// access here (the sysfs and /dev reading is shell/system/iioreader.*).

// "in_accel_x_raw" -> type "accel", modifier "x", suffix "raw", id "in_accel_x".
// "in_voltage3_raw" -> type "voltage", index "3", id "in_voltage3". "in_intensity_both_raw" -> type
// "intensity", modifier "both". "in_timestamp_en" -> type "timestamp", suffix "en".
struct IioChannelName {
    bool valid = false;
    QString id;        // the name without the attribute suffix: "in_accel_x"
    QString type;      // "accel", "anglvel", "magn", "proximity", "intensity", "illuminance", "temp", "voltage" ...
    QString index;     // "3" for voltage3, "" without
    QString modifier;  // "x", "y", "z", "both", "ir" ... "" without
    QString suffix;    // "raw", "input", "scale", "offset", "en", "index", "type" ...
};
IioChannelName parseIioChannelName(const QString &fileName);

// "iio:device3" -> 3; anything else -> -1.
int iioDeviceNumber(const QString &dirName);

// The scan_type attribute of a buffered channel: "le:s32/32>>0", "be:u12/16>>4", "le:s16/16X3>>0".
struct IioScanType {
    bool valid = false;
    bool bigEndian = false;
    bool isSigned = false;
    int realBits = 0;     // significant bits
    int storageBits = 0;  // bits the sample takes in the record: 8, 16, 32 or 64
    int shift = 0;        // right shift before masking
    int repeat = 1;       // elements per sample (only the first one is decoded)
    int bytes() const { return storageBits / 8 * repeat; }
};
// Whitespace and a trailing newline are ignored. Anything malformed gives valid == false.
IioScanType parseScanType(const QByteArray &text);

// One entry of scan_elements: <name>_en, <name>_index, <name>_type.
struct IioScanChannel {
    QString id;  // "in_accel_x", "in_timestamp"
    int index = -1;
    bool enabled = false;
    IioScanType type;
};
// The channels that can be part of a record (index >= 0, valid type), in index order.
QList<IioScanChannel> orderedScanChannels(const QList<IioScanChannel> &channels);

// Where each enabled channel sits in one buffer record. The kernel aligns every sample to its own size
// and the record to the largest sample.
struct IioRecordField {
    QString id;
    IioScanType type;
    int offset = 0;
};
struct IioRecordLayout {
    bool valid = false;
    QList<IioRecordField> fields;
    int size = 0;  // bytes per record
};
// `channels` in index order (orderedScanChannels); only the enabled ones take part.
IioRecordLayout recordLayout(const QList<IioScanChannel> &channels);

// One sample as a number: byte order, shift, mask and sign extension applied. `data` must hold
// type.storageBits / 8 bytes.
qint64 decodeIioSample(const IioScanType &type, const char *data);

// The values of record number `record` (0-based) of `data`, one per field of the layout, in field order.
// Empty when the layout is invalid or `data` does not hold that record.
QList<qint64> decodeIioRecord(const IioRecordLayout &layout, const QByteArray &data, int record = 0);

// How many whole records `data` holds.
int iioRecordCount(const IioRecordLayout &layout, const QByteArray &data);

// Device kind from its channel types and name: "accel", "gyro", "magnetometer", "proximity", "light",
// "voltage", "temperature" or "other". Channel types win over the device name; several kinds present give
// the first of that list (an ADC with voltage and temperature channels is "voltage").
QString iioKind(const QString &deviceName, const QStringList &channelTypes);

// Unit shown with a channel type ("m/s²" for accel, "mV" for voltage ...), "" when it has none.
QString iioUnit(const QString &channelType);
// Factor from the sysfs unit to the shown unit: 0.001 for temp (milli degrees to degrees), else 1.
double iioDisplayFactor(const QString &channelType);

// A sysfs number (raw, scale, offset, input) as a double; false when the text is not a number.
bool parseIioNumber(const QByteArray &text, double *out);

// (raw + offset) * scale * factor.
double iioValue(double raw, double scale, double offset, double factor = 1.0);

// A reading as text: "-" for NaN, no decimals from 1000 up, one from 100, two otherwise.
QString formatIioValue(double value);
