#pragma once
#include "core/AudioBuffer.h"

namespace epe {

// Highest frequency at which the recording still contains the sound itself, and not only the noise of
// the microphone and converter or an empty band. For files above 48 kHz.
//
// The spectrum is compared between the loudest and the quietest moments, zone by zone (1/7 octave):
// real content rises with the sound, noise does not. A sudden drop marks a file that was converted
// from a lower sample rate.
double realBandwidthHz(const AudioBuffer &source);

} // namespace epe
