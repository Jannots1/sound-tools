// Signalsmith Stretch (MIT). Duration preserved; the whole buffer is processed with
// exact(), which removes the latency so that output time matches input time.
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include "pitch/Engines.h"
#include "signalsmith-stretch/signalsmith-stretch.h"

namespace epe {

class SignalsmithEngine final : public IPitchEngine {
public:
    explicit SignalsmithEngine(SignalsmithPreset p) : preset_(p) {}
    std::string id() const override { return preset_ == SignalsmithPreset::Default ? "ss-default" : "ss-dense"; }
    std::string description() const override {
        return preset_ == SignalsmithPreset::Default
            ? "Signalsmith Stretch, default preset (120 ms blocks, 30 ms interval)"
            : "Signalsmith Stretch, dense overlap (120 ms blocks, 7.5 ms interval = 16x overlap)";
    }
    std::string library() const override { return "Signalsmith Stretch 1.4.0 (double precision)"; }
    bool preservesDuration() const override { return true; }

    AudioBuffer process(const AudioBuffer &in, const PitchSettings &s) override {
        const int ch = static_cast<int>(in.numChannels());
        signalsmith::stretch::SignalsmithStretch<double> stretch(static_cast<long>(s.seed));
        if (preset_ == SignalsmithPreset::Default) stretch.presetDefault(ch, in.sampleRate);
        else {
            // The default 4x overlap cancels steady tones at some extreme ratios (measured: up to
            // -60 dB on a sine near -47 st). 16x overlap keeps the worst case at about -3 dB.
            const int block = int(in.sampleRate * 0.12);
            stretch.configure(ch, block, block / 16);
        }
        stretch.setTransposeSemitones(s.semitones);   // no tonality limit: a plain transposition

        // exact() needs at least one block of input: pad very short sounds with silence.
        const std::size_t n = in.numFrames();
        const std::size_t minLen = static_cast<std::size_t>(stretch.blockSamples() + stretch.intervalSamples()) * 2;
        AudioBuffer src = in;
        if (n < minLen) src.resizeFrames(minLen);
        const auto outLen = static_cast<int>(std::lround(double(src.numFrames()) * s.durationFactor));
        AudioBuffer out(in.numChannels(), static_cast<std::size_t>(outLen), in.sampleRate);
        const int len = static_cast<int>(src.numFrames());
        if (!stretch.exact(src.channels, len, out.channels, outLen))
            throw std::runtime_error("Signalsmith Stretch: input too short");
        out.resizeFrames(static_cast<std::size_t>(std::lround(double(n) * s.durationFactor)));
        return out;
    }

private:
    SignalsmithPreset preset_;
};

std::unique_ptr<IPitchEngine> makeSignalsmithEngine(SignalsmithPreset p) {
    return std::make_unique<SignalsmithEngine>(p);
}

} // namespace epe
