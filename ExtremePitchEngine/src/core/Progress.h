#pragma once
// Progress of a long render, from 0 to 1. Only observes: it never changes the sound.
// The function may be called from several threads, and values may come slightly out of order.
#include <functional>
#include <utility>

namespace epe {

using ProgressFn = std::function<void(double)>;

// A job made of stages whose cost is known roughly in advance (any unit, here seconds on a test machine).
class Stages {
public:
    Stages(ProgressFn out, double total) : out_(std::move(out)), total_(total > 0 ? total : 1) {}
    // Ends the current stage and starts one of this cost; returns the progress function of the new stage.
    ProgressFn next(double cost) {
        done_ += current_; current_ = cost;
        if (!out_) return {};
        report(out_, done_ / total_);
        return [out = out_, from = done_ / total_, part = cost / total_](double f) { report(out, from + part * f); };
    }
private:
    static void report(const ProgressFn &out, double f) { out(f < 0 ? 0 : f > 1 ? 1 : f); }
    ProgressFn out_;
    double total_, done_ = 0, current_ = 0;
};

} // namespace epe
