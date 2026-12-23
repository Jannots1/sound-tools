#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace undertow {

struct Attack { std::int64_t position = -1; float strength = 0; };

// Attacks: the high frequencies rise clearly within 2 ms, compared with the 12 ms before.
struct AttackDetector {
    static constexpr int MAXCH = 2;
    static constexpr double PI = 3.14159265358979323846;

    void prepare(double sr, int q) {
        q_ = q;
        a1_ = float(std::exp(-2 * PI * 800 / sr)); a2_ = float(std::exp(-2 * PI * 4000 / sr));
        const double perSecond = sr / q;
        after_ = std::max(2, int(0.002 * perSecond)); before_ = int(0.012 * perSecond); guard_ = int(0.003 * perSecond);
        slow_ = float(3.0 / perSecond);
        e_.fill(1e-14f); r_.fill(0);
        x1_.fill(0); y1_.fill(0); y2_.fill(0); x2_.fill(0);
        t_ = 0; floor_ = -60; top_ = -60;
    }
    Attack push(const float *const *in, int ch, std::int64_t at) {
        float e = 1e-14f;
        for (int c = 0; c < ch; ++c) {
            auto C = std::size_t(c);
            for (int i = 0; i < q_; ++i) {
                const float x = in[c][i], y = a1_ * (y1_[C] + x - x1_[C]);
                x1_[C] = x; y1_[C] = y;
                const float z = a2_ * (y2_[C] + y - x2_[C]);
                x2_[C] = y; y2_[C] = z;
                e += z * z;
            }
            if (std::fabs(y1_[C]) < 1e-20f) y1_[C] = 0;
            if (std::fabs(y2_[C]) < 1e-20f) y2_[C] = 0;
        }
        e /= float(q_);
        const float level = 10 * std::log10(e);
        floor_ = level < floor_ ? level : std::min(floor_ + slow_, level);
        e = std::max(e, 2.f * std::pow(10.f, floor_ / 10));
        e_[std::size_t(t_) & 255] = e;
        const int k = t_ - after_ + 1;                       // frame being judged
        auto mean = [&](int a, int b) { float s = 0; for (int i = a; i < b; ++i) s += e_[std::size_t(i) & 255]; return 10 * std::log10(s / float(b - a)); };
        float rise = 0;
        if (k > before_) {
            const float loud = mean(k, k + after_);
            top_ = std::max(top_ - slow_, loud);
            rise = (loud - mean(k - before_, k)) * std::clamp(1 + (loud - top_) / 40, 0.f, 1.f);
        }
        r_[std::size_t(k) & 255] = rise;
        Attack found;
        const int j = k - guard_;                            // is frame j the peak of its surroundings?
        if (j > before_ + guard_) {
            const float v = r_[std::size_t(j) & 255];
            bool peak = v >= 4;
            for (int i = j - guard_; peak && i <= j + guard_; ++i) if (i != j && (r_[std::size_t(i) & 255] > v || (r_[std::size_t(i) & 255] == v && i < j))) peak = false;
            if (peak) found = {at - std::int64_t(t_ - j) * q_, v};
        }
        if (++t_ > (1 << 30)) t_ -= 1 << 29;
        return found;
    }
    int q_ = 16, after_ = 6, before_ = 36, guard_ = 9, t_ = 0;
    float a1_ = 0, a2_ = 0, slow_ = 0, floor_ = 0, top_ = 0;
    std::array<float, 256> e_{}, r_{};
    std::array<float, MAXCH> x1_{}, y1_{}, x2_{}, y2_{};
};

} // namespace undertow
