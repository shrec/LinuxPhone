#pragma once
#include <functional>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusServiceWatcher>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>
#include "backend.h"

// The Wi-Fi backend "iwd": iwd on the system D-Bus (net.connman.iwd). Linux only, part of
// revive_system_linux. Every D-Bus call is asynchronous; a failure goes to the error handler and never
// blocks or crashes.

// The iwd agent: iwd calls it while connecting to a secured network that has no saved profile.
// It answers with the passphrase IwdWifiBackend::connectTo stored for that network, or with Canceled.
class WifiAgent : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "net.connman.iwd.Agent")
public:
    explicit WifiAgent(QObject *parent = nullptr) : QObject(parent) {}
    void setPassphrase(const QString &networkPath, const QString &passphrase);
    void clearPassphrase(const QString &networkPath);

public slots:
    void Release();
    QString RequestPassphrase(const QDBusObjectPath &network);
    QString RequestPrivateKeyPassphrase(const QDBusObjectPath &network);
    QString RequestUserNameAndPassword(const QDBusObjectPath &network, QString &password);
    void Cancel(const QString &reason);

private:
    QHash<QString, QString> m_passphrases;  // network object path -> passphrase
};

class IwdWifiBackend : public QObject, public WifiBackend {
    Q_OBJECT
public:
    explicit IwdWifiBackend(QObject *parent = nullptr);
    QString id() const override { return QStringLiteral("iwd"); }
    void start(std::function<void(const WifiState &state)> onState, std::function<void(const QString &error)> onError) override;
    void refresh() override;
    void scan() override;
    void setPowered(bool on) override;
    void connectTo(const QString &path, const QString &passphrase, std::function<void()> done) override;
    void forget(const QString &path) override;

private slots:
    void onIwdSignal(const QDBusMessage &message);

private:
    struct NetInfo {
        QString name;
        QString type;
        QString knownPath;
        bool connected = false;
    };
    struct Snapshot {
        QString devicePath;
        QString stationPath;
        bool powered = false;
        bool scanning = false;
        QString state;
        QString connectedNetwork;
        QHash<QString, NetInfo> nets;  // network object path -> properties
    };

    void asyncCall(const QDBusMessage &message, int timeoutMs, const QString &what, std::function<void(bool)> done);
    void registerAgent();
    void onManagedObjects(const QDBusMessage &reply);
    void onOrderedNetworks(const Snapshot &snap, const QDBusMessage &reply);
    void finishRefresh();
    void applySnapshot(const Snapshot &snap, const QList<Network> &networks);
    void setError(const QString &error);

    std::function<void(const WifiState &)> m_onState;
    std::function<void(const QString &)> m_onError;
    WifiAgent *m_agent = nullptr;
    QDBusServiceWatcher *m_watcher = nullptr;
    QTimer m_pollTimer;
    QTimer m_debounce;
    bool m_started = false;
    bool m_refreshBusy = false;
    bool m_refreshAgain = false;

    QString m_devicePath;
    QString m_stationPath;
    QHash<QString, QString> m_knownPaths;  // network object path -> KnownNetwork object path
};
