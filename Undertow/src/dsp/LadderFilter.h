#pragma once
// Transistor-ladder low-pass in the spirit of the classic Moog circuit.
//
// Four one-pole stages, each with the tanh curve of its transistor pair, inside one feedback loop.
// The loop is solved at every sample without a delay (trapezoidal rule, the curves are refined by
// iteration), so cutoff and resonance stay exact and stable however fast they are automated. It runs at
// 176 kHz or more, so the harmonics made by the curves do not fold back into hearing range.
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include <emmintrin.h>

namespace undertow {

// Linear-phase half-band filter, one stage of 2x up and down sampling. Polyphase: one branch is a pure delay.
class HalfBand {
public:
    static constexpr int TAPS = 32;                      // up then down: delay of TAPS - 1 samples
    HalfBand() {
        const double beta = 10.0, pi = 3.14159265358979323846;
        auto i0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 40; ++k) { t *= x / (2 * k) * (x / (2 * k)); s += t; } return s; };
        double sum = 0;
        for (int i = 0; i < TAPS; ++i) {
            const double d = 2 * i - (TAPS - 1), u = d / TAPS;   // odd distances from the centre
            const double h = std::sin(pi * d / 2) / (pi * d / 2) * i0(beta * std::sqrt(1 - u * u)) / i0(beta);
            c_[std::size_t(i)] = float(h); sum += h;
        }
        for (auto &c : c_) c = float(c / sum);
        reset();
    }
    void reset() { up_.fill(0); a_.fill(0); b_.fill(0); pu_ = pd_ = 0; }
    void up(float in, float &first, float &second) {
        push(up_, pu_, in);
        first = up_[std::size_t(pu_ + TAPS / 2)];        // delay branch, half a sample before the other one
        second = dot(&up_[std::size_t(pu_)]);
    }
    float down(float first, float second) {
        int p = pd_;
        push(a_, pd_, first);
        push(b_, p, second);
        return 0.5f * (dot(&b_[std::size_t(pd_)]) + a_[std::size_t(pd_ + TAPS / 2 - 1)]);
    }
private:
    using Line = std::array<float, 2 * TAPS>;
    static void push(Line &l, int &p, float v) { p = (p + TAPS - 1) % TAPS; l[std::size_t(p)] = l[std::size_t(p + TAPS)] = v; }
    float dot(const float *x) const { float s = 0; for (int i = 0; i < TAPS; ++i) s += c_[std::size_t(i)] * x[i]; return s; }
    std::array<float, TAPS> c_{};
    Line up_{}, a_{}, b_{};
    int pu_ = 0, pd_ = 0;
};

struct LadderSettings {
    float cutoffHz = 20000.f;
    float resonance = 0.f;       // 0 to 1; sings by itself close to 1
    float driveDb = 0.f;
    bool twoPole = false;        // 12 dB per octave instead of 24
};

class LadderFilter {
public:
    void prepare(double sampleRate, int channels) {
        stages_ = 0;
        double r = sampleRate;
        while (r < 170000.0 && stages_ < 2) { r *= 2; ++stages_; }
        rate_ = r;
        ch_.assign(std::size_t(std::clamp(channels, 1, 2)), {});
        s_.fill(_mm_setzero_ps()); v_.fill(_mm_setzero_ps());
        glide_ = 1.0 - std::exp(-1.0 / (0.004 * sampleRate));      // two of these in a row: no corner, no zipper noise
        first_ = true; made_.fill(-1);
    }
    int latency() const { return stages_ == 0 ? 0 : stages_ == 1 ? 31 : 47; }

    // `channels` pointers, processed in place. Settings are reached smoothly.
    void process(float *const *x, int frames, const LadderSettings &s) {
        const double nyq = 0.45 * rate_;
        // Four poles at 20 kHz would still dull the top. Above 10 kHz the filter opens faster than the
        // setting says, so that the end of the range is really open (less than 0.5 dB lost at 20 kHz).
        const double asked = std::log2(std::clamp(double(s.cutoffHz), 10.0, 20000.0)), above = std::max(0.0, asked - std::log2(10000.0));
        const double pitch = asked + 2 * above * above;
        const double res = std::clamp(double(s.resonance), 0.0, 1.0), drive = std::pow(10.0, s.driveDb / 20.0), pole = s.twoPole ? 1 : 0;
        const std::array<double, 4> want{pitch, 4.15 * std::pow(res, 0.85), drive, pole};
        if (first_) { now_ = mid_ = want; first_ = false; }
        for (int i = 0; i < frames; ++i) {
            for (std::size_t p = 0; p < 4; ++p) {
                mid_[p] += glide_ * (want[p] - mid_[p]);
                now_[p] += glide_ * (mid_[p] - now_[p]);
            }
            if (now_ != made_) {
                made_ = now_;
                const double hz = std::min(std::exp2(now_[0]), nyq);
                const float g = float(std::tan(3.14159265358979323846 * hz / rate_)), k = float(now_[1]), d = float(now_[2]);
                g_ = _mm_set1_ps(g); k_ = _mm_set1_ps(k); two_ = _mm_set1_ps(float(now_[3]));
                // Resonance thins the lows of a ladder; half of that loss is given back.
                in_ = _mm_set1_ps(HEAT * d * (1.f + 0.5f * k)); out_ = _mm_set1_ps(1.f / (HEAT * std::pow(d, 0.75f)));
            }
            // Both channels go through the ladder side by side.
            const std::size_t last = ch_.size() - 1;
            Channel &l = ch_[0], &r = ch_[last];
            const float vl = x[0][i], vr = x[last][i];
            auto run = [&](float &p, float &q) {
                const __m128 y = _mm_mul_ps(tick(_mm_mul_ps(_mm_setr_ps(p, q, 0, 0), in_)), out_);
                p = _mm_cvtss_f32(y); q = _mm_cvtss_f32(_mm_shuffle_ps(y, y, 1));
            };
            auto both = [&](auto &&f) { f(l, 0); if (last) f(r, 1); };
            if (stages_ == 0) { float p = vl, q = vr; run(p, q); x[last][i] = q; x[0][i] = p; continue; }
            float a[2] = {}, b[2] = {};
            both([&](Channel &h, int c) { h.outer.up(c ? vr : vl, a[c], b[c]); });
            if (stages_ == 1) {
                run(a[0], a[1]); run(b[0], b[1]);
                both([&](Channel &h, int c) { x[c][i] = h.outer.down(a[c], b[c]); });
            } else {
                float p[2] = {}, q[2] = {}, t[2] = {}, u[2] = {};
                both([&](Channel &h, int c) { h.inner.up(a[c], p[c], q[c]); h.inner.up(b[c], t[c], u[c]); });
                run(p[0], p[1]); run(q[0], q[1]); run(t[0], t[1]); run(u[0], u[1]);
                both([&](Channel &h, int c) {
                    a[c] = h.inner.down(p[c], q[c]); b[c] = h.inner.down(t[c], u[c]);
                    x[c][i] = h.outer.down(h.held, a[c]);        // one more sample here makes the total delay a whole number
                    h.held = b[c];
                });
            }
        }
    }

private:
    static constexpr float HEAT = 0.35f;      // how hard full scale drives the transistors with Drive at 0 dB
    struct Channel { HalfBand outer, inner; float held = 0; };

