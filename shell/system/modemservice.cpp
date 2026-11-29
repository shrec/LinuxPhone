#include "modemservice.h"
#include "backends.h"
#include "linuxbackends.h"

ModemService::ModemService(QObject *parent) : QObject(parent), m_backend(createModemBackend(systemDeviceProfile()))
{
    m_backend->start([this](const ModemInfo &info) { onInfo(info); });
}

ModemService::~ModemService() = default;

int ModemService::bars() const
{
    return signalPercentToBars(m_info.signalPercent);
}

bool ModemService::registered() const
{
    return m_info.available && modemStateRegistered(m_info.state);
}

QString ModemService::accessTechLabel() const
{
    return ::accessTechLabel(m_info.accessTech);
}

void ModemService::onInfo(const ModemInfo &info)
{
    const bool same = m_info.available == info.available && m_info.state == info.state
                      && m_info.failedReason == info.failedReason && m_info.simPresent == info.simPresent
                      && m_info.operatorName == info.operatorName && m_info.signalPercent == info.signalPercent
                      && m_info.accessTech == info.accessTech;
    if (same)
        return;
    m_info = info;
    emit changed();
}
