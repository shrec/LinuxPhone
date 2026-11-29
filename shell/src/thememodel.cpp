#include "thememodel.h"
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QDebug>

static QStringList themeDirs()
{
    const QString env = qEnvironmentVariable("REVIVE_THEME_DIRS");
    if (!env.isEmpty())
        return env.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    return {QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/revive/themes"),
            QStringLiteral("/usr/share/revive/themes")};
}

ThemeModel::ThemeModel(QObject *parent) : QObject(parent) { reload(); }

void ThemeModel::reload()
{
    const ThemeData base = builtinTheme();
    QMap<QString, ThemeData> found;  // sorted by id
    found.insert(base.id, base);     // a revive-dark.json replaces it

    QSet<QString> seen;
    for (const QString &dir : themeDirs()) {
        QDirIterator it(dir, {QStringLiteral("*.json")}, QDir::Files);
        while (it.hasNext()) {
            const QString path = it.next();
            const QString id = QFileInfo(path).completeBaseName();
            if (seen.contains(id))
                continue;  // an earlier directory (the user's) wins
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly))
                continue;
            ThemeData fallback = base;
            fallback.id = id;
            fallback.name = id;
            QString error;
            ThemeData t = themeFromJson(f.readAll(), fallback, &error);
            if (!error.isEmpty()) {
                // Skipped without claiming the id, so a valid system theme of the same id stays.
                qWarning() << "theme" << path << "ignored:" << error;
                continue;
            }
            seen.insert(id);
            found.insert(id, t);
        }
    }

    const QStringList ids = found.keys();
    QString want = m_current.id;
    if (want.isEmpty())
        want = QSettings(QStringLiteral("revive"), QStringLiteral("shell")).value(QStringLiteral("theme")).toString();
    const ThemeData next = found.contains(want) ? found.value(want) : found.value(base.id);

    m_themes = found.values();
    const bool idsChanged = ids != m_ids;
    m_ids = ids;
    const bool themeDiffers = next != m_current;
    m_current = next;
    if (idsChanged)
        emit themesChanged();
    if (themeDiffers)
        emit themeChanged();
}

void ThemeModel::setTheme(const QString &id)
{
    for (const ThemeData &t : m_themes) {
        if (t.id != id)
            continue;
        QSettings(QStringLiteral("revive"), QStringLiteral("shell")).setValue(QStringLiteral("theme"), id);
        if (t != m_current) {
            m_current = t;
            emit themeChanged();
        }
        return;
    }
}
