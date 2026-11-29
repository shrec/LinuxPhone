#include "theme.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>

ThemeData builtinTheme()
{
    ThemeData t;
    t.id = QStringLiteral("revive-dark");
    t.name = QStringLiteral("revive-dark");
    t.background = QStringLiteral("#050806");
    t.panel = QStringLiteral("#0b120d");
    t.accent = QStringLiteral("#39ff88");
    t.text = QStringLiteral("#c9e8d3");
    t.dim = QStringLiteral("#6f8f7a");
    t.warn = QStringLiteral("#ff5d5d");
    t.mono = QStringLiteral("JetBrains Mono");
    return t;
}

// Leaves `out` alone unless `obj[key]` is a string of the form #rgb, #rrggbb or #aarrggbb.
static void readColor(const QJsonObject &obj, const char *key, QString &out)
{
    const QJsonValue v = obj.value(QLatin1String(key));
    if (!v.isString())
        return;
    static const QRegularExpression re(QStringLiteral("^#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$"));
    const QString s = v.toString().trimmed();
    if (re.match(s).hasMatch())
        out = s.toLower();
}

ThemeData themeFromJson(const QByteArray &json, const ThemeData &fallback, QString *error)
{
    if (error)
        error->clear();
    if (json.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("empty theme file");
        return fallback;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error)
            *error = parseError.errorString();
        return fallback;
    }
    if (!doc.isObject()) {
        if (error)
            *error = QStringLiteral("theme must be a JSON object");
        return fallback;
    }

    const QJsonObject root = doc.object();
    ThemeData t = fallback;
    const QJsonValue name = root.value(QLatin1String("name"));
    if (name.isString() && !name.toString().trimmed().isEmpty())
        t.name = name.toString().trimmed();

    const QJsonObject colors = root.value(QLatin1String("colors")).toObject();
    readColor(colors, "background", t.background);
    readColor(colors, "panel", t.panel);
    readColor(colors, "accent", t.accent);
    readColor(colors, "text", t.text);
    readColor(colors, "dim", t.dim);
    readColor(colors, "warn", t.warn);

    const QJsonValue mono = root.value(QLatin1String("font")).toObject().value(QLatin1String("mono"));
    if (mono.isString() && !mono.toString().trimmed().isEmpty())
        t.mono = mono.toString().trimmed();
    return t;
}
