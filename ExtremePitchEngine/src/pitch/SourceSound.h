#pragma once
// Gets a recording ready for the engines, which all work at 48 kHz.
//
// A 96 or 192 kHz recording holds real sound above 24 kHz, exactly what a pitch-down needs. Instead
// of converting it to 48 kHz, its samples are kept as they are and read as a 48 kHz recording that
// plays 2 or 4 times slower: that is already a varispeed of 12 or 24 semitones, without any
// processing. The engines do the remaining semitones. Files at 48 kHz or below, or converted
// from there, have nothing more to offer and simply go through at 48 kHz.
#include <string>
#include "core/AudioBuffer.h"
#include "core/ProcessingSettings.h"

namespace epe {

struct SourceSound {
    AudioBuffer play;            // what the pitch engines read, 48 kHz
    double slow = 1;             // how much slower than the original `play` is
    AudioBuffer donor;           // what the highs are rebuilt from, 48 kHz (empty: `play`)
    double donorSlow = 1;
    double originalRate = 48000;
    double topHz = 0;            // real content of the original; 0 = not measured (48 kHz path)

    const AudioBuffer &donorSound() const { return donor.numFrames() ? donor : play; }
    bool highResolution() const { return topHz > 0; }
    PitchSettings forEngine(PitchSettings s) const;              // settings meant for the original -> for `play`
    double donorSemitones(double semitones) const;
    double brightFromHz(double semitones) const;                 // see ReconstructionSettings::balanceFromHz
    AudioBuffer atOriginalSpeed() const;                         // the original at 48 kHz
    std::string report() const;
};

SourceSound prepareSource(const AudioBuffer &original, bool only48k = false);
AudioBuffer convertTo48k(const AudioBuffer &in);                 // unchanged if already 48 kHz

} // namespace epe
