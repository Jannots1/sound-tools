#pragma once
// Planar (de-interleaved) audio buffer in double precision.
#include <cstddef>
#include <vector>

namespace epe {

struct AudioBuffer {
    double sampleRate = 48000.0;
    std::vector<std::vector<double>> channels;   // channels[c][frame]

    AudioBuffer() = default;
    AudioBuffer(std::size_t numChannels, std::size_t numFrames, double rate)
        : sampleRate(rate), channels(numChannels, std::vector<double>(numFrames, 0.0)) {}

    std::size_t numChannels() const { return channels.size(); }
    std::size_t numFrames() const { return channels.empty() ? 0 : channels[0].size(); }
    double durationSeconds() const { return sampleRate > 0 ? double(numFrames()) / sampleRate : 0.0; }
    void resizeFrames(std::size_t frames) { for (auto &c : channels) c.resize(frames, 0.0); }
};

} // namespace epe
