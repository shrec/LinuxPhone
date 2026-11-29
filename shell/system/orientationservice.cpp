#include "orientationservice.h"
#include <QSettings>
#include "backends.h"
#include "linuxbackends.h"
#include "orientation.h"

OrientationService::OrientationService(QObject *parent) : QObject(parent)
{
    const DeviceProfile profile = systemDeviceProfile();
    m_allowBottomUp = profile.orientationBottomUp;
    m_locked = QSettings(QStringLiteral("revive"), QStringLiteral("shell")).value(QStringLiteral("rotationLocked"), true).toBool();
    m_backend = createOrientationBackend(profile);
    m_backend->start([this](const OrientationState &state) { onState(state); });
}

OrientationService::~OrientationService() = default;

void OrientationService::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    m_backend->setActive(active);
    emit activeChanged();
}

void OrientationService::setLocked(bool locked)
{
    if (m_locked == locked)
        return;
    m_locked = locked;
    QSettings(QStringLiteral("revive"), QStringLiteral("shell")).setValue(QStringLiteral("rotationLocked"), locked);
    emit lockedChanged();
}

void OrientationService::onState(const OrientationState &state)
{
    const int rotation = rotationForOrientation(state.orientation, m_allowBottomUp);
    if (m_available == state.available && m_orientation == state.orientation && m_rotation == rotation)
        return;
    m_available = state.available;
    m_orientation = state.orientation;
    m_rotation = rotation;
    emit changed();
}
