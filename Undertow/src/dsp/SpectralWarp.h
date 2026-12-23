#pragma once
// Frequency warp: each component of the sound moves from its own frequency to the one the curve gives it.
//
//   - The components are found in the spectrum, their frequency measured much finer than one bin, and each one is
//     moved whole, by exactly the distance the curve asks for: a steady tone stays one steady tone.
//   - Several windows work side by side, long for the lows, short for the highs, so that lows stay precise and
//     highs stay sharp. Where two windows meet, the shorter one follows the longer one's phase.
//   - Follow: each component's own loudness decides how far it goes along. The sound bends itself, frequency by frequency.
//   - On an attack, all the components meet again in phase at that very instant: it stays one attack.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include "dsp/AttackDetector.h"
#include "dsp/Fft.h"
#include "dsp/WarpCurve.h"

namespace undertow {

struct WarpSettings {
    bool on = true;
    float amount = 1, morph = 0, blur = 0;       // 0 to 1; morph: from curve A to curve B
    float follow = 0;                            // 1: only loud components reach the curve, they come home as they fade; -1: the reverse
    bool tone = false;                           // long windows everywhere, for sounds made of steady tones
};

class SpectralWarp {
public:
    static constexpr int SHOWN = 160;            // spectrum for the display, 20 Hz to 20 kHz
    std::array<std::atomic<float>, SHOWN> shownIn{}, shownOut{};

    // `quick`: windows half as long, half the latency; the lows are less precise.
    void prepare(double sampleRate, int channels, bool quick) {
        sr_ = sampleRate; ch_ = std::clamp(channels, 1, MAXCH);
        base_ = sr_ < 60000 ? 1 : sr_ < 120000 ? 2 : 4;
        Q_ = 16 * base_; N0_ = (quick ? 2048 : 4096) * base_; ring_ = 2 * N0_;
        for (auto &v : in_) v.assign(std::size_t(ring_), 0.f);
        for (auto &v : sum_) v.assign(std::size_t(ring_), 0.f);
        count_ = std::int64_t(8) * ring_;
        for (int l = 0; l < LAYERS; ++l) layer_[std::size_t(l)].prepare(N0_ >> l, sr_, l, quick);
        for (int i = 0; i <= 64; ++i) {          // level lost by a component that lands between two bins
            const double d = i / 128.0;
            auto sinc = [](double x) { return std::fabs(x) < 1e-9 ? 1.0 : std::sin(PI * x) / (PI * x); };
            lost_[std::size_t(i)] = float(0.375 / (0.375 * sinc(d) + 0.25 * (sinc(d - 1) + sinc(d + 1)) + 0.0625 * (sinc(d - 2) + sinc(d + 2))));
        }
        detector_.prepare(sr_, Q_);
        events_.fill({}); eventCount_ = 0;
        running_ = false; warm_ = 0; gate_ = 0; tone_ = -1;
    }
    void rest() { for (int i = 0; i < SHOWN; ++i) { shownIn[std::size_t(i)] = 0; shownOut[std::size_t(i)] = 0; } }      // left out of the path
    static float blurSeconds(float amount) { return 10 * amount * amount; }   // time to fall by 60 dB
    int latency() const { return N0_ + Q_; }                     // samples, on top of the block being processed
    int frameLag() const { return N0_ / 2 / Q_ + 1; }            // in blocks: age of the sound whose settings process() wants
    void setCurves(const WarpTable &a, const WarpTable &b) { a_ = a; b_ = b; }
    bool idle(const WarpSettings &s) const {                     // nothing to do: the sound goes through untouched
        const bool straight = (a_.flat && b_.flat) || (a_.flat && s.morph <= 0) || (b_.flat && s.morph >= 1) || s.amount <= 0;
        return !s.on || (straight && s.blur <= 0);
    }

