#include "appmodel.h"
#include "languagemodel.h"
#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTimer>

AppModel::AppModel(QObject *parent)
    : QAbstractListModel(parent), m_watcher(new QFileSystemWatcher(this)), m_coalesce(new QTimer(this))
{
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
    beginResetModel();
    m_apps = DesktopEntry::scan(dirs, LanguageModel::activeLanguage());  // Name[xx] follows the UI language
    endResetModel();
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

bool AppModel::launch(const QString &appId)
{
    const AppEntry *e = find(appId);
    if (!e) return false;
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
    args += DesktopEntry::systemdRunArgs(*e, QString::number(QRandomGenerator::global()->generate(), 16));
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
