#include "appmodel.h"
#include "languagemodel.h"
#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTimer>
#include <iterator>

AppModel::AppModel(QObject *parent)
    : QAbstractListModel(parent), m_watcher(new QFileSystemWatcher(this)), m_coalesce(new QTimer(this))
{
    m_uptime.start();
    // Bursts (apt writes many files) coalesce into one reload.
    m_coalesce->setSingleShot(true);
    m_coalesce->setInterval(300);
    connect(m_coalesce, &QTimer::timeout, this, &AppModel::reload);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, m_coalesce, qOverload<>(&QTimer::start));
    connect(m_watcher, &QFileSystemWatcher::fileChanged, m_coalesce, qOverload<>(&QTimer::start));
    reload();
}

int AppModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : int(m_apps.size()); }

QVariant AppModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_apps.size()) return {};
    const AppEntry &e = m_apps.at(index.row());
    switch (role) {
    case NameRole: return e.name;
    case IconRole: return e.icon;
    case AppIdRole: return e.id;
    }
    return {};
}

QHash<int, QByteArray> AppModel::roleNames() const
{
    return {{NameRole, "name"}, {IconRole, "icon"}, {AppIdRole, "appId"}};
}

QStringList AppModel::scanDirs()
{
    // REVIVE_APP_DIRS (a PATH-style list: ':' on Linux, ';' on Windows, where ':' is in "C:/")
    // overrides the XDG locations, for testing.
    const QString env = qEnvironmentVariable("REVIVE_APP_DIRS");
    return env.isEmpty()
        ? QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation)
        : env.split(QDir::listSeparator(), Qt::SkipEmptyParts);
}

void AppModel::rearmWatches()
{
    // Watch each scanned directory that exists; for a missing one, its nearest existing parent, so
    // the directory being created later is noticed. Re-armed after every reload because Qt drops
    // a watch when its directory is removed.
    // Drop every old watch (directories and files) first so nothing leaks across reloads.
    const QStringList old = m_watcher->directories() + m_watcher->files();
    if (!old.isEmpty()) m_watcher->removePaths(old);
    QStringList paths;
    for (const QString &dir : scanDirs()) {
        // Walk up by path: QDir::cdUp() refuses to step into a missing directory, so it would stop
        // after one level when several are missing (~/.local/share/applications on a fresh home).
        QString p = QDir::cleanPath(QDir::current().absoluteFilePath(dir));
        while (!QFileInfo(p).isDir()) {
            const QString up = QFileInfo(p).path();
            if (up == p) break;
            p = up;
        }
        if (QFileInfo(p).isDir() && !paths.contains(p)) paths << p;
    }
    // Also watch each .desktop file the scan will read: a directory watch does not report a file
    // rewritten in place. Bounded by what the scan finds (the scanned directories, not recursive).
    QStringList files;
    for (const QString &dir : scanDirs()) {
        const QDir d(QDir::current().absoluteFilePath(dir));
        const QStringList names = d.entryList({QStringLiteral("*.desktop")}, QDir::Files);
        for (const QString &n : names) {
            const QString f = d.absoluteFilePath(n);
            if (!files.contains(f)) files << f;
        }
    }
    paths += files;
    if (!paths.isEmpty()) m_watcher->addPaths(paths);
}

void AppModel::reload()
{
    // Watch first, then scan: a change made while scanning fires the watch again, so it is never lost.
    rearmWatches();
    const QStringList dirs = scanDirs();
    const int before = count();
    beginResetModel();
    // Earlier directories shadow later ones with the same desktop id, and NoDisplay/Hidden entries are
    // dropped (see DesktopEntry::scan), so rootfs/usr/local/share/applications can hide a system entry.
    m_apps = DesktopEntry::scan(dirs, LanguageModel::activeLanguage());  // Name[xx] follows the UI language
    endResetModel();
    if (count() != before) emit countChanged();
}

const AppEntry *AppModel::find(const QString &appId) const
{
    for (const AppEntry &e : m_apps)
        if (e.id == appId) return &e;
    return nullptr;
}

