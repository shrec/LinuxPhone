#pragma once
#include <QObject>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

// Wi-Fi signal for the status bar, from iwd over the system D-Bus; every D-Bus call is asynchronous
// and any failure just means "not connected". The battery lives in Revive.System (Battery).
class StatusModel : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool wifiConnected READ wifiConnected NOTIFY wifiChanged)
    Q_PROPERTY(QString wifiName READ wifiName NOTIFY wifiChanged)
    Q_PROPERTY(int wifiBars READ wifiBars NOTIFY wifiChanged)
public:
    explicit StatusModel(QObject *parent = nullptr);
    bool wifiConnected() const { return m_wifiConnected; }
    QString wifiName() const { return m_wifiName; }
    int wifiBars() const { return m_wifiBars; }

signals:
    void wifiChanged();

private:
    void pollWifi();
    void setWifi(bool connected, const QString &name, int bars);
    void onManagedObjects(const QString &stationPath, const QString &networkPath, const QString &name);

    bool m_wifiConnected = false;
    QString m_wifiName;
    int m_wifiBars = 0;
    bool m_wifiBusy = false;  // a poll is in flight; skip overlapping ones
    QTimer m_wifiTimer;
};
