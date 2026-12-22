// Rubber Band Library (GPL-2.0-or-later). Offline mode: the whole input is studied first,
// then processed; in offline mode Rubber Band compensates its own latency.
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include "pitch/Engines.h"
#include "rubberband/RubberBandStretcher.h"

namespace epe {

using RubberBand::RubberBandStretcher;

class RubberBandEngine final : public IPitchEngine {
public:
    explicit RubberBandEngine(RubberBandVariant v) : variant_(v) {}
    std::string id() const override {
        switch (variant_) {
            case RubberBandVariant::R3Standard: return "rb-r3";
            case RubberBandVariant::R3Short: return "rb-r3-short";
            default: return "rb-r2";
        }
    }
    std::string description() const override {
        switch (variant_) {
            case RubberBandVariant::R3Standard: return "Rubber Band R3 (finer engine), standard multi-resolution window, channels together";
            case RubberBandVariant::R3Short: return "Rubber Band R3 (finer engine), short window, channels together";
            default: return "Rubber Band R2 (faster engine), crisp transients, channels together";
        }
    }
    std::string library() const override { return "Rubber Band Library 4.0.0 (built-in FFT, double precision)"; }
    bool preservesDuration() const override { return true; }

    AudioBuffer process(const AudioBuffer &in, const PitchSettings &s) override {
        RubberBandStretcher::Options opt = RubberBandStretcher::OptionProcessOffline
            | RubberBandStretcher::OptionChannelsTogether      // stereo coherence
            | RubberBandStretcher::OptionFormantShifted;       // plain transposition
        switch (variant_) {
            case RubberBandVariant::R3Standard:
                opt |= RubberBandStretcher::OptionEngineFiner | RubberBandStretcher::OptionWindowStandard; break;
            case RubberBandVariant::R3Short:
                opt |= RubberBandStretcher::OptionEngineFiner | RubberBandStretcher::OptionWindowShort; break;
            case RubberBandVariant::R2Crisp:
                opt |= RubberBandStretcher::OptionEngineFaster | RubberBandStretcher::OptionTransientsCrisp
                     | RubberBandStretcher::OptionDetectorCompound | RubberBandStretcher::OptionPhaseLaminar; break;
        }
        const std::size_t ch = in.numChannels(), n = in.numFrames();
        RubberBandStretcher rb(static_cast<std::size_t>(std::lround(in.sampleRate)), ch, opt, s.durationFactor,
                               pitchRatio(s.semitones));
        rb.setExpectedInputDuration(n);
        const std::size_t block = 8192;
        rb.setMaxProcessSize(block);

        std::vector<std::vector<float>> fin(ch, std::vector<float>(block));
        std::vector<const float *> inPtr(ch);
        auto fill = [&](std::size_t pos, std::size_t len) {
            for (std::size_t c = 0; c < ch; ++c) {
                for (std::size_t i = 0; i < len; ++i) fin[c][i] = static_cast<float>(in.channels[c][pos + i]);
                inPtr[c] = fin[c].data();
            }
        };
        for (std::size_t pos = 0; pos < n; pos += block) {           // pass 1: study
            const std::size_t len = std::min(block, n - pos);
            fill(pos, len);
            rb.study(inPtr.data(), len, pos + len >= n);
        }

        AudioBuffer out(ch, 0, in.sampleRate);
        std::vector<std::vector<float>> fout(ch);
        std::vector<float *> outPtr(ch);
        auto drain = [&] {
            for (int avail = rb.available(); avail > 0; avail = rb.available()) {
                const auto a = static_cast<std::size_t>(avail);
                for (std::size_t c = 0; c < ch; ++c) { fout[c].resize(a); outPtr[c] = fout[c].data(); }
                const std::size_t got = rb.retrieve(outPtr.data(), a);
                for (std::size_t c = 0; c < ch; ++c)
                    out.channels[c].insert(out.channels[c].end(), fout[c].begin(), fout[c].begin() + long(got));
            }
        };
        for (std::size_t pos = 0; pos < n; pos += block) {           // pass 2: process
            const std::size_t len = std::min(block, n - pos);
            fill(pos, len);
            rb.process(inPtr.data(), len, pos + len >= n);
            drain();
        }
        drain();
        out.resizeFrames(static_cast<std::size_t>(std::lround(double(n) * s.durationFactor)));
        return out;
    }

private:
    RubberBandVariant variant_;
};

std::unique_ptr<IPitchEngine> makeRubberBandEngine(RubberBandVariant v) {
    return std::make_unique<RubberBandEngine>(v);
}

} // namespace epe
