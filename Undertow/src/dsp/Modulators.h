#pragma once
// Everything that moves the settings by itself: LFOs, random movements, and followers that listen to the sound.
//
// Each follower listens to its own part of the spectrum and measures one thing there: its level, its brightness
// (where the energy sits inside the part), its noisiness (steady tone or noise) or its hits.
// Values are computed a little later than the sound, then handed over with the moment they belong to: since every
// setting travels with the sound, a movement falls exactly on the event that caused it.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include "dsp/Fft.h"

namespace undertow {

enum Target { TO_PITCH, TO_PITCH_MIX, TO_WARP_AMOUNT, TO_WARP_MORPH, TO_WARP_BLUR, TO_WARP_FOLLOW, TO_CUTOFF, TO_RESONANCE, TO_DRIVE, TO_OUTPUT, TO_PITCH_LEVEL, TO_WARP_LEVEL, TO_FILTER_LEVEL,
              TO_FLANGER_TIME, TO_FLANGER_FEEDBACK, TO_FLANGER_PHASER, TO_FLANGER_MORPH, TO_FLANGER_SPIN, TO_FLANGER_MIX, TO_FLANGER_LEVEL, TO_TABLE_POSITION, TO_TABLE_TUNE, TO_TABLE_AMOUNT, TARGETS };
constexpr int LFOS = 2, RANDOMS = 2, FOLLOWERS = 4, SOURCES = LFOS + RANDOMS + FOLLOWERS;
using Sends = std::array<std::array<float, TARGETS>, SOURCES>;   // -1 to 1; 1 moves a setting over its whole range

struct Clock { double seconds = 0, beats = 0, bpm = 120; bool playing = false; };

// Lengths of a tempo-synced cycle, in quarter notes.
constexpr std::array<double, 15> DIVISIONS{32, 16, 8, 4, 2, 1.5, 4.0 / 3, 1, 0.75, 2.0 / 3, 0.5, 1.0 / 3, 0.25, 1.0 / 6, 0.125};

struct LfoSettings { int shape = 0; float hz = 1; bool sync = false; int division = 7; float phase = 0, depth = 1; };
struct RandomSettings { float hz = 2; bool sync = false; int division = 7; float smooth = 1, depth = 1; };
enum Listen { LEVEL, BRIGHTNESS, NOISE, HITS };
struct FollowerSettings { int listen = LEVEL; float low = 20, high = 20000, sensitivityDb = 0, attackMs = 5, releaseMs = 120, depth = 1; };
struct ModSettings {
    std::array<LfoSettings, LFOS> lfo;
    std::array<RandomSettings, RANDOMS> random;
    std::array<FollowerSettings, FOLLOWERS> follower;
    float depth(int source) const {
        return source < LFOS ? lfo[std::size_t(source)].depth : source < LFOS + RANDOMS ? random[std::size_t(source - LFOS)].depth : follower[std::size_t(source - LFOS - RANDOMS)].depth;
    }
};

class Modulators {
public:
    static constexpr int SHOWN = 160;                            // spectrum for the display, 20 Hz to 20 kHz
    std::array<std::atomic<float>, SHOWN> shown{};

    void prepare(double sampleRate, int channels, int quantum) {
        sr_ = sampleRate; ch_ = std::clamp(channels, 1, 2); Q_ = quantum; perSecond_ = sr_ / Q_;
        const int base = Q_ / 16;
        N_ = 2048 * base; H_ = N_ / 8; late_ = 1536 * base / Q_;
        fft_ = Fft(std::size_t(N_)); z_.assign(std::size_t(N_), {}); power_.assign(std::size_t(N_ / 2 + 1), 0.f);
        for (auto &v : in_) v.assign(std::size_t(N_), 0.f);
        window_.resize(std::size_t(N_));
        for (int i = 0; i < N_; ++i) window_[std::size_t(i)] = float(0.5 - 0.5 * std::cos(2 * PI * i / N_));
        ear_ = {}; cycle_ = {}; tick_ = std::int64_t(RING) * 64; was_ = {}; started_ = false;
        for (auto &s : shown) s = 0;
    }
    int lag() const { return late_; }                            // in blocks: age of the sound values() talks about

