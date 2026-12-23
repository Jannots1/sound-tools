#pragma once
// A flanger whose teeth are drawn.
//
// A delay added to the sound makes teeth in the spectrum, evenly spaced, 1 / time apart. Here the delay line is read
// sixteen times, each time one delay later, and the weights of the sixteen echoes give every tooth the drawn shape: the
// plain flanger is only one of the possible drawings. The echoes come out as early as they can (minimum phase), so the
// module adds no latency.
//
// Three things act on the same line:
//   feedback   goes round the first delay and sharpens the teeth into resonances,
//   phaser     trades the delay for four all-pass stages: the teeth spread out, wide apart in the highs,
//   spin       turns the teeth without changing their spacing, so that they climb or fall for ever.
// The last one, like teeth that lean to one side, needs both halves of every wave: the sound, and the same sound a quarter
// of a cycle later. The filters that make them change the phase of the lows, so they are only heard when they are needed.
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>
#include <emmintrin.h>
#include "dsp/WarpCurve.h"

namespace undertow {

struct FlangerSettings {
    static constexpr float SHORTEST = 0.1f, LONGEST = 50.f, SPREAD = 8.965784f;      // ms, and the octaves between them
    bool on = true;              // off: the sound untouched
    float timeMs = 2;
    float feedback = 0;          // -1 to 1; below 0 the teeth sharpen on their other side
    float phaser = 0;            // 0 = delay, 1 = all-pass stages
    float morph = 0;             // from the first drawing to the second
    float spin = 0;              // -1 to 1, see spinHz
    float width = 0;             // turns the teeth of the two channels apart, half a tooth at 1
    float mix = 1;
    static float spinHz(float p) { return 10 * p * p * p; }      // teeth per second
};

constexpr int FLANGER_TAPS = 16;
using ToothTaps = std::array<std::complex<float>, FLANGER_TAPS + 1>;

// One drawn tooth, x = place in the tooth, y = level (1 = full), as the logarithm of its weights: two drawings blend like sounds, not like echoes.
struct ToothTable {
    static constexpr float FLOOR = 0.003f;
    ToothTaps a{};
    ToothTable() : ToothTable(classic()) {}
    explicit ToothTable(const WarpShape &w) {
        constexpr int N = 512; constexpr double PI = 3.14159265358979323846;
        std::array<std::complex<double>, FLANGER_TAPS + 1> sum{};
        for (int i = 0; i < N; ++i) {
            const double u = (i + 0.5) / N, l = std::log(std::max(double(FLOOR), double(w.at(float(u)))));
            const auto turn = std::polar(1.0, 2 * PI * u); std::complex<double> z = l * 2.0 / N;
            for (auto &s : sum) { s += z; z *= turn; }
        }
        sum[0] *= 0.5;
        for (std::size_t k = 0; k < a.size(); ++k) a[k] = std::complex<float>(sum[k]);
    }
    static WarpShape classic() { return WarpShape{{{0, 1, 0.207f}, {0.5f, 0, 0.207f}, {1, 1, 0}}}; }        // the sound plus one echo
    static WarpShape peaks() { return WarpShape{{{0, 1, -0.2f}, {0.25f, 0.04f, 0}, {0.75f, 0.04f, -0.2f}, {1, 1, 0}}}; }

    static ToothTaps taps(const ToothTable &x, const ToothTable &y, float morph) {        // the exponential of a series, term by term
        ToothTaps l, c;
        for (std::size_t k = 0; k < l.size(); ++k) l[k] = (x.a[k] + morph * (y.a[k] - x.a[k])) * float(k);
        c[0] = std::exp(x.a[0] + morph * (y.a[0] - x.a[0]));
        for (std::size_t n = 1; n < c.size(); ++n) {
            std::complex<float> s = 0;
            for (std::size_t k = 1; k <= n; ++k) s += l[k] * c[n - k];
            c[n] = s / float(n);
        }
        for (std::size_t n = 1; n < c.size(); ++n) { const float w = 3.14159265f * float(n) / float(FLANGER_TAPS + 1); c[n] *= std::sin(w) / w; }     // no ripples beside steep edges
        return c;
    }
};

// What one setting of the flanger does to each frequency; used by the sound and by the display.
struct FlangerForm {
    static constexpr int STAGES = 4;
    ToothTaps c;
    float r = 0, gain = 1, delay = 0, corner = 1;                // delay in samples; corner: DC delay of the four stages, in samples

