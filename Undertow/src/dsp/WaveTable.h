#pragma once
// A wavetable used as a filter: each frame of the table is a shape for the spectrum, harmonic 1, 2, 3... at 1, 2, 3...
// times a chosen frequency, and a position travels through the frames.
//
// Between two frames there are two kinds of transition:
//   fade    the level of each harmonic goes from one frame to the other, in decibels,
//   glide   the peaks themselves travel: the energy is moved along the spectrum by the shortest way (optimal transport),
//           so a peak at harmonic 4 becomes a peak at harmonic 16 by passing through 8.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "dsp/Fft.h"
#include "dsp/Flanger.h"

namespace undertow {

class WaveTable {
public:
    static constexpr int HARMONICS = 256, PER_OCTAVE = 96, CELLS = 8 * PER_OCTAVE, MOST = 256;     // cells: the harmonics on a log scale, 1 to 256
    static constexpr float FLOOR = -6.9077553f;                  // natural logarithm of -60 dB
    using Levels = std::array<float, CELLS>;                     // natural logarithm of the gain
    using Frame = std::array<std::uint8_t, HARMONICS>;           // 255 = the loudest harmonic of the frame, 0 = -60 dB or less

    std::string name;

    // From the levels of the harmonics; this is also how a project keeps its table.
    static std::shared_ptr<const WaveTable> make(std::string name, std::vector<Frame> frames) {
        auto t = std::make_shared<WaveTable>(); t->name = std::move(name); t->frames_ = std::move(frames);
        if (t->frames_.empty()) t->frames_.push_back(Frame{});
        for (const auto &f : t->frames_) {
            Shape s;
            for (int i = 0; i < CELLS; ++i) {
                const float h = std::exp2((float(i) + 0.5f) / PER_OCTAVE) - 1; const int k = std::min(int(h), HARMONICS - 2); const float u = std::min(1.f, h - float(k));
                s.level[std::size_t(i)] = FLOOR * (1 - (float(f[std::size_t(k)]) * (1 - u) + float(f[std::size_t(k + 1)]) * u) / 255);
            }
            t->shapes_.push_back(finish(s));
        }
        return t;
    }
    // Two drawn curves: harmonics across on a log scale, level up, 60 dB from bottom to top.
    static std::shared_ptr<const WaveTable> drawn(const WarpShape &a, const WarpShape &b) {
        auto t = std::make_shared<WaveTable>(); t->name = "Drawn";
        for (const auto *w : {&a, &b}) { Shape s; for (int i = 0; i < CELLS; ++i) s.level[std::size_t(i)] = FLOOR * (1 - w->at((float(i) + 0.5f) / CELLS)); t->shapes_.push_back(finish(s)); }
        return t;
    }
    // From sound: `cycle` samples per frame. A sound that is not a wavetable is cut in slices all the same.
    static std::shared_ptr<const WaveTable> read(std::string name, const std::vector<float> &x, int cycle, bool isTable) {
        constexpr int N = 2048;
        const int whole = std::max(1, isTable ? int(x.size()) / cycle : int(x.size()) / 1024), n = std::min(whole, MOST);
        Fft fft(N); std::vector<Complex> z(N); std::vector<Frame> frames;
        for (int f = 0; f < n; ++f) {
            const int which = n > 1 ? int(std::int64_t(f) * (whole - 1) / (n - 1)) : 0; const double from = isTable ? double(which) * cycle : which * 1024.0, step = isTable ? double(cycle) / N : 1;
            for (int i = 0; i < N; ++i) {
                const double p = from + i * step; const auto k = std::size_t(p); const float u = float(p - double(k)), a = k < x.size() ? x[k] : 0.f, b = k + 1 < x.size() ? x[k + 1] : a;
                z[std::size_t(i)] = (a + u * (b - a)) * (isTable ? 1.f : 0.5f - 0.5f * float(std::cos(6.283185307179586 * i / N)));
            }
            fft.forward(z.data());
            std::array<float, HARMONICS> level{}; float top = 1e-9f;
            for (std::size_t k = 0; k < HARMONICS; ++k) top = std::max(top, level[k] = std::abs(z[k + 1]));
            Frame out{}; for (std::size_t k = 0; k < HARMONICS; ++k) out[k] = byte(20 * std::log10(level[k] / top + 1e-9f));
            frames.push_back(out);
        }
        return make(std::move(name), std::move(frames));
    }
    static std::uint8_t byte(float db) { return std::uint8_t(std::clamp(255 * (1 + db / 60), 0.f, 255.f) + 0.5f); }

