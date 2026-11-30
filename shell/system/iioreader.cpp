#include "iioreader.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <fcntl.h>
#include <unistd.h>
#include <QDir>
#include <QFile>
#include <QStringList>

static const double kNaN = std::numeric_limits<double>::quiet_NaN();

// A whole sysfs attribute as text, empty when missing. Attributes are small.
static QByteArray readText(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.read(4096);
}

// Reads a sysfs attribute with errno: `err` is 0 when it was read.
static QByteArray readAttribute(const QString &path, int *err)
{
    const QByteArray p = path.toLocal8Bit();
    const int fd = ::open(p.constData(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        *err = errno;
        return QByteArray();
    }
    char buf[256];
    const ssize_t n = ::read(fd, buf, sizeof buf);
    *err = n < 0 ? errno : 0;
    ::close(fd);
    return n > 0 ? QByteArray(buf, int(n)) : QByteArray();
}

// Writes a sysfs attribute; false with `err` set (EBUSY, EACCES ...) when it did not go through.
static bool writeAttribute(const QString &path, const QByteArray &value, int *err)
{
    const QByteArray p = path.toLocal8Bit();
    const int fd = ::open(p.constData(), O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        *err = errno;
        return false;
    }
    const ssize_t n = ::write(fd, value.constData(), size_t(value.size()));
    *err = n < 0 ? errno : 0;
    ::close(fd);
    return n >= 0;
}

// The first of `names` (relative to `dir`) that holds a number, else `fallback`.
static double firstNumber(const QString &dir, const QStringList &names, double fallback)
{
    for (const QString &name : names) {
        double v = 0;
        if (parseIioNumber(readText(dir + QLatin1Char('/') + name), &v))
            return v;
    }
    return fallback;
}

// Scale and offset of a channel: <id>_scale, then in_<type><index>_scale, then in_<type>_scale.
static void readScaleAndOffset(const QString &dir, const IioChannelName &n, IioChannelInfo *ch)
{
    const QString prefix = n.id.startsWith(QLatin1String("out_")) ? QStringLiteral("out_") : QStringLiteral("in_");
    const QStringList scales = {n.id + QStringLiteral("_scale"), prefix + n.type + n.index + QStringLiteral("_scale"),
                                prefix + n.type + QStringLiteral("_scale")};
    const QStringList offsets = {n.id + QStringLiteral("_offset"), prefix + n.type + n.index + QStringLiteral("_offset"),
                                 prefix + n.type + QStringLiteral("_offset")};
    ch->scale = firstNumber(dir, scales, 1.0);
    ch->offset = firstNumber(dir, offsets, 0.0);
}

static QString channelLabel(const QString &dir, const IioChannelName &n)
{
    const QString own = QString::fromUtf8(readText(dir + QLatin1Char('/') + n.id + QStringLiteral("_label"))).trimmed();
    if (!own.isEmpty())
        return own;
    const QString base = n.type + n.index;
    if (n.modifier.isEmpty())
        return base;
    return n.index.isEmpty() ? n.modifier : base + QLatin1Char('_') + n.modifier;
}

static IioChannelInfo makeChannel(const QString &dir, const IioChannelName &n)
{
    IioChannelInfo ch;
    ch.id = n.id;
    ch.type = n.type;
    ch.label = channelLabel(dir, n);
    ch.unit = iioUnit(n.type);
    ch.factor = iioDisplayFactor(n.type);
    readScaleAndOffset(dir, n, &ch);
    return ch;
}

QList<IioDeviceInfo> scanIioDevices(const QString &root)
{
    QList<IioDeviceInfo> out;
    const QDir rootDir(root);
    const QStringList names = rootDir.entryList(QStringList{QStringLiteral("iio:device*")},
                                                QDir::AllEntries | QDir::NoDotAndDotDot, QDir::NoSort);
    for (const QString &dirName : names) {
        const int number = iioDeviceNumber(dirName);
        if (number < 0)
            continue;
        IioDeviceInfo info;
        info.number = number;
        info.dir = rootDir.filePath(dirName);
        info.name = QString::fromUtf8(readText(info.dir + QStringLiteral("/name"))).trimmed();
        if (info.name.isEmpty())
            info.name = dirName;

        QStringList types;

        // Polled channels: *_raw, or *_input where the kernel already scaled the value.
        const QStringList files = QDir(info.dir).entryList(QDir::Files, QDir::Name);
        QStringList seen;
        for (const QString &file : files) {
            const IioChannelName n = parseIioChannelName(file);
            if (!n.valid || n.type == QLatin1String("timestamp"))
                continue;
            if (n.suffix != QLatin1String("raw") && n.suffix != QLatin1String("input"))
                continue;
            if (seen.contains(n.id))
                continue;  // a channel with both *_input and *_raw: the first one in name order (input) is used
            seen.append(n.id);
            IioChannelInfo ch = makeChannel(info.dir, n);
            ch.rawPath = info.dir + QLatin1Char('/') + file;
            if (n.suffix == QLatin1String("input")) {
                ch.processed = true;
                ch.scale = 1.0;
                ch.offset = 0.0;
            }
            info.channels.append(ch);
            types.append(n.type);
        }

        // Buffer: scan_elements/<id>_en, _index and _type.
        const QString scanDir = info.dir + QStringLiteral("/scan_elements");
        QList<IioScanChannel> scan;
        for (const QString &file : QDir(scanDir).entryList(QDir::Files, QDir::Name)) {
            const IioChannelName n = parseIioChannelName(file);
            if (!n.valid || n.suffix != QLatin1String("en"))
                continue;
            IioScanChannel sc;
            sc.id = n.id;
            sc.enabled = readText(scanDir + QLatin1Char('/') + n.id + QStringLiteral("_en")).trimmed() == "1";
            bool ok = false;
            sc.index = readText(scanDir + QLatin1Char('/') + n.id + QStringLiteral("_index")).trimmed().toInt(&ok);
            if (!ok)
                sc.index = -1;
            sc.type = parseScanType(readText(scanDir + QLatin1Char('/') + n.id + QStringLiteral("_type")));
            scan.append(sc);
        }
        info.scanChannels = orderedScanChannels(scan);
        if (QDir(info.dir + QStringLiteral("/buffer")).exists())
            info.bufferDir = info.dir + QStringLiteral("/buffer");
        else if (QDir(info.dir + QStringLiteral("/buffer0")).exists())
            info.bufferDir = info.dir + QStringLiteral("/buffer0");

        info.buffered = info.channels.isEmpty() && !info.scanChannels.isEmpty() && !info.bufferDir.isEmpty();
        if (info.buffered) {
            for (const IioScanChannel &sc : std::as_const(info.scanChannels)) {
                const IioChannelName n = parseIioChannelName(sc.id + QStringLiteral("_en"));
                if (!n.valid || n.type == QLatin1String("timestamp"))
                    continue;
                info.channels.append(makeChannel(info.dir, n));
                types.append(n.type);
            }
        }
        info.kind = iioKind(info.name, types);
        out.append(info);
    }
    std::sort(out.begin(), out.end(), [](const IioDeviceInfo &a, const IioDeviceInfo &b) { return a.number < b.number; });
    return out;
}

IioDeviceReader::IioDeviceReader(const IioDeviceInfo &info, const QString &devRoot) : m_info(info), m_devRoot(devRoot) {}

IioDeviceReader::~IioDeviceReader() { stop(); }

void IioDeviceReader::start()
{
    stop();
    m_state = NoData;
    m_gotData = false;
    m_pending.clear();
    m_values.clear();
    for (int i = 0; i < m_info.channels.size(); ++i)
        m_values.append(kNaN);
    if (m_info.buffered)
        startBuffered();
}

void IioDeviceReader::stop()
{
    if (m_fd >= 0) {
        int err = 0;
        writeAttribute(m_info.bufferDir + QStringLiteral("/enable"), "0", &err);
        ::close(m_fd);
        m_fd = -1;
    }
    m_pending.clear();
}

// A failed open or write: EBUSY means somebody else (iio-sensor-proxy) has the sensor, EACCES / EPERM that
// the user may not use it, anything else that there is nothing to read.
void IioDeviceReader::failWith(int err)
{
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
    if (err == EBUSY)
        m_state = InUse;
    else if (err == EACCES || err == EPERM)
        m_state = NoPermission;
    else
        m_state = NoData;
}

void IioDeviceReader::startBuffered()
{
    // The character device first: it can only be opened once, so EBUSY here is "in use" and nothing of the
    // other owner's setup has been touched.
    const QByteArray node = (m_devRoot + QStringLiteral("/iio:device") + QString::number(m_info.number)).toLocal8Bit();
    m_fd = ::open(node.constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (m_fd < 0) {
        failWith(errno);
        return;
    }

    const QString enable = m_info.bufferDir + QStringLiteral("/enable");
    int err = 0;
    writeAttribute(enable, "0", &err);  // channels can only change while the buffer is off; a failure shows below

    // Channels in index order, all of them: the record layout needs every enabled one (timestamp included).
    QList<IioScanChannel> channels = m_info.scanChannels;
    const QString scanDir = m_info.dir + QStringLiteral("/scan_elements");
    for (IioScanChannel &c : channels) {
        const bool timestamp = c.id == QLatin1String("in_timestamp");
        if (!writeAttribute(scanDir + QLatin1Char('/') + c.id + QStringLiteral("_en"), "1", &err)) {
            if (timestamp)
                continue;  // a sensor without a usable timestamp still gives values
            failWith(err);
            return;
        }
        c.enabled = true;
    }
    m_layout = recordLayout(channels);
    if (!m_layout.valid) {
        failWith(ENODATA);
        return;
    }
    m_fieldOfChannel.clear();
    for (const IioChannelInfo &ch : std::as_const(m_info.channels)) {
        int field = -1;
        for (int i = 0; i < m_layout.fields.size(); ++i) {
            if (m_layout.fields.at(i).id == ch.id) {
                field = i;
                break;
            }
        }
        m_fieldOfChannel.append(field);
    }

    writeAttribute(m_info.bufferDir + QStringLiteral("/length"), "32", &err);  // best effort
    if (!writeAttribute(enable, "1", &err)) {
        failWith(err);
        return;
    }
}

IioDeviceReader::State IioDeviceReader::poll()
{
    if (m_info.buffered)
        pollBuffered();
    else
        pollPolled();
    return m_state;
}

void IioDeviceReader::pollBuffered()
{
    if (m_fd < 0)
        return;  // the state was decided in start()
    char buf[4096];
    for (int rounds = 0; rounds < 16; ++rounds) {
        const ssize_t n = ::read(m_fd, buf, sizeof buf);
        if (n <= 0)
            break;  // EAGAIN: nothing more right now
        m_pending.append(buf, int(n));
    }
    const int count = iioRecordCount(m_layout, m_pending);
    if (count > 0) {
        // Only the newest record counts; the older ones are what happened since the last poll.
        const QList<qint64> raw = decodeIioRecord(m_layout, m_pending, count - 1);
        for (int i = 0; i < m_info.channels.size() && i < m_fieldOfChannel.size(); ++i) {
            const int field = m_fieldOfChannel.at(i);
            if (field < 0 || field >= raw.size())
                continue;
            const IioChannelInfo &ch = m_info.channels.at(i);
            m_values[i] = iioValue(double(raw.at(field)), ch.scale, ch.offset, ch.factor);
        }
        m_pending.remove(0, count * m_layout.size);
        m_gotData = true;
    }
    if (m_pending.size() > 65536)
        m_pending.clear();  // cannot happen with whole records; a broken layout must not grow forever
    m_state = m_gotData ? Ok : NoData;
}

void IioDeviceReader::pollPolled()
{
    bool any = false;
    bool denied = false;
    for (int i = 0; i < m_info.channels.size(); ++i) {
        const IioChannelInfo &ch = m_info.channels.at(i);
        int err = 0;
        const QByteArray text = readAttribute(ch.rawPath, &err);
        double raw = 0;
        if (err == 0 && parseIioNumber(text, &raw)) {
            m_values[i] = ch.processed ? raw * ch.factor : iioValue(raw, ch.scale, ch.offset, ch.factor);
            any = true;
        } else {
            m_values[i] = kNaN;
            if (err == EACCES || err == EPERM)
                denied = true;
        }
    }
    m_state = any ? Ok : (denied ? NoPermission : NoData);
}