    static FlangerForm make(const FlangerSettings &s, const ToothTable &a, const ToothTable &b, double sampleRate) {
        FlangerForm f;
        f.c = ToothTable::taps(a, b, std::clamp(s.morph, 0.f, 1.f));
        f.r = 0.98f * std::clamp(s.feedback, -1.f, 1.f);
        f.split(float(std::clamp(s.timeMs, FlangerSettings::SHORTEST, FlangerSettings::LONGEST) * 0.001 * sampleRate), std::clamp(s.phaser, 0.f, 1.f));
        f.level();
        return f;
    }
    void split(float samples, float phaser) {                    // the reader needs 4 samples, the stages 1 to stay well-behaved
        samples = std::max(samples, 5.f);
        delay = std::max(4.f, samples - std::max(1.f, phaser * samples)); corner = samples - delay;
    }
    void level() {                                               // noise comes out as loud as it went in, whatever the drawing and the feedback
        std::complex<float> h = 0; float power = 0;
        for (std::size_t k = 0; k < c.size(); ++k) { h = r * h + c[k]; power += std::norm(h) * (k + 1 == c.size() ? 1 / (1 - r * r) : 1.f); }
        gain = 1 / std::sqrt(std::max(power, 0.001f));
    }
    // Place in the teeth, in teeth, at w radians per sample.
    double turns(double w) const { return (w * double(delay) + 2 * STAGES * std::atan(std::tan(std::min(w, 3.1415) / 2) * double(corner) / STAGES)) / 6.283185307179586; }
    float at(double place) const {                               // gain there; place = turns - spin
        const auto z = std::polar(1.f, float(-6.283185307179586 * (place - std::floor(place)))); std::complex<float> h = 0;
        for (std::size_t k = c.size(); k-- > 0;) h = h * z + c[k];
        return gain * std::abs(h / (1.f - r * z));
    }
};

class Flanger {
public:
    static constexpr double SMOOTHING = 0.010;                   // seconds a setting takes to get there

    void prepare(double sampleRate, int channels) {
        sr_ = sampleRate; ch_ = channels;
        size_ = int(FlangerSettings::LONGEST * 0.001 * sampleRate) + READ + 2; at_ = 0;
        ring_.assign(std::size_t(size_ + READ) * FLANGER_TAPS, _mm_setzero_ps());
        for (auto &s : stage_) s.fill(_mm_setzero_ps());
        for (auto &c : quarter_) c = {};
        late_.fill(0); turn_ = 0; first_ = true;
        design(30 * 2 / sampleRate);
        reader();
    }
    void setTeeth(const ToothTable &a, const ToothTable &b) { teeth_ = {a, b}; }
    float turned() const { return float(turn_); }

