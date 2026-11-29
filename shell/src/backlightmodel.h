#pragma once
#include <QObject>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

// Screen brightness: reads the first device in /sys/class/backlight and writes through
// systemd-logind (Session.SetBrightness on the system bus), which lets the active session set the
// backlight without root. The D-Bus call is asynchronous; while dragging at most one call is sent
// every 50 ms, and the last value always goes out. Never goes below 5% of the maximum.
class BacklightModel : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(int percent READ percent NOTIFY percentChanged)
public:
    explicit BacklightModel(QObject *parent = nullptr);

    bool available() const { return m_max > 0; }
    int percent() const { return m_percent; }

    // 0-100; clamped to the 5% floor. The new value shows at once, the write is throttled.
    Q_INVOKABLE void setPercent(int percent);
    // Sends a still pending value now (call on release).
    Q_INVOKABLE void commit();
    // Re-reads the device (call when the shade opens). Ignored while a write is pending.
    Q_INVOKABLE void refresh();

signals:
    void availableChanged();
    void percentChanged();

private:
    void send(int value);
    void onThrottleTimeout();

    QString m_name;   // device directory name under /sys/class/backlight
    QString m_dir;    // full device path
    int m_max = 0;
    int m_brightness = 0;
    int m_percent = 0;
    bool m_hasPending = false;
    int m_pending = 0;
    QTimer m_throttle;
};
