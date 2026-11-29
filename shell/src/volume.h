#pragma once
#include <QString>

// Output of `wpctl get-volume @DEFAULT_AUDIO_SINK@` ("Volume: 0.40" or "Volume: 0.40 [MUTED]") as a
// 0-100 percent, rounded to the nearest percent and capped at 100. -1 when the text is not a volume
// line (garbage, empty, negative or non-numeric level). Pure, so it is unit-tested on its own.
int volumePercentFromWpctl(const QString &output);
