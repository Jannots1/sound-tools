#include "app/TestSignals.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include "core/AudioFile.h"

namespace epe {
namespace {

constexpr double SR = 48000.0;
constexpr double PI = std::numbers::pi;

// xorshift64*: identical on every compiler (std:: distributions are not).
struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed) : s(seed ? seed : 1) {}
    double uniform() {   // [0, 1)
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        return double((s * 2685821657736338717ull) >> 11) * (1.0 / 9007199254740992.0);
    }
    double noise() { return 2.0 * uniform() - 1.0; }
};

double fade(std::size_t i, std::size_t n, double fadeSec = 0.005) {
    const double f = fadeSec * SR, t = double(i), e = double(n - 1 - i);
    return std::min({1.0, t / f, e / f});
}

AudioBuffer sine(double freq, double seconds, double amp) {
    const auto n = static_cast<std::size_t>(seconds * SR);
    AudioBuffer b(1, n, SR);
    for (std::size_t i = 0; i < n; ++i) b.channels[0][i] = amp * std::sin(2 * PI * freq * double(i) / SR) * fade(i, n);
    return b;
}

AudioBuffer harmonic(double f0, double seconds) {
    const auto n = static_cast<std::size_t>(seconds * SR);
    AudioBuffer b(1, n, SR);
    for (int k = 1; k * f0 < 20000.0; ++k) {
        const double a = 0.25 * std::pow(double(k), -0.8), d = 1.0 + 0.02 * k;
        for (std::size_t i = 0; i < n; ++i) {
            const double t = double(i) / SR;
            b.channels[0][i] += a * std::sin(2 * PI * k * f0 * t + k) * std::exp(-d * t);
        }
    }
    for (std::size_t i = 0; i < n; ++i) b.channels[0][i] *= std::min(1.0, double(i) / (0.003 * SR));
    return b;
}

AudioBuffer clicks(double seconds, double every) {
    const auto n = static_cast<std::size_t>(seconds * SR);
    AudioBuffer b(1, n, SR);
    for (double t = 0.25; t < seconds - 0.1; t += every) b.channels[0][static_cast<std::size_t>(t * SR)] = 0.5;
    return b;
}

AudioBuffer noiseBursts(double seconds, double every, std::uint64_t seed, bool stereoIdentical, bool stereoWide) {
    const auto n = static_cast<std::size_t>(seconds * SR);
    const std::size_t ch = (stereoIdentical || stereoWide) ? 2 : 1;
    AudioBuffer b(ch, n, SR);
    Rng r1(seed), r2(seed * 7 + 3);
    for (double t0 = 0.25; t0 < seconds - 0.3; t0 += every) {
        const auto s0 = static_cast<std::size_t>(t0 * SR);
        for (std::size_t i = 0; i < static_cast<std::size_t>(0.25 * SR) && s0 + i < n; ++i) {
            const double t = double(i) / SR;
            const double env = 0.5 * std::min(1.0, t / 0.001) * std::exp(-t / 0.03);
            const double a = r1.noise();
            b.channels[0][s0 + i] = env * a;
            if (ch == 2) b.channels[1][s0 + i] = env * (stereoWide ? r2.noise() : a);
        }
    }
    return b;
}

AudioBuffer metalImpact(double seconds) {
    const auto n = static_cast<std::size_t>(seconds * SR);
    AudioBuffer b(1, n, SR);
    Rng r(42);
    const double t0 = 0.1;
    for (int k = 1; k <= 14; ++k) {   // inharmonic modes, like a struck plate
        const double f = 520.0 * std::pow(double(k), 1.45) * (1.0 + 0.013 * std::sin(k * 3.7));
        if (f > 20000.0) break;
        const double a = 0.12 / std::sqrt(double(k)), tau = 1.8 / (1.0 + 0.35 * k);
        for (std::size_t i = static_cast<std::size_t>(t0 * SR); i < n; ++i) {
            const double t = double(i) / SR - t0;
            b.channels[0][i] += a * std::sin(2 * PI * f * t + k) * std::exp(-t / tau);
        }
    }
    for (std::size_t i = 0; i < static_cast<std::size_t>(0.004 * SR); ++i)   // strike noise
        b.channels[0][static_cast<std::size_t>(t0 * SR) + i] += 0.4 * r.noise() * std::exp(-double(i) / (0.0008 * SR));
    return b;
}

AudioBuffer logSweep(double seconds, double f1, double f2) {
    const auto n = static_cast<std::size_t>(seconds * SR);
    AudioBuffer b(1, n, SR);
    const double k = std::log(f2 / f1);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = double(i) / SR;
        const double ph = 2 * PI * f1 * seconds / k * (std::exp(t / seconds * k) - 1.0);
        b.channels[0][i] = 0.25 * std::sin(ph) * fade(i, n, 0.02);
    }
    return b;
}

} // namespace

std::vector<std::filesystem::path> writeTestSignals(const std::filesystem::path &dir) {
    std::vector<std::pair<std::string, AudioBuffer>> sig;
    sig.emplace_back("sine_1k", sine(1000.0, 2.0, 0.25));
    sig.emplace_back("harmonic_220", harmonic(220.0, 3.0));
    sig.emplace_back("clicks", clicks(3.0, 0.5));
    sig.emplace_back("noise_bursts", noiseBursts(3.0, 0.5, 11, false, false));
    sig.emplace_back("metal_impact", metalImpact(3.0));
    sig.emplace_back("log_sweep", logSweep(4.0, 20.0, 20000.0));
    sig.emplace_back("stereo_identical", noiseBursts(3.0, 0.5, 23, true, false));
    sig.emplace_back("stereo_wide", noiseBursts(3.0, 0.5, 31, false, true));
    std::vector<std::filesystem::path> files;
    for (auto &[name, buf] : sig) {
        auto p = dir / (name + ".wav");
        writeWavFloat32(p, buf);
        files.push_back(p);
    }
    return files;
}

} // namespace epe
