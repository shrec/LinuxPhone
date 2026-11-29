#pragma once
#include <memory>
#include <QObject>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then Display.percent etc. The stable API of the screen: brightness and
// power. Where the numbers go is the backend's business (device profile, display.backend and
// display.backlight).
//
// Brightness: setPercent() shows the new value at once and writes it throttled (at most one write per
// 50 ms while dragging, the last value always goes out); never below 5% of the maximum. commit() sends a
// still pending value now (call on release).
class DisplayService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Display)
    QML_SINGLETON
    Q_PROPERTY(bool available READ available CONSTANT)                       // the device has a backlight
    Q_PROPERTY(int percent READ percent NOTIFY percentChanged)               // 0-100
    Q_PROPERTY(bool screenOn READ screenOn NOTIFY screenOnChanged)           // the screen is powered (as last set)
    Q_PROPERTY(int rotation READ rotation NOTIFY rotationChanged)            // 0, 90, 180 or 270 (as last set)
public:
    explicit DisplayService(QObject *parent = nullptr);
    ~DisplayService() override;

    bool available() const { return m_max > 0; }
    int percent() const { return m_percent; }
    bool screenOn() const { return m_screenOn; }
    int rotation() const { return m_rotation; }

    // 0-100; clamped to the 5% floor. The new value shows at once, the write is throttled.
    Q_INVOKABLE void setPercent(int percent);
    // Sends a still pending value now (call on release).
    Q_INVOKABLE void commit();
    // Re-reads the device (call when the shade opens). Ignored while a write is pending.
    Q_INVOKABLE void refresh();
    // Screen power (DPMS). toggleScreen() flips it; setScreenOn() does nothing when already in that state.
    Q_INVOKABLE void toggleScreen();
    Q_INVOKABLE void setScreenOn(bool on);
    // Turns the screen: 0 (portrait), 90, 180 or 270 degrees; anything else is ignored. The compositor is
    // always told (also when `rotation` already has that value), so the shell can re-apply its portrait
    // default after a restart; `rotationChanged` only fires on a change.
    Q_INVOKABLE void setRotation(int degrees);

signals:
    void percentChanged();
    void screenOnChanged();
    void rotationChanged();

private:
    void send(int value);
    void onThrottleTimeout();

    std::unique_ptr<DisplayBackend> m_backend;
    int m_max = 0;
    int m_brightness = 0;
    int m_percent = 0;
    bool m_hasPending = false;
    int m_pending = 0;
    bool m_screenOn = true;
    int m_rotation = 0;
    QTimer m_throttle;
};
