#include "analysis/Loudness.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace epe {
namespace {

struct Biquad {
    double b0, b1, b2, a1, a2;
    void run(std::vector<double> &x) const {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (double &v : x) {
            const double y = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = v; y2 = y1; y1 = y; v = y;
        }
    }
};

// K-weighting for any sample rate: analog prototype + bilinear transform (as in libebur128),
// which reproduces the ITU-R BS.1770 coefficients exactly at 48 kHz.
std::vector<Biquad> kWeighting(double fs) {
    const double pi = std::numbers::pi;
    std::vector<Biquad> f;
    {   // high shelf, about +4 dB above 2 kHz
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan(pi * f0 / fs), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        f.push_back({(Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0,
                     2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0});
    }
    {   // high pass, 38 Hz
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan(pi * f0 / fs), a0 = 1.0 + K / Q + K * K;
        f.push_back({1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0});
    }
    return f;
}

std::vector<double> blockPowers(const AudioBuffer &b) {
    const std::size_t n = b.numFrames();
    const std::size_t len = static_cast<std::size_t>(0.4 * b.sampleRate), hop = static_cast<std::size_t>(0.1 * b.sampleRate);
    const auto filters = kWeighting(b.sampleRate);
    std::vector<std::vector<double>> sq;
    for (std::size_t c = 0; c < std::min<std::size_t>(b.numChannels(), 2); ++c) {
        auto x = b.channels[c];
        for (const auto &f : filters) f.run(x);
        for (double &v : x) v *= v;
        sq.push_back(std::move(x));
    }
    std::vector<double> powers;
    if (n < len) {
        double s = 0;
        for (const auto &x : sq) for (double v : x) s += v;
        powers.push_back(n ? s / double(n) : 0.0);
        return powers;
    }
    std::vector<double> cum(n + 1, 0.0);   // cumulative sum over channels
    for (std::size_t i = 0; i < n; ++i) {
        double s = 0;
        for (const auto &x : sq) s += x[i];
        cum[i + 1] = cum[i] + s;
    }
    for (std::size_t i = 0; i + len <= n; i += hop) powers.push_back((cum[i + len] - cum[i]) / double(len));
    return powers;
}

double toLufs(double p) { return -0.691 + 10.0 * std::log10(p + 1e-30); }

} // namespace

double activeLoudness(const AudioBuffer &b) {
    const auto p = blockPowers(b);
    const double top = *std::max_element(p.begin(), p.end());
    double s = 0; std::size_t k = 0;
    for (double v : p) if (v >= top * 0.01) { s += v; ++k; }   // within 20 dB of the loudest block
    return toLufs(k ? s / double(k) : 0.0);
}

double integratedLoudness(const AudioBuffer &b) {
    const auto p = blockPowers(b);
    double s = 0; std::size_t k = 0;
    for (double v : p) if (toLufs(v) > -70.0) { s += v; ++k; }
    if (!k) return -70.0;
    const double rel = toLufs(s / double(k)) - 10.0;
    double s2 = 0; std::size_t k2 = 0;
    for (double v : p) if (toLufs(v) > -70.0 && toLufs(v) > rel) { s2 += v; ++k2; }
    return toLufs(k2 ? s2 / double(k2) : s / double(k));
}

double peakDbfs(const AudioBuffer &b) {
    double m = 0;
    for (const auto &c : b.channels) for (double v : c) m = std::max(m, std::fabs(v));
    return 20.0 * std::log10(m + 1e-30);
}

double stereoCorrelation(const AudioBuffer &b) {
    if (b.numChannels() < 2) return 1.0;
    const auto &l = b.channels[0], &r = b.channels[1];
    double ml = 0, mr = 0;
    for (std::size_t i = 0; i < l.size(); ++i) { ml += l[i]; mr += r[i]; }
    ml /= double(l.size()); mr /= double(r.size());
    double sll = 0, srr = 0, slr = 0;
    for (std::size_t i = 0; i < l.size(); ++i) {
        const double a = l[i] - ml, c = r[i] - mr;
        sll += a * a; srr += c * c; slr += a * c;
    }
    return (sll > 0 && srr > 0) ? slr / std::sqrt(sll * srr) : 1.0;
}

} // namespace epe
