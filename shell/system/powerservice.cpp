#include "powerservice.h"
#include "backends.h"
#include "linuxbackends.h"

PowerService::PowerService(QObject *parent) : QObject(parent), m_backend(createPowerBackend(systemDeviceProfile())) {}

PowerService::~PowerService() = default;

void PowerService::reboot()
{
    setLastError(QString());
    m_backend->reboot([this](const QString &error) { setLastError(error); });
}

void PowerService::powerOff()
{
    setLastError(QString());
    m_backend->powerOff([this](const QString &error) { setLastError(error); });
}

void PowerService::clearError() { setLastError(QString()); }

void PowerService::setLastError(const QString &error)
{
    if (m_lastError == error)
        return;
    m_lastError = error;
    emit lastErrorChanged();
}
