#include "linuxbackends.h"
#include "orientation.h"
#include "volume.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDebug>
#include <QDir>
#include <QProcess>
#include <QSocketNotifier>
#include <QVariant>

#ifdef __linux__
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <cerrno>
#endif

static const int kBrightnessCallTimeoutMs = 5000;
static const int kPowerCallTimeoutMs = 10000;

// ---- Display ----------------------------------------------------------------------------------------

LogindDisplayBackend::LogindDisplayBackend(const BacklightDevice &device, const QString &output, QObject *parent)
    : QObject(parent), m_device(device), m_output(output)
{
}

int LogindDisplayBackend::readBrightness()
{
    if (!m_device.isValid())
        return -1;
    return readSysfsInt(m_device.dir + QStringLiteral("/brightness"));
}

void LogindDisplayBackend::writeBrightness(int value)
{
    if (!m_device.isValid())
        return;
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.login1"), QStringLiteral("/org/freedesktop/login1/session/auto"),
        QStringLiteral("org.freedesktop.login1.Session"), QStringLiteral("SetBrightness"));
    msg << QStringLiteral("backlight") << m_device.name << QVariant::fromValue(static_cast<quint32>(value));
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, kBrightnessCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [watcher](QDBusPendingCallWatcher *w) {
        const QDBusPendingReply<> reply = *w;
        if (reply.isError())
            qWarning().noquote() << "display: SetBrightness failed:" << reply.error().message();
        watcher->deleteLater();
    });
}

void LogindDisplayBackend::setScreenPower(bool on)
{
    // Argument list, no shell: the "*" goes to wlopm as is (all outputs).
    QProcess::startDetached(QStringLiteral("wlopm"), {on ? QStringLiteral("--on") : QStringLiteral("--off"), QStringLiteral("*")});
}

void LogindDisplayBackend::setRotation(int degrees)
{
    if (!isValidRotation(degrees)) {
        qWarning() << "display: invalid rotation" << degrees;
        return;
    }
    const QString transform = transformForRotation(degrees);
    if (!m_output.isEmpty()) {
        applyTransform(transform);
        return;
    }

    // No output configured: take the first one `wlr-randr` lists, once. Requests that arrive while the
    // listing runs only keep the latest transform.
    m_pendingTransform = transform;
    if (m_resolving)
        return;
    m_resolving = true;
    auto *list = new QProcess(this);
    connect(list, &QProcess::finished, this, [this, list]() {
        const QString name = firstWlrRandrOutput(QString::fromUtf8(list->readAllStandardOutput()));
        list->deleteLater();
        m_resolving = false;
        if (name.isEmpty()) {
            qWarning() << "display: wlr-randr lists no output, cannot rotate";
            return;
        }
        m_output = name;
        applyTransform(m_pendingTransform);
    });
    connect(list, &QProcess::errorOccurred, this, [this, list](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        qWarning() << "display: wlr-randr failed to start";
        list->deleteLater();
        m_resolving = false;
    });
    list->start(QStringLiteral("wlr-randr"), QStringList());
}

void LogindDisplayBackend::applyTransform(const QString &transform)
{
    // Argument list, no shell.
    QProcess::startDetached(QStringLiteral("wlr-randr"),
                            {QStringLiteral("--output"), m_output, QStringLiteral("--transform"), transform});
}

// ---- Power ------------------------------------------------------------------------------------------

LogindPowerBackend::LogindPowerBackend(QObject *parent) : QObject(parent) {}

void LogindPowerBackend::reboot(std::function<void(const QString &error)> done) { call(QStringLiteral("Reboot"), std::move(done)); }

void LogindPowerBackend::powerOff(std::function<void(const QString &error)> done) { call(QStringLiteral("PowerOff"), std::move(done)); }

