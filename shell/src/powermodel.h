#pragma once
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>

// Restart and power off through systemd-logind (Manager.Reboot / PowerOff on the system bus).
// The calls are asynchronous; a failure ends up in lastError and never blocks.
class PowerModel : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
public:
    explicit PowerModel(QObject *parent = nullptr);

    QString lastError() const { return m_lastError; }

    Q_INVOKABLE void reboot();
    Q_INVOKABLE void powerOff();
    Q_INVOKABLE void clearError();

signals:
    void lastErrorChanged();

private:
    void call(const QString &method);
    void setLastError(const QString &error);

    QString m_lastError;
};
