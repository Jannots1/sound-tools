#pragma once
// Common interface of the pitch-down engines, so that algorithms can be benchmarked and
// replaced without touching the rest of the system.
#include <memory>
#include <string>
#include <vector>
#include "core/AudioBuffer.h"
#include "core/ProcessingSettings.h"

namespace epe {

class IPitchEngine {
public:
    virtual ~IPitchEngine() = default;
    virtual std::string id() const = 0;            // short name used on the command line and in file names
    virtual std::string description() const = 0;
    virtual std::string library() const = 0;        // library and version, for benchmark reports
    // true: output lasts input duration x durationFactor (pitch shift). false: duration x ratio (varispeed).
    virtual bool preservesDuration() const = 0;
    // Offline processing of a whole buffer. Output is time-aligned with the input
    // (latency removed); for varispeed, output time = input time / pitch ratio.
    virtual std::string report() const { return {}; }   // what the last process() did, if of interest
    // Rough processing time, in seconds on a test machine; only used to share out the progress bar.
    virtual double estimatedSeconds(std::size_t frames, std::size_t channels, const PitchSettings &settings) const {
        return 0.45e-6 * double(frames * channels) / pitchRatio(settings.semitones);
    }
    virtual AudioBuffer process(const AudioBuffer &input, const PitchSettings &settings) = 0;
};

std::vector<std::string> engineIds();               // every engine built into this executable
std::unique_ptr<IPitchEngine> createEngine(const std::string &id);   // nullptr if unknown

} // namespace epe
