#pragma once
#include <cmath>
#include <string>

namespace epe {

// Settings of one pitch-down render.
struct PitchSettings {
    double semitones = -24.0;   // negative = down; the project targets -24 to -48
    unsigned long seed = 1;     // for engines with randomness (fixed for reproducible renders)
};

inline double pitchRatio(double semitones) { return std::pow(2.0, semitones / 12.0); }

} // namespace epe
