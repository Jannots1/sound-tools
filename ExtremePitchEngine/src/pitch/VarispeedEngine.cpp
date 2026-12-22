// Varispeed: the "tape" pitch-down. Pitch and duration change together (x ratio), with no
// spectral processing at all: the reference against which pitch shifters are judged.
#include <cmath>
#include "pitch/IPitchEngine.h"
#include "pitch/Resampler.h"
#include "pitch/Engines.h"

namespace epe {

class VarispeedEngine final : public IPitchEngine {
public:
    std::string id() const override { return "varispeed"; }
    std::string description() const override {
        return "Varispeed (tape-style): pitch and duration change together; Kaiser-windowed sinc, 256 zero crossings";
    }
    std::string library() const override { return "built-in"; }
    bool preservesDuration() const override { return false; }
    double estimatedSeconds(std::size_t frames, std::size_t, const PitchSettings &s) const override {   // one thread per channel
        return 0.45e-6 * double(frames) / pitchRatio(s.semitones);
    }
    AudioBuffer process(const AudioBuffer &in, const PitchSettings &s) override {
        const double ratio = 1.0 / pitchRatio(s.semitones);   // duration factor, > 1 when going down
        const auto outFrames = static_cast<std::size_t>(std::llround(double(in.numFrames()) * ratio));
        if (ratio == 1.0) return in;                          // 192 kHz recording at -24: its own samples, untouched
        AudioBuffer out(in.numChannels(), outFrames, in.sampleRate);
        const std::size_t channels = in.numChannels();
        for (std::size_t c = 0; c < channels; ++c) {
            ProgressFn part;
            if (s.progress) part = [&, c](double f) { s.progress((double(c) + f) / double(channels)); };
            out.channels[c] = resample(in.channels[c], 1.0 / ratio, outFrames, {}, part);
        }
        return out;
    }
};

std::unique_ptr<IPitchEngine> makeVarispeedEngine() { return std::make_unique<VarispeedEngine>(); }

} // namespace epe
