#pragma once
#include <memory>
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then Power.reboot() / Power.powerOff(). The calls are asynchronous; a
// failure ends up in lastError and never blocks. Where the request goes is the backend's business
// (device profile, power.backend; the default asks systemd-logind without a polkit prompt).
class PowerService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Power)
    QML_SINGLETON
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)  // "" when the last request went through
public:
    explicit PowerService(QObject *parent = nullptr);
    ~PowerService() override;

    QString lastError() const { return m_lastError; }

    Q_INVOKABLE void reboot();
    Q_INVOKABLE void powerOff();
    Q_INVOKABLE void clearError();

signals:
    void lastErrorChanged();

private:
    void setLastError(const QString &error);

    std::unique_ptr<PowerBackend> m_backend;
    QString m_lastError;
};
