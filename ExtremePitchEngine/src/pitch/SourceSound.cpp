#include "pitch/SourceSound.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include "analysis/Bandwidth.h"
#include "pitch/Resampler.h"

namespace epe {
namespace {

AudioBuffer readSlower(const AudioBuffer &in, double step) {     // step: original samples per new sample
    const auto n = std::size_t(std::llround(double(in.numFrames()) / step));
    AudioBuffer out(in.numChannels(), n, 48000.0);
    for (std::size_t c = 0; c < in.numChannels(); ++c) out.channels[c] = resample(in.channels[c], step, n);
    return out;
}

} // namespace

AudioBuffer convertTo48k(const AudioBuffer &in) {
    return std::fabs(in.sampleRate - 48000.0) < 0.5 ? in : readSlower(in, in.sampleRate / 48000.0);
}

SourceSound prepareSource(const AudioBuffer &original, bool only48k) {
    SourceSound s;
    s.originalRate = original.sampleRate;
    const double top = !only48k && original.sampleRate > 50000 ? realBandwidthHz(original) : 0;
    if (top <= 24500) {       // nothing that a 48 kHz file does not hold
        s.play = convertTo48k(original);
        return s;
    }
    s.topHz = top;
    s.slow = original.sampleRate / 48000.0;
    s.play = original;
    s.play.sampleRate = 48000.0;
    // The highs are rebuilt from the highest octave with real content, brought down to 10-20 kHz.
    s.donorSlow = std::min(s.slow, top / 20000.0);
    if (s.donorSlow < s.slow * 0.999) s.donor = readSlower(original, s.slow / s.donorSlow);
    else s.donorSlow = s.slow;
    return s;
}

PitchSettings SourceSound::forEngine(PitchSettings s) const {
    s.semitones += 12 * std::log2(slow);
    s.durationFactor /= slow;
    return s;
}

double SourceSound::donorSemitones(double semitones) const { return semitones + 12 * std::log2(donorSlow); }

double SourceSound::brightFromHz(double semitones) const { return highResolution() ? 20000.0 * pitchRatio(semitones) : 0.0; }

AudioBuffer SourceSound::atOriginalSpeed() const { return highResolution() ? readSlower(play, slow) : play; }

std::string SourceSound::report() const {
    char text[160];
    if (highResolution()) std::snprintf(text, sizeof text, "source: %.4g kHz file, real content up to %.0f kHz: used as recorded, not converted", originalRate / 1000, topHz / 1000);
    else if (std::fabs(originalRate - 48000) < 0.5) return {};
    else std::snprintf(text, sizeof text, "source: %.4g kHz file, converted to 48 kHz", originalRate / 1000);
    return text;
}

} // namespace epe
