#include "volume.h"
#include <QRegularExpression>
#include <QStringList>
#include <QtGlobal>
#include <cmath>

int volumePercentFromWpctl(const QString &output) {
    const QStringList parts = output.trimmed().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (parts.size() < 2 || parts.at(0) != QStringLiteral("Volume:"))
        return -1;
    bool ok = false;
    const double level = parts.at(1).toDouble(&ok);
    if (!ok || !std::isfinite(level) || level < 0.0)
        return -1;
    return qMin(100, qRound(level * 100.0));
}
