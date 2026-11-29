#pragma once
#include <QList>
#include <QObject>
#include <QtQml/qqmlregistration.h>

class QSocketNotifier;

// Hardware keys (power, volume up/down) read straight from /dev/input/event* (evdev, read-only, never
// grabbed, so the compositor keeps seeing them). Linux only: elsewhere there are no devices and the
// class just holds the state.
//
// - powerPressed(): KEY_POWER pressed. Main.qml decides what it means (toggleScreen()).
// - volumeStep(+1/-1): volume key pressed or auto-repeating. Each step changes the PipeWire default
//   sink by 5% (capped at 100%) through wpctl; volumeUpdated() fires once the level was read back.
// - screenOn / toggleScreen(): display power through `wlopm` (DPMS + backlight under phoc).
class HwKeys : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool screenOn READ screenOn NOTIFY screenOnChanged)
    Q_PROPERTY(int volume READ volume NOTIFY volumeChanged)
public:
    explicit HwKeys(QObject *parent = nullptr);
    ~HwKeys() override;

    bool screenOn() const { return m_screenOn; }
    int volume() const { return m_volume; }

    Q_INVOKABLE void toggleScreen();

signals:
    void powerPressed();
    void volumeStep(int direction);
    void screenOnChanged();
    void volumeChanged();
    void volumeUpdated();

private:
    void applyPendingSteps();
    void readVolume(bool announce);
    void finishVolumeJob();
    void setVolume(int percent);
#ifdef __linux__
    void openDevices();
    void onDeviceReadable(int fd);
    void closeDevice(int fd);
    struct Device {
        int fd;
        QSocketNotifier *notifier;
    };
    QList<Device> m_devices;
#endif

    bool m_screenOn = true;
    int m_volume = 0;
    int m_pendingSteps = 0;  // net steps not yet sent to wpctl
    bool m_volumeBusy = false;
};
