#pragma once
#include <QColor>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QtQml/qqmlregistration.h>
#include "theme.h"

// The shell's colour scheme. Themes are *.json files in $XDG_DATA_HOME/revive/themes (default
// ~/.local/share/revive/themes), then /usr/share/revive/themes; the file name without ".json" is the
// id and a user file overrides a system file with the same id. Without any file the built-in
// "revive-dark" (the original colours) is used. The choice is kept in QSettings (revive/shell, theme).
// REVIVE_THEME_DIRS (colon-separated) replaces the two directories, for testing.
class ThemeModel : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QColor background READ background NOTIFY themeChanged)
    Q_PROPERTY(QColor panel READ panel NOTIFY themeChanged)
    Q_PROPERTY(QColor accent READ accent NOTIFY themeChanged)
    Q_PROPERTY(QColor text READ text NOTIFY themeChanged)
    Q_PROPERTY(QColor dim READ dim NOTIFY themeChanged)
    Q_PROPERTY(QColor warn READ warn NOTIFY themeChanged)
    Q_PROPERTY(QString mono READ mono NOTIFY themeChanged)
    Q_PROPERTY(QStringList themes READ themes NOTIFY themesChanged)
    Q_PROPERTY(QString current READ current NOTIFY themeChanged)
    Q_PROPERTY(QString currentName READ currentName NOTIFY themeChanged)
public:
    explicit ThemeModel(QObject *parent = nullptr);

    QColor background() const { return QColor::fromString(m_current.background); }
    QColor panel() const { return QColor::fromString(m_current.panel); }
    QColor accent() const { return QColor::fromString(m_current.accent); }
    QColor text() const { return QColor::fromString(m_current.text); }
    QColor dim() const { return QColor::fromString(m_current.dim); }
    QColor warn() const { return QColor::fromString(m_current.warn); }
    QString mono() const { return m_current.mono; }
    QStringList themes() const { return m_ids; }
    QString current() const { return m_current.id; }
    QString currentName() const { return m_current.name; }

    // Switches to theme `id` (one of themes) and remembers it. Unknown ids are ignored.
    Q_INVOKABLE void setTheme(const QString &id);
    // Rescans the theme directories, so a file dropped in shows up without a restart.
    Q_INVOKABLE void reload();

signals:
    void themeChanged();
    void themesChanged();

private:
    QList<ThemeData> m_themes;
    QStringList m_ids;
    ThemeData m_current;
};