    // One block of Q samples. `frame`: settings of the sound frameLag() blocks ago; `heard`: of the sound leaving now.
    void process(const float *const *in, float *const *out, const WarpSettings &frame, const WarpSettings &heard, bool run) {
        for (int c = 0; c < ch_; ++c) for (int i = 0; i < Q_; ++i) in_[std::size_t(c)][std::size_t((count_ + i) & (ring_ - 1))] = in[c][i];
        if (const auto e = detector_.push(in, ch_, count_); e.position >= 0) events_[std::size_t(eventCount_++) % events_.size()] = e;
        count_ += Q_;
        if (run && !running_) {
            for (auto &v : sum_) std::fill(v.begin(), v.end(), 0.f);
            for (auto &l : layer_) l.clear();
            warm_ = 0; tone_ = frame.tone ? 1.f : 0.f; pending_ = false;
        }
        if (!run && running_) for (int i = 0; i < SHOWN; ++i) { shownIn[std::size_t(i)] = 0; shownOut[std::size_t(i)] = 0; }
        running_ = run;
        if (run) {
            tone_ += std::clamp((frame.tone ? 1.f : 0.f) - tone_, -float(Q_ / (0.06 * sr_)), float(Q_ / (0.06 * sr_)));
            Layer &big = layer_[0];                              // spread over three blocks, away from the big moments of the pitch
            if (count_ % big.H == big.H / 2) { spectrum(big, count_ - N0_ / 2); pending_ = true; }
            if (pending_ && count_ % big.H == big.H / 2 + Q_) move(0, frame);
            if (pending_ && count_ % big.H == big.H / 2 + 2 * Q_) back(big);
            const std::int64_t at = count_ - 2 * Q_ - N0_ / 2;
            for (int l = 1; l < LAYERS; ++l) if (Layer &d = layer_[std::size_t(l)]; at % d.H == 0) {
                if (!d.wanted(tone_)) { d.clear(); continue; }
                spectrum(d, at); move(l, frame); back(d);
            }
            ++warm_;
        }
        const std::int64_t first = count_ - N0_ - 2 * Q_;
        const bool ready = run && warm_ > (N0_ + N0_ / 8) / Q_ + 3, want = ready && !idle(heard);
        const float g0 = gate_, step = float(Q_ / (0.03 * sr_));
        gate_ = !run ? 0.f : std::clamp(gate_ + (want ? step : -step), 0.f, 1.f);
        for (int c = 0; c < ch_; ++c) for (int i = 0; i < Q_; ++i) {
            const auto p = std::size_t((first + i) & (ring_ - 1));
            const float dry = in_[std::size_t(c)][p], g = g0 + (gate_ - g0) * float(i) / float(Q_);
            out[c][i] = dry + g * (sum_[std::size_t(c)][p] - dry);
            sum_[std::size_t(c)][p] = 0;
        }
    }

private:
    static constexpr int MAXCH = 2, LAYERS = 4, OVER = 8;
    static constexpr double PI = 3.14159265358979323846;

    static float step(double f, double edge) {                   // soft crossover, 0.6 octave wide
        const double u = std::clamp(std::log2(std::max(f, 1e-3) / edge) / 0.6 + 0.5, 0.0, 1.0), s = std::sin(0.5 * PI * u);
        return float(s * s);
    }
    // Share of each window: 85, 43, 21 and 11 ms, or 43, 21, 11 and 5 ms.
    static float share(int layer, bool tone, double f, bool quick) {
        const float low = step(f, 400), mid = step(f, 2500), high = step(f, 4000);
        if (tone) return layer == 0 ? 1 - high : layer == 1 ? high : 0.f;
        if (quick) return layer == 0 ? 1 - low : layer == 1 ? low - low * mid : layer == 2 ? low * mid : 0.f;
        return layer == 0 ? 1 - low : layer == 2 ? low - low * mid : layer == 3 ? low * mid : 0.f;
    }

