#include "audioservice.h"
#include <algorithm>
#include <cstdlib>
#include "backends.h"
#include "linuxbackends.h"

static const int kVolumeStepPercent = 5;
static const int kInitialReadRetryMs = 2000;  // pause between retries of the first read
static const int kInitialReadRetries = 10;    // retries before giving up on the first read

AudioService::AudioService(QObject *parent) : QObject(parent), m_backend(createAudioBackend(systemDeviceProfile()))
{
    m_retriesLeft = kInitialReadRetries;
    m_retryTimer.setSingleShot(true);
    m_retryTimer.setInterval(kInitialReadRetryMs);
    connect(&m_retryTimer, &QTimer::timeout, this, [this]() {
        if (m_volumeKnown)
            return;
        if (m_busy) {  // a job runs: look again after it, without using up a retry
            m_retryTimer.start();
            return;
        }
        --m_retriesLeft;
        m_busy = true;
        readVolume(false);
    });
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
    applyPending();
}

// Absolute set. It replaces steps still pending (they were made against a level the user has since moved
// away from); steps made afterwards add on top of it.
void AudioService::setVolume(int percent)
{
    m_pendingAbsolute = std::clamp(percent, 0, 100);
    m_pendingSteps = 0;
    applyPending();
}

// Re-reads the level without a bar. Goes through the one-job queue: with a job running the read waits
// for it (finishJob), so it never overlaps a change and never reports a level older than that change.
void AudioService::refresh()
{
    m_refreshPending = true;
    if (m_busy)
        return;
    m_refreshPending = false;
    m_busy = true;
    readVolume(false);
}

void AudioService::setCachedVolume(int percent)
{
    if (percent < 0 || percent == m_volume)
        return;
    m_volume = percent;
    emit volumeChanged();
}

// One backend job at a time; whatever arrives meanwhile is merged and sent as one change afterwards:
// steps are summed, the latest absolute level wins and takes the steps made after it with it.
void AudioService::applyPending()
{
    if (m_busy || (m_pendingAbsolute < 0 && m_pendingSteps == 0))
        return;
    m_busy = true;
    const int steps = m_pendingSteps;
    m_pendingSteps = 0;
    if (m_pendingAbsolute >= 0) {
        const int target = std::clamp(m_pendingAbsolute + steps * kVolumeStepPercent, 0, 100);
        m_pendingAbsolute = -1;
        // A slider drag pops no on-screen bar; steps folded into the set still do.
        const bool announce = steps != 0;
        m_backend->setVolume(target, [this, announce](bool ok) {
            if (ok)
                readVolume(announce);
            else
                finishJob();
        });
        return;
    }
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
        if (ok && percent >= 0) {
            m_volumeKnown = true;
            m_retryTimer.stop();
            setCachedVolume(percent);
            if (announce)
                emit volumeUpdated();
        } else {
            scheduleInitialRetry();
        }
        finishJob();
    });
}

// The first read may fail or find no level while PipeWire is not up yet: try again a few times.
void AudioService::scheduleInitialRetry()
{
    if (m_volumeKnown || m_retriesLeft <= 0 || m_retryTimer.isActive())
        return;
    m_retryTimer.start();
}

void AudioService::finishJob()
{
    m_busy = false;
    applyPending();
    // A requested refresh reads after the changes that were queued before it.
    if (!m_busy && m_refreshPending) {
        m_refreshPending = false;
        m_busy = true;
        readVolume(false);
    }
}
