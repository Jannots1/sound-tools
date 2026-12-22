#include "pitch/Resampler.h"

#include <atomic>
#include "core/Parallel.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace epe {
namespace {

double besselI0(double x) {
    double sum = 1.0, term = 1.0, k = 1.0;
    const double h = x * x / 4.0;
    while (term > 1e-20 * sum) {
        term *= h / (k * k);
        sum += term;
        k += 1.0;
    }
    return sum;
}

} // namespace

std::vector<double> resample(const std::vector<double> &x, double step, std::size_t outLength,
                             const ResamplerQuality &q, const ProgressFn &progress) {
    std::vector<double> y(outLength, 0.0);
    if (x.empty() || outLength == 0) return y;
    const double pi = std::numbers::pi;
    // Cutoff in cycles per input sample (Nyquist = 0.5); lowered when the rate goes down.
    const double fc = 0.5 * q.cutoff * std::min(1.0, 1.0 / step);
    const double halfLength = q.zeroCrossings / (2.0 * fc);   // in input samples
    const int res = q.tableResolution;
    const std::size_t tableSize = static_cast<std::size_t>(std::ceil(halfLength * res)) + 2;
    std::vector<double> table(tableSize);
    const double i0b = besselI0(q.beta);
    parallelFor(tableSize, 4096, [&](std::size_t from, std::size_t to) {
    for (std::size_t i = from; i < to; ++i) {
        const double u = double(i) / res;
        const double v = u / halfLength;
        const double w = v < 1.0 ? besselI0(q.beta * std::sqrt(1.0 - v * v)) / i0b : 0.0;
        const double s = u == 0.0 ? 1.0 : std::sin(2.0 * pi * fc * u) / (2.0 * pi * fc * u);
        table[i] = 2.0 * fc * s * w;   // unit gain at DC
    }
    });
    auto kernel = [&](double u) {
        u = std::fabs(u) * res;
        const std::size_t i = static_cast<std::size_t>(u);
        if (i + 1 >= tableSize) return 0.0;
        const double f = u - double(i);
        return table[i] + f * (table[i + 1] - table[i]);
    };
    const long long n = static_cast<long long>(x.size());
    const long long reach = static_cast<long long>(std::ceil(halfLength));
    // Whole-number slow-down (exactly -12, -24, -36, -48 st): only 1/step different phases exist, so
    // their kernels are computed once. Same coefficients and same order: the output is bit-identical.
    const double inv = std::round(1.0 / step);
    const bool whole = inv >= 1 && inv <= 64 && inv * step == 1.0;
    const std::size_t phases = whole ? static_cast<std::size_t>(inv) : 0, width = static_cast<std::size_t>(2 * reach + 2);
    std::vector<double> bank(phases * width);
    parallelFor(phases, 1, [&](std::size_t from, std::size_t to) {
        for (std::size_t p = from; p < to; ++p)
            for (std::size_t i = 0; i < width; ++i)
                bank[p * width + i] = kernel(double(p) * step - (double(i) - double(reach)));
    });
    std::atomic<std::size_t> done{0};
    parallelFor(outLength, 4096, [&](std::size_t from, std::size_t to) {
    for (std::size_t m = from; m < to; ++m) {
        if (progress && (m & 0x3fff) == 0x3fff) progress(double(done += 0x4000) / double(outLength));
        const double t = double(m) * step;
        const long long centre = static_cast<long long>(std::floor(t));
        const long long k0 = std::max(0LL, centre - reach);
        const long long k1 = std::min(n - 1, centre + reach + 1);
        double acc = 0.0;
        if (whole) {
            const double *h = &bank[(m % phases) * width];
            const long long first = centre - reach;
            for (long long k = k0; k <= k1; ++k) acc += x[static_cast<std::size_t>(k)] * h[k - first];
        } else {
            for (long long k = k0; k <= k1; ++k) acc += x[static_cast<std::size_t>(k)] * kernel(t - double(k));
        }
        y[m] = acc;
    }
    });
    return y;
}

} // namespace epe
