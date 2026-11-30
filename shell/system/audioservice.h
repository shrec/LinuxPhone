#pragma once
#include <memory>
#include <QObject>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then Audio.volume / Audio.stepVolume(+1 or -1) / Audio.setVolume(percent) /
// Audio.refresh().
// The output volume of the default sink; where it comes from is the backend's business (device profile,
// audio.backend).
//
// One backend job runs at a time: key auto-repeat is faster than the tool, so steps that arrive meanwhile
// are summed and sent as one change afterwards. Each step is 5%, capped at 100%. volumeUpdated() fires
// once a step's new level was read back (not for the initial read, not after setVolume()).
// setVolume() is an absolute set: the latest requested level wins, an absolute set replaces steps that
// are still pending, steps made after it apply on top of it.
// The first read is retried every 2 s (10 times at most) until it gives a level.
class AudioService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Audio)
    QML_SINGLETON
    Q_PROPERTY(int volume READ volume NOTIFY volumeChanged)  // 0-100; 0 until the first read finishes
public:
    explicit AudioService(QObject *parent = nullptr);
    ~AudioService() override;

    int volume() const { return m_volume; }

    // One volume step: direction > 0 up, < 0 down (5% each).
    Q_INVOKABLE void stepVolume(int direction);
    // Sets the system volume to `percent` (clamped to 0-100); `volume` follows once it was read back.
    Q_INVOKABLE void setVolume(int percent);
    // Re-reads the level (it may have changed elsewhere: another app, wpctl). The read goes through the
    // job queue after whatever is running or pending, and pops no on-screen bar (no volumeUpdated()).
    Q_INVOKABLE void refresh();

signals:
    void volumeChanged();
    void volumeUpdated();

private:
    void applyPending();
    void readVolume(bool announce);
    void finishJob();
    void scheduleInitialRetry();
    void setCachedVolume(int percent);

    std::unique_ptr<AudioBackend> m_backend;
    QTimer m_retryTimer;     // re-reads the volume while the first read has not given a level
    int m_volume = 0;
    int m_pendingSteps = 0;  // net steps not yet sent, applied on top of m_pendingAbsolute when set
    int m_pendingAbsolute = -1;  // latest absolute level not yet sent (0-100), -1 = none
    int m_retriesLeft = 10;  // initial-read retries still allowed
    bool m_volumeKnown = false;  // a read has given a level
    bool m_refreshPending = false;  // refresh() asked for a read that waits for the running job
    bool m_busy = false;
};
