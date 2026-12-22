#pragma once
#include <filesystem>
#include <ostream>
#include <string>
#include <vector>
#include "core/AudioBuffer.h"

namespace epe {

struct BenchmarkOptions {
    std::filesystem::path corpus;          // folder of WAV files; sub-folders = categories
    std::filesystem::path out;
    std::vector<double> semitones{-24.0, -36.0, -48.0};
    std::vector<double> durations{1.0};    // duration factors (varispeed is rendered once per pitch)
    std::vector<double> highs;             // extra renders with rebuilt highs, at these brightness values
    std::vector<std::string> engines;      // empty = all
    bool levelMatch = true;
    unsigned long seed = 1;
};

// Renders every corpus file with every engine at every pitch, writes level-matched 48 kHz
// float WAV files for listening, results.csv and info.txt. Returns 0 on success.
int runBenchmark(const BenchmarkOptions &opt, std::ostream &log);

// Converts a buffer to 48 kHz with the high-quality resampler (no change if already 48 kHz).
AudioBuffer convertTo48k(const AudioBuffer &in);

} // namespace epe
