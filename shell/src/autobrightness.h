#pragma once

// Automatic brightness, pure logic (Qt6::Core only, no Qt types needed). The ambient light sensor reports
// lux; the screen wants a backlight percent. The policy that ties them together lives in Main.qml.

// Backlight percent (1-100) for an ambient light level in lux, on a logarithmic curve: the eye judges
// light in ratios, so every ten times more light adds about the same brightness.
//   0 lux -> 5 %, 10 lux -> 20 %, 100 lux -> 45 %, 1000 lux -> 80 %, 10000 lux and more -> 100 %.
// Between those points the curve is linear in log10(lux) (below 10 lux in log10(1 + lux)), so it is
// monotonic. Negative or not-a-number input counts as 0 lux; the result is clamped to 1..100.
int brightnessForLux(double lux);

// Smoothing threshold: the brightness only follows the light when the target is further than this many
// percentage points from the current brightness, so small changes and noise never move the screen.
constexpr int kAutoBrightnessThreshold = 5;

// True when `targetPercent` differs from `currentPercent` by more than `threshold` points. Strictly
// more: a difference of exactly `threshold` leaves the screen alone.
bool shouldChangeBrightness(int currentPercent, int targetPercent, int threshold = kAutoBrightnessThreshold);
