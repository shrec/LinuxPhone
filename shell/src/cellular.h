#pragma once
#include <QString>
#include <QtGlobal>

// Pure helpers for the Modem capability (Qt6::Core only, unit-tested in tst_cellular). The numbers are
// ModemManager's: MMModemState, MMModemStateFailedReason, MMModemAccessTechnology (a bit mask) and the
// SignalQuality percentage.

// Signal quality 0-100 (-1 unknown) as 0-4 bars: 1-25 -> 1, 26-50 -> 2, 51-75 -> 3, 76-100 -> 4.
// 0, unknown and negative values give 0 bars; values above 100 count as 100.
int signalPercentToBars(int percent);

// MMModemState as a name: -1 "failed", 0 "unknown", 1 "initializing", 2 "locked", 3 "disabled",
// 4 "disabling", 5 "enabling", 6 "enabled", 7 "searching", 8 "registered", 9 "disconnecting",
// 10 "connecting", 11 "connected". Anything else is "unknown".
QString modemStateName(int mmState);

// MMModemStateFailedReason as a name: 0 "" (none), 2 "sim-missing", 3 "sim-error", anything else "unknown".
QString modemFailedReasonName(uint mmReason);

// True for the states in which the modem is attached to a network (registered, connecting, connected,
// disconnecting). Only then are the signal quality and the operator meaningful.
bool modemStateRegistered(const QString &state);

// MMModemAccessTechnology bit mask as the best technology it contains: "5gnr", "lte" (also LTE-M and
// NB-IoT), "umts" (UMTS and all HSPA flavours), "gsm" (GSM, GPRS, EDGE), or "" when none / not mapped.
QString accessTechName(uint mmMask);

// Status-bar label of an access technology: "lte" -> "4G", "umts" -> "3G", "gsm" -> "2G", "5gnr" -> "5G",
// anything else "".
QString accessTechLabel(const QString &tech);
