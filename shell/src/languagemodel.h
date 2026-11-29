#pragma once
#include <QObject>
#include <QString>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

class QJSEngine;
class QQmlEngine;

// The shell's UI language. "en" is the source language of the qsTr() strings; every other language
// is a compiled translation (:/i18n/revive-shell_<code>.qm). setLanguage() swaps the QTranslator and
// retranslates the running QML, so no restart is needed. The choice is kept in QSettings
// (revive/shell, language); on the first start the system locale's language is used if a translation
// exists for it, else English.
class LanguageModel : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QStringList languages READ languages CONSTANT)
    Q_PROPERTY(QString current READ current NOTIFY currentChanged)
public:
    static LanguageModel *create(QQmlEngine *engine, QJSEngine *);

    // "en" plus each translation compiled into the executable.
    static QStringList availableLanguages();
    // Saved choice, else the system language, else "en".
    static QString initialLanguage();
    // Installs the translator for `code` (call once before the QML is loaded). Also what AppModel
    // reads for .desktop Name[xx].
    static void apply(const QString &code);
    static QString activeLanguage();

    QStringList languages() const { return availableLanguages(); }
    QString current() const { return m_current; }

    Q_INVOKABLE void setLanguage(const QString &code);

signals:
    void currentChanged();

private:
    explicit LanguageModel(QQmlEngine *engine);

    QQmlEngine *m_engine;
    QString m_current;
};
