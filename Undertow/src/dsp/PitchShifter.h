#pragma once
// Real-time pitch shifter made for very large drops (down to -48 semitones), at the original duration.
//
// The sound is split into third-octave bands. Each band plays true tape-speed pieces of the recording,
// taken where they happen in the original, so grain and texture stay real. What makes it hold together:
//   - every band gets pieces as long as its own output needs (a fixed number of cycles), so the lows
//     are not chopped and the highs are not smeared;
//   - at a join, the best matching moment is searched and its phase is turned to continue the previous
//     piece: a steady tone stays a steady tone;
//   - attacks are detected; all the bands restart together on them, unrotated: they stay sharp;
//   - each band then follows the loudness contour the original has at its original speed. At -48 a piece
//     evolves 16 times too slowly; this gives the sound its own rhythm back.
// At 0 semitones the bands add up to the input again.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include <emmintrin.h>
#include "dsp/AttackDetector.h"
#include "dsp/Fft.h"

namespace undertow {

class PitchShifter {
public:
    static constexpr float LOWEST = -48.f, HIGHEST = 12.f;

    // How far the pitch looks around the instant it plays: longer is finer in the lows, shorter answers faster.
    struct Reach {
        int window = 4096;                   // of the filters, samples at 48 kHz
        double ahead = 0.040;                // sound known in advance when a piece is chosen, seconds
        double loudness = 0.042;             // half width of the longest loudness contour, seconds
        double lowest = 110;                 // top of the first band, Hz
        bool tight = false;                  // take pieces up to the newest sound that can be played
    };

    static Reach quick() { return {2048, 0.018, 0.020, 160, true}; }    // 62 ms instead of 131

    void prepare(double sampleRate, int channels, Reach reach) {
        sr_ = sampleRate;
        ch_ = std::clamp(channels, 1, MAXCH);
        base_ = sr_ < 60000 ? 1 : sr_ < 120000 ? 2 : 4;
        M_ = reach.window * base_; tight_ = reach.tight; lowest_ = reach.lowest; B_ = M_ / 8; Q_ = 16 * base_;
        gd_ = (M_ - B_) / 2;
        ahead_ = roundQ(reach.ahead); room_ = ahead_ - B_; gainAhead_ = roundQ(reach.loudness);
        gainTicks_ = gainAhead_ / Q_;
        fft_ = Fft(std::size_t(M_));
        spec_.assign(std::size_t(M_), {});
        for (auto &x : in_) x.assign(std::size_t(M_), 0.f);
        inPos_ = 0;
        count_ = start_ = std::int64_t(64) * M_; start_ -= M_;
        tick_ = 0;
        makeSinc(); makePowers(3, cubic_); makePowers(5, quintic_);
        makeBands();
        semis_.assign(1024, 0.f);
        for (auto &v : near_) v.assign(std::size_t(SEARCH + 0.5 * sr_), 0.f);
        detector_.prepare(sr_, Q_);
        events_.fill({});
        eventCount_ = nextEvent_ = 0;
        ratio_ = -1;
    }
    int quantum() const { return Q_; }
    int latency() const { return gd_ + B_ + ahead_ + gainAhead_; }

    // Exactly quantum() frames. `semitones` belongs to the input given `age` calls ago (40 ms at most); it is applied when that input is heard.
    void process(const float *const *in, float *const *out, float semitones, int age = 0) {
        for (int i = 0; i < Q_; ++i) {
            for (int c = 0; c < ch_; ++c) in_[c][std::size_t(inPos_ + i)] = in[c][i];
        }
        inPos_ = (inPos_ + Q_) % M_;
        const std::int64_t n = count_;
        if (tick_ >= age) semis_[std::size_t(n / Q_ - age) & 1023] = std::clamp(semitones, LOWEST, HIGHEST);
        count_ += Q_;
        if (const auto e = detector_.push(in, ch_, n); e.position >= 0) events_[std::size_t(eventCount_++) % events_.size()] = e;
        if (count_ % B_ == 0) transform();
        // One hop is split over its 32 quanta, lowest bands first, so that no single call is heavy.
        const int slots = B_ / Q_, slot = int((count_ % B_) / Q_), total = int(bands_.size());
        for (int i = slot * total / slots; i < (slot + 1) * total / slots; ++i) split(bands_[std::size_t(i)]);

        const std::int64_t s = n - (gd_ + B_ + ahead_);      // instant of the original rendered now
        auto ratioAt = [&](std::int64_t p) { return std::exp2(double(semis_[std::size_t(p / Q_) & 1023]) / 12.0); };
        const double next = ratioAt(s + Q_), now = ratio_ < 0 ? next : ratio_;
        ratio_ = next;
        for (int c = 0; c < ch_; ++c) std::fill(out[c], out[c] + Q_, 0.f);
        nextEvent_ = std::max(nextEvent_, eventCount_ - int(events_.size()));
        while (nextEvent_ < eventCount_ && events_[std::size_t(nextEvent_) % events_.size()].position < s) ++nextEvent_;
        for (auto &b : bands_) render(b, s, now, next, out);
        ++tick_;
    }

private:
    static constexpr int MAXCH = 2, TAPS = 12, PHASES = 512, GRAINS = 4, SEARCH = 2048;
    static constexpr double PI = 3.14159265358979323846;
    static constexpr double CYCLES = 8, SHORTEST = 0.008, LONGEST = 0.2;    // length of a piece

