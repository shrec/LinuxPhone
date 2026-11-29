#pragma once
#include <memory>
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then Modem.state, Modem.bars ... The stable API of the mobile network;
// where the numbers come from is the backend's business (device profile, modem.backend; the default is
// ModemManager over the system D-Bus). Read-only: nothing here enables, connects or dials.
class ModemService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Modem)
    QML_SINGLETON
    Q_PROPERTY(bool available READ available NOTIFY changed)             // a modem object exists
    Q_PROPERTY(QString state READ state NOTIFY changed)                  // "failed", "disabled", "enabled", "searching", "registered", "connected" ...
    Q_PROPERTY(QString failedReason READ failedReason NOTIFY changed)    // "sim-missing", "sim-error" ... while failed, else ""
    Q_PROPERTY(bool simPresent READ simPresent NOTIFY changed)           // a SIM is attached to the modem
    Q_PROPERTY(QString operatorName READ operatorName NOTIFY changed)    // "" when unknown
    Q_PROPERTY(int signalPercent READ signalPercent NOTIFY changed)      // 0-100, -1 unknown
    Q_PROPERTY(QString accessTech READ accessTech NOTIFY changed)        // "lte", "umts", "gsm", "5gnr" or ""
    Q_PROPERTY(int bars READ bars NOTIFY changed)                        // 0-4, from signalPercent
    Q_PROPERTY(bool registered READ registered NOTIFY changed)           // attached to a network (registered or connected)
    Q_PROPERTY(QString accessTechLabel READ accessTechLabel NOTIFY changed)  // "4G", "3G", "2G", "5G" or ""
public:
    explicit ModemService(QObject *parent = nullptr);
    ~ModemService() override;

    bool available() const { return m_info.available; }
    QString state() const { return m_info.state; }
    QString failedReason() const { return m_info.failedReason; }
    bool simPresent() const { return m_info.simPresent; }
    QString operatorName() const { return m_info.operatorName; }
    int signalPercent() const { return m_info.signalPercent; }
    QString accessTech() const { return m_info.accessTech; }
    int bars() const;
    bool registered() const;
    QString accessTechLabel() const;

signals:
    void changed();

private:
    void onInfo(const ModemInfo &info);

    std::unique_ptr<ModemBackend> m_backend;
    ModemInfo m_info;
};
