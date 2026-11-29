#include "cellular.h"

int signalPercentToBars(int percent)
{
    if (percent <= 0)
        return 0;
    if (percent <= 25)
        return 1;
    if (percent <= 50)
        return 2;
    if (percent <= 75)
        return 3;
    return 4;
}

QString modemStateName(int mmState)
{
    switch (mmState) {
    case -1: return QStringLiteral("failed");
    case 1: return QStringLiteral("initializing");
    case 2: return QStringLiteral("locked");
    case 3: return QStringLiteral("disabled");
    case 4: return QStringLiteral("disabling");
    case 5: return QStringLiteral("enabling");
    case 6: return QStringLiteral("enabled");
    case 7: return QStringLiteral("searching");
    case 8: return QStringLiteral("registered");
    case 9: return QStringLiteral("disconnecting");
    case 10: return QStringLiteral("connecting");
    case 11: return QStringLiteral("connected");
    default: return QStringLiteral("unknown");
    }
}

QString modemFailedReasonName(uint mmReason)
{
    switch (mmReason) {
    case 0: return QString();
    case 2: return QStringLiteral("sim-missing");
    case 3: return QStringLiteral("sim-error");
    default: return QStringLiteral("unknown");
    }
}

bool modemStateRegistered(const QString &state)
{
    return state == QLatin1String("registered") || state == QLatin1String("connecting")
           || state == QLatin1String("connected") || state == QLatin1String("disconnecting");
}

QString accessTechName(uint mmMask)
{
    const uint gsm = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4);               // GSM, compact, GPRS, EDGE
    const uint umts = (1u << 5) | (1u << 6) | (1u << 7) | (1u << 8) | (1u << 9);  // UMTS, HSDPA, HSUPA, HSPA, HSPA+
    const uint lte = (1u << 14) | (1u << 16) | (1u << 17);                         // LTE, LTE Cat-M, NB-IoT
    const uint nr5g = 1u << 15;
    if (mmMask & nr5g)
        return QStringLiteral("5gnr");
    if (mmMask & lte)
        return QStringLiteral("lte");
    if (mmMask & umts)
        return QStringLiteral("umts");
    if (mmMask & gsm)
        return QStringLiteral("gsm");
    return QString();
}

QString accessTechLabel(const QString &tech)
{
    if (tech == QLatin1String("5gnr"))
        return QStringLiteral("5G");
    if (tech == QLatin1String("lte"))
        return QStringLiteral("4G");
    if (tech == QLatin1String("umts"))
        return QStringLiteral("3G");
    if (tech == QLatin1String("gsm"))
        return QStringLiteral("2G");
    return QString();
}