    // n samples in place. seconds: place in the project, so that a turning flanger sounds the same wherever the playback starts.
    void process(float *const *x, int n, const FlangerSettings &s, double seconds, bool playing) {
        const double block = n / sr_;
        const float k = float(1 - std::exp(-block / (0.5 * SMOOTHING)));
        const std::array<float, 7> want{std::log2(std::clamp(s.timeMs, FlangerSettings::SHORTEST, FlangerSettings::LONGEST)), s.feedback, s.phaser, s.morph, s.width, s.on ? s.mix : 0.f, s.spin};
        if (first_) half_ = now_ = want;
        for (std::size_t i = 0; i < want.size(); ++i) { half_[i] += k * (want[i] - half_[i]); now_[i] += k * (half_[i] - now_[i]); if (std::fabs(now_[i] - want[i]) + std::fabs(half_[i] - want[i]) < 1e-5f) half_[i] = now_[i] = want[i]; }
        const double hz = FlangerSettings::spinHz(now_[6]);
        turn_ += hz * block;
        if (hz == 0) {                                           // no longer turning: back to the drawing
            turn_ -= std::round(turn_); turn_ *= std::exp(-block / 0.1); if (std::fabs(turn_) < 1e-4) turn_ = 0;
        } else if (playing && (first_ || std::fabs(seconds - next_) > 0.02)) turn_ = hz * seconds;
        turn_ -= std::floor(turn_ + 0.5); next_ = seconds + block;

        const FlangerForm f = FlangerForm::make({true, std::exp2(now_[0]), now_[1], now_[2], now_[3], now_[6], now_[4], now_[5]}, teeth_[0], teeth_[1], sr_);
        State to;                                                // both channels: weights of the echoes, turned
        for (int c = 0; c < 2; ++c) {
            const auto one = std::polar(1.f, float(6.283185307179586 * (turn_ + (c ? -0.25 : 0.25) * double(now_[4])))); std::complex<float> z = f.gain;
            for (std::size_t t = 0; t <= FLANGER_TAPS; ++t) { const auto w = f.c[t] * z; to.w[t][std::size_t(2 * c)] = w.real(); to.w[t][std::size_t(2 * c + 1)] = -w.imag(); z *= one; }
            for (std::size_t i = 0; i < 2; ++i) to.same[std::size_t(2 * c) + i] = f.r * one.real();
            to.cross[std::size_t(2 * c)] = -f.r * one.imag(); to.cross[std::size_t(2 * c + 1)] = f.r * one.imag();
        }
        float lean = 0, all = 0;
        for (const auto &w : f.c) { lean += std::fabs(w.imag()); all += std::fabs(w.real()); }
        const float need = !s.on ? 0.f : hz != 0 || turn_ != 0 || now_[4] != 0 || lean > 0.002f * all ? 1.f : 0.f;
        to.turned = first_ ? need : was_.turned + std::clamp(need - was_.turned, -float(block / 0.02), float(block / 0.02));
        to.delay = f.delay; to.pass = float(FlangerForm::STAGES) / (float(FlangerForm::STAGES) + f.corner); to.mix = now_[5];
        if (first_) was_ = to;
        run(x, n, was_, to);
        was_ = to; first_ = false;
    }

private:
    static constexpr int READ = 8, PHASES = 512;                 // samples used to read between two samples
    struct alignas(16) State { std::array<std::array<float, 4>, FLANGER_TAPS + 1> w{}; std::array<float, 4> same{}, cross{}; float delay = 5, pass = 0.8f, mix = 1, turned = 0; };

