#include "autobrightness.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {
// Anchor points of the curve: decades of lux and the percent they map to.
struct Anchor {
    double lux;
    double percent;
};
constexpr Anchor kAnchors[] = {{10.0, 20.0}, {100.0, 45.0}, {1000.0, 80.0}, {10000.0, 100.0}};
constexpr double kDarkPercent = 5.0;  // at 0 lux
}  // namespace

int brightnessForLux(double lux)
{
    if (!(lux > 0.0))  // negative, zero and NaN
        return static_cast<int>(kDarkPercent);
    double percent = 100.0;
    if (lux >= kAnchors[3].lux) {
        percent = kAnchors[3].percent;
    } else if (lux < kAnchors[0].lux) {
        // 0..10 lux: log10(1 + lux) runs 0..log10(11), so the curve starts at 0 lux and stays finite.
        const double t = std::log10(1.0 + lux) / std::log10(1.0 + kAnchors[0].lux);
        percent = kDarkPercent + t * (kAnchors[0].percent - kDarkPercent);
    } else {
        // 10..10000 lux: linear in log10(lux) between the anchors.
        for (int i = 1; i < 4; ++i) {
            if (lux < kAnchors[i].lux) {
                const Anchor &lo = kAnchors[i - 1];
                const Anchor &hi = kAnchors[i];
                const double t = (std::log10(lux) - std::log10(lo.lux)) / (std::log10(hi.lux) - std::log10(lo.lux));
                percent = lo.percent + t * (hi.percent - lo.percent);
                break;
            }
        }
    }
    return std::clamp(static_cast<int>(std::lround(percent)), 1, 100);
}

bool shouldChangeBrightness(int currentPercent, int targetPercent, int threshold)
{
    return std::abs(targetPercent - currentPercent) > threshold;
}
