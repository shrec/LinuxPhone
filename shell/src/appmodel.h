#pragma once
#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QHash>
#include <QString>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <functional>
#include "desktopentry.h"

class QFileSystemWatcher;
class QTimer;

// Installed apps for the launcher, and launching them.
//
// Double-launch guard: a GTK app or Firefox needs seconds before its window maps, and a second tap in that
// time used to start a second instance. launch() therefore refuses the same app for 5 s, and any app while
// another launch is pending. A launch stays pending until clearLaunch() (the app's window appeared, the
// splash ended) or 15 s have passed.
class AppModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString launchingAppId READ launchingAppId NOTIFY launchingAppIdChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
public:
    enum Role { NameRole = Qt::UserRole + 1, IconRole, AppIdRole };
    static constexpr qint64 RepeatLaunchMs = 5000;    // same app again: refused for this long
    static constexpr qint64 PendingLaunchMs = 15000;  // a pending launch expires by itself after this
    explicit AppModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = {}) const override;
    int count() const { return int(m_apps.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void reload();
    // Starts the app. False when unknown, when the guard refuses it, or when the process did not start.
    Q_INVOKABLE bool launch(const QString &appId);
    // The pending launch is over (window appeared, splash ended or timed out).
    Q_INVOKABLE void clearLaunch();
    Q_INVOKABLE bool matches(const QString &appId, const QString &waylandAppId) const;
    // First of desktopIds that is installed, or an empty string.
    Q_INVOKABLE QString resolve(const QStringList &desktopIds) const;
    // {name, icon, appId} of one row / of one app id; empty when there is no such app.
    Q_INVOKABLE QVariantMap get(int row) const;
    Q_INVOKABLE QVariantMap entryFor(const QString &appId) const;
    // Desktop icon name of the entry that a window with this Wayland app_id belongs to, or "".
    Q_INVOKABLE QString iconFor(const QString &waylandAppId) const;

    QString launchingAppId() const { return m_launching; }

    // Test seams: a clock in milliseconds (default: monotonic) and the process starter (default: setpriv +
    // systemd-run). An empty function restores the default.
    void setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }
    void setStarter(std::function<bool(const AppEntry &)> starter) { m_starter = std::move(starter); }

signals:
    void launchingAppIdChanged();
    void countChanged();

private:
    const AppEntry *find(const QString &appId) const;
    static QStringList scanDirs();
    void rearmWatches();
    bool startProcess(const AppEntry &e);
    qint64 nowMs() const;
    void setLaunching(const QString &appId, qint64 now);
    QList<AppEntry> m_apps;
    QFileSystemWatcher *m_watcher;
    QTimer *m_coalesce;
    QString m_launching;
    qint64 m_launchingSince = 0;
    QHash<QString, qint64> m_lastLaunch;
    QElapsedTimer m_uptime;
    std::function<qint64()> m_clock;
    std::function<bool(const AppEntry &)> m_starter;
};