    // Hears one block of Q samples.
    void listen(const float *const *in, const ModSettings &s) {
        for (int c = 0; c < ch_; ++c) std::copy(in[c], in[c] + Q_, in_[std::size_t(c)].begin() + long((tick_ * Q_) % N_));
        for (int f = 0; f < FOLLOWERS; ++f) band(ear_[std::size_t(f)], s.follower[std::size_t(f)], in);
        ++tick_;
        if (tick_ * Q_ % H_ == 0) spectrum(s);
    }

    // The value of each source, lag() blocks ago; `s` and `clock` are those of that moment. LFO and random: -1 to 1, followers: 0 to 1.
    void values(const ModSettings &s, const Clock &clock, std::array<float, SOURCES> &out) {
        const double dt = 1 / perSecond_;
        const bool jumped = clock.playing && (!started_ || !was_.playing || std::fabs(clock.seconds - was_.seconds - dt) > 0.01);
        const double passed = clock.playing && !jumped ? clock.seconds - was_.seconds : dt;
        started_ = true; was_ = clock;
        const float ease = float(1 - std::exp(-dt / 0.0025));    // no hard corner: 2.5 ms
        auto turns = [&](double &t, bool sync, float hz, int division) {
            const double length = DIVISIONS[std::size_t(std::clamp(division, 0, int(DIVISIONS.size()) - 1))], speed = sync ? clock.bpm / 60 / length : double(hz);
            if (clock.playing && sync) t = clock.beats / length;
            else if (jumped) t = clock.seconds * speed;          // the same place in the project gives the same movement
            else t += speed * passed;
            return t + 1e-7;                                     // rounding never decides on which side of a step we are
        };
        std::size_t n = 0;
        for (const auto &l : s.lfo) {
            Cycle &c = cycle_[n];
            const float v = wave(l.shape, turns(c.turns, l.sync, l.hz, l.division) + double(l.phase));
            c.value = jumped ? v : c.value + ease * (v - c.value); out[n++] = c.value;
        }
        for (const auto &r : s.random) {
            Cycle &c = cycle_[n];
            const float v = wander(turns(c.turns, r.sync, r.hz, r.division), r.smooth, int(n));
            c.value = jumped ? v : c.value + ease * (v - c.value); out[n++] = c.value;
        }
        for (int f = 0; f < FOLLOWERS; ++f) out[n++] = follow(ear_[std::size_t(f)], s.follower[std::size_t(f)]);
    }

    static float wave(int shape, double turns) {
        const float u = float(turns - std::floor(turns));
        switch (shape) {
            case 1: return u < 0.25f ? 4 * u : u < 0.75f ? 2 - 4 * u : 4 * u - 4;
            case 2: return 2 * u - 1;
            case 3: return 1 - 2 * u;
            case 4: return u < 0.5f ? 1.f : -1.f;
            default: return float(std::sin(2 * PI * double(u)));
        }
    }
    static float wander(double turns, float smooth, int seed) {  // a new value each turn; smooth = part of the turn spent moving to it
        const double k = std::floor(turns); const float u = float(turns - k), from = 1 - std::clamp(smooth, 0.f, 1.f);
        const float a = dice(std::int64_t(k), seed), b = dice(std::int64_t(k) + 1, seed);
        if (u <= from) return a;
        const float t = (u - from) / (1 - from);
        return a + (b - a) * t * t * (3 - 2 * t);
    }

private:
    static constexpr int RING = 1024;
    static constexpr double PI = 3.14159265358979323846;

    struct Svf { float a = 0, b = 0; };
    struct Ear {
        std::array<std::array<Svf, 4>, 2> filter{};
        float low = 0, high = 0;                                 // edges in use, log2
        std::array<float, RING> power{};                         // of the part listened to, per block
        std::array<std::array<float, 32>, 2> feature{};          // brightness, noise: one value per spectrum
        std::array<float, 2> last{0.5f, 0.f};
        float value = 0, rise = 0, top = 0; bool armed = true, up = false; int rest = 0;
    };
    struct Cycle { double turns = 0; float value = 0; };

    static float dice(std::int64_t k, int seed) {
        std::uint64_t x = std::uint64_t(k) * 0x9E3779B97F4A7C15ull + std::uint64_t(seed + 1) * 0xD1B54A32D192ED03ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull; x = (x ^ (x >> 27)) * 0x94D049BB133111EBull; x ^= x >> 31;
        return float(double(x >> 11) / 4503599627370496.0 - 1.0);
    }

