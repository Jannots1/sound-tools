#include "analysis/Bandwidth.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <numeric>
#include <vector>
#include "core/Fft.h"
#include "core/Parallel.h"

namespace epe {

double realBandwidthHz(const AudioBuffer &s) {
    const double sr = s.sampleRate, limit = 0.46 * sr;
    const std::size_t N = sr > 100000 ? 4096 : 2048, n = s.numFrames();
    if (!n) return limit;
    std::vector<double> edge{8000, 18000};                       // zone 0: the audible reference
    for (double f = 10000; f * 1.1 < limit; f *= 1.1) { edge.push_back(f); edge.push_back(f * 1.1); }
    const std::size_t zones = edge.size() / 2, all = (n + N / 2 - 1) / (N / 2);
    const std::size_t skip = std::max<std::size_t>(1, all / 6000), frames = (all + skip - 1) / skip;
    std::vector<double> P(frames * zones, 0.0);
    parallelFor(frames, 32, [&](std::size_t from, std::size_t to) {
        std::vector<std::complex<double>> z(N);
        for (std::size_t t = from; t < to; ++t)
            for (const auto &c : s.channels) {
                const std::size_t a = t * skip * (N / 2);
                for (std::size_t i = 0; i < N; ++i) {
                    const double w = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * double(i) / double(N));
                    z[i] = a + i < n ? c[a + i] * w : 0.0;
                }
                fft(z);
                for (std::size_t b = 0; b < zones; ++b) {
                    double e = 0; int m = 0;
                    for (std::size_t k = std::size_t(std::ceil(edge[2 * b] * double(N) / sr)); double(k) * sr / double(N) < edge[2 * b + 1]; ++k, ++m) e += std::norm(z[k]);
                    P[t * zones + b] += e / std::max(1, m);
                }
            }
    });
    std::vector<std::size_t> order(frames);
    std::iota(order.begin(), order.end(), std::size_t(0));
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return P[a * zones] < P[b * zones]; });
    const std::size_t quiet = std::max<std::size_t>(1, frames / 5), loud = std::max<std::size_t>(1, frames / 20);
    std::vector<double> level(zones), rise(zones);               // dB: loud moments; loud over quiet moments
    for (std::size_t b = 0; b < zones; ++b) {
        double L = 0, Q = 0;
        for (std::size_t i = 0; i < quiet; ++i) Q += P[order[i] * zones + b] / double(quiet);
        for (std::size_t i = frames - loud; i < frames; ++i) L += P[order[i] * zones + b] / double(loud);
        level[b] = 10 * std::log10(L + 1e-30);
        rise[b] = 10 * std::log10((L + 1e-30) / (Q + 1e-30));
    }
    const double enough = std::clamp(0.5 * rise[0], 1.5, 10.0);
    for (std::size_t b = 1; b < zones; ++b) {
        const double before = std::max(level[b - 1], b > 2 ? level[b - 2] : level[b - 1]);
        if (b > 1 && before - level[b] > 30) return edge[2 * (b - 1)];   // the cut is somewhere in the zone before
        if (rise[b] < enough) return edge[2 * b];
    }
    return limit;
}

} // namespace epe
