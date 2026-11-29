#include "audioservice.h"
#include <cstdlib>
#include "backends.h"
#include "linuxbackends.h"

static const int kVolumeStepPercent = 5;

AudioService::AudioService(QObject *parent) : QObject(parent), m_backend(createAudioBackend(systemDeviceProfile()))
{
    // Initial level for the first on-screen bar; no bar for this read.
    m_busy = true;
    readVolume(false);
}

AudioService::~AudioService() = default;

void AudioService::stepVolume(int direction)
{
    if (direction == 0)
        return;
    m_pendingSteps += direction > 0 ? 1 : -1;
    applyPendingSteps();
}

void AudioService::setVolume(int percent)
{
    if (percent < 0 || percent == m_volume)
        return;
    m_volume = percent;
    emit volumeChanged();
}

// One backend job at a time; steps that arrive meanwhile are summed and sent as one change afterwards.
void AudioService::applyPendingSteps()
{
    if (m_busy || m_pendingSteps == 0)
        return;
    m_busy = true;
    const int steps = m_pendingSteps;
    m_pendingSteps = 0;
    m_backend->changeVolume(steps * kVolumeStepPercent, [this](bool ok) {
        if (ok)
            readVolume(true);
        else
            finishJob();
    });
}

void AudioService::readVolume(bool announce)
{
    m_backend->readVolume([this, announce](bool ok, int percent) {
        if (ok) {
            setVolume(percent);
            if (announce)
                emit volumeUpdated();
        }
        finishJob();
    });
}

void AudioService::finishJob()
{
    m_busy = false;
    applyPendingSteps();
}
