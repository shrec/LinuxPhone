#pragma once

// Screen brightness arithmetic, kept pure so it can be unit-tested without a display.
// The floor is 5% of the maximum (at least 1): a fully black screen has no way back.

// Raw brightness value for a 0-100 percent request: clamped to [floor, maxBrightness] and rounded
// to the nearest step. maxBrightness <= 0 -> 0.
int brightnessFromPercent(int percent, int maxBrightness);

// 0-100 percent for a raw brightness value, rounded to the nearest percent.
// maxBrightness <= 0 -> 0.
int percentFromBrightness(int brightness, int maxBrightness);
