#pragma once
#include <memory>
#include <QObject>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then connect to Keys.powerPressed / Keys.volumeStep. The hardware keys
// (power, volume up/down) are only reported, never consumed: the backend reads them read-only and never
// grabs the devices, so the compositor keeps seeing them. What a key means is policy and lives in the
// shell (Main.qml); which devices are watched is the backend's business (device profile, `keys`).
//
// Note: QtQuick has an attached `Keys` too. With `import QtQuick` first and `import Revive.System`
// after it, `Keys` is this singleton.
class KeysService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(HardwareKeys)
    QML_SINGLETON
public:
    explicit KeysService(QObject *parent = nullptr);
    ~KeysService() override;

signals:
    void powerPressed();           // the power key went down
    void volumeStep(int direction);  // +1 volume up, -1 volume down; repeats while the key is held

private:
    std::unique_ptr<KeysBackend> m_backend;
};
