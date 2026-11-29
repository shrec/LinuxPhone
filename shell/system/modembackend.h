#pragma once
#include <functional>
#include <QDBusMessage>
#include <QObject>
#include <QString>
#include <QTimer>
#include "backend.h"

// The modem backend "modemmanager": ModemManager on the system D-Bus (org.freedesktop.ModemManager1),
// read-only. Linux only, part of revive_system_linux. It follows InterfacesAdded / InterfacesRemoved
// and PropertiesChanged (debounced) and only re-reads everything (one asynchronous GetManagedObjects)
// when something changed, plus a slow 30 s backstop. It never enables, connects or dials.
class ModemManagerBackend : public QObject, public ModemBackend {
    Q_OBJECT
public:
    explicit ModemManagerBackend(QObject *parent = nullptr);
    QString id() const override { return QStringLiteral("modemmanager"); }
    void start(std::function<void(const ModemInfo &info)> onInfo) override;
    void refresh() override;

private slots:
    void onModemManagerSignal(const QDBusMessage &message);

private:
    void onManagedObjects(const QDBusMessage &reply);
    void publish(const ModemInfo &info);

    std::function<void(const ModemInfo &)> m_onInfo;
    QTimer m_pollTimer;
    QTimer m_debounce;
    bool m_started = false;
    bool m_busy = false;
    bool m_again = false;
};
