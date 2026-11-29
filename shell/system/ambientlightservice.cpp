#include "ambientlightservice.h"
#include <QSettings>
#include "autobrightness.h"
#include "backends.h"
#include "linuxbackends.h"

static const QString kAutoKey = QStringLiteral("autoBrightness");

AmbientLightService::AmbientLightService(QObject *parent) : QObject(parent)
{
    const DeviceProfile profile = systemDeviceProfile();
    const QSettings settings(QStringLiteral("revive"), QStringLiteral("shell"));
    if (settings.contains(kAutoKey)) {
        m_autoSet = true;
        m_auto = settings.value(kAutoKey).toBool();
    }
    m_backend = createAmbientLightBackend(profile);
    m_backend->start([this](const AmbientLightState &state) { onState(state); });
}

AmbientLightService::~AmbientLightService() = default;

void AmbientLightService::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    m_backend->setActive(active);
    emit activeChanged();
}

void AmbientLightService::setAutoBrightness(bool on)
{
    const bool before = autoBrightness();
    m_autoSet = true;
    m_auto = on;
    QSettings(QStringLiteral("revive"), QStringLiteral("shell")).setValue(kAutoKey, on);
    if (before != on)
        emit autoBrightnessChanged();
}

int AmbientLightService::brightnessForLux(double lux) const { return ::brightnessForLux(lux); }

bool AmbientLightService::shouldChangeBrightness(int currentPercent, int targetPercent) const
{
    return ::shouldChangeBrightness(currentPercent, targetPercent);
}

void AmbientLightService::onState(const AmbientLightState &state)
{
    if (m_available == state.available && m_lux == state.lux)
        return;
    const bool before = autoBrightness();
    m_available = state.available;
    m_lux = state.lux;
    emit changed();
    if (before != autoBrightness())  // the default follows `available`
        emit autoBrightnessChanged();
}
