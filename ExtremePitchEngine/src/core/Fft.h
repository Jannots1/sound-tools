#pragma once
#include <complex>
#include <vector>

namespace epe {

// In-place forward transform; the size must be a power of two.
void fft(std::vector<std::complex<double>> &a);

// Zero-phase band filter on every channel. Edges are raised cosines on a log frequency axis,
// `width` octaves to each side, power-complementary: the band below and the band above the same
// edge add up to the original power. low = 0 or high = 0 leaves that side open. No time wrap-around.
std::vector<std::vector<double>> bandFilter(const std::vector<std::vector<double>> &x, double low, double high,
                                            double sampleRate, double width = 0.08);

// Applies a gain curve given in dB as a function of frequency (zero phase).
template <class DbOfHz>
void applyCurve(std::vector<std::vector<double>> &x, double sampleRate, DbOfHz &&curve);

} // namespace epe

#include "core/Fft.inl"
