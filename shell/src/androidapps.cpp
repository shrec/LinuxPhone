#include "androidapps.h"
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

namespace {

// Groups revive-android knows (tools/atl/revive_android.py GRANTABLE + UNAVAILABLE). "audio" is the old name
// of "microphone".
const QStringList &grantableGroups()
{
    static const QStringList g{QStringLiteral("network"), QStringLiteral("camera"), QStringLiteral("microphone"),
                               QStringLiteral("files")};
    return g;
}

const QStringList &knownGroups()
{
    static const QStringList g = grantableGroups() + QStringList{QStringLiteral("location"), QStringLiteral("contacts")};
    return g;
}

// "network, camera" -> the known groups of it. "none" and "nothing that needs a grant" fall out.
QStringList splitGroups(const QString &values)
{
    QStringList out;
    const QStringList parts = values.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &p : parts) {
        QString g = p.trimmed().toLower();
        if (g == QLatin1String("audio")) g = QStringLiteral("microphone");
        if (knownGroups().contains(g) && !out.contains(g)) out << g;
    }
    return out;
}

bool validPackage(const QString &package)
{
    // A Java package name: dotted identifiers. It also never starts with '-', so it is never read as an option.
    static const QRegularExpression re(QStringLiteral("^[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z][A-Za-z0-9_]*)*$"));
    return re.match(package).hasMatch();
}

constexpr int RunTimeoutMs = 60000;  // a hung revive-android must not keep the page busy for good

}  // namespace

// Text format (tools/atl/revive_android.py, out_groups):
//   Requests: network, camera, location      ("nothing that needs a grant" when empty)
//   Granted: network                         ("none" when empty)
//   Not available in the sandbox: location   (only when location or contacts are requested)
AndroidApps::Permissions AndroidApps::parsePermissions(const QString &text)
{
    Permissions r;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.startsWith(QLatin1String("Requests:"))) {
            r.valid = true;
            for (const QString &g : splitGroups(line.mid(9))) {
                if (grantableGroups().contains(g)) {
                    if (!r.requested.contains(g)) r.requested << g;
                } else if (!r.unavailable.contains(g)) {
                    r.unavailable << g;
                }
            }
        } else if (line.startsWith(QLatin1String("Granted:"))) {
            r.valid = true;
            r.granted = splitGroups(line.mid(8));
        } else if (line.startsWith(QLatin1String("Not available in the sandbox:"))) {
            for (const QString &g : splitGroups(line.mid(29)))
                if (!r.unavailable.contains(g)) r.unavailable << g;
        }
    }
    return r;
}

QString AndroidApps::packageForAppId(const QString &appId)
{
    static const QString prefix = QStringLiteral("revive-android-");
    if (!appId.startsWith(prefix)) return QString();
    const QString package = appId.mid(prefix.size());
    return validPackage(package) ? package : QString();
}

QString AndroidApps::errorText(int exitCode, const QString &standardError, const QString &standardOutput)
{
    const QString err = standardError.trimmed();
    if (!err.isEmpty()) return err;
    const QString out = standardOutput.trimmed();
    if (!out.isEmpty()) return out;
    return tr("revive-android failed (exit code %1)").arg(exitCode);
}

AndroidApps::AndroidApps(QObject *parent) : QObject(parent) {}

void AndroidApps::setError(const QString &error)
{
    if (m_error == error) return;
    m_error = error;
    emit errorChanged();
}

void AndroidApps::setPackage(const QString &package)
{
    m_package = package;
    m_loaded = false;
    m_permissions = Permissions();
    emit permissionsChanged();
}

void AndroidApps::clear()
{
    setPackage(QString());
    setError(QString());
}

void AndroidApps::load(const QString &package)
{
    setError(QString());
    setPackage(package);
    if (!validPackage(package)) {
        setError(tr("Not a valid Android package name: %1").arg(package));
        return;
    }
    run(Op::Permissions, package, {QStringLiteral("permissions"), package});
}

void AndroidApps::grant(const QString &package, const QString &group)
{
    setError(QString());
    if (!validPackage(package) || !grantableGroups().contains(group)) {
        setError(tr("Cannot grant %1 to %2").arg(group, package));
        return;
    }
    run(Op::Permissions, package, {QStringLiteral("permissions"), package, QStringLiteral("grant"), group});
}

void AndroidApps::revoke(const QString &package, const QString &group)
{
    setError(QString());
    if (!validPackage(package) || !knownGroups().contains(group)) {
        setError(tr("Cannot revoke %1 from %2").arg(group, package));
        return;
    }
    run(Op::Permissions, package, {QStringLiteral("permissions"), package, QStringLiteral("revoke"), group});
}

void AndroidApps::remove(const QString &package)
{
    setError(QString());
    if (!validPackage(package)) {
        setError(tr("Not a valid Android package name: %1").arg(package));
        return;
    }
    run(Op::Remove, package, {QStringLiteral("remove"), package});
}

void AndroidApps::run(Op op, const QString &package, const QStringList &args)
{
    auto *process = new QProcess(this);
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, process, [process] {
        process->setProperty("timedOut", true);
        process->kill();
    });
    // A program that cannot be started never reports finished(); every other end of the process does.
    connect(process, &QProcess::errorOccurred, this, [this, op, package, process](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) finished(op, package, process, -1, true, false);
    });
    connect(process, &QProcess::finished, this,
            [this, op, package, process](int exitCode, QProcess::ExitStatus status) {
                finished(op, package, process, exitCode, status != QProcess::NormalExit,
                         process->property("timedOut").toBool());
            });
    if (++m_running == 1) emit busyChanged();
    process->setProgram(m_program);
    process->setArguments(args);
    process->start();
    timer->start(RunTimeoutMs);
}

void AndroidApps::finished(Op op, const QString &package, QProcess *process, int exitCode, bool crashed,
                           bool timedOut)
{
    process->disconnect(this);  // the one end of this process is handled; FailedToStart must not count twice
    process->deleteLater();
    if (--m_running == 0) emit busyChanged();
    const QString out = QString::fromUtf8(process->readAllStandardOutput());
    const QString err = QString::fromUtf8(process->readAllStandardError());
    const bool current = package == m_package;  // another page may have been opened while this ran

    QString failure;
    if (process->error() == QProcess::FailedToStart)
        failure = tr("Cannot start %1: %2").arg(m_program, process->errorString());
    else if (timedOut)
        failure = tr("revive-android did not answer in time");
    else if (crashed)
        failure = tr("revive-android stopped unexpectedly");
    else if (exitCode != 0)
        failure = errorText(exitCode, err, out);
    if (!failure.isEmpty()) {
        if (current) setError(failure);
        return;
    }

    if (op == Op::Remove) {
        if (current) clear();
        emit removed(package);
        return;
    }
    if (!current) return;
    const Permissions parsed = parsePermissions(out);
    if (!parsed.valid) {
        setError(tr("revive-android answered with something that is not a permission list"));
        return;
    }
    m_permissions = parsed;
    m_loaded = true;
    emit permissionsChanged();
}