    // Level of one part of the spectrum: 24 dB per octave on each side.
    void band(Ear &e, const FollowerSettings &s, const float *const *in) {
        const float low = std::log2(std::clamp(s.low, 10.f, 20000.f)), high = std::log2(std::clamp(s.high, 20.f, 22000.f));
        if (e.low == 0) { e.low = low; e.high = high; }
        const float ease = float(1 - std::exp(-1 / (0.01 * perSecond_)));
        e.low += ease * (low - e.low); e.high += ease * (high - e.high);
        const bool cutLow = e.low > std::log2(21.f), cutHigh = e.high < std::log2(19500.f);
        const float gl = float(std::tan(PI * std::min(0.45, double(std::exp2(e.low)) / sr_))), gh = float(std::tan(PI * std::min(0.45, double(std::exp2(e.high)) / sr_)));
        static constexpr float K[2] = {1.84775907f, 0.76536686f};
        float sum = 0;
        for (int c = 0; c < ch_; ++c) {
            auto &f = e.filter[std::size_t(c)];
            for (int i = 0; i < Q_; ++i) {
                float x = in[c][i];
                auto pass = [&](Svf &v, float g, float k, bool top) {
                    const float a1 = 1 / (1 + g * (g + k)), a2 = g * a1, d = x - v.b, m = a1 * v.a + a2 * d, l = v.b + a2 * v.a + g * a2 * d;
                    v.a = 2 * m - v.a; v.b = 2 * l - v.b;
                    x = top ? x - k * m - l : l;
                };
                if (cutLow) { pass(f[0], gl, K[0], true); pass(f[1], gl, K[1], true); }
                if (cutHigh) { pass(f[2], gh, K[0], false); pass(f[3], gh, K[1], false); }
                sum += x * x;
            }
            for (auto &v : f) { if (std::fabs(v.a) < 1e-15f) v.a = 0; if (std::fabs(v.b) < 1e-15f) v.b = 0; }
        }
        e.power[std::size_t(tick_ % RING)] = 2 * sum / float(Q_ * ch_);      // a full-scale sine reads 0 dB
    }

    void spectrum(const ModSettings &s) {
        const auto start = std::size_t(tick_ * Q_ % N_);
        for (int i = 0; i < N_; ++i) {
            const auto p = (start + std::size_t(i)) & std::size_t(N_ - 1); const float w = window_[std::size_t(i)];
            z_[std::size_t(i)] = {w * in_[0][p], ch_ > 1 ? w * in_[1][p] : 0.f};
        }
        fft_.forward(z_.data());
        const float scale = 8.f / (float(N_) * float(N_) * float(ch_));
        for (int k = 0; k <= N_ / 2; ++k) power_[std::size_t(k)] = scale * (std::norm(z_[std::size_t(k)]) + std::norm(z_[std::size_t((N_ - k) & (N_ - 1))]));
        const float bin = float(sr_ / N_);
        for (int i = 0; i < SHOWN; ++i) {
            const float a = 20 * std::exp2(9.965784f * float(i) / SHOWN) / bin, b = 20 * std::exp2(9.965784f * float(i + 1) / SHOWN) / bin;
            float v = 0;
            for (int k = int(a + 0.5f); k <= std::max(int(a + 0.5f), int(b - 0.5f)) && k <= N_ / 2; ++k) v = std::max(v, power_[std::size_t(k)]);
            auto &to = shown[std::size_t(i)];
            to.store(std::max(v, to.load(std::memory_order_relaxed) * 0.93f), std::memory_order_relaxed);
        }
        const auto slot = std::size_t(tick_ * Q_ / H_) & 31;
        for (int f = 0; f < FOLLOWERS; ++f) {
            Ear &e = ear_[std::size_t(f)]; const auto &w = s.follower[std::size_t(f)];
            if (w.listen == BRIGHTNESS || w.listen == NOISE) {
                const int k1 = std::clamp(int(w.low / bin + 0.5f), 1, N_ / 2 - 4), k2 = std::clamp(int(w.high / bin + 0.5f), k1 + 3, N_ / 2 - 1);
                float sum = 0;
                for (int k = k1; k <= k2; ++k) sum += power_[std::size_t(k)];
                if (sum > 3e-8f) {                               // in silence, the last value stays
                    if (w.listen == BRIGHTNESS) {
                        float m = 0;
                        for (int k = k1; k <= k2; ++k) m += power_[std::size_t(k)] * std::log2(float(k));
                        const float a = std::log2(float(k1)), b = std::log2(float(k2));
                        e.last[0] = std::clamp((m / sum - a) / (b - a), 0.f, 1.f);
                    } else e.last[1] = noisiness(k1, k2, sum);
                }
            }
            for (std::size_t i = 0; i < 2; ++i) e.feature[i][slot] = e.last[i];
        }
    }