    struct Layer {
        int N = 0, H = 0;
        Fft fft;
        std::vector<float> window, power, theta, delta, newTheta, newDelta, part, newPart, top, level;
        std::array<std::vector<float>, 2> share;                 // texture, tone
        std::array<std::array<int, 2>, 2> range{};               // bins in use
        std::vector<Complex> z;
        std::array<std::vector<Complex>, MAXCH> x, before, y, turn;
        std::array<std::vector<float>, MAXCH> held;
        std::vector<int> peak, place;                            // place: position on the display
        std::int64_t at = 0, lastEvent = -1;
        int frames = 0;

        void prepare(int size, double sr, int index, bool quick) {
            N = size; H = N / OVER; fft = Fft(std::size_t(N));
            const auto half = std::size_t(N / 2 + 1);
            window.resize(std::size_t(N)); z.resize(std::size_t(N));
            for (int i = 0; i < N; ++i) window[std::size_t(i)] = float(0.5 - 0.5 * std::cos(2 * PI * i / N));
            for (auto *v : {&power, &theta, &delta, &newTheta, &newDelta, &part, &newPart}) v->assign(half, 0.f);
            top.assign(std::size_t(SHOWN), -200.f);
            for (int c = 0; c < MAXCH; ++c) {
                for (auto *v : {&x[std::size_t(c)], &before[std::size_t(c)], &y[std::size_t(c)], &turn[std::size_t(c)]}) v->assign(half, {});
                held[std::size_t(c)].assign(half, 0.f);
            }
            place.assign(half, -1);
            for (int t = 0; t < 2; ++t) {
                share[std::size_t(t)].assign(half, 0.f); range[std::size_t(t)] = {N, 0};
                for (int k = 0; k <= N / 2; ++k) {
                    const float s = SpectralWarp::share(index, t == 1, k * sr / N, quick);
                    share[std::size_t(t)][std::size_t(k)] = s;
                    if (s > 0) { auto &r = range[std::size_t(t)]; r[0] = std::min(r[0], k); r[1] = k; }
                }
            }
            for (int k = 1; k <= N / 2; ++k) { const double p = std::log2(k * sr / N / WARP_LOW) / WARP_OCTAVES * SHOWN; if (p >= 0 && p < SHOWN) place[std::size_t(k)] = int(p); }
            peak.reserve(half); level.reserve(half); frames = 1;     // so that clear() does its work
            clear();
        }
        void clear() {
            if (frames == 0 && lastEvent == -1) return;
            frames = 0; lastEvent = -1;
            for (auto *v : {&theta, &delta, &part}) std::fill(v->begin(), v->end(), 0.f);
            std::fill(top.begin(), top.end(), -200.f);
            for (auto &v : held) std::fill(v.begin(), v.end(), 0.f);
        }
        bool wanted(float tone) const { return (tone < 1 && range[0][1] > 0) || (tone > 0 && range[1][1] > 0); }
        float shareAt(int k, float tone) const { return share[0][std::size_t(k)] * (1 - tone) + share[1][std::size_t(k)] * tone; }
    };

    // Spectrum of the sound around instant `at`, phases relative to that instant.
    void spectrum(Layer &d, std::int64_t at) {
        d.at = at;
        const int N = d.N, half = N / 2;
        const float *l = in_[0].data(), *r = in_[std::size_t(ch_ - 1)].data();
        for (int i = 0; i < N; ++i) {
            const auto p = std::size_t((at - half + i) & (ring_ - 1));
            const float w = d.window[std::size_t(i)];
            d.z[std::size_t((i + half) & (N - 1))] = {w * l[p], ch_ > 1 ? w * r[p] : 0.f};
        }
        d.fft.forward(d.z.data());
        for (int c = 0; c < ch_; ++c) std::swap(d.x[std::size_t(c)], d.before[std::size_t(c)]);
        for (int k = 0; k <= half; ++k) {                        // two real signals in one transform
            const Complex a = d.z[std::size_t(k)], b = d.z[std::size_t((N - k) & (N - 1))];
            const Complex left{0.5f * (a.real() + b.real()), 0.5f * (a.imag() - b.imag())};
            d.x[0][std::size_t(k)] = left; float p = std::norm(left);
            if (ch_ > 1) { const Complex right{0.5f * (a.imag() + b.imag()), 0.5f * (b.real() - a.real())}; d.x[1][std::size_t(k)] = right; p += std::norm(right); }
            d.power[std::size_t(k)] = p;
        }
    }

