#include "keysservice.h"
#include "backends.h"
#include "linuxbackends.h"

KeysService::KeysService(QObject *parent) : QObject(parent), m_backend(createKeysBackend(systemDeviceProfile()))
{
    m_backend->start([this]() { emit powerPressed(); }, [this](int direction) { emit volumeStep(direction); });
}

KeysService::~KeysService() = default;
