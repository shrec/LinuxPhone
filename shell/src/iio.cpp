#include "iio.h"
#include <algorithm>
#include <cmath>

IioChannelName parseIioChannelName(const QString &fileName)
{
    IioChannelName r;
    QString prefix;
    if (fileName.startsWith(QLatin1String("in_")))
        prefix = QStringLiteral("in_");
    else if (fileName.startsWith(QLatin1String("out_")))
        prefix = QStringLiteral("out_");
    else
        return r;
    const QStringList tokens = fileName.mid(prefix.size()).split(QLatin1Char('_'), Qt::SkipEmptyParts);
    if (tokens.size() < 2)
        return r;
    // The first token is the type, optionally followed by an index ("voltage3", "voltage0-voltage1").
    const QString first = tokens.first();
    int n = 0;
    while (n < first.size() && first.at(n).isLetter())
        ++n;
    if (n == 0)
        return r;
    r.type = first.left(n);
    r.index = first.mid(n);
    r.suffix = tokens.last();
    r.modifier = tokens.mid(1, tokens.size() - 2).join(QLatin1Char('_'));
    r.id = prefix + tokens.mid(0, tokens.size() - 1).join(QLatin1Char('_'));
    r.valid = true;
    return r;
}

int iioDeviceNumber(const QString &dirName)
{
    const QString head = QStringLiteral("iio:device");
    if (!dirName.startsWith(head))
        return -1;
    bool ok = false;
    const int n = dirName.mid(head.size()).toInt(&ok);
    return ok && n >= 0 ? n : -1;
}

IioScanType parseScanType(const QByteArray &input)
{
    IioScanType t;
    const QByteArray text = input.trimmed();
    const int size = text.size();
    if (size < 4 || text.at(2) != ':')
        return t;
    const QByteArray endian = text.left(2);
    if (endian == "le")
        t.bigEndian = false;
    else if (endian == "be")
        t.bigEndian = true;
    else
        return t;
    int pos = 3;
    if (text.at(pos) == 's')
        t.isSigned = true;
    else if (text.at(pos) == 'u')
        t.isSigned = false;
    else
        return t;
    ++pos;

    auto readInt = [&](int *out) -> bool {
        const int start = pos;
        long v = 0;
        while (pos < size && text.at(pos) >= '0' && text.at(pos) <= '9') {
            v = v * 10 + (text.at(pos) - '0');
            if (v > 100000)
                return false;
            ++pos;
        }
        if (pos == start)
            return false;
        *out = int(v);
        return true;
    };

    int real = 0;
    int storage = 0;
    int repeat = 1;
    int shift = 0;
    if (!readInt(&real))
        return t;
    if (pos >= size || text.at(pos) != '/')
        return t;
    ++pos;
    if (!readInt(&storage))
        return t;
    if (pos < size && text.at(pos) == 'X') {
        ++pos;
        if (!readInt(&repeat))
            return t;
    }
    if (pos < size) {
        if (text.mid(pos, 2) != ">>")
            return t;
        pos += 2;
        if (!readInt(&shift))
            return t;
    }
    if (pos != size)
        return t;
    if (storage != 8 && storage != 16 && storage != 32 && storage != 64)
        return t;
    if (real < 1 || real > storage || repeat < 1 || repeat > 64 || shift >= storage)
        return t;

    t.realBits = real;
    t.storageBits = storage;
    t.repeat = repeat;
    t.shift = shift;
    t.valid = true;
    return t;
}

QList<IioScanChannel> orderedScanChannels(const QList<IioScanChannel> &channels)
{
    QList<IioScanChannel> out;
    for (const IioScanChannel &c : channels) {
        if (c.index >= 0 && c.type.valid)
            out.append(c);
    }
    std::stable_sort(out.begin(), out.end(), [](const IioScanChannel &a, const IioScanChannel &b) { return a.index < b.index; });
    return out;
}

IioRecordLayout recordLayout(const QList<IioScanChannel> &channels)
{
    IioRecordLayout layout;
    int offset = 0;
    int widest = 1;
    for (const IioScanChannel &c : channels) {
        if (!c.enabled || !c.type.valid)
            continue;
        const int len = c.type.bytes();
        if (len <= 0)
            continue;
        offset = (offset + len - 1) / len * len;  // aligned to its own size, like the kernel does
        IioRecordField f;
        f.id = c.id;
        f.type = c.type;
        f.offset = offset;
        layout.fields.append(f);
        offset += len;
        widest = qMax(widest, len);
    }
    if (layout.fields.isEmpty())
        return layout;
    layout.size = (offset + widest - 1) / widest * widest;
    layout.valid = true;
    return layout;
}

qint64 decodeIioSample(const IioScanType &type, const char *data)
{
    if (!type.valid || !data)
        return 0;
    const int nbytes = type.storageBits / 8;
    quint64 u = 0;
    for (int i = 0; i < nbytes; ++i) {
        const quint64 b = quint8(data[type.bigEndian ? i : nbytes - 1 - i]);
        u = (u << 8) | b;
    }
    u >>= type.shift;
    if (type.realBits < 64) {
        const quint64 mask = (Q_UINT64_C(1) << type.realBits) - 1;
        u &= mask;
        if (type.isSigned && ((u >> (type.realBits - 1)) & 1))
            u |= ~mask;
    }
    return qint64(u);
}