    static int region(float hz) { return std::clamp(int(std::log2(std::max(hz, 1.f) / WARP_LOW) / WARP_OCTAVES * SHOWN), 0, SHOWN - 1); }

    // Frequency of the component at a peak, in bins.
    float measure(const Layer &d, int k) const {
        if (d.frames > 0) {                                      // from the phase it gained since the last look
            float re = 0, im = 0;
            for (int c = 0; c < ch_; ++c) {
                const Complex a = d.x[std::size_t(c)][std::size_t(k)], b = d.before[std::size_t(c)][std::size_t(k)];
                re += a.real() * b.real() + a.imag() * b.imag(); im += a.imag() * b.real() - a.real() * b.imag();
            }
            if (re != 0 || im != 0) {
                float turns = std::atan2(im, re) / float(2 * PI) - float(k % OVER) / OVER;
                turns -= std::round(turns);
                if (std::fabs(turns * OVER) <= 1) return float(k) + turns * OVER;
            }
        }
        const float m = std::sqrt(d.power[std::size_t(k)]), a = std::sqrt(d.power[std::size_t(k - 1)]), b = std::sqrt(d.power[std::size_t(k + 1)]);
        const float q = std::max(a, b) / std::max(m, 1e-20f), off = std::clamp((2 * q - 1) / (q + 1), 0.f, 0.5f);
        return float(k) + (b > a ? off : -off);
    }

    // The attack this window has to keep together, if any.
    const Attack *attack(Layer &d) const {
        const Attack *best = nullptr;
        for (int i = std::max(0, eventCount_ - int(events_.size())); i < eventCount_; ++i) {
            const Attack &e = events_[std::size_t(i) % events_.size()];
            const auto far = std::llabs(e.position - d.at);
            if (far * 20 > std::int64_t(d.N) * 7) continue;      // 35 % of the window on each side
            if (e.position == d.lastEvent) return &e;
            if (d.lastEvent >= 0 && std::llabs(e.position - d.lastEvent) * 10 < std::int64_t(d.N) * 7) continue;
            if (!best || e.strength > best->strength) best = &e;
        }
        if (best) d.lastEvent = best->position;
        return best;
    }

