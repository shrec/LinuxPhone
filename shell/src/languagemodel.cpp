#include "languagemodel.h"
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QLocale>
#include <QQmlEngine>
#include <QSettings>
#include <QTranslator>

namespace {
const QString kPrefix = QStringLiteral("revive-shell_");

QString &activeRef()
{
    static QString code;
    return code;
}

QTranslator *translator()
{
    static QTranslator *t = new QTranslator(QCoreApplication::instance());
    return t;
}
}  // namespace

QStringList LanguageModel::availableLanguages()
{
    QStringList langs{QStringLiteral("en")};
    const QStringList files = QDir(QStringLiteral(":/i18n")).entryList({kPrefix + QLatin1Char('*') + QStringLiteral(".qm")},
                                                                     QDir::Files, QDir::Name);
    for (const QString &f : files) {
        QString code = f.mid(kPrefix.size());
        code.chop(3);  // ".qm"
        if (!code.isEmpty() && !langs.contains(code))
            langs << code;
    }
    return langs;
}

QString LanguageModel::initialLanguage()
{
    const QStringList langs = availableLanguages();
    const QString saved = QSettings(QStringLiteral("revive"), QStringLiteral("shell"))
                              .value(QStringLiteral("language")).toString();
    if (langs.contains(saved))
        return saved;
    const QString system = QLocale::system().name().section(QLatin1Char('_'), 0, 0);  // "ka_GE" -> "ka"
    return langs.contains(system) ? system : QStringLiteral("en");
}

void LanguageModel::apply(const QString &code)
{
    QTranslator *t = translator();
    QCoreApplication::removeTranslator(t);
    activeRef() = code;
    if (code == QLatin1String("en"))
        return;  // the strings in the source are English
    if (t->load(QStringLiteral(":/i18n/") + kPrefix + code + QStringLiteral(".qm")))
        QCoreApplication::installTranslator(t);
    else
        qWarning() << "no translation for" << code;
}

QString LanguageModel::activeLanguage()
{
    if (activeRef().isEmpty())
        activeRef() = initialLanguage();
    return activeRef();
}

LanguageModel *LanguageModel::create(QQmlEngine *engine, QJSEngine *)
{
    return new LanguageModel(engine);
}

LanguageModel::LanguageModel(QQmlEngine *engine) : QObject(nullptr), m_engine(engine), m_current(activeLanguage()) {}

void LanguageModel::setLanguage(const QString &code)
{
    if (code == m_current || !availableLanguages().contains(code))
        return;
    apply(code);
    m_current = code;
    QSettings(QStringLiteral("revive"), QStringLiteral("shell")).setValue(QStringLiteral("language"), code);
    emit currentChanged();
    if (m_engine)
        m_engine->retranslate();
}