int iioRecordCount(const IioRecordLayout &layout, const QByteArray &data)
{
    if (!layout.valid || layout.size <= 0)
        return 0;
    return int(data.size() / layout.size);
}

QList<qint64> decodeIioRecord(const IioRecordLayout &layout, const QByteArray &data, int record)
{
    QList<qint64> out;
    if (!layout.valid || layout.size <= 0 || record < 0)
        return out;
    if ((qint64(record) + 1) * layout.size > data.size())
        return out;
    const char *base = data.constData() + qint64(record) * layout.size;
    for (const IioRecordField &f : layout.fields)
        out.append(decodeIioSample(f.type, base + f.offset));
    return out;
}

static QString kindForType(const QString &type)
{
    if (type == QLatin1String("accel"))
        return QStringLiteral("accel");
    if (type == QLatin1String("anglvel"))
        return QStringLiteral("gyro");
    if (type == QLatin1String("magn"))
        return QStringLiteral("magnetometer");
    if (type == QLatin1String("proximity"))
        return QStringLiteral("proximity");
    if (type == QLatin1String("illuminance") || type == QLatin1String("intensity") || type == QLatin1String("light"))
        return QStringLiteral("light");
    if (type == QLatin1String("voltage"))
        return QStringLiteral("voltage");
    if (type == QLatin1String("temp"))
        return QStringLiteral("temperature");
    return QString();
}

QString iioKind(const QString &deviceName, const QStringList &channelTypes)
{
    const QStringList order = {QStringLiteral("accel"), QStringLiteral("gyro"), QStringLiteral("magnetometer"),
                               QStringLiteral("proximity"), QStringLiteral("light"), QStringLiteral("voltage"),
                               QStringLiteral("temperature")};
    int best = order.size();
    for (const QString &t : channelTypes) {
        const int rank = order.indexOf(kindForType(t));
        if (rank >= 0 && rank < best)
            best = rank;
    }
    if (best < order.size())
        return order.at(best);

    const QString n = deviceName.toLower();
    if (n.contains(QLatin1String("accel")))
        return QStringLiteral("accel");
    if (n.contains(QLatin1String("gyro")) || n.contains(QLatin1String("anglvel")))
        return QStringLiteral("gyro");
    if (n.contains(QLatin1String("magn")) || n.endsWith(QLatin1String("-mag")) || n.endsWith(QLatin1String("_mag")))
        return QStringLiteral("magnetometer");
    if (n.contains(QLatin1String("prox")))
        return QStringLiteral("proximity");
    if (n.contains(QLatin1String("light")) || n.contains(QLatin1String("illum")) || n.endsWith(QLatin1String("-als")))
        return QStringLiteral("light");
    if (n.contains(QLatin1String("adc")))
        return QStringLiteral("voltage");
    if (n.contains(QLatin1String("temp")))
        return QStringLiteral("temperature");
    return QStringLiteral("other");
}

QString iioUnit(const QString &channelType)
{
    if (channelType == QLatin1String("accel"))
        return QStringLiteral("m/s²");
    if (channelType == QLatin1String("anglvel"))
        return QStringLiteral("rad/s");
    if (channelType == QLatin1String("magn"))
        return QStringLiteral("G");
    if (channelType == QLatin1String("illuminance"))
        return QStringLiteral("lx");
    if (channelType == QLatin1String("temp"))
        return QStringLiteral("°C");
    if (channelType == QLatin1String("voltage"))
        return QStringLiteral("mV");
    if (channelType == QLatin1String("current"))
        return QStringLiteral("mA");
    if (channelType == QLatin1String("pressure"))
        return QStringLiteral("kPa");
    if (channelType == QLatin1String("humidityrelative"))
        return QStringLiteral("%");
    return QString();
}

double iioDisplayFactor(const QString &channelType)
{
    if (channelType == QLatin1String("temp") || channelType == QLatin1String("humidityrelative"))
        return 0.001;
    return 1.0;
}

bool parseIioNumber(const QByteArray &text, double *out)
{
    const QByteArray t = text.trimmed();
    if (t.isEmpty())
        return false;
    bool ok = false;
    const double v = t.toDouble(&ok);
    if (!ok || !std::isfinite(v))
        return false;
    *out = v;
    return true;
}

double iioValue(double raw, double scale, double offset, double factor)
{
    return (raw + offset) * scale * factor;
}

QString formatIioValue(double value)
{
    if (std::isnan(value) || std::isinf(value))
        return QStringLiteral("-");
    const double a = qAbs(value);
    const int decimals = a >= 1000.0 ? 0 : (a >= 100.0 ? 1 : 2);
    QString s = QString::number(value, 'f', decimals);
    if (s.startsWith(QLatin1Char('-'))) {  // "-0.00" is just 0
        bool zero = true;
        for (const QChar c : s.mid(1)) {
            if (c != QLatin1Char('0') && c != QLatin1Char('.'))
                zero = false;
        }
        if (zero)
            s.remove(0, 1);
    }
    return s;
}