    // 0 = one steady tone, 1 = noise: how even the spectrum is inside pieces a third of an octave wide, louder pieces count more.
    float noisiness(int k1, int k2, float sum) const {
        float total = 0;
        for (int a = k1; a <= k2;) {
            const int b = std::min(k2 + 1, std::max(a + 12, int(float(a) * 1.26f)));
            float mean = 0, logs = 0;
            for (int k = a; k < b; ++k) { const float p = power_[std::size_t(k)] + 1e-20f; mean += p; logs += std::log(p); }
            const float n = float(b - a);
            if (n >= 4) total += mean * std::min(1.f, std::exp(logs / n) / (mean / n) / 0.5f);
            a = b;
        }
        return std::clamp(total / sum, 0.f, 1.f);
    }

    float follow(Ear &e, const FollowerSettings &s) {
        const std::int64_t at = tick_ - 1 - late_;
        auto mean = [&](std::int64_t from, int n) { float v = 1e-12f; for (int i = 0; i < n; ++i) v += e.power[std::size_t((from + i) % RING)]; return v / float(n); };
        const double low = std::exp2(double(e.low));
        auto ticks = [&](double seconds) { return std::max(1, int(seconds * perSecond_ + 0.5)); };
        const float up = float(1 - std::exp(-1 / (std::max(0.0002, 0.0005 * double(s.attackMs)) * perSecond_))), down = float(1 - std::exp(-1 / (std::max(0.0005, 0.00033 * double(s.releaseMs)) * perSecond_)));
        if (s.listen == HITS) {
            const int fast = ticks(std::clamp(0.5 / low, 0.002, 0.012)), before = std::max(ticks(0.012), 3 * fast);
            const float loud = mean(at, fast), rise = loud > 1e-7f ? 10 * std::log10(loud / mean(at - before, before)) : 0.f;
            const float limit = 9 * std::exp2(-s.sensitivityDb / 24);
            if (e.rest > 0) --e.rest;
            if (e.armed && e.rest == 0 && e.rise > limit && rise < e.rise) {       // just past the steepest moment
                e.top = std::clamp(0.5f + (e.rise - limit) / 30, 0.f, 1.f); e.up = true; e.armed = false; e.rest = ticks(0.03);
            }
            if (rise < 0.6f * limit) e.armed = true;
            e.rise = rise;
            if (e.up) { e.value += up * (1.02f * e.top - e.value); if (e.value >= e.top) e.up = false; } else e.value -= down * e.value;
            e.value = std::clamp(e.value, 0.f, 1.f);
            return e.value;
        }
        float v;
        if (s.listen == LEVEL) {
            const int wide = ticks(std::clamp(1 / low, 0.004, 0.02));
            v = std::clamp((10 * std::log10(mean(at - wide + 1 + wide / 8, wide)) + s.sensitivityDb + 54) / 48, 0.f, 1.f);     // -54 to -6 dB
        } else {
            const double p = double(at * Q_ + N_ / 2) / H_; const auto i = std::int64_t(p); const float t = float(p - double(i));
            const auto &f = e.feature[s.listen == NOISE ? 1 : 0];
            v = f[std::size_t(i) & 31] * (1 - t) + f[std::size_t(i + 1) & 31] * t;
            v = std::clamp(0.5f + (v - 0.5f) * std::exp2(s.sensitivityDb / 12), 0.f, 1.f);
        }
        e.value += (v > e.value ? up : down) * (v - e.value);
        return e.value;
    }

    double sr_ = 48000, perSecond_ = 3000;
    int ch_ = 2, Q_ = 16, N_ = 2048, H_ = 256, late_ = 96;
    std::int64_t tick_ = 0;
    Fft fft_;
    std::vector<Complex> z_;
    std::vector<float> power_, window_;
    std::array<std::vector<float>, 2> in_;
    std::array<Ear, FOLLOWERS> ear_{};
    std::array<Cycle, LFOS + RANDOMS> cycle_{};
    Clock was_;
    bool started_ = false;
};

} // namespace undertow