    // Tables that need no file.
    static constexpr std::array<const char *, 6> BUILT_IN{"Vowels", "Low-pass", "Wandering peaks", "Pulse width", "Odd to even", "Crystal"};
    static std::shared_ptr<const WaveTable> builtIn(int which) {
        which = std::clamp(which, 0, int(BUILT_IN.size()) - 1);
        std::vector<Frame> frames;
        auto peak = [](double octaves, double width) { return 1 / (1 + octaves * octaves / (width * width)); };
        const int count = which == 0 ? 5 : which == 5 ? 9 : 33;
        for (int f = 0; f < count; ++f) {
            const double t = double(f) / (count - 1); std::array<double, HARMONICS> a{}; double top = 1e-9;
            for (int h = 1; h <= HARMONICS; ++h) {
                const double x = std::log2(double(h)); double v = 0;
                switch (which) {
                    case 0: { static constexpr double F[5][3] = {{730, 1090, 2440}, {530, 1840, 2480}, {270, 2290, 3010}, {570, 840, 2410}, {300, 870, 2240}}, G[3] = {1, 0.5, 0.25};      // a e i o u, for a fundamental near 30 Hz
                              v = 0.004; for (int k = 0; k < 3; ++k) v += G[k] * peak(x - std::log2(F[f][k] / 30), 0.09); break; }
                    case 1: { const double c = 0.5 + 7 * t, d = x - c; v = (d < 0 ? 1 : std::exp2(-4 * d)) + 1.5 * peak(d, 0.12); break; }
                    case 2: for (int k = 0; k < 4; ++k) v += peak(x - (4 + 3.6 * std::sin(6.283185 * (t * (k % 2 ? 1 : 0.5) + 0.27 * k))), 0.07); v += 0.003; break;
                    case 3: v = std::fabs(std::sin(3.14159265 * h * (0.5 - 0.47 * t))) / std::sqrt(double(h)); break;
                    case 4: v = (h % 2 ? 1 - t : t) / std::pow(double(h), 0.4) + (h == 1 ? 0.3 : 0); break;
                    default: { std::uint32_t r = std::uint32_t(f * 7919 + 13); v = 0.002; for (int k = 0; k < 7; ++k) { r = r * 1664525u + 1013904223u; const double at = 8.0 * double(r >> 8) / 16777216.0; r = r * 1664525u + 1013904223u; v += (0.3 + 0.7 * double(r >> 8) / 16777216.0) * peak(x - at, 0.03); } }
                }
                a[std::size_t(h - 1)] = v; top = std::max(top, v);
            }
            Frame out{}; for (std::size_t k = 0; k < a.size(); ++k) out[k] = byte(float(20 * std::log10(a[k] / top + 1e-9)));
            frames.push_back(out);
        }
        return make(BUILT_IN[std::size_t(which)], std::move(frames));
    }

    // Samples in one frame of a sound file. Wavetables made for synths say it in their header ("clm " and "<!>2048"); without it, a file
    // made of whole frames of 2048 is a table, a very short one is a single frame, and anything else is a sound (0).
    static int cycleOf(const char *file, std::size_t bytes, std::size_t samples) {
        static constexpr char MARK[] = {'c', 'l', 'm', ' '};
        const auto *end = file + bytes, *at = std::search(file, end, MARK, MARK + 4);
        if (end - at > 16 && at[8] == '<' && at[9] == '!' && at[10] == '>') { int n = 0; for (const char *c = at + 11; c < end && *c >= '0' && *c <= '9' && n < 100000; ++c) n = 10 * n + (*c - '0'); if (n >= 16 && n <= 65536) return n; }
        return samples > 0 && samples <= 4096 && samples % 2048 != 0 ? int(samples) : samples >= 2048 && samples % 2048 == 0 && samples <= MOST * 2048 ? 2048 : 0;
    }

    int frames() const { return int(shapes_.size()); }
    const std::vector<Frame> &data() const { return frames_; }   // empty for drawn curves

