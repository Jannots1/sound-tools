#include "core/Fft.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numbers>
#include "core/Parallel.h"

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
    // Swap each index with its mirror image in binary.
    parallelFor(n, std::size_t(1) << 16, [&](std::size_t from, std::size_t to) {
        std::size_t j = 0;
        for (std::size_t bit = 1, r = n >> 1; bit < n; bit <<= 1, r >>= 1) if (from & bit) j |= r;
        for (std::size_t i = from; i < to; ++i) {
            if (i < j) std::swap(a[i], a[j]);
            std::size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
        }
    });
    auto butterflies = [&](std::size_t start, std::size_t half, const std::complex<double> *tw, std::size_t from, std::size_t to) {
        for (std::size_t k = from; k < to; ++k) {
            const auto u = a[start + k], v = a[start + k + half] * tw[k];
            a[start + k] = u + v; a[start + k + half] = u - v;
        }
    };
    // Same operations as the textbook loop, in an order that suits the processor cache: the first
    // stages block by block, then the long ones, each spread over the cores.
    const int inner = std::min(stages, 14);
    const std::size_t block = std::size_t(1) << inner;
    parallelFor(n / block, 4, [&](std::size_t from, std::size_t to) {
        for (std::size_t b = from; b < to; ++b)
            for (int t = 1; t <= inner; ++t) {
                const std::size_t half = std::size_t(1) << (t - 1);
                for (std::size_t i = b * block; i < (b + 1) * block; i += 2 * half) butterflies(i, half, tables[t].data(), 0, half);
            }
    });
    for (int t = inner + 1; t <= stages; ++t) {
        const std::size_t half = std::size_t(1) << (t - 1), slice = std::size_t(1) << 13;      // slices of a half
        parallelFor(n / 2 / slice, 4, [&](std::size_t from, std::size_t to) {
            for (std::size_t q = from; q < to; ++q) {
                const std::size_t p = q * slice, group = p / half, k = p % half;
                butterflies(group * 2 * half, half, tables[t].data(), k, k + slice);
            }
        });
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
