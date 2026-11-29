#pragma once
#include <functional>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include "backend.h"

// The orientation backend "iio-sensor-proxy": net.hadess.SensorProxy on the system D-Bus, asynchronous
// QtDBus. Linux only, part of revive_system_linux. It reads HasAccelerometer and
// AccelerometerOrientation (normal, left-up, right-up, bottom-up) and follows PropertiesChanged. The
// accelerometer is claimed (ClaimAccelerometer) only between setActive(true) and setActive(false), so the
// sensor sleeps while nobody listens; the claim is repeated when the proxy restarts. Claiming needs an
// active local session (or root).
class SensorProxyBackend : public QObject, public OrientationBackend {
    Q_OBJECT
public:
    explicit SensorProxyBackend(QObject *parent = nullptr);
    QString id() const override { return QStringLiteral("iio-sensor-proxy"); }
    void start(std::function<void(const OrientationState &state)> onState) override;
    void setActive(bool active) override;

private slots:
    void onPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);

private:
    void readAll();
    void applyProperties(const QVariantMap &props);
    void callProxy(const QString &method, bool readAfter);
    void publish();

    std::function<void(const OrientationState &)> m_onState;
    OrientationState m_state;
    bool m_started = false;
    bool m_active = false;
};

// The ambient light backend "iio-sensor-proxy": the same net.hadess.SensorProxy service, its light sensor.
// It reads HasAmbientLight and LightLevel (lux; some drivers report a vendor unit, the value is used as it
// comes) and follows PropertiesChanged. The sensor is claimed (ClaimLight) only between setActive(true) and
// setActive(false); the claim is repeated when the proxy restarts. While released (or without a sensor)
// `lux` is -1. Claiming needs an active local session (or root).
class SensorProxyLightBackend : public QObject, public AmbientLightBackend {
    Q_OBJECT
public:
    explicit SensorProxyLightBackend(QObject *parent = nullptr);
    QString id() const override { return QStringLiteral("iio-sensor-proxy"); }
    void start(std::function<void(const AmbientLightState &state)> onState) override;
    void setActive(bool active) override;

private slots:
    void onPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);

private:
    void readAll();
    void applyProperties(const QVariantMap &props);
    void callProxy(const QString &method, bool readAfter);
    void publish();

    std::function<void(const AmbientLightState &)> m_onState;
    AmbientLightState m_state;
    bool m_started = false;
    bool m_active = false;
};