    // The shape at a position from 0 to 1.
    void at(float position, bool glide, Levels &out) const {
        const float p = std::clamp(position, 0.f, 1.f) * float(frames() - 1); const int i = std::min(int(p), std::max(0, frames() - 2)); const float t = p - float(i);
        const Shape &a = shapes_[std::size_t(i)], &b = shapes_[std::size_t(std::min(i + 1, frames() - 1))];
        if (t <= 0 || !glide) { for (std::size_t k = 0; k < out.size(); ++k) out[k] = a.level[k] + t * (b.level[k] - a.level[k]); return; }
        // Both shapes are piles of energy, cut into slices at the same heights; each slice travels from its place in one to its place in the other.
        std::array<float, CELLS> pile{}; std::size_t m = 0, n = 0; float q = 0, xa = 0, xb = 0;
        while (m < CELLS && n < CELLS) {
            const float next = std::min(a.sum[m + 1], b.sum[n + 1]), ya = std::min(float(m + 1), float(m) + (next - a.sum[m]) / (a.sum[m + 1] - a.sum[m])), yb = std::min(float(n + 1), float(n) + (next - b.sum[n]) / (b.sum[n + 1] - b.sum[n]));
            const float from = xa + t * (xb - xa), to = std::max(from + 1e-4f, ya + t * (yb - ya)), density = (next - q) / (to - from);
            for (int c = int(from); c < CELLS && float(c) < to; ++c) pile[std::size_t(c)] += density * (std::min(to, float(c + 1)) - std::max(from, float(c)));
            q = next; xa = ya; xb = yb;
            if (a.sum[m + 1] <= next) ++m;
            if (b.sum[n + 1] <= next) ++n;
        }
        const float mass = a.mass + t * (b.mass - a.mass);
        for (std::size_t k = 0; k < out.size(); ++k) out[k] = std::log(pile[k] + 1e-9f);
        for (std::size_t k = 0; k < out.size(); ++k) out[k] = std::max(FLOOR, out[k] + mass);
    }

private:
    struct Shape { Levels level{}; std::array<float, CELLS + 1> sum{}; float mass = 0; };      // sum: share of the energy below each cell
    static Shape finish(Shape s) {
        double all = 0; for (float l : s.level) all += std::exp(l);
        double sum = 0; for (std::size_t i = 0; i < CELLS; ++i) { sum += std::exp(s.level[i]) / all; s.sum[i + 1] = float(sum); }
        s.sum[CELLS] = 1; s.mass = float(std::log(all));
        return s;
    }
    std::vector<Frame> frames_;
    std::vector<Shape> shapes_;
};

// Reads a shape of the table at any harmonic number, or its mean between two of them.
class TableReader {
public:
    void set(const WaveTable::Levels &l) { level_ = l; float s = 0; for (std::size_t i = 0; i < l.size(); ++i) { sum_[i] = s; s += l[i]; } sum_[l.size()] = s; }
    static float cell(double harmonic) { return float(std::log2(std::max(harmonic, 1e-6))) * WaveTable::PER_OCTAVE; }
    float at(float x) const { const float p = std::clamp(x - 0.5f, 0.f, float(WaveTable::CELLS - 1)); const auto i = std::min(std::size_t(p), std::size_t(WaveTable::CELLS - 2)); return level_[i] + (p - float(i)) * (level_[i + 1] - level_[i]); }
    float mean(float a, float b) const {
        if (b - a < 1.5f || b <= 0 || a >= WaveTable::CELLS) return at(0.5f * (a + b));
        return (below(b) - below(a)) / (b - a);
    }
private:
    float below(float x) const {                                 // beyond the ends, the level of the end
        if (x <= 0) return x * level_.front();
        if (x >= WaveTable::CELLS) return sum_.back() + (x - WaveTable::CELLS) * level_.back();
        const auto i = std::size_t(x); return sum_[i] + (x - float(i)) * level_[i];
    }
    WaveTable::Levels level_{};
    std::array<float, WaveTable::CELLS + 1> sum_{};
};

struct TableSettings {
    static constexpr float LOWEST = -8, HIGHEST = 1, DEEPEST = 2;
    float position = 0;          // 0 = first frame, 1 = last
    float tune = -4;             // octaves from the distance between two teeth to harmonic 1; at 0 each tooth has the level of its own harmonic
    float depth = 1;             // 0 = flat, above 1 the peaks and the hollows are exaggerated
    bool glide = true;           // between two frames: peaks travel instead of fading
    float timeMs = 2, phaser = 0, mix = 1;                       // of the flanger, which the table follows
    bool operator==(const TableSettings &) const = default;
};

// What the table does to each frequency; used by the sound and by the display.
struct TableForm {
    FlangerForm teeth;                                           // only for the place in the teeth
    TableReader reader;
    double scale = 1;
    float depth = 1, gain = 0;                                   // gain: natural logarithm

