#pragma once
#include <QString>

// Screen orientation, pure logic (Qt6::Core only). iio-sensor-proxy reports where the device is held:
// "normal", "left-up", "right-up", "bottom-up" or "" (unknown). The screen is turned with a wlr-randr
// transform: "normal", "90", "180" or "270".

// Rotation in degrees (0, 90, 180, 270) the screen should take for an iio-sensor-proxy orientation:
// normal -> 0, left-up -> 90, right-up -> 270, bottom-up -> 180. Returns -1 ("keep what you have")
// for "", "undefined" and any unknown name, and for bottom-up unless `allowBottomUp` (phones usually
// ignore it, so the screen does not flip when the phone is picked up).
int rotationForOrientation(const QString &orientation, bool allowBottomUp = false);

// 0, 90, 180 or 270.
bool isValidRotation(int degrees);

// The wlr-randr --transform argument for a rotation: "normal", "90", "180", "270"; "normal" for any
// other value.
QString transformForRotation(int degrees);

// The name of the first output in the text `wlr-randr` prints (the first line that does not start with
// whitespace, up to its first space, e.g. "DSI-1"); "" when there is none.
QString firstWlrRandrOutput(const QString &text);
