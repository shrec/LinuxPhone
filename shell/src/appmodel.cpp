#include "appmodel.h"
#include "languagemodel.h"
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>

AppModel::AppModel(QObject *parent) : QAbstractListModel(parent) { reload(); }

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

void AppModel::reload()
{
    // REVIVE_APP_DIRS (colon-separated) overrides the XDG locations, for testing.
    const QString env = qEnvironmentVariable("REVIVE_APP_DIRS");
    const QStringList dirs = env.isEmpty()
        ? QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation)
        : env.split(QLatin1Char(':'), Qt::SkipEmptyParts);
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
