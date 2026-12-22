#pragma once
#include "core/AudioBuffer.h"

namespace epe {

// Time (s) of the first moment the signal rises to within `dbBelowPeak` dB of its loudest point,
// on a 0.5 ms RMS envelope (all channels). Used to check time alignment and pre-echo.
double firstOnsetSeconds(const AudioBuffer &b, double dbBelowPeak = 30.0);

} // namespace epe
