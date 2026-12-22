#include "core/Fft.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numbers>

namespace epe {

void fft(std::vector<std::complex<double>> &a) {   // in-place radix-2
    const std::size_t n = a.size();
    static std::vector<std::complex<double>> tables[48];   // twiddles, one table per stage, shared by all threads
    static std::once_flag built[48];
    int stages = 0;
    while ((std::size_t(1) << stages) < n) ++stages;
    for (int t = 1; t <= stages; ++t)
        std::call_once(built[t], [t] {
            const std::size_t len = std::size_t(1) << t;
            tables[t].resize(len / 2);
            for (std::size_t k = 0; k < len / 2; ++k) tables[t][k] = std::polar(1.0, -2 * std::numbers::pi * double(k) / double(len));
        });
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    int stage = 1;
    for (std::size_t len = 2; len <= n; len <<= 1, ++stage) {
        const std::complex<double> *tw = tables[stage].data();
        for (std::size_t i = 0; i < n; i += len) {
            for (std::size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * tw[k];
                a[i + k] = u + v; a[i + k + len / 2] = u - v;
            }
        }
    }
}

std::vector<std::vector<double>> bandFilter(const std::vector<std::vector<double>> &x, double low, double high,
                                            double sampleRate, double width) {
    auto y = x;
    auto rise = [&](double f, double edge) {
        return std::sin(0.5 * std::numbers::pi * std::clamp(std::log2(std::max(f, 1e-9) / edge) / (2 * width) + 0.5, 0.0, 1.0));
    };
    filterSpectrum(y, sampleRate, [&](double f) {
        double g = low > 0 ? rise(f, low) : 1.0;
        if (high > 0 && high < sampleRate / 2) { const double r = rise(f, high); g *= std::sqrt(std::max(0.0, 1.0 - r * r)); }
        return g;
    });
    return y;
}

} // namespace epe
