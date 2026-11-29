#include "orientation.h"
#include <QStringList>

int rotationForOrientation(const QString &orientation, bool allowBottomUp)
{
    const QString name = orientation.trimmed();
    if (name == QLatin1String("normal"))
        return 0;
    if (name == QLatin1String("left-up"))
        return 90;
    if (name == QLatin1String("right-up"))
        return 270;
    if (name == QLatin1String("bottom-up"))
        return allowBottomUp ? 180 : -1;
    return -1;
}

bool isValidRotation(int degrees)
{
    return degrees == 0 || degrees == 90 || degrees == 180 || degrees == 270;
}

QString transformForRotation(int degrees)
{
    switch (degrees) {
    case 90: return QStringLiteral("90");
    case 180: return QStringLiteral("180");
    case 270: return QStringLiteral("270");
    default: return QStringLiteral("normal");
    }
}

QString firstWlrRandrOutput(const QString &text)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (line.isEmpty() || line.at(0).isSpace())
            continue;
        const QString name = line.section(QLatin1Char(' '), 0, 0).trimmed();
        if (!name.isEmpty())
            return name;
    }
    return QString();
}
