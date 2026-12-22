#pragma once
// Level measurements used for level-matched listening.
#include "core/AudioBuffer.h"

namespace epe {

// K-weighted loudness (ITU-R BS.1770 filters, 400 ms blocks, 100 ms hop) averaged over the blocks
// within 20 dB of the loudest block. Unlike BS.1770 gating (absolute -70 LUFS gate, relative gate
// at -10 LU below the mean), it does not depend on the noise floor, which matters for short SFX.
double activeLoudness(const AudioBuffer &b);
// Standard BS.1770-4 integrated loudness (for reference only).
double integratedLoudness(const AudioBuffer &b);
double peakDbfs(const AudioBuffer &b);
// Pearson correlation between channels 0 and 1 (1 for mono).
double stereoCorrelation(const AudioBuffer &b);

} // namespace epe