    void run(float *const *x, int n, const State &a, const State &b) {
        const float step = 1.f / float(n);
        std::array<__m128, FLANGER_TAPS + 1> w0, w1;
        for (std::size_t t = 0; t < w0.size(); ++t) { w0[t] = _mm_loadu_ps(a.w[t].data()); w1[t] = _mm_sub_ps(_mm_loadu_ps(b.w[t].data()), w0[t]); }
        const __m128 s0 = _mm_loadu_ps(a.same.data()), s1 = _mm_sub_ps(_mm_loadu_ps(b.same.data()), s0), c0 = _mm_loadu_ps(a.cross.data()), c1 = _mm_sub_ps(_mm_loadu_ps(b.cross.data()), c0);
        std::array<__m128, FLANGER_TAPS> v;
        for (int i = 0; i < n; ++i) {
            const float t = float(i + 1) * step; const __m128 T = _mm_set1_ps(t);
            // The sound and its quarter turn: left, left turned, right, right turned.
            alignas(16) float in[4];
            const float turned = a.turned + (b.turned - a.turned) * t;
            for (int c = 0; c < ch_; ++c) { const auto [p, q] = quarter(quarter_[std::size_t(c)], x[c][i], c); in[2 * c] = x[c][i] + turned * (p - x[c][i]); in[2 * c + 1] = turned * q; }
            if (ch_ == 1) { in[2] = in[0]; in[3] = in[1]; }
            const __m128 dry = _mm_load_ps(in);
            // All sixteen echoes are read at the same distance, each in the line of the one before.
            const float d = a.delay + (b.delay - a.delay) * t; const int whole = int(d);
            const float phase = (d - float(whole)) * PHASES; const int row = std::min(int(phase), PHASES - 1); const __m128 part = _mm_set1_ps(phase - float(row));
            const float *r0 = read_.data() + row * READ;
            alignas(16) float weight[READ];
            for (int m = 0; m < READ; m += 4) { const __m128 u = _mm_loadu_ps(r0 + m); _mm_store_ps(weight + m, _mm_add_ps(u, _mm_mul_ps(part, _mm_sub_ps(_mm_loadu_ps(r0 + READ + m), u)))); }
            int from = at_ - whole - READ / 2; if (from < 0) from += size_;
            const __m128 *line = ring_.data() + std::size_t(from) * FLANGER_TAPS;
            { const __m128 g = _mm_set1_ps(weight[0]); for (std::size_t e = 0; e < FLANGER_TAPS; ++e) v[e] = _mm_mul_ps(g, line[e]); }
            for (int m = 1; m < READ; ++m) { line += FLANGER_TAPS; const __m128 g = _mm_set1_ps(weight[m]); for (std::size_t e = 0; e < FLANGER_TAPS; ++e) v[e] = _mm_add_ps(v[e], _mm_mul_ps(g, line[e])); }
            const __m128 G = _mm_set1_ps(a.pass + (b.pass - a.pass) * t);
            for (auto &stage : stage_) for (std::size_t e = 0; e < FLANGER_TAPS; ++e) {
                const __m128 u = _mm_mul_ps(_mm_sub_ps(v[e], stage[e]), G), low = _mm_add_ps(u, stage[e]);
                stage[e] = _mm_add_ps(low, u); v[e] = _mm_sub_ps(_mm_add_ps(low, low), v[e]);
            }
            // Feedback: the first echo, turned.
            const __m128 back = _mm_add_ps(_mm_mul_ps(v[0], _mm_add_ps(s0, _mm_mul_ps(T, s1))), _mm_mul_ps(_mm_shuffle_ps(v[0], v[0], _MM_SHUFFLE(2, 3, 0, 1)), _mm_add_ps(c0, _mm_mul_ps(T, c1))));
            const __m128 head = _mm_add_ps(dry, back);
            __m128 y0 = _mm_mul_ps(head, w0[0]), y1 = _mm_mul_ps(head, w1[0]);
            for (std::size_t e = 0; e < FLANGER_TAPS; ++e) { y0 = _mm_add_ps(y0, _mm_mul_ps(v[e], w0[e + 1])); y1 = _mm_add_ps(y1, _mm_mul_ps(v[e], w1[e + 1])); }
            alignas(16) float y[4]; _mm_store_ps(y, _mm_add_ps(y0, _mm_mul_ps(T, y1)));
            const float mix = a.mix + (b.mix - a.mix) * t;
            for (int c = 0; c < ch_; ++c) x[c][i] = in[2 * c] + mix * (y[2 * c] + y[2 * c + 1] - in[2 * c]);
            // The line starts again at its beginning; its first samples are repeated after its end, to be read in one go.
            __m128 *w = ring_.data() + std::size_t(at_) * FLANGER_TAPS;
            w[0] = head; for (std::size_t e = 1; e < FLANGER_TAPS; ++e) w[e] = v[e - 1];
            if (at_ < READ) std::copy(w, w + FLANGER_TAPS, w + std::size_t(size_) * FLANGER_TAPS);
            if (++at_ == size_) at_ = 0;
        }
    }

