#pragma once
// WAV input/output (dr_wav). Reads 8/16/24/32-bit integer and 32-bit float PCM WAV
// (RIFF, RF64, W64); writes 32-bit float WAV. Integer input is converted exactly to double.
#include <filesystem>
#include <string>
#include "core/AudioBuffer.h"

namespace epe {

struct WavInfo {
    double sampleRate = 0;
    unsigned channels = 0;
    unsigned bitsPerSample = 0;
    bool isFloat = false;
    unsigned long long frames = 0;
};

WavInfo readWavInfo(const std::filesystem::path &path);
AudioBuffer readWav(const std::filesystem::path &path);            // throws std::runtime_error
void writeWavFloat32(const std::filesystem::path &path, const AudioBuffer &buffer);  // throws

} // namespace epe
