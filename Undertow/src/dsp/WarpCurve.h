#pragma once
// The curve of the warp: input frequency across, output frequency up, both on a log scale (0 = 20 Hz, 1 = 20 kHz).
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace undertow {

constexpr float WARP_LOW = 20.f, WARP_OCTAVES = 9.965784f;      // 20 Hz to 20 kHz

struct WarpPoint { float x = 0, y = 0, bend = 0; };              // bend: bulge of the line that leaves the point

struct WarpShape {
    std::vector<WarpPoint> points{{0, 0, 0}, {1, 1, 0}};         // always sorted, from x = 0 to x = 1

    std::size_t segment(float x) const {
        std::size_t i = 0;
        while (i + 2 < points.size() && x >= points[i + 1].x) ++i;
        return i;
    }
    float at(float x) const {
        const WarpPoint &a = points[segment(x)], &b = points[segment(x) + 1];
        const float t = b.x > a.x ? std::clamp((x - a.x) / (b.x - a.x), 0.f, 1.f) : 1.f;
        return std::clamp(a.y + (b.y - a.y) * t + 4 * a.bend * t * (1 - t), 0.f, 1.f);
    }
    std::string text() const {                                   // "x y bend; x y bend; ...", the same on every system
        std::string s;
        for (const auto &p : points) {
            if (!s.empty()) s += "; ";
            for (float v : {p.x, p.y, p.bend}) { char b[32]; s.append(b, std::to_chars(b, b + sizeof b, v).ptr); s += ' '; }
            s.pop_back();
        }
        return s;
    }
    static WarpShape from(const std::string &s) {                // anything unreadable gives the straight line
        WarpShape w; std::vector<WarpPoint> v;
        for (std::size_t i = 0; i < s.size();) {
            const auto e = std::min(s.find(';', i), s.size());
            float n[3]{}; int got = 0;
            for (const char *c = s.data() + i, *stop = s.data() + e; got < 3; ++got) {
                while (c < stop && *c == ' ') ++c;
                const auto [next, bad] = std::from_chars(c, stop, n[got]);
                if (bad != std::errc() || !std::isfinite(n[got])) break;
                c = next;
            }
            if (got == 3) v.push_back({std::clamp(n[0], 0.f, 1.f), std::clamp(n[1], 0.f, 1.f), std::clamp(n[2], -1.f, 1.f)});
            i = e + 1;
        }
        if (v.size() < 2) return w;
        std::stable_sort(v.begin(), v.end(), [](const WarpPoint &a, const WarpPoint &b) { return a.x < b.x; });
        v.front().x = 0; v.back().x = 1;
        w.points = std::move(v);
        return w;
    }
};

struct WarpTable {                                               // the same curve, ready for the sound: octaves to add
    static constexpr int SIZE = 1024;
    std::array<float, SIZE + 1> shift{};
    bool flat = true;
    WarpTable() = default;
    explicit WarpTable(const WarpShape &w) {
        for (int i = 0; i <= SIZE; ++i) {
            const float x = float(i) / SIZE;
            shift[std::size_t(i)] = (w.at(x) - x) * WARP_OCTAVES;
            if (std::fabs(shift[std::size_t(i)]) > 1e-4f) flat = false;
        }
    }
    float at(float x) const {                                    // beyond the ends, the shift of the end
        const float p = std::clamp(x, 0.f, 1.f) * SIZE; const int i = std::min(int(p), SIZE - 1); const float t = p - float(i);
        return shift[std::size_t(i)] * (1 - t) + shift[std::size_t(i + 1)] * t;
    }
};

} // namespace undertow
