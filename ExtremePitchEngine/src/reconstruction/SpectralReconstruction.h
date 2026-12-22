#pragma once
// Rebuilds the octaves that a pitch-down leaves empty, from real pieces of the same recording.
//
// After a pitch-down by a ratio K, everything above (source bandwidth / K) is empty. The source,
// however, shows everywhere what the octave above such a sound looks like. Octave by octave:
//   1. the sound rebuilt so far is played back at the speed where its top meets the middle of the
//      source spectrum, so that both can be compared on equal terms;
//   2. for every instant, the most similar instant of the source is found (level, spectral shape and
//      fine envelope below the junction), as a path that prefers to keep playing the same piece;
//   3. the real octave above of those pieces is grafted, at the level the source itself shows between
//      the two sides of the junction, and its fine envelope is tied to the sound underneath.
// Nothing is synthesized and nothing is distorted: every added sample comes from the recording.
// It is a plausible continuation, not a recovery of information that was never recorded.
#include <string>
#include "core/AudioBuffer.h"
#include "core/Progress.h"

namespace epe {

struct ReconstructionSettings {
    // 0: natural slope. The level falls a little faster with every octave, as measured on recordings
    // made at 96 and 192 kHz: a bigger object, darker. 100: the spectral balance of the source.
    double brightness = 0.0;
    // For recordings above 48 kHz, whose `source` is a slowed-down copy (see SourceSound): the original
    // at its own speed, which sets the balance for `brightness`, and where the lift starts. By default
    // they are the source itself and the junction.
    const AudioBuffer *balance = nullptr;
    double balanceFromHz = 0;
    double sourceSlow = 1;            // how much slower than the original `source` is (for the report)
    ProgressFn progress;              // optional
};

struct ReconstructionResult {
    AudioBuffer base;                 // the pitched sound, below the junction
    AudioBuffer highs;                // the rebuilt octaves; base + highs is the full sound
    double sourceTopHz = 0;           // highest frequency with real content in the original
    double junctionHz = 0;
    std::string report;
};

// pitched: any engine's output for `source` at `semitones`. Both at 48 kHz with the same channels.
ReconstructionResult reconstructHighs(const AudioBuffer &pitched, const AudioBuffer &source, double semitones,
                                      const ReconstructionSettings &settings = {});

// Rough processing time, in seconds on a test machine (see IPitchEngine::estimatedSeconds).
double reconstructionSeconds(std::size_t outputFrames, std::size_t sourceFrames, std::size_t channels, double semitones);

// Highest frequency (at most 20 kHz) with real content: detects a brick-wall cut, as left by lossy codecs.
double contentTopHz(const AudioBuffer &source);

} // namespace epe