    // Two chains of all-pass filters whose outputs stay a quarter of a cycle apart from 30 Hz up.
    static constexpr int PAIRS = 5;
    struct Quarter { std::array<std::array<__m128d, 2>, PAIRS> x{}, y{}; int odd = 0; };
    std::pair<float, float> quarter(Quarter &q, float in, int c) {
        __m128d v = _mm_set_pd(late_[std::size_t(c)], in); late_[std::size_t(c)] = in;
        const auto o = std::size_t(q.odd); q.odd ^= 1;
        for (std::size_t i = 0; i < PAIRS; ++i) {
            const __m128d y = _mm_sub_pd(_mm_mul_pd(_mm_add_pd(v, q.y[i][o]), pass_[i]), q.x[i][o]);
            q.x[i][o] = v; q.y[i][o] = y; v = y;
        }
        const __m128 f = _mm_cvtpd_ps(v);
        return {_mm_cvtss_f32(f), _mm_cvtss_f32(_mm_shuffle_ps(f, f, 1))};
    }
    void design(double transition) {                             // elliptic half-band filter in two all-pass chains (Valenzuela and Constantinides)
        constexpr double PI = 3.14159265358979323846; constexpr int N = 2 * PAIRS;
        const double k = std::pow(std::tan((1 - 2 * transition) * PI / 4), 2), kk = std::pow(1 - k * k, 0.25), e = 0.5 * (1 - kk) / (1 + kk), e4 = e * e * e * e, q = e * (1 + e4 * (2 + e4 * (15 + 150 * e4)));
        std::array<double, N> c{};
        for (int j = 1; j <= N; ++j) {
            const double a = j * PI / (2 * N + 1); double num = 0, den = 0.5;
            for (int i = 0; i < 40; ++i) num += std::pow(q, i * (i + 1)) * std::sin((2 * i + 1) * a) * (i & 1 ? -1 : 1);
            for (int i = 1; i < 40; ++i) den += std::pow(q, i * i) * std::cos(2 * i * a) * (i & 1 ? -1 : 1);
            const double w = std::pow(num * std::pow(q, 0.25) / den, 2), v = std::sqrt((1 - w * k) * (1 - w / k)) / (1 + w);
            c[std::size_t(j - 1)] = (1 - v) / (1 + v);
        }
        for (std::size_t i = 0; i < PAIRS; ++i) pass_[i] = _mm_set_pd(c[2 * i + 1], c[2 * i]);
    }
    void reader() {                                              // weights to read between two samples, oldest sample first
        auto i0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 30; ++k) { t *= x / (2 * k) * (x / (2 * k)); s += t; } return s; };
        read_.assign(std::size_t(PHASES + 1) * READ, 0.f);
        for (int p = 0; p <= PHASES; ++p) {
            std::array<double, READ> w{}; double sum = 0;
            for (int m = 0; m < READ; ++m) {                     // the sample m is READ / 2 - m samples older than the whole part of the delay
                const double d = double(READ / 2 - m) - double(p) / PHASES, u = d / (READ / 2), a = 3.14159265358979323846 * d;
                w[std::size_t(m)] = (std::fabs(d) < 1e-9 ? 1 : std::sin(a) / a) * i0(6 * std::sqrt(std::max(0.0, 1 - u * u))); sum += w[std::size_t(m)];
            }
            for (int m = 0; m < READ; ++m) read_[std::size_t(p * READ + m)] = float(w[std::size_t(m)] / sum);
        }
    }

    double sr_ = 48000, turn_ = 0, next_ = 0;
    int ch_ = 2, size_ = 16, at_ = 0;
    bool first_ = true;
    std::array<float, 7> half_{}, now_{};
    std::array<ToothTable, 2> teeth_{ToothTable(ToothTable::classic()), ToothTable(ToothTable::peaks())};
    State was_;
    std::vector<__m128> ring_;                                   // [sample][echo]: left, left turned, right, right turned
    std::vector<float> read_;
    std::array<std::array<__m128, FLANGER_TAPS>, FlangerForm::STAGES> stage_{};
    std::array<__m128d, PAIRS> pass_{};
    std::array<Quarter, 2> quarter_{};
    std::array<float, 2> late_{};
};

} // namespace undertow