    void set(const WaveTable &t, const TableSettings &s, double sampleRate, WaveTable::Levels &work) {
        teeth.split(float(std::clamp(s.timeMs, FlangerSettings::SHORTEST, FlangerSettings::LONGEST) * 0.001 * sampleRate), std::clamp(s.phaser, 0.f, 1.f));
        t.at(s.position, s.glide, work); reader.set(work);
        scale = std::exp2(-double(s.tune)); depth = s.depth;
        // Half of what the shape takes away from a sound with even octaves is given back.
        float power = 0; double before = cell(125.66370614 / sampleRate);
        for (int i = 1; i <= 64; ++i) { const double next = cell(std::min(3.1, 125.66370614 * std::exp2(9.965784 * i / 64) / sampleRate)); power += std::exp(2 * depth * reader.mean(float(before), float(next))); before = next; }
        gain = std::min(1.75f, -0.25f * std::log(power / 64 + 1e-9f));
    }
    double cell(double w) const { return TableReader::cell(teeth.turns(w) * scale); }                                 // w: radians per sample
    float at(double turns) const { return std::exp(gain + depth * reader.at(TableReader::cell(turns * scale))); }     // turns: place in the teeth
};

// Filters with the shape of the table, made anew every 1.3 ms. The sound is cut in overlapping pieces, each with its own filter;
// from one to the next the fade is straight, so that a steady movement leaves no trace of the steps.
class TableFilter {
public:
    void prepare(double sampleRate, int channels, int block) {
        ch_ = channels; Q_ = block; sr_ = sampleRate;
        H_ = 64 * (sampleRate < 60000 ? 1 : sampleRate < 120000 ? 2 : 4); N_ = 32 * H_; fft_ = Fft(std::size_t(N_));
        for (auto &v : in_) v.assign(std::size_t(2 * H_), 0.f);
        for (auto &v : out_) v.assign(std::size_t(N_), 0.f);
        z_.assign(std::size_t(N_), {}); h_.assign(std::size_t(N_), {}); work_.assign(std::size_t(N_), {}); window_.resize(std::size_t(2 * H_)); tail_.assign(std::size_t(N_), 0.f);
        for (int i = 0; i < 2 * H_; ++i) window_[std::size_t(i)] = 1 - std::fabs(float(i) / float(H_) - 1);
        const int length = N_ - 2 * H_, fade = length / 3;       // of the filters: what does not fit in one piece fades out
        for (int i = 0; i < length; ++i) tail_[std::size_t(i)] = (i < length - fade ? 1.f : 0.5f + 0.5f * float(std::cos(3.14159265 * (i - length + fade) / fade))) / float(N_) / float(N_);
        for (auto *v : {&edge_, &level_, &grow_, &turn_, &re_, &im_}) v->assign(std::size_t(N_ / 2 + 2), 0.f);
        cut_ = {-1, -1};
        at_ = fill_ = 0; first_ = true; made_ = nullptr;
    }
    int latency() const { return 2 * H_ - Q_; }
    void setTable(std::shared_ptr<const WaveTable> &t) { table_.swap(t); made_ = nullptr; }      // the old one goes back to the caller, so that the sound frees nothing

    // One block in place. `s`: settings of the sound coming in.
    void process(float *const *x, const TableSettings &s) {
        if (first_) next_ = s;
        for (int c = 0; c < ch_; ++c) std::copy(x[c], x[c] + Q_, in_[std::size_t(c)].begin() + H_ + fill_);
        if ((fill_ += Q_) == H_) {
            fill_ = 0;
            if (table_) shape(next_); else std::fill(h_.begin(), h_.end(), Complex(1.f / float(N_)));
            piece(); next_ = s;                                  // read now, the middle of the next piece
            for (auto &v : in_) std::copy(v.begin() + H_, v.end(), v.begin());
        }
        for (int c = 0; c < ch_; ++c) for (int i = 0; i < Q_; ++i) { float &v = out_[std::size_t(c)][std::size_t(at_ + i)]; x[c][i] = v; v = 0; }
        at_ = (at_ + Q_) & (N_ - 1); first_ = false;
    }

private:
    void piece() {
        std::fill(z_.begin(), z_.end(), Complex{});
        for (std::size_t i = 0; i < window_.size(); ++i) z_[i] = {window_[i] * in_[0][i], ch_ > 1 ? window_[i] * in_[1][i] : 0.f};
        fft_.forward(z_.data());
        for (std::size_t k = 0; k < z_.size(); ++k) { const float a = z_[k].real(), b = z_[k].imag(), c = h_[k].real(), d = h_[k].imag(); z_[k] = {a * c - b * d, a * d + b * c}; }
        fft_.inverse(z_.data());
        for (int i = 0; i < N_; ++i) { const auto to = std::size_t((at_ + i) & (N_ - 1)); out_[0][to] += z_[std::size_t(i)].real(); if (ch_ > 1) out_[1][to] += z_[std::size_t(i)].imag(); }
    }

