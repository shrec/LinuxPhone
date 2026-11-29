#pragma once
#include <memory>
#include <QAbstractListModel>
#include <QList>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include "backend.h"

// QML: `import Revive.System`, then Wifi.powered, Wifi.scan() ... The stable API of the Wi-Fi capability;
// where the state comes from is the backend's business (device profile, wifi.backend; the default is
// iwd over the system D-Bus). The singleton is also the list model of the visible networks, with the
// roles name, path, bars, strength, secured, known and connected: `ListView { model: Wifi }`.
//
// Every request is asynchronous; a failure ends up in lastError and never blocks.
class WifiService : public QAbstractListModel {
    Q_OBJECT
    QML_NAMED_ELEMENT(Wifi)
    QML_SINGLETON
    Q_PROPERTY(bool available READ available NOTIFY changed)              // a Wi-Fi device exists (also while off)
    Q_PROPERTY(bool powered READ powered NOTIFY changed)
    Q_PROPERTY(bool scanning READ scanning NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)              // associated with a network (status bar)
    Q_PROPERTY(QString connectedName READ connectedName NOTIFY changed)  // SSID, "" when none
    Q_PROPERTY(QString state READ state NOTIFY changed)                   // the station state, e.g. "connected"
    Q_PROPERTY(int bars READ bars NOTIFY changed)                         // 0-4, signal of the connected network
    Q_PROPERTY(QString connectingName READ connectingName NOTIFY connectingNameChanged)  // while a connect runs
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)  // "" when the last request went through
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
public:
    enum Role { NameRole = Qt::UserRole + 1, PathRole, BarsRole, SecuredRole, KnownRole, ConnectedRole, StrengthRole };

    explicit WifiService(QObject *parent = nullptr);
    ~WifiService() override;

    bool available() const { return m_available; }
    bool powered() const { return m_powered; }
    bool scanning() const { return m_scanning; }
    bool connected() const { return m_connected; }
    QString connectedName() const { return m_connectedName; }
    QString state() const { return m_state; }
    int bars() const { return m_bars; }
    QString connectingName() const { return m_connectingName; }
    QString lastError() const { return m_lastError; }
    bool active() const { return m_active; }
    // True while the quick settings panel is open: it reads the device again when it becomes true.
    void setActive(bool active);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void scan();
    Q_INVOKABLE void setPowered(bool on);
    // Both take the network's object path (the "path" role): SSIDs are not unique.
    Q_INVOKABLE void connectTo(const QString &path, const QString &passphrase);
    Q_INVOKABLE void forget(const QString &path);
    Q_INVOKABLE void refresh();

signals:
    void changed();
    void connectingNameChanged();
    void lastErrorChanged();
    void activeChanged();

private:
    void onState(const WifiState &state);
    void setNetworks(const QList<Network> &networks);
    void setLastError(const QString &error);

    std::unique_ptr<WifiBackend> m_backend;
    bool m_available = false;
    bool m_powered = false;
    bool m_scanning = false;
    bool m_connected = false;
    QString m_connectedName;
    QString m_state;
    int m_bars = 0;
    QString m_connectingName;
    QString m_lastError;
    bool m_active = false;
    QList<Network> m_networks;
};
