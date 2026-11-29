#include "backlight.h"
#include <algorithm>

// 5% of max, rounded up so the result is never below 5%, and at least 1.
static int floorBrightness(int maxBrightness) {
    const long long five = (5LL * maxBrightness + 99) / 100;
    return static_cast<int>(std::max(1LL, five));
}

int brightnessFromPercent(int percent, int maxBrightness) {
    if (maxBrightness <= 0)
        return 0;
    const long long p = std::clamp(percent, 0, 100);
    const long long raw = (p * maxBrightness + 50) / 100;
    const long long lo = floorBrightness(maxBrightness);
    return static_cast<int>(std::clamp(raw, lo, static_cast<long long>(maxBrightness)));
}

int percentFromBrightness(int brightness, int maxBrightness) {
    if (maxBrightness <= 0 || brightness <= 0)
        return 0;
    const long long b = std::min(brightness, maxBrightness);
    return static_cast<int>((b * 100 + maxBrightness / 2) / maxBrightness);
}
