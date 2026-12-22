#include <algorithm>
#include <cmath>

namespace epe {

// Multiplies the spectrum of real channels by a real gain(Hz), two channels per transform.
template <class GainOfHz>
void filterSpectrum(std::vector<std::vector<double>> &x, double sampleRate, GainOfHz &&gain) {
    if (x.empty() || x[0].empty()) return;
    const std::size_t len = x[0].size();
    std::size_t n = 1;
    while (n < len + std::min<std::size_t>(len / 2 + 2048, 48000)) n <<= 1;
    std::vector<double> g(n / 2 + 1);
    for (std::size_t k = 0; k <= n / 2; ++k) g[k] = gain(double(k) * sampleRate / double(n)) / double(n);
    std::vector<std::complex<double>> z(n);
    for (std::size_t c = 0; c < x.size(); c += 2) {
        const bool two = c + 1 < x.size();
        for (std::size_t i = 0; i < n; ++i) z[i] = i < len ? std::complex<double>(x[c][i], two ? x[c + 1][i] : 0.0) : 0.0;
        fft(z);
        for (std::size_t k = 0; k < n; ++k) z[k] = std::conj(z[k]) * g[std::min(k, n - k)];   // inverse through conjugation
        fft(z);
        for (std::size_t i = 0; i < len; ++i) {
            x[c][i] = z[i].real();
            if (two) x[c + 1][i] = -z[i].imag();
        }
    }
}

template <class DbOfHz>
void applyCurve(std::vector<std::vector<double>> &x, double sampleRate, DbOfHz &&curve) {
    filterSpectrum(x, sampleRate, [&](double f) { return std::pow(10.0, curve(f) / 20.0); });
}

} // namespace epe