    void move(int index, const WarpSettings &s) {
        Layer &d = layer_[std::size_t(index)];
        const int half = d.N / 2;
        for (int c = 0; c < ch_; ++c) std::fill(d.y[std::size_t(c)].begin(), d.y[std::size_t(c)].end(), Complex{});
        int lo = half, hi = 0;
        for (int t = 0; t < 2; ++t) if (t ? tone_ > 0 : tone_ < 1) { lo = std::min(lo, d.range[std::size_t(t)][0]); hi = std::max(hi, d.range[std::size_t(t)][1]); }
        lo = std::max(lo, 1); hi = std::min(hi, half - 1);
        std::array<float, SHOWN> seenIn{}, seenOut{};
        const auto &p = d.power;
        d.peak.clear();
        for (int k = std::max(2, lo - 2); k <= std::min(half - 2, hi + 2); ++k) {
            const auto K = std::size_t(k);
            if (p[K] > p[K - 1] && p[K] >= p[K + 1] && p[K] > p[K - 2] && p[K] >= p[K + 2] && p[K] > 1e-18f) d.peak.push_back(k);
        }
        const Attack *hit = attack(d);
        const float toHz = float(sr_ / d.N), amount = std::clamp(s.amount, 0.f, 1.f), morph = std::clamp(s.morph, 0.f, 1.f);
        const float follow = std::clamp(s.follow, -1.f, 1.f), settle = d.frames > 0 ? float(1 - std::exp(-d.H / (0.015 * sr_))) : 1.f;
        for (auto &t : d.top) t -= float(6 * d.H / sr_);         // the loudest each region has been lately
        d.level.clear();
        for (const int k : d.peak) {
            const float level = 10 * std::log10(p[std::size_t(k)] + 1e-20f); const int q = region(k * toHz);
            for (int j = std::max(0, q - 6); j <= std::min(SHOWN - 1, q + 6); ++j) d.top[std::size_t(j)] = std::max(d.top[std::size_t(j)], level - float(std::abs(j - q)));
            d.level.push_back(level);
        }
        int from = lo;
        for (std::size_t i = 0; i < d.peak.size(); ++i) {
            const int k = d.peak[i];
            int end = hi;                                        // the component owns the bins up to the dip before the next one
            if (i + 1 < d.peak.size()) { end = k; for (int j = k + 1; j < d.peak[i + 1]; ++j) if (p[std::size_t(j)] < p[std::size_t(end)]) end = j; end = std::min(end, hi); }
            const float f = std::max(measure(d, k), 0.2f), hz = f * toHz, x = std::log2(hz / WARP_LOW) / WARP_OCTAVES;
            float by = amount * (a_.at(x) * (1 - morph) + b_.at(x) * morph);
            const float loud = std::clamp(1 + (d.level[i] - d.top[std::size_t(region(hz))]) / 36, 0.f, 1.f);
            const float part = hit ? loud : d.part[std::size_t(k)] + settle * (loud - d.part[std::size_t(k)]);
            by *= 1 - std::fabs(follow) * (follow > 0 ? 1 - part : part);
            by = f * (std::exp2(by) - 1);                        // bins to move
            float theta;
            const Layer *lead = nullptr; int there = 0;
            for (int l = index - 1; l >= 0 && !lead; --l) {
                const Layer &o = layer_[std::size_t(l)];
                there = std::clamp(int(f * float(o.N / d.N) + 0.5f), 0, o.N / 2);
                if (o.frames > 0 && o.shareAt(there, tone_) > 0.02f) lead = &o;
            }
            if (lead) {
                const float bins = lead->delta[std::size_t(there)];
                by = bins * float(d.N) / float(lead->N);
                theta = lead->theta[std::size_t(there)] + float(2 * PI) * bins * float(d.at - lead->at) / float(lead->N);
            } else
                theta = d.theta[std::size_t(k)] + float(PI / OVER) * (by + d.delta[std::size_t(k)]);
            const int whole = int(std::lround(by));
            if (hit) theta = float(2 * PI) * float(whole) * float(d.at - hit->position) / float(d.N);
            theta -= float(2 * PI) * std::round(theta / float(2 * PI));
            const float g = lost_[std::size_t(std::min(64.f, std::fabs(by - float(whole)) * 128 + 0.5f))];
            const Complex turn = turned(theta / float(2 * PI)); const float cr = g * turn.real(), ci = g * turn.imag();
            for (int j = from; j <= end; ++j) {
                const auto J = std::size_t(j);
                d.newTheta[J] = theta; d.newDelta[J] = by; d.newPart[J] = part;
                const float w = d.shareAt(j, tone_);
                if (w <= 0) continue;
                if (const int q = d.place[J]; q >= 0) seenIn[std::size_t(q)] += w * p[J];
                const int to = j + whole;
                if (to < 1 || to >= half) continue;
                if (const int q = d.place[std::size_t(to)]; q >= 0) seenOut[std::size_t(q)] += w * p[J];
                for (int c = 0; c < ch_; ++c) {
                    const Complex v = d.x[std::size_t(c)][J];
                    Complex &y = d.y[std::size_t(c)][std::size_t(to)];
                    y = {y.real() + w * (v.real() * cr - v.imag() * ci), y.imag() + w * (v.real() * ci + v.imag() * cr)};
                }
            }
            from = std::max(from, end + 1);
        }
        std::swap(d.theta, d.newTheta); std::swap(d.delta, d.newDelta); std::swap(d.part, d.newPart);
        ++d.frames; if (d.frames > 1000000) d.frames = 1000;
        blur(d, s.blur);
        show(d, seenIn, seenOut);
    }