QString AppModel::resolve(const QStringList &desktopIds) const
{
    for (const QString &id : desktopIds)
        if (find(id)) return id;
    return QString();
}

QVariantMap AppModel::get(int row) const
{
    if (row < 0 || row >= m_apps.size()) return {};
    const AppEntry &e = m_apps.at(row);
    return {{QStringLiteral("name"), e.name}, {QStringLiteral("icon"), e.icon}, {QStringLiteral("appId"), e.id}};
}

QVariantMap AppModel::entryFor(const QString &appId) const
{
    const AppEntry *e = find(appId);
    if (!e) return {};
    return {{QStringLiteral("name"), e->name}, {QStringLiteral("icon"), e->icon}, {QStringLiteral("appId"), e->id}};
}

QString AppModel::iconFor(const QString &waylandAppId) const
{
    for (const AppEntry &e : m_apps)
        if (DesktopEntry::matchesAppId(e, waylandAppId)) return e.icon;
    return QString();
}

qint64 AppModel::nowMs() const
{
    return m_clock ? m_clock() : m_uptime.elapsed();
}

void AppModel::setLaunching(const QString &appId, qint64 now)
{
    m_launchingSince = now;
    if (m_launching == appId) return;
    m_launching = appId;
    emit launchingAppIdChanged();
}

void AppModel::clearLaunch()
{
    setLaunching(QString(), 0);
}

bool AppModel::launch(const QString &appId)
{
    const AppEntry *e = find(appId);
    if (!e) return false;
    const qint64 now = nowMs();
    // A pending launch whose window never came must not block the launcher for good, even if the QML side
    // forgot to clear it.
    if (!m_launching.isEmpty() && now - m_launchingSince >= PendingLaunchMs) clearLaunch();
    if (!m_launching.isEmpty()) return false;  // another launch is still starting
    const auto last = m_lastLaunch.constFind(appId);
    if (last != m_lastLaunch.constEnd() && now - last.value() < RepeatLaunchMs) return false;  // same app again
    if (!(m_starter ? m_starter(*e) : startProcess(*e))) return false;  // not started: nothing pending
    // Forget stale entries so the table stays as small as the apps launched in the last few seconds.
    for (auto it = m_lastLaunch.begin(); it != m_lastLaunch.end();)
        it = (now - it.value() >= RepeatLaunchMs) ? m_lastLaunch.erase(it) : std::next(it);
    m_lastLaunch.insert(appId, now);
    setLaunching(appId, now);
    return true;
}

bool AppModel::startProcess(const AppEntry &e)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // WAYLAND_DISPLAY is inherited from the shell's environment (phoc sets it).
    env.insert("QT_QPA_PLATFORM", "wayland");
    env.insert("GDK_BACKEND", "wayland");
    env.insert("SDL_VIDEODRIVER", "wayland");
    env.insert("MOZ_ENABLE_WAYLAND", "1");
    env.insert("XDG_SESSION_TYPE", "wayland");
    env.remove("QT_SCALE_FACTOR");  // apps get their scale from wl_output, not from the shell's setting
    env.remove("QT_WAYLAND_SHELL_INTEGRATION");  // main.cpp sets layer-shell for the shell itself; apps must not become layer surfaces
    // The shell runs in a PAM session that systemd gives CAP_WAKE_ALARM as an ambient capability, and
    // a scope runs the app as our child, so apps would inherit it. bubblewrap then refuses to start
    // ("unexpected capabilities"), which kills every glycin image loader: Firefox and GTK apps abort
    // on their first SVG icon. setpriv drops the ambient/inheritable set before systemd-run.
    QStringList args{"--inh-caps=-all", "--ambient-caps=-all", "systemd-run"};
    args += DesktopEntry::systemdRunArgs(e, QString::number(QRandomGenerator::global()->generate(), 16));
    QProcess p;
    p.setProgram("setpriv");
    p.setArguments(args);
    p.setProcessEnvironment(env);
    return p.startDetached();
}

bool AppModel::matches(const QString &appId, const QString &waylandAppId) const
{
    const AppEntry *e = find(appId);
    return e && DesktopEntry::matchesAppId(*e, waylandAppId);
}
