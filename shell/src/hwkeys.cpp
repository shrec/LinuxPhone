#include "hwkeys.h"
#include "volume.h"
#include <QDebug>
#include <QDir>
#include <QProcess>
#include <QSocketNotifier>
#include <QStringList>
#include <cstdlib>

#ifdef __linux__
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <cerrno>
#endif

static const int kVolumeStepPercent = 5;

HwKeys::HwKeys(QObject *parent) : QObject(parent) {
#ifdef __linux__
    openDevices();
#endif
    // Initial level for the first on-screen bar; no bar for this read.
    m_volumeBusy = true;
    readVolume(false);
}

HwKeys::~HwKeys() {
#ifdef __linux__
    for (const Device &d : std::as_const(m_devices))
        ::close(d.fd);
#endif
}

void HwKeys::toggleScreen() {
    m_screenOn = !m_screenOn;
    // Argument list, no shell: the "*" goes to wlopm as is (all outputs).
    QProcess::startDetached(QStringLiteral("wlopm"),
                            {m_screenOn ? QStringLiteral("--on") : QStringLiteral("--off"), QStringLiteral("*")});
    emit screenOnChanged();
}

void HwKeys::setVolume(int percent) {
    if (percent < 0 || percent == m_volume)
        return;
    m_volume = percent;
    emit volumeChanged();
}

// One wpctl job at a time: key auto-repeat is faster than wpctl, so steps that arrive meanwhile are
// summed and sent as one change afterwards.
void HwKeys::applyPendingSteps() {
    if (m_volumeBusy || m_pendingSteps == 0)
        return;
    m_volumeBusy = true;
    const int steps = m_pendingSteps;
    m_pendingSteps = 0;
    const QString delta = QString::number(std::abs(steps) * kVolumeStepPercent) + QStringLiteral("%")
                          + (steps > 0 ? QStringLiteral("+") : QStringLiteral("-"));
    auto *set = new QProcess(this);
    connect(set, &QProcess::finished, this, [this, set]() {
        set->deleteLater();
        readVolume(true);
    });
    connect(set, &QProcess::errorOccurred, this, [this, set](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        qWarning() << "hwkeys: wpctl set-volume failed to start";
        set->deleteLater();
        finishVolumeJob();
    });
    set->start(QStringLiteral("wpctl"),
               {QStringLiteral("set-volume"), QStringLiteral("-l"), QStringLiteral("1.0"),
                QStringLiteral("@DEFAULT_AUDIO_SINK@"), delta});
}

void HwKeys::readVolume(bool announce) {
    auto *get = new QProcess(this);
    connect(get, &QProcess::finished, this, [this, get, announce]() {
        const int percent = volumePercentFromWpctl(QString::fromUtf8(get->readAllStandardOutput()));
        get->deleteLater();
        setVolume(percent);
        if (announce)
            emit volumeUpdated();
        finishVolumeJob();
    });
    connect(get, &QProcess::errorOccurred, this, [this, get](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        qWarning() << "hwkeys: wpctl get-volume failed to start";
        get->deleteLater();
        finishVolumeJob();
    });
    get->start(QStringLiteral("wpctl"), {QStringLiteral("get-volume"), QStringLiteral("@DEFAULT_AUDIO_SINK@")});
}

void HwKeys::finishVolumeJob() {
    m_volumeBusy = false;
    applyPendingSteps();
}

#ifdef __linux__
static bool testBit(const unsigned long *bits, int bit) {
    const int perWord = static_cast<int>(sizeof(unsigned long) * 8);
    return (bits[bit / perWord] >> (bit % perWord)) & 1UL;
}

// Opens every /dev/input/event* that has KEY_POWER, KEY_VOLUMEUP or KEY_VOLUMEDOWN. Read-only and
// non-blocking, never EVIOCGRAB.
void HwKeys::openDevices() {
    const QDir dir(QStringLiteral("/dev/input"));
    const QStringList names = dir.entryList({QStringLiteral("event*")}, QDir::System | QDir::Files | QDir::Readable, QDir::Name);
    for (const QString &name : names) {
        const QByteArray path = dir.filePath(name).toLocal8Bit();
        const int fd = ::open(path.constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        unsigned long keys[KEY_MAX / (sizeof(unsigned long) * 8) + 1] = {};
        if (::ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0
            || !(testBit(keys, KEY_POWER) || testBit(keys, KEY_VOLUMEUP) || testBit(keys, KEY_VOLUMEDOWN))) {
            ::close(fd);
            continue;
        }
        auto *notifier = new QSocketNotifier(fd, QSocketNotifier::Read, this);
        connect(notifier, &QSocketNotifier::activated, this, [this, fd]() { onDeviceReadable(fd); });
        m_devices.append({fd, notifier});
        qInfo().noquote() << "hwkeys: watching" << path;
    }
    if (m_devices.isEmpty())
        qWarning() << "hwkeys: no readable key devices in /dev/input (is the user allowed to read them?)";
}

void HwKeys::onDeviceReadable(int fd) {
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
                emit powerPressed();
            } else if ((ev.code == KEY_VOLUMEUP || ev.code == KEY_VOLUMEDOWN) && (ev.value == 1 || ev.value == 2)) {
                const int direction = ev.code == KEY_VOLUMEUP ? 1 : -1;
                m_pendingSteps += direction;
                emit volumeStep(direction);
                applyPendingSteps();
            }
        }
    }
}

void HwKeys::closeDevice(int fd) {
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
#endif