    // Holds each frequency: levels rise and fall slowly, the sound dissolves into a cloud.
    void blur(Layer &d, float amount) {
        const float seconds = blurSeconds(amount) / 13.8f, keep = amount > 0 ? std::exp(-float(d.H / sr_) / std::max(seconds, 1e-4f)) : 0.f;
        static constexpr float R = 0.70710678f;
        static constexpr Complex eighth[8] = {{1, 0}, {R, R}, {0, 1}, {-R, R}, {-1, 0}, {-R, -R}, {0, -1}, {R, -R}};
        for (int c = 0; c < ch_; ++c) for (int k = 1; k < d.N / 2; ++k) {
            const auto K = std::size_t(k);
            Complex &y = d.y[std::size_t(c)][K], &t = d.turn[std::size_t(c)][K];
            float &h = d.held[std::size_t(c)][K];
            const float p = std::norm(y);
            h = p + keep * (h - p);
            if (amount <= 0) continue;
            if (h < 1e-20f) { h = 0; y = {}; continue; }
            if (p > 1e-6f * h) { const float g = 1 / std::sqrt(p); t = {y.real() * g, y.imag() * g}; }
            else { const Complex e = eighth[k & 7]; t = {t.real() * e.real() - t.imag() * e.imag(), t.real() * e.imag() + t.imag() * e.real()}; }
            const float m = std::sqrt(h);
            y = {t.real() * m, t.imag() * m};
        }
    }

    void show(const Layer &d, const std::array<float, SHOWN> &in, const std::array<float, SHOWN> &out) {
        const float fall = std::exp(-float(d.H / sr_) / 0.12f), scale = 16.f / (float(d.N) * float(d.N));
        for (int i = 0; i < SHOWN; ++i) {
            const auto I = std::size_t(i);
            for (auto [to, v] : {std::pair{&shownIn[I], in[I]}, {&shownOut[I], out[I]}})
                to->store(std::max(v * scale, to->load(std::memory_order_relaxed) * (d.range[tone_ > 0.5f][0] < d.N ? fall : 1.f)), std::memory_order_relaxed);
        }
    }

    void back(Layer &d) {
        const int N = d.N, half = N / 2;
        d.z[0] = d.z[std::size_t(half)] = {};
        for (int k = 1; k < half; ++k) {
            const Complex l = d.y[0][std::size_t(k)], r = ch_ > 1 ? d.y[1][std::size_t(k)] : Complex{};
            d.z[std::size_t(k)] = {l.real() - r.imag(), l.imag() + r.real()};
            d.z[std::size_t(N - k)] = {l.real() + r.imag(), r.real() - l.imag()};
        }
        d.fft.inverse(d.z.data());
        const float g = float(1.0 / (N * 0.375 * OVER));
        for (int i = 0; i < N; ++i) {
            const auto p = std::size_t((d.at - half + i) & (ring_ - 1));
            const Complex v = d.z[std::size_t((i + half) & (N - 1))];
            const float w = g * d.window[std::size_t(i)];
            sum_[0][p] += w * v.real();
            if (ch_ > 1) sum_[1][p] += w * v.imag();
        }
    }

    double sr_ = 48000;
    int ch_ = 2, base_ = 1, Q_ = 16, N0_ = 4096, ring_ = 8192, warm_ = 0, eventCount_ = 0;
    std::int64_t count_ = 0;
    bool running_ = false, pending_ = false;
    float gate_ = 0, tone_ = 0;
    WarpTable a_, b_;
    std::array<std::vector<float>, MAXCH> in_, sum_;
    std::array<Layer, LAYERS> layer_;
    std::array<float, 65> lost_{};
    AttackDetector detector_;
    std::array<Attack, 64> events_{};
};

} // namespace undertow
