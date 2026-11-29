#pragma once
#include <QString>

// Battery state read from a sysfs power_supply tree.
struct Battery {
    int percent = -1;        // 0-100, or -1 when unknown
    bool charging = false;   // true only for status "Charging"
    bool full = false;       // status "Full"
    bool present = false;    // "present" is not "0" (true when the file is missing); false when percent is -1
    bool hasTemperature = false;
    double temperatureC = 0; // from "temp" (tenths of a degree), valid when hasTemperature
};

// The supply directory `name` under powerSupplyRoot when it exists and has type "Battery"; otherwise
// (empty or unknown name) the first entry whose "type" is "Battery". Reads "capacity", "status",
// "present" and "temp". Missing or unreadable capacity -> percent -1.
Battery readBattery(const QString &powerSupplyRoot, const QString &name = QString());

// True when any non-Battery supply (USB, Mains, Wireless, ...) under powerSupplyRoot has online == 1.
bool externalPowerOnline(const QString &powerSupplyRoot);

// Wi-Fi signal strength in dBm as 0-4 bars.
int signalBars(int dBm);