void LogindPowerBackend::call(const QString &method, std::function<void(const QString &error)> done)
{
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.login1"), QStringLiteral("/org/freedesktop/login1"),
        QStringLiteral("org.freedesktop.login1.Manager"), method);
    msg << false;  // interactive: do not ask polkit for a password prompt
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, kPowerCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [watcher, done](QDBusPendingCallWatcher *w) {
        const QDBusPendingReply<> reply = *w;
        QString error;
        if (reply.isError()) {
            error = reply.error().message();
            if (error.isEmpty())
                error = reply.error().name();
        }
        watcher->deleteLater();
        if (done)
            done(error);
    });
}

// ---- Keys -------------------------------------------------------------------------------------------

EvdevKeysBackend::EvdevKeysBackend(const QStringList &names, const QString &inputRoot, QObject *parent)
    : QObject(parent), m_names(names), m_root(inputRoot)
{
}

EvdevKeysBackend::~EvdevKeysBackend()
{
#ifdef __linux__
    for (const Device &d : std::as_const(m_devices))
        ::close(d.fd);
#endif
}

void EvdevKeysBackend::start(std::function<void()> power, std::function<void(int direction)> volume)
{
    m_power = std::move(power);
    m_volume = std::move(volume);
#ifdef __linux__
    int opened = openDevices(m_names);
    if (opened == 0 && !m_names.isEmpty()) {
        qWarning().noquote() << "keys: none of the configured devices" << m_names << "found, auto-detecting";
        opened = openDevices(QStringList());
    }
    if (opened == 0)
        qWarning() << "keys: no readable key devices in" << m_root << "(is the user allowed to read them?)";
#endif
}

#ifdef __linux__
static bool testBit(const unsigned long *bits, int bit)
{
    const int perWord = static_cast<int>(sizeof(unsigned long) * 8);
    return (bits[bit / perWord] >> (bit % perWord)) & 1UL;
}

