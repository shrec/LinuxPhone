#include "displayservice.h"
#include "backlight.h"
#include "backends.h"
#include "linuxbackends.h"
#include "orientation.h"

static const int kThrottleMs = 50;

DisplayService::DisplayService(QObject *parent)
    : QObject(parent), m_backend(createDisplayBackend(systemDeviceProfile()))
{
    m_throttle.setSingleShot(true);
    m_throttle.setInterval(kThrottleMs);
    connect(&m_throttle, &QTimer::timeout, this, &DisplayService::onThrottleTimeout);

    m_max = m_backend->maxBrightness();
    if (m_max > 0) {
        const int b = m_backend->readBrightness();
        m_brightness = b < 0 ? m_max : b;
        m_percent = percentFromBrightness(m_brightness, m_max);
    }
}

DisplayService::~DisplayService() = default;

void DisplayService::refresh()
{
    if (m_max <= 0 || m_hasPending || m_throttle.isActive())
        return;
    const int b = m_backend->readBrightness();
    if (b < 0)
        return;
    m_brightness = b;
    const int percent = percentFromBrightness(b, m_max);
    if (percent != m_percent) {
        m_percent = percent;
        emit percentChanged();
    }
}

void DisplayService::setPercent(int percent)
{
    if (m_max <= 0)
        return;
    const int value = brightnessFromPercent(percent, m_max);
    m_brightness = value;
    const int shown = percentFromBrightness(value, m_max);
    if (shown != m_percent) {
        m_percent = shown;
        emit percentChanged();
    }
    if (m_throttle.isActive()) {
        m_pending = value;
        m_hasPending = true;
        return;
    }
    send(value);
    m_throttle.start();
}

void DisplayService::commit()
{
    if (!m_hasPending)
        return;
    m_hasPending = false;
    m_throttle.stop();
    send(m_pending);
    m_throttle.start();
}

void DisplayService::onThrottleTimeout()
{
    if (!m_hasPending)
        return;
    m_hasPending = false;
    send(m_pending);
    m_throttle.start();
}

void DisplayService::send(int value) { m_backend->writeBrightness(value); }

void DisplayService::toggleScreen() { setScreenOn(!m_screenOn); }

void DisplayService::setScreenOn(bool on)
{
    if (on == m_screenOn)
        return;
    m_screenOn = on;
    m_backend->setScreenPower(on);
    emit screenOnChanged();
}

void DisplayService::setRotation(int degrees)
{
    if (!isValidRotation(degrees))
        return;
    m_backend->setRotation(degrees);
    if (degrees == m_rotation)
        return;
    m_rotation = degrees;
    emit rotationChanged();
}