    static __m128 add(__m128 a, __m128 b) { return _mm_add_ps(a, b); }
    static __m128 mul(__m128 a, __m128 b) { return _mm_mul_ps(a, b); }
    static __m128 low(__m128 a) { return _mm_movelh_ps(a, a); }
    static __m128 high(__m128 a) { return _mm_movehl_ps(a, a); }
    static __m128 pair(__m128 a, __m128 b) { return _mm_movelh_ps(a, b); }
    // tanh(x) / x
    static __m128 bend(__m128 x) {
        const __m128 q = _mm_min_ps(mul(x, x), _mm_set1_ps(24.f));
        const __m128 a = add(_mm_set1_ps(135135.f), mul(q, add(_mm_set1_ps(17325.f), mul(q, add(_mm_set1_ps(378.f), q)))));
        const __m128 b = add(_mm_set1_ps(135135.f), mul(q, add(_mm_set1_ps(62370.f), mul(q, add(_mm_set1_ps(3150.f), mul(q, _mm_set1_ps(28.f)))))));
        return _mm_div_ps(a, b);
    }
    // One step of the circuit. Left and right are in the first two places of each vector.
    __m128 tick(__m128 x) {
        const __m128 one = _mm_set1_ps(1.f), g = g_, k = k_;
        __m128 v0 = v_[0], v1 = v_[1], v2 = v_[2], v3 = v_[3];
        __m128 u = _mm_sub_ps(x, mul(k, v3));
        for (int pass = 0; pass < 3; ++pass) {
            const __m128 t01 = bend(pair(u, v0)), t23 = bend(pair(v1, v2)), t4 = bend(v3);
            const __m128 t12 = _mm_shuffle_ps(t01, t23, _MM_SHUFFLE(1, 0, 3, 2)), t34 = pair(high(t23), t4);
            const __m128 d12 = _mm_div_ps(one, add(one, mul(g, t12))), d34 = _mm_div_ps(one, add(one, mul(g, t34)));
            // Stage n: v = (s + g * t(previous) * previous) * d. Chain them, then close the loop.
            const __m128 g12 = mul(mul(g, t01), d12), g34 = mul(mul(g, t23), d34);
            const __m128 g1 = g12, g2 = high(g12), g3 = g34, g4 = high(g34);
            const __m128 a = mul(s_[0], d12), b = mul(s_[1], high(d12)), c = mul(s_[2], d34), d = mul(s_[3], high(d34));
            const __m128 free = add(mul(add(mul(add(mul(a, g2), b), g3), c), g4), d);
            const __m128 loop = mul(mul(g1, g2), mul(g3, g4));
            const __m128 last = _mm_div_ps(add(free, mul(loop, x)), add(one, mul(k, loop)));
            u = _mm_sub_ps(x, mul(k, last));
            v0 = add(a, mul(g1, u)); v1 = add(b, mul(g2, v0)); v2 = add(c, mul(g3, v1)); v3 = last;
        }
        const __m128 size = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff)), tiny = _mm_set1_ps(1e-15f), two = _mm_set1_ps(2.f);
        v_ = {v0, v1, v2, v3};
        for (std::size_t i = 0; i < 4; ++i) {
            const __m128 n = _mm_sub_ps(mul(two, v_[i]), s_[i]);
            s_[i] = low(_mm_and_ps(n, _mm_cmpge_ps(_mm_and_ps(n, size), tiny)));
        }
        return add(v3, mul(two_, _mm_sub_ps(v1, v3)));
    }

    double rate_ = 192000, glide_ = 1;
    int stages_ = 0;
    bool first_ = true;
    std::array<double, 4> now_{}, mid_{}, made_{-1, -1, -1, -1};   // made_: settings of the values below
    __m128 g_{}, k_{}, two_{}, in_{}, out_{};
    std::array<__m128, 4> s_{}, v_{};
    std::vector<Channel> ch_;
};

} // namespace undertow