    using Event = Attack;
    using Detector = AttackDetector;

    struct Grain {
        bool on = false;
        double pos = 0;                  // read position, input samples
        double phase = 0;                // turns added to the carrier
        float from = 0, to = 0, now = 0; // fade
        int t = 0, len = 1;              // in ticks
        float weight() const { return now; }
        float next() {                   // one tick later
            if (++t >= len) return now = to;
            return now = from + (to - from) * (0.5f - 0.5f * turned(0.5f * float(t) / float(len)).real());
        }
        void fade(float target, int ticks) { from = now; to = target; t = 0; len = std::max(1, ticks); }
    };

    struct Band {
        double f0 = 0, low = 0, high = 0;            // Hz
        int kc = 0, k1 = 0, k2 = 0;                  // bins: carrier, range
        std::vector<float> h;                        // response over k1..k2
        int md = 0, dec = 1;
        Fft fft;
        std::array<std::vector<float>, MAXCH> re, im, pw;    // the band around 0 Hz, ring + TAPS mirrored
        std::int64_t mask = 0, written = 0;
        std::array<Grain, GRAINS> grain;
        int cur = -1, hopLeft = 0;
        std::int64_t lastEvent = -1;                 // position of the last attack taken
        std::array<std::int64_t, 16> cut{};          // ticks where attacks start: loudness is not averaged across them
        int cuts = 0;
        std::array<std::vector<float>, MAXCH> delay, es, ey;
        std::array<float, MAXCH> gain{}, peak{};
        std::vector<float> window; int half = -1;
        float gate = 0;
        alignas(16) std::array<float, 64> carrierRe{}, carrierIm{};   // one block of the carrier, from phase 0
        double carrier0 = -1, carrier1 = -1;         // the ratios it was made for
        std::vector<int> halfAt;                     // half width of the loudness window, per tick; 0 = leave as is
    };

    int roundQ(double seconds) const { return int(std::ceil(seconds * sr_ / Q_)) * Q_; }

