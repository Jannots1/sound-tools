#include "analysis/Onset.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace epe {

double firstOnsetSeconds(const AudioBuffer &b, double dbBelowPeak) {
    const std::size_t n = b.numFrames();
    const std::size_t w = std::max<std::size_t>(1, static_cast<std::size_t>(0.0005 * b.sampleRate));
    if (n < w) return 0.0;
    std::vector<double> e;
    for (std::size_t i = 0; i + w <= n; i += w) {
        double s = 0;
        for (const auto &c : b.channels) for (std::size_t k = i; k < i + w; ++k) s += c[k] * c[k];
        e.push_back(s);
    }
    const double top = *std::max_element(e.begin(), e.end());
    const double thr = top * std::pow(10.0, -dbBelowPeak / 10.0);
    for (std::size_t i = 0; i < e.size(); ++i)
        if (e[i] >= thr && e[i] > 0) return double(i * w) / b.sampleRate;
    return 0.0;
}

} // namespace epe