    // The filter: the wanted level at each frequency, with the shortest possible answer (minimum phase).
    void shape(const TableSettings &s) {
        const int half = N_ / 2; constexpr int STEP = 8;
        if (made_ == table_.get() && s == asked_) return;
        made_ = table_.get(); asked_ = s;
        form_.set(*table_, s, sr_, levels_);
        const auto n = std::size_t(half);
        if (cut_ != std::array<float, 2>{s.timeMs, s.phaser}) {  // place in the table of the edges of every bin; the place in the teeth is worked out every eighth
            cut_ = {s.timeMs, s.phaser};
            const double bin = 6.283185307179586 / N_; auto turns = [&](double k) { return form_.teeth.turns(std::min(k * bin, 3.1415)); };
            double from = turns(0.5); edge_[0] = TableReader::cell(turns(0.25)); edge_[1] = TableReader::cell(from);
            for (int k = 1; k <= half; k += STEP) { const double to = turns(double(k + STEP) - 0.5); for (int i = 1; i <= STEP && k + i <= half + 1; ++i) edge_[std::size_t(k + i)] = TableReader::cell(from + (to - from) * i / STEP); from = to; }
        }
        const float shift = -s.tune * WaveTable::PER_OCTAVE, mix = std::clamp(s.mix, 0.f, 1.f), gain = form_.gain, depth = s.depth;
        for (std::size_t k = 0; k <= n; ++k) level_[k] = form_.reader.mean(edge_[k] + shift, edge_[k + 1] + shift);
        for (std::size_t k = 0; k <= n; ++k) level_[k] = gain + depth * level_[k];
        if (mix < 1) for (std::size_t k = 0; k <= n; ++k) level_[k] = std::log(1 - mix + mix * std::exp(level_[k]) + 1e-9f);
        for (std::size_t k = 0; k <= n; ++k) work_[k] = level_[k];
        for (int k = 1; k < half; ++k) work_[std::size_t(N_ - k)] = work_[std::size_t(k)];
        fft_.forward(work_.data());
        const float one = 1.f / float(N_);
        work_[0] = work_[0].real() * one; work_[std::size_t(half)] = work_[std::size_t(half)].real() * one;
        for (int i = 1; i < half; ++i) { work_[std::size_t(i)] = 2 * one * work_[std::size_t(i)].real(); work_[std::size_t(half + i)] = 0; }
        fft_.forward(work_.data());
        for (std::size_t k = 0; k <= n; ++k) { grow_[k] = work_[k].real(); turn_[k] = work_[k].imag(); }
        for (std::size_t k = 0; k <= n; ++k) grow_[k] = std::exp(grow_[k]);
        for (std::size_t k = 0; k <= n; ++k) re_[k] = std::cos(turn_[k]);
        for (std::size_t k = 0; k <= n; ++k) im_[k] = std::sin(turn_[k]);
        for (std::size_t k = 0; k <= n; ++k) h_[k] = {grow_[k] * re_[k], grow_[k] * im_[k]};
        for (std::size_t k = 1; k < n; ++k) h_[std::size_t(N_) - k] = std::conj(h_[k]);
        fft_.inverse(h_.data());
        for (std::size_t i = 0; i < h_.size(); ++i) h_[i] = h_[i].real() * tail_[i];
        fft_.forward(h_.data());
    }

    double sr_ = 48000;
    int ch_ = 2, Q_ = 16, H_ = 256, N_ = 2048, at_ = 0, fill_ = 0;
    bool first_ = true;
    Fft fft_;
    std::array<std::vector<float>, 2> in_, out_;
    std::vector<float> window_, tail_;
    std::vector<float> edge_, level_, grow_, turn_, re_, im_;    // one value per bin
    std::array<float, 2> cut_{};                                 // time and phaser the edges were made for
    std::vector<Complex> z_, h_, work_;
    std::shared_ptr<const WaveTable> table_;
    const WaveTable *made_ = nullptr;
    TableSettings asked_, next_;
    TableForm form_;
    WaveTable::Levels levels_{};
};

} // namespace undertow
