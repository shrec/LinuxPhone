#pragma once
#include <memory>
#include <QObject>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then Audio.volume / Audio.stepVolume(+1 or -1). The output volume of the
// default sink; where it comes from is the backend's business (device profile, audio.backend).
//
// One backend job runs at a time: key auto-repeat is faster than the tool, so steps that arrive meanwhile
// are summed and sent as one change afterwards. Each step is 5%, capped at 100%. volumeUpdated() fires
// once a step's new level was read back (not for the initial read).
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

signals:
    void volumeChanged();
    void volumeUpdated();

private:
    void applyPendingSteps();
    void readVolume(bool announce);
    void finishJob();
    void setVolume(int percent);

    std::unique_ptr<AudioBackend> m_backend;
    int m_volume = 0;
    int m_pendingSteps = 0;  // net steps not yet sent to the backend
    bool m_busy = false;
};
