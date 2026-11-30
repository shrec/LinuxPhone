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
#include <QTimer>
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

// phoc sometimes refuses a DPMS change ("ERROR: Setting power mode for output 'DSI-1' failed.", 33 times in
// one boot on the Mi A2), e.g. while an output commit is still pending. A fire-and-forget wlopm then leaves
// the panel off while the shell believes it is on. So one wlopm runs at a time (two quick presses must not
// race), the latest requested state wins, and a refused change is retried a few times.
static const int kWlopmRetryDelayMs = 150;
static const int kWlopmMaxAttempts = 5;

void LogindDisplayBackend::setScreenPower(bool on)
{
    m_wantedOn = on;
    if (m_wlopmRunning)
        return; // finishWlopm() runs again if the wanted state differs from what this run applies
    if (m_retryTimer && m_retryTimer->isActive()) {
        if (on == m_wlopmOn)
            return; // the pending retry already asks for this state
        m_retryTimer->stop(); // a newer wanted state replaces the pending retry
    }
    m_attempts = 0;
    startWlopm();
}

void LogindDisplayBackend::startWlopm()
{
    if (!m_wlopm) {
        m_wlopm = new QProcess(this);
        connect(m_wlopm, &QProcess::finished, this, [this]() {
            const QString err = QString::fromUtf8(m_wlopm->readAllStandardError()).trimmed();
            const bool failed = m_wlopm->exitStatus() != QProcess::NormalExit || m_wlopm->exitCode() != 0
                                || err.contains(QStringLiteral("failed"));
            finishWlopm(failed, err);
        });
        // Queued: finishWlopm() may start() again, which must not happen inside QProcess's own startup-failure path.
        connect(m_wlopm, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                finishWlopm(true, m_wlopm->errorString());
        }, Qt::QueuedConnection);
        m_retryTimer = new QTimer(this);
        m_retryTimer->setSingleShot(true);
        m_retryTimer->setInterval(kWlopmRetryDelayMs);
        connect(m_retryTimer, &QTimer::timeout, this, [this]() { startWlopm(); });
    }
    m_wlopmOn = m_wantedOn;
    m_wlopmRunning = true;
    // Argument list, no shell: the "*" goes to wlopm as is (all outputs).
    m_wlopm->start(QStringLiteral("wlopm"), {m_wlopmOn ? QStringLiteral("--on") : QStringLiteral("--off"), QStringLiteral("*")});
}

void LogindDisplayBackend::finishWlopm(bool failed, const QString &err)
{
    m_wlopmRunning = false;
    if (m_wantedOn != m_wlopmOn) {
        m_attempts = 0;
        startWlopm(); // latest press wins, in order
        return;
    }
    if (!failed) {
        m_attempts = 0;
        return;
    }
    if (++m_attempts >= kWlopmMaxAttempts) {
        qWarning().noquote() << "display: wlopm" << (m_wlopmOn ? "--on" : "--off") << "failed after" << m_attempts
                             << "attempts:" << err;
        m_attempts = 0;
        return;
    }
    m_retryTimer->start();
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

static constexpr int kRepeatDelayMs = 400;     // a held volume key waits this long before it starts repeating
static constexpr int kRepeatIntervalMs = 100;  // then steps once per this interval until released

EvdevKeysBackend::EvdevKeysBackend(const QStringList &names, const QString &inputRoot, QObject *parent)
    : QObject(parent), m_names(names), m_root(inputRoot), m_repeatTimer(this)
{
    m_repeatTimer.setSingleShot(false);
    connect(&m_repeatTimer, &QTimer::timeout, this, [this]() { onRepeatTimeout(); });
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
            } else if (ev.code == KEY_VOLUMEUP || ev.code == KEY_VOLUMEDOWN) {
                // Kernel repeats (value 2) are ignored: autorepeat is done in software below.
                if (ev.value == 1) {
                    if (m_volume)
                        m_volume(ev.code == KEY_VOLUMEUP ? 1 : -1);
                    startRepeat(fd, ev.code);  // replaces the repeat of the other volume key
                } else if (ev.value == 0 && m_repeatKey == static_cast<int>(ev.code)) {
                    stopRepeat();
                }
            }
        }
    }
}

void EvdevKeysBackend::closeDevice(int fd)
{
    if (m_repeatFd == fd)
        stopRepeat();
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

void EvdevKeysBackend::stopRepeat()
{
    m_repeatTimer.stop();
    m_repeatKey = 0;
    m_repeatFd = -1;
}

void EvdevKeysBackend::startRepeat(int fd, int code)
{
    m_repeatKey = code;
    m_repeatFd = fd;
    m_repeatTimer.start(kRepeatDelayMs);
}

void EvdevKeysBackend::onRepeatTimeout()
{
    if (m_repeatKey == 0) {
        m_repeatTimer.stop();
        return;
    }
    m_repeatTimer.setInterval(kRepeatIntervalMs);
    if (m_volume)
        m_volume(m_repeatKey == KEY_VOLUMEUP ? 1 : -1);
}
#else
int EvdevKeysBackend::openDevices(const QStringList &) { return 0; }
void EvdevKeysBackend::onDeviceReadable(int) {}
void EvdevKeysBackend::closeDevice(int) {}
void EvdevKeysBackend::stopRepeat() {}
void EvdevKeysBackend::startRepeat(int, int) {}
void EvdevKeysBackend::onRepeatTimeout() {}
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

void WpctlAudioBackend::setVolume(int percent, std::function<void(bool ok)> done)
{
    const QString level = QString::number(qBound(0, percent, 100)) + QStringLiteral("%");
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
               {QStringLiteral("set-volume"), QStringLiteral("@DEFAULT_AUDIO_SINK@"), level});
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