// Opens the event devices to watch: those called one of `names`, or with an empty list every
// /dev/input/event* that has KEY_POWER, KEY_VOLUMEUP or KEY_VOLUMEDOWN. Read-only and non-blocking,
// never EVIOCGRAB. Returns how many devices are watched.
int EvdevKeysBackend::openDevices(const QStringList &names)
{
    int opened = 0;
    const QDir dir(m_root);
    const QStringList files = dir.entryList({QStringLiteral("event*")}, QDir::System | QDir::Files | QDir::Readable, QDir::Name);
    for (const QString &file : files) {
        const QByteArray path = dir.filePath(file).toLocal8Bit();
        const int fd = ::open(path.constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        bool wanted = false;
        if (!names.isEmpty()) {
            char name[256] = {};
            wanted = ::ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0 && names.contains(QString::fromLocal8Bit(name));
        } else {
            unsigned long keys[KEY_MAX / (sizeof(unsigned long) * 8) + 1] = {};
            wanted = ::ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0
                     && (testBit(keys, KEY_POWER) || testBit(keys, KEY_VOLUMEUP) || testBit(keys, KEY_VOLUMEDOWN));
        }
        if (!wanted) {
            ::close(fd);
            continue;
        }
        auto *notifier = new QSocketNotifier(fd, QSocketNotifier::Read, this);
        connect(notifier, &QSocketNotifier::activated, this, [this, fd]() { onDeviceReadable(fd); });
        m_devices.append({fd, notifier});
        ++opened;
        qInfo().noquote() << "keys: watching" << path;
    }
    return opened;
}

void EvdevKeysBackend::onDeviceReadable(int fd)
{
    input_event events[32];
    for (;;) {
        const ssize_t n = ::read(fd, events, sizeof(events));
        if (n < 0) {
            if (errno != EAGAIN && errno != EINTR)
                closeDevice(fd);  // e.g. ENODEV: the device went away
            return;
        }
        if (n == 0)
            return;
        const int count = static_cast<int>(n / static_cast<ssize_t>(sizeof(input_event)));
        for (int i = 0; i < count; ++i) {
            const input_event &ev = events[i];
            if (ev.type != EV_KEY)
                continue;
            if (ev.code == KEY_POWER && ev.value == 1) {
                if (m_power)
                    m_power();
            } else if ((ev.code == KEY_VOLUMEUP || ev.code == KEY_VOLUMEDOWN) && (ev.value == 1 || ev.value == 2)) {
                if (m_volume)
                    m_volume(ev.code == KEY_VOLUMEUP ? 1 : -1);
            }
        }
    }
}

void EvdevKeysBackend::closeDevice(int fd)
{
    for (int i = 0; i < m_devices.size(); ++i) {
        if (m_devices.at(i).fd != fd)
            continue;
        m_devices.at(i).notifier->setEnabled(false);
        m_devices.at(i).notifier->deleteLater();
        ::close(fd);
        m_devices.removeAt(i);
        return;
    }
}
#else
int EvdevKeysBackend::openDevices(const QStringList &) { return 0; }
void EvdevKeysBackend::onDeviceReadable(int) {}
void EvdevKeysBackend::closeDevice(int) {}
#endif

// ---- Audio ------------------------------------------------------------------------------------------

WpctlAudioBackend::WpctlAudioBackend(QObject *parent) : QObject(parent) {}

void WpctlAudioBackend::readVolume(std::function<void(bool ok, int percent)> done)
{
    auto *get = new QProcess(this);
    connect(get, &QProcess::finished, this, [get, done]() {
        const int percent = volumePercentFromWpctl(QString::fromUtf8(get->readAllStandardOutput()));
        get->deleteLater();
        done(true, percent);
    });
    connect(get, &QProcess::errorOccurred, this, [get, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        qWarning() << "audio: wpctl get-volume failed to start";
        get->deleteLater();
        done(false, -1);
    });
    get->start(QStringLiteral("wpctl"), {QStringLiteral("get-volume"), QStringLiteral("@DEFAULT_AUDIO_SINK@")});
}

void WpctlAudioBackend::changeVolume(int deltaPercent, std::function<void(bool ok)> done)
{
    const QString delta = QString::number(qAbs(deltaPercent)) + QStringLiteral("%")
                          + (deltaPercent > 0 ? QStringLiteral("+") : QStringLiteral("-"));
    auto *set = new QProcess(this);
    connect(set, &QProcess::finished, this, [set, done]() {
        set->deleteLater();
        done(true);
    });
    connect(set, &QProcess::errorOccurred, this, [set, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        qWarning() << "audio: wpctl set-volume failed to start";
        set->deleteLater();
        done(false);
    });
    set->start(QStringLiteral("wpctl"),
               {QStringLiteral("set-volume"), QStringLiteral("-l"), QStringLiteral("1.0"),
                QStringLiteral("@DEFAULT_AUDIO_SINK@"), delta});
}

// ---- Factories --------------------------------------------------------------------------------------

std::unique_ptr<DisplayBackend> createDisplayBackend(const DeviceProfile &profile, const QString &backlightRoot)
{
    if (!profile.displayBackend.isEmpty() && profile.displayBackend != QLatin1String("logind"))
        qWarning() << "unknown display backend" << profile.displayBackend << "- using logind";
    return std::make_unique<LogindDisplayBackend>(findBacklightDevice(backlightRoot, profile.displayBacklight), profile.displayOutput);
}

std::unique_ptr<PowerBackend> createPowerBackend(const DeviceProfile &profile)
{
    if (!profile.powerBackend.isEmpty() && profile.powerBackend != QLatin1String("logind"))
        qWarning() << "unknown power backend" << profile.powerBackend << "- using logind";
    return std::make_unique<LogindPowerBackend>();
}

std::unique_ptr<KeysBackend> createKeysBackend(const DeviceProfile &profile)
{
    return std::make_unique<EvdevKeysBackend>(profile.keysDevices);
}

std::unique_ptr<AudioBackend> createAudioBackend(const DeviceProfile &profile)
{
    if (!profile.audioBackend.isEmpty() && profile.audioBackend != QLatin1String("wpctl"))
        qWarning() << "unknown audio backend" << profile.audioBackend << "- using wpctl";
    return std::make_unique<WpctlAudioBackend>();
}
