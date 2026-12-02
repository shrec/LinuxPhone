#pragma once
#include <QObject>
#include <QString>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

class QProcess;

// The sandboxed Android apps of the launcher (installed by revive-android), their permissions and removal.
// Every call runs `revive-android` as a QProcess and returns at once; the answer arrives as a property
// change or a signal, so the UI thread never waits for it.
//
// revive-android's text output (tools/atl/revive_android.py, out_groups) is read by parsePermissions(), a
// pure function that the Qt test covers.
class AndroidApps : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // The package whose permissions below are shown (the last load()), and what revive-android said about it.
    Q_PROPERTY(QString package READ package NOTIFY permissionsChanged)
    Q_PROPERTY(bool loaded READ loaded NOTIFY permissionsChanged)
    Q_PROPERTY(QStringList requested READ requested NOTIFY permissionsChanged)    // groups with a switch
    Q_PROPERTY(QStringList granted READ granted NOTIFY permissionsChanged)
    Q_PROPERTY(QStringList unavailable READ unavailable NOTIFY permissionsChanged)  // not offered by the sandbox
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
public:
    // What `revive-android permissions <package>` printed.
    struct Permissions {
        bool valid = false;  // false: neither the Requests nor the Granted line was there
        QStringList requested;    // grantable groups the app asks for, in the order printed
        QStringList granted;      // granted groups
        QStringList unavailable;  // asked for, but the sandbox cannot grant them (location, contacts)
    };

    // The pure parser. `grant` and `revoke` print one more line first ("Granted network for ..."), which
    // has no colon after "Granted" and is ignored.
    static Permissions parsePermissions(const QString &text);
    // The Android package of a launcher app id (file name revive-android-<package>.desktop without the
    // extension), or "" for any other app and for an id that is not a plain package name.
    static QString packageForAppId(const QString &appId);
    // The text to show for a failed run: its stderr (else stdout), else the exit code.
    static QString errorText(int exitCode, const QString &standardError, const QString &standardOutput);

    explicit AndroidApps(QObject *parent = nullptr);

    QString package() const { return m_package; }
    bool loaded() const { return m_loaded; }
    QStringList requested() const { return m_permissions.requested; }
    QStringList granted() const { return m_permissions.granted; }
    QStringList unavailable() const { return m_permissions.unavailable; }
    bool busy() const { return m_running > 0; }
    QString error() const { return m_error; }

    Q_INVOKABLE bool isAndroid(const QString &appId) const { return !packageForAppId(appId).isEmpty(); }
    Q_INVOKABLE QString packageFor(const QString &appId) const { return packageForAppId(appId); }
    // Reads the permissions of the app. Forgets what was shown before.
    Q_INVOKABLE void load(const QString &package);
    Q_INVOKABLE void grant(const QString &package, const QString &group);
    Q_INVOKABLE void revoke(const QString &package, const QString &group);
    // Removes the app. removed() follows on success; the launcher reloads by itself (AppModel watches the
    // applications folder).
    Q_INVOKABLE void remove(const QString &package);
    // Drops what is shown (the page was left) and the error.
    Q_INVOKABLE void clear();

    // Test seam: the program to run instead of `revive-android`.
    void setProgram(const QString &program) { m_program = program; }

signals:
    void permissionsChanged();
    void busyChanged();
    void errorChanged();
    void removed(const QString &package);

private:
    enum class Op { Permissions, Remove };
    void run(Op op, const QString &package, const QStringList &args);
    void finished(Op op, const QString &package, QProcess *process, int exitCode, bool crashed, bool timedOut);
    void setError(const QString &error);
    void setPackage(const QString &package);
    QString m_program = QStringLiteral("revive-android");
    QString m_package;
    bool m_loaded = false;
    Permissions m_permissions;
    QString m_error;
    int m_running = 0;
};
