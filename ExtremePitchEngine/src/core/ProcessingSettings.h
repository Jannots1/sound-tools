#pragma once
#include <cmath>
#include <string>
#include "core/Progress.h"

namespace epe {

// Settings of one pitch-down render.
struct PitchSettings {
    double semitones = -24.0;   // negative = down; the project targets -24 to -48
    double durationFactor = 1.0;   // output duration / input duration (varispeed ignores it)
    unsigned long seed = 1;     // for engines with randomness (fixed for reproducible renders)
    ProgressFn progress;        // optional
};

inline double pitchRatio(double semitones) { return std::pow(2.0, semitones / 12.0); }

} // namespace epe
