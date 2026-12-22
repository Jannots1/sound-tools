#pragma once
// Band-limited interpolation with a Kaiser-windowed sinc, in double precision.
// Used for varispeed (pitch and duration change together) and sample-rate conversion.
#include <cstddef>
#include <vector>
#include "core/Progress.h"

namespace epe {

struct ResamplerQuality {
    int zeroCrossings = 256;     // half-length of the kernel, in zero crossings of the sinc
    double beta = 12.0;          // Kaiser window (about -120 dB stop band)
    double cutoff = 0.985;       // centre of the transition band, relative to the lower Nyquist
    int tableResolution = 8192;  // kernel table points per input sample (linear interpolation)
};

// Reads x at positions t_n = n * step (in input samples), n = 0 .. outLength-1.
// step < 1 slows the signal down (varispeed down); step > 1 lowers the sample rate.
std::vector<double> resample(const std::vector<double> &x, double step, std::size_t outLength,
                             const ResamplerQuality &q = {}, const ProgressFn &progress = {});

} // namespace epe