    void makeSinc() {
        sinc_.assign(std::size_t((PHASES + 1) * TAPS), 0.f);
        auto i0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 40; ++k) { t *= x / (2 * k) * (x / (2 * k)); s += t; } return s; };
        const double beta = 8.0;
        for (int p = 0; p <= PHASES; ++p) {
            double sum = 0;
            std::array<double, TAPS> w{};
            for (int t = 0; t < TAPS; ++t) {
                const double d = t - (TAPS / 2 - 1) - double(p) / PHASES, u = d / (TAPS / 2);
                w[std::size_t(t)] = (std::fabs(d) < 1e-12 ? 1.0 : std::sin(PI * d) / (PI * d)) * (std::fabs(u) >= 1 ? 0.0 : i0(beta * std::sqrt(1 - u * u)) / i0(beta));
                sum += w[std::size_t(t)];
            }
            for (int t = 0; t < TAPS; ++t) sinc_[std::size_t(p * TAPS + t)] = float(w[std::size_t(t)] / sum);
        }
    }

    void makeBands() {
        std::vector<double> edge;
        for (double e = lowest_; e < 0.42 * sr_; e *= std::exp2(1.0 / 3)) edge.push_back(e);
        const int count = int(edge.size()) + 1;
        bands_ = std::vector<Band>(std::size_t(count));
        const double width = 0.27;                               // octaves
        auto step = [&](double f, double e) {
            const double u = std::clamp(std::log2(std::max(f, 1e-6) / e) / width + 0.5, 0.0, 1.0), s = std::sin(0.5 * PI * u);
            return s * s;
        };
        auto i0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 40; ++k) { t *= x / (2 * k) * (x / (2 * k)); s += t; } return s; };
        std::vector<Complex> z(static_cast<std::size_t>(M_));
        for (int b = 0; b < count; ++b) {
            Band &d = bands_[std::size_t(b)];
            d.low = b ? edge[std::size_t(b - 1)] : 20.0;
            d.high = b < count - 1 ? edge[std::size_t(b)] : 0.5 * sr_;
            d.f0 = b ? std::sqrt(d.low * std::min(d.high, d.low * 1.26)) : 70.0 * lowest_ / 110;
            for (int k = 0; k < M_; ++k) {
                const double f = std::min(k, M_ - k) * sr_ / M_;
                z[std::size_t(k)] = float((b ? step(f, d.low) : 1.0) - (b < count - 1 ? step(f, d.high) : 0.0));
            }
            fft_.inverse(z.data());                              // impulse response, shortened so that blocks join exactly
            for (int i = 0; i < M_; ++i) {
                const double u = double(std::min(i, M_ - i)) / (gd_ + 1);
                z[std::size_t(i)] *= u >= 1 ? 0.f : float(i0(8.0 * std::sqrt(1 - u * u)) / i0(8.0) / M_);
            }
            fft_.forward(z.data());
            int k1 = M_ / 2, k2 = 0;
            for (int k = 0; k <= M_ / 2; ++k) if (std::fabs(z[std::size_t(k)].real()) > 1e-4f) { k1 = std::min(k1, k); k2 = std::max(k2, k); }
            d.k1 = k1; d.k2 = k2; d.kc = (k1 + k2) / 2;
            for (int k = k1; k <= k2; ++k) d.h.push_back(z[std::size_t(k)].real() * (k == 0 || k == M_ / 2 ? 1.f : 2.f) / float(M_));
            d.md = 16;
            while (d.md < 1.8 * (k2 - k1 + 1) && d.md < M_) d.md *= 2;
            d.dec = M_ / d.md;
            d.fft = Fft(std::size_t(d.md));
            std::int64_t size = 64;
            while (size < std::int64_t(0.6 * sr_ / d.dec) + 64) size *= 2;
            d.mask = size - 1;
            for (int c = 0; c < ch_; ++c) {
                for (auto *v : {&d.re[std::size_t(c)], &d.im[std::size_t(c)], &d.pw[std::size_t(c)]}) v->assign(std::size_t(size + TAPS), 0.f);
                d.delay[std::size_t(c)].assign(std::size_t(gainAhead_ + Q_), 0.f);
                d.es[std::size_t(c)].assign(1024, 0.f); d.ey[std::size_t(c)].assign(1024, 0.f);
                d.gain[std::size_t(c)] = 1; d.peak[std::size_t(c)] = 0;
            }
            d.carrierRe.fill(0); d.carrierIm.fill(0); d.carrier0 = d.carrier1 = -1;
            d.halfAt.assign(512, 1); d.written = start_ + gd_ + B_;
            d.cut.fill(-1);
        }
        bandSpec_.assign(std::size_t(M_), {});
    }

    void transform() {
        for (int i = 0; i < M_; ++i) {
            const auto j = std::size_t((inPos_ + i) & (M_ - 1));
            spec_[std::size_t(i)] = {in_[0][j], ch_ > 1 ? in_[1][j] : 0.f};
        }
        fft_.forward(spec_.data());
        start_ = count_ - M_;
    }

    // Takes one band out of the newest block.
    void split(Band &d) {
        const double turns = -double((d.kc * (start_ / B_ % 8)) % 8) / 8.0;
        const Complex turn{float(std::cos(2 * PI * turns)), float(std::sin(2 * PI * turns))};
        for (int c = 0; c < ch_; ++c) {
            std::fill(bandSpec_.begin(), bandSpec_.begin() + d.md, Complex{});
            for (int k = d.k1; k <= d.k2; ++k) {
                const Complex a = spec_[std::size_t(k)], b = spec_[std::size_t((M_ - k) & (M_ - 1))];
                const float h = 0.5f * d.h[std::size_t(k - d.k1)];           // two real signals in one transform
                bandSpec_[std::size_t((k - d.kc) & (d.md - 1))] = c == 0
                    ? Complex{h * (a.real() + b.real()), h * (a.imag() - b.imag())}
                    : Complex{h * (a.imag() + b.imag()), h * (b.real() - a.real())};
            }
            d.fft.inverse(bandSpec_.data());
            auto &re = d.re[std::size_t(c)], &im = d.im[std::size_t(c)], &pw = d.pw[std::size_t(c)];
            for (int i = gd_ / d.dec; i < (gd_ + B_) / d.dec; ++i) {
                const Complex z = bandSpec_[std::size_t(i)];
                const float x = z.real() * turn.real() - z.imag() * turn.imag(), y = z.real() * turn.imag() + z.imag() * turn.real();
                const auto p = std::size_t((start_ / d.dec + i) & d.mask);
                re[p] = x; im[p] = y; pw[p] = x * x + y * y;
                if (p < std::size_t(TAPS)) { const auto q = p + std::size_t(d.mask) + 1; re[q] = re[p]; im[q] = im[p]; pw[q] = pw[p]; }
            }
        }
        d.written = start_ + gd_ + B_;
    }

    // Value of a band between its samples; u in band samples.
    void weights(double u, std::int64_t &first, __m128 (&w)[3]) const {
        const auto i = std::int64_t(u);
        const float f = float(u - double(i)) * PHASES;
        const int row = std::min(int(f), PHASES - 1);
        const __m128 a = _mm_set1_ps(f - float(row));
        const float *p = &sinc_[std::size_t(row * TAPS)], *q = p + TAPS;
        for (int k = 0; k < 3; ++k) {
            const __m128 x = _mm_loadu_ps(p + 4 * k);
            w[k] = _mm_add_ps(x, _mm_mul_ps(a, _mm_sub_ps(_mm_loadu_ps(q + 4 * k), x)));
        }
        first = i - (TAPS / 2 - 1);
    }
    static float dot(const float *x, const __m128 (&w)[3]) {
        __m128 s = _mm_mul_ps(_mm_loadu_ps(x), w[0]);
        s = _mm_add_ps(s, _mm_mul_ps(_mm_loadu_ps(x + 4), w[1]));
        s = _mm_add_ps(s, _mm_mul_ps(_mm_loadu_ps(x + 8), w[2]));
        s = _mm_add_ps(s, _mm_movehl_ps(s, s));
        return _mm_cvtss_f32(_mm_add_ss(s, _mm_shuffle_ps(s, s, 1)));
    }

    float power(const Band &b, int c, double from, double to) const {     // mean power between two input positions
        const auto &pw = b.pw[std::size_t(c)];
        const double a = from / b.dec, e = to / b.dec;
        if (e - a < 1.5) {
            const double m = 0.5 * (a + e); const auto i = std::int64_t(m); const float f = float(m - double(i));
            return pw[std::size_t(i & b.mask)] * (1 - f) + pw[std::size_t((i + 1) & b.mask)] * f;
        }
        const auto i0 = std::int64_t(std::ceil(a)), i1 = std::max(i0 + 1, std::int64_t(std::ceil(e)));
        float s = 0;
        for (auto i = i0; i < i1; ++i) s += pw[std::size_t(i & b.mask)];
        return s / float(i1 - i0);
    }

    double pieceSeconds(const Band &b, double r) const {
        double l = std::clamp(CYCLES / (r * b.f0), SHORTEST, LONGEST);
        if (r > 1) l = std::min(l, (tight_ ? 4 / (r + 1) : 1.1 / r) * room_ / sr_);   // going up reads faster than the sound comes in
        return l;
    }

    int freeGrain(Band &b) const {
        int best = 0; float w = 2;
        for (int i = 0; i < GRAINS; ++i) {
            const Grain &g = b.grain[std::size_t(i)];
            if (!g.on) return i;
            if (i != b.cur && g.weight() < w) { w = g.weight(); best = i; }
        }
        return best;
    }

    void startGrain(Band &b, double pos, double phase, int fadeTicks) {
        const int i = freeGrain(b);
        const bool first = b.cur < 0;
        for (int k = 0; k < GRAINS; ++k) if (Grain &g = b.grain[std::size_t(k)]; g.on && k != i) g.fade(0, fadeTicks);
        Grain &g = b.grain[std::size_t(i)];
        g.on = true; g.pos = pos; g.phase = phase - std::floor(phase); g.from = g.now = first ? 1.f : 0.f; g.to = 1; g.t = 0; g.len = std::max(1, fadeTicks);
        b.cur = i;
    }

    // Restarts the band on an attack if one is about to be heard.
    bool takeEvent(Band &b, std::int64_t s, double r, int pieceTicks) {
        const double fo = r * b.f0;
        const int fade = std::max(1, int(std::ceil(std::min(1.0 / fo, 0.004) * sr_ / Q_)));
        const std::int64_t piece = std::int64_t(pieceTicks) * Q_;
        for (int i = nextEvent_; i < eventCount_; ++i) {
            const Event &e = events_[std::size_t(i) % events_.size()];
            const std::int64_t wait = e.position - s;
            if (e.position <= b.lastEvent || wait < 0 || wait >= std::int64_t(fade + 1) * Q_) continue;
            if (b.lastEvent >= 0 && e.position - b.lastEvent < piece * 6 / 5) continue;
            bool stronger = false;                               // a stronger one right after it wins
            for (int j = i + 1; j < eventCount_; ++j) {
                const Event &o = events_[std::size_t(j) % events_.size()];
                if (o.position - e.position < piece * 6 / 5 && o.strength > e.strength) stronger = true;
            }
            if (stronger) continue;
            const double a = std::min(double(piece) / 4, 0.02 * sr_), p = double(e.position);
            float up = 1e-16f, down = 1e-16f;
            for (int c = 0; c < ch_; ++c) { up += power(b, c, p, p + a); down += power(b, c, p - a, p); }
            if (up < 2.f * down) continue;
            startGrain(b, p - double(wait) * r, 0.0, fade);
            b.hopLeft = pieceTicks;
            if (r > 1) b.hopLeft = std::clamp(int((room_ - r * piece / 2) / (r - 1) / Q_), 1, pieceTicks);
            b.lastEvent = e.position;
            b.cut[std::size_t(b.cuts++) % b.cut.size()] = tick_ + wait / Q_;
            return true;
        }
        return false;
    }

    // Finds the piece that continues the present one best, near the instant to be heard now.
    void join(Band &b, std::int64_t s, double r, int hopTicks) {
        const double hop = double(hopTicks) * Q_, reads = tight_ ? std::max(r, 2 * (r - 1)) * hop : 2 * r * hop;
        const double newest = double(b.written) - reads - 8.0 * b.dec;
        const double nominal = std::min(double(s) + 0.5 * (1 - r) * hop, newest);
        const double turnsPer = double(b.kc) / M_;
        b.hopLeft = hopTicks;
        if (b.cur < 0) { startGrain(b, double(s), 0.0, 1); return; }
        const Grain old = b.grain[std::size_t(b.cur)];
        if (std::fabs(r - 1) < 1e-5) {                           // no pitch change: be the input
            if (std::fabs(old.pos - double(s)) > 0.01 || old.phase != 0) startGrain(b, double(s), 0.0, hopTicks);
            return;
        }
        const double reach = 0.5 * hop + reads;
        const int stride = std::max(1, int(r * hop / b.dec / 16));
        const int points = std::clamp(int(std::ceil(r * hop / b.dec / stride)), 4, 16);
        std::array<std::array<Complex, 16>, MAXCH> tail;
        float tailE = 1e-20f;
        for (int c = 0; c < ch_; ++c) for (int i = 0; i < points; ++i) {
            __m128 w[3]; std::int64_t first;
            weights(old.pos / b.dec + i * stride, first, w);
            const auto p = std::size_t(first & b.mask);
            const Complex v{dot(&b.re[std::size_t(c)][p], w), dot(&b.im[std::size_t(c)][p], w)};
            tail[std::size_t(c)][std::size_t(i)] = v; tailE += std::norm(v);
        }
        const auto lo = std::int64_t(std::ceil((nominal - reach) / b.dec)), hi = std::int64_t(std::floor(std::min(nominal + reach, newest) / b.dec));
        const int count = int(std::min<std::int64_t>(hi - lo + 1, std::int64_t(SEARCH)));
        if (count > 0) {
            float *cr = found_[0].data(), *ci = found_[1].data(), *e = found_[2].data();
            std::fill(cr, cr + count, 0.f); std::fill(ci, ci + count, 0.f); std::fill(e, e + count, 1e-20f);
            const int length = count + (points - 1) * stride;
            for (int c = 0; c < ch_; ++c) {
                float *x = near_[0].data(), *y = near_[1].data();        // the stretch to search, in one piece
                for (int i = 0; i < length;) {
                    const auto p = std::size_t((lo + i) & b.mask); const int n = std::min(length - i, int(b.mask + 1 - std::int64_t(p)));
                    std::copy_n(&b.re[std::size_t(c)][p], n, x + i); std::copy_n(&b.im[std::size_t(c)][p], n, y + i); i += n;
                }
                for (int i = 0; i < points; ++i) {
                    const Complex t = tail[std::size_t(c)][std::size_t(i)];
                    const float *u = x + i * stride, *v = y + i * stride;
                    const __m128 tr = _mm_set1_ps(t.real()), ti = _mm_set1_ps(t.imag());
                    for (int j = 0; j < count; j += 4) {                 // up to three more than needed: there is room
                        const __m128 a = _mm_loadu_ps(u + j), d = _mm_loadu_ps(v + j);
                        _mm_storeu_ps(cr + j, _mm_add_ps(_mm_loadu_ps(cr + j), _mm_add_ps(_mm_mul_ps(tr, a), _mm_mul_ps(ti, d))));
                        _mm_storeu_ps(ci + j, _mm_add_ps(_mm_loadu_ps(ci + j), _mm_sub_ps(_mm_mul_ps(ti, a), _mm_mul_ps(tr, d))));
                        _mm_storeu_ps(e + j, _mm_add_ps(_mm_loadu_ps(e + j), _mm_add_ps(_mm_mul_ps(a, a), _mm_mul_ps(d, d))));
                    }
                }
            }
        }
        const float *cr = found_[0].data(), *ci = found_[1].data(), *energy = found_[2].data();
        float loudest = 1e-20f;
        for (int j = 0; j < count; ++j) loudest = std::max(loudest, energy[j]);
        auto score = [&](float match, float e, double pos) {
            const float level = std::max(10 * std::log10(e / loudest), -20.f) / 20.f;
            const double d = (pos - nominal) / reach;
            return match + 0.35f * level - 0.15f * float(d * d);
        };
        float best = -10; int at = -1;
        for (int j = 0; j < count; ++j) {
            const float match = std::sqrt((cr[j] * cr[j] + ci[j] * ci[j]) / (energy[j] * tailE));
            if (match <= best) continue;                         // the rest of the score only takes away
            const float v = score(match, energy[j], double(lo + j) * b.dec);
            if (v > best) { best = v; at = j; }
        }
        if (std::fabs(old.pos - nominal) <= reach && old.pos <= newest && score(1.05f, tailE, old.pos) >= best) return;   // simply play on
        if (at < 0) { startGrain(b, nominal, 0.0, hopTicks); return; }
        const double q = double(lo + at) * b.dec;
        startGrain(b, q, old.phase + turnsPer * (old.pos - q) + std::atan2(double(ci[at]), double(cr[at])) / (2 * PI), hopTicks);
    }

    // The pieces of a band over one block, around 0 Hz. There a band moves slowly, so it is read at a few instants only,
    // with a polynomial between them; the pieces are added as polynomials, and the carrier is applied once, at the end.
    void play(Band &b, double r0, double r1, float (&re)[MAXCH][64], float (&im)[MAXCH][64]) {
        const double turnsPer = double(b.kc) / M_, dr = (r1 - r0) / Q_, inv = 1.0 / b.dec;
        auto travel = [&](double t) { return t * (r0 + 0.5 * dr * (t - 1)); };      // input samples read after t output samples
        if (b.carrier0 != r0 || b.carrier1 != r1) {
            b.carrier0 = r0; b.carrier1 = r1;
            for (int i = 0; i < Q_; ++i) {
                double t = travel(i) * turnsPer; t -= std::floor(t);
                const Complex z = turned(float(t));
                b.carrierRe[std::size_t(i)] = z.real(); b.carrierIm[std::size_t(i)] = z.imag();
            }
        }
        const double span = Q_ * std::max(r0, r1) * inv;         // samples of the band read in this block
        const int order = span <= 0.4 ? 3 : 5;
        int parts = 1;
        while (span > 1.5 * parts) parts *= 2;
        const int length = Q_ / parts;
        const bool each = parts * order >= Q_;                   // so fast that every instant is read
        __m128 sum[8][7];                                        // [part][power]: left re, im, right re, im
        if (!each) for (int p = 0; p < parts; ++p) for (auto &v : sum[p]) v = _mm_setzero_ps();
        for (auto &g : b.grain) {
            if (!g.on) continue;
            const float w0 = g.weight(), w1 = g.next(), dw = (w1 - w0) / float(Q_);
            double t = g.pos * turnsPer + g.phase; t -= std::floor(t);
            const Complex z = turned(float(t));
            const __m128 zr = _mm_set1_ps(z.real()), zi = _mm_setr_ps(-z.imag(), z.imag(), -z.imag(), z.imag());
            auto read = [&](double at) {
                const __m128 v = value(b, (g.pos + travel(at)) * inv);
                return _mm_add_ps(_mm_mul_ps(v, zr), _mm_mul_ps(_mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1)), zi));
            };
            if (each) {
                for (int i = 0; i < Q_; ++i) {
                    alignas(16) float v[4]; _mm_store_ps(v, _mm_mul_ps(read(i), _mm_set1_ps(w0 + dw * float(i))));
                    re[0][i] += v[0]; im[0][i] += v[1]; re[1][i] += v[2]; im[1][i] += v[3];
                }
            } else {
                __m128 last = read(0);
                for (int p = 0; p < parts; ++p) {
                    __m128 y[6]; y[0] = last;
                    for (int k = 1; k <= order; ++k) y[k] = read(length * (p + double(k) / order));
                    last = y[order];
                    const float *m = order == 3 ? cubic_.data() : quintic_.data();
                    // Weight over this part: middle + slope * u, with u from -1 to 1.
                    const __m128 slope = _mm_set1_ps(dw * 0.5f * float(length)), middle = _mm_set1_ps(w0 + dw * float(length) * (float(p) + 0.5f));
                    for (int k = 0; k <= order; ++k) {
                        __m128 c = _mm_mul_ps(y[0], _mm_set1_ps(*m++));
                        for (int j = 1; j <= order; ++j) c = _mm_add_ps(c, _mm_mul_ps(y[j], _mm_set1_ps(*m++)));
                        sum[p][k] = _mm_add_ps(sum[p][k], _mm_mul_ps(c, middle));
                        sum[p][k + 1] = _mm_add_ps(sum[p][k + 1], _mm_mul_ps(c, slope));
                    }
                }
            }
            g.pos += travel(Q_);
            if (g.t >= g.len && g.to == 0) g.on = false;
        }
        if (each) return;
        const float du = 2.f / float(length);
        for (int p = 0; p < parts; ++p) {
            alignas(16) float k[7][4];
            for (int j = 0; j <= order + 1; ++j) _mm_store_ps(k[j], sum[p][j]);
            for (int lane = 0; lane < 2 * ch_; ++lane) {
                float *to = (lane & 1 ? im : re)[lane >> 1] + p * length;
                __m128 u = _mm_setr_ps(-1, -1 + du, -1 + 2 * du, -1 + 3 * du);
                for (int i = 0; i < length; i += 4, u = _mm_add_ps(u, _mm_set1_ps(4 * du))) {
                    __m128 v = _mm_set1_ps(k[order + 1][lane]);
                    for (int j = order; j >= 0; --j) v = _mm_add_ps(_mm_mul_ps(v, u), _mm_set1_ps(k[j][lane]));
                    _mm_storeu_ps(to + i, v);
                }
            }
        }
    }

    // Both channels of a band between its samples: left re, im, right re, im.
    __m128 value(const Band &b, double u) const {
        __m128 k[3]; std::int64_t first;
        weights(u, first, k);
        const auto p = std::size_t(first & b.mask);
        auto one = [&](const float *x) { return _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(x), k[0]), _mm_mul_ps(_mm_loadu_ps(x + 4), k[1])), _mm_mul_ps(_mm_loadu_ps(x + 8), k[2])); };
        __m128 a = one(&b.re[0][p]), c = one(&b.im[0][p]), d = _mm_setzero_ps(), e = _mm_setzero_ps();
        if (ch_ > 1) { d = one(&b.re[1][p]); e = one(&b.im[1][p]); }
        _MM_TRANSPOSE4_PS(a, c, d, e);
        return _mm_add_ps(_mm_add_ps(a, c), _mm_add_ps(d, e));
    }

    // Rows of the matrix that turns values at order + 1 even instants from -1 to 1 into the powers of a polynomial.
    template <std::size_t SIZE> static void makePowers(int order, std::array<float, SIZE> &m) {
        for (int j = 0; j <= order; ++j) {
            std::array<double, 8> c{}; c[0] = 1;                 // product over the other instants
            int degree = 0;
            const double xj = -1 + 2.0 * j / order;
            for (int i = 0; i <= order; ++i) if (i != j) {
                const double x = -1 + 2.0 * i / order, d = 1 / (xj - x);
                for (int k = ++degree; k >= 0; --k) c[std::size_t(k)] = d * ((k ? c[std::size_t(k - 1)] : 0.0) - x * c[std::size_t(k)]);
            }
            for (int k = 0; k <= order; ++k) m[std::size_t(k * (order + 1) + j)] = float(c[std::size_t(k)]);
        }
    }

    void render(Band &b, std::int64_t s, double r0, double r1, float *const *out) {
        const float wanted = r1 * b.high > 16 && r1 * std::min(b.high, b.low * 1.3) < 0.49 * sr_ ? 1.f : 0.f;
        const float gate0 = b.gate;
        b.gate += std::clamp(wanted - b.gate, -0.03f, 0.03f);
        const bool sounding = b.gate > 0 || gate0 > 0;
        const double piece = pieceSeconds(b, r1) * sr_ / Q_;     // ticks
        const int hopTicks = std::max(1, int(std::lround(piece / 2)));
        alignas(16) float re[MAXCH][64] = {}, im[MAXCH][64] = {};  // the band around 0 Hz; its real part at the right frequency
        if (sounding) {
            if (!takeEvent(b, s, r1, 2 * hopTicks) && --b.hopLeft <= 0) join(b, s, r1, hopTicks);
            play(b, r0, r1, re, im);
        } else if (b.cur >= 0) { for (auto &g : b.grain) g.on = false; b.cur = -1; b.hopLeft = 0; }

        // Loudness of the original at this instant and of what was just played.
        const auto T = std::size_t(tick_) & 511;
        const std::int64_t outTick = tick_ - gainTicks_;
        b.halfAt[T] = std::clamp(int(std::max(piece / 4, 0.0015 * sr_ / Q_)), 1, gainTicks_ - 1);
        if (std::fabs(r1 - 1) < 1e-5) b.halfAt[T] = 0;           // no pitch change: nothing to restore
        std::int64_t from = outTick - 511, to = tick_;
        const int half = b.halfAt[std::size_t(outTick) & 511];
        from = std::max(from, outTick - half); to = std::min(to, outTick + half);
        for (const auto cut : b.cut) {                           // do not average across an attack
            if (cut < 0) continue;
            if (cut <= outTick) from = std::max(from, cut); else to = std::min(to, cut - 1);
        }
        if (half > 0 && half != b.half) {
            b.half = half; b.window.assign(std::size_t(2 * half + 1), 0.f);
            for (int i = -half; i <= half; ++i) { const float x = float(i) / float(half + 1); b.window[std::size_t(i + half)] = (1 - x * x) * (1 - x * x); }
        }
        const auto D = std::size_t((tick_ % (gainTicks_ + 1)) * Q_), R = std::size_t(((tick_ + 1) % (gainTicks_ + 1)) * Q_);
        for (int c = 0; c < ch_; ++c) {
            const auto C = std::size_t(c);
            float e = 0, *delay = &b.delay[C][D];
            const float *x = re[C], *y0 = im[C], *cr = b.carrierRe.data(), *ci = b.carrierIm.data(), opening = (b.gate - gate0) / float(Q_);
            for (int i = 0; i < Q_; ++i) {
                e += x[i] * x[i] + y0[i] * y0[i];
                delay[i] = (x[i] * cr[i] - y0[i] * ci[i]) * (gate0 + opening * float(i));
            }
            b.ey[C][T] = b.ey[C][T + 512] = e / float(Q_);
            b.es[C][T] = b.es[C][T + 512] = sounding ? power(b, c, double(s), double(s + Q_)) : 0.f;
            b.peak[C] = std::max(b.peak[C] * 0.9999f, b.es[C][T]);
            float target = 1;
            if (outTick >= 0 && half > 0) {
                float a = 0, y = 0;
                const auto at = std::size_t(from) & 511; const int count = int(to - from) + 1;     // kept twice in a row: no wrap to care for
                const float *w = &b.window[std::size_t(from - outTick + half)], *es = &b.es[C][at], *ey = &b.ey[C][at];
                for (int i = 0; i < count; ++i) { a += w[i] * es[i]; y += w[i] * ey[i]; }
                const float floor = 1e-7f * b.peak[C] + 1e-15f;
                target = std::min(std::sqrt((a + floor) / (y + floor)), 8.f);
                if (std::fabs(target - 1) < 1e-4f) target = 1;
            }
            const float g0 = b.gain[C], dg = (target - g0) / float(Q_);
            for (int i = 0; i < Q_; ++i) out[c][i] += b.delay[C][R + std::size_t(i)] * (g0 + dg * float(i));
            b.gain[C] = target;
        }
    }

    double sr_ = 48000, ratio_ = -1;
    bool tight_ = false;
    double lowest_ = 110;
    int ch_ = 1, base_ = 1, M_ = 4096, B_ = 512, Q_ = 16, gd_ = 0, ahead_ = 0, room_ = 0, gainAhead_ = 0, gainTicks_ = 0;
    std::int64_t count_ = 0, start_ = 0, tick_ = 0;   // start_: first input sample of the block in spec_
    int inPos_ = 0;
    Fft fft_;
    std::vector<Complex> spec_, bandSpec_;
    std::array<std::vector<float>, MAXCH> in_;
    std::vector<float> sinc_, semis_;
    std::array<float, 16> cubic_{};
    std::array<float, 36> quintic_{};
    std::vector<Band> bands_;
    Detector detector_;
    std::array<Event, 64> events_{};
    int eventCount_ = 0, nextEvent_ = 0;          // nextEvent_: the first one still to be heard
    std::array<std::array<float, SEARCH + 4>, 3> found_{};                 // match (re, im) and energy of every candidate
    std::array<std::vector<float>, 2> near_;
};

} // namespace undertow
