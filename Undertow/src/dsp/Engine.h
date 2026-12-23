#pragma once
// The whole signal path, free of any plug-in framework: pitch, warp, flanger and filter in any order, in series or side by side, then output level.
// Modulators listen to the sound coming in and move the settings.
// Settings travel with the sound: a move of the automation is heard on the sound it was drawn on.
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include "dsp/Flanger.h"
#include "dsp/LadderFilter.h"
#include "dsp/Modulators.h"
#include "dsp/PitchShifter.h"
#include "dsp/Route.h"
#include "dsp/SpectralWarp.h"
#include "dsp/WaveTable.h"

namespace undertow {

constexpr float LOWEST_LEVEL = -60, HIGHEST_LEVEL = 12;
constexpr std::array<int, MODULES> LEVEL_TARGETS{TO_PITCH_LEVEL, TO_WARP_LEVEL, TO_FILTER_LEVEL, TO_FLANGER_LEVEL};

struct Settings {
    bool pitchOn = true;
    float semitones = 0, glideMs = 0, pitchMix = 1;
    WarpSettings warp;
    bool filterOn = true;
    LadderSettings filter;
    FlangerSettings flanger;
    TableSettings table;                                         // its time, phaser and mix are those of the flanger
    float outputDb = 0;
    std::array<float, MODULES> levelDb{};                        // of each module, LOWEST_LEVEL = silent
    ModSettings mod;

    // Moves the settings; by[target] = 1 is the whole range. The pitch is moved later, after the glide.
    void move(const std::array<float, TARGETS> &by) {
        auto part = [&](float &v, int t) { v = std::clamp(v + by[std::size_t(t)], 0.f, 1.f); };
        part(pitchMix, TO_PITCH_MIX); part(warp.amount, TO_WARP_AMOUNT); part(warp.morph, TO_WARP_MORPH); part(warp.blur, TO_WARP_BLUR); part(filter.resonance, TO_RESONANCE);
        part(flanger.phaser, TO_FLANGER_PHASER); part(flanger.morph, TO_FLANGER_MORPH); part(flanger.mix, TO_FLANGER_MIX);
        if (by[TO_FLANGER_TIME] != 0) flanger.timeMs = std::clamp(flanger.timeMs * std::exp2(by[TO_FLANGER_TIME] * FlangerSettings::SPREAD), FlangerSettings::SHORTEST, FlangerSettings::LONGEST);
        flanger.feedback = std::clamp(flanger.feedback + 2 * by[TO_FLANGER_FEEDBACK], -1.f, 1.f); flanger.spin = std::clamp(flanger.spin + 2 * by[TO_FLANGER_SPIN], -1.f, 1.f);
        part(table.position, TO_TABLE_POSITION);
        table.tune = std::clamp(table.tune + (TableSettings::HIGHEST - TableSettings::LOWEST) * by[TO_TABLE_TUNE], TableSettings::LOWEST, TableSettings::HIGHEST); table.depth = std::clamp(table.depth + TableSettings::DEEPEST * by[TO_TABLE_AMOUNT], 0.f, TableSettings::DEEPEST);
        warp.follow = std::clamp(warp.follow + 2 * by[TO_WARP_FOLLOW], -1.f, 1.f);
        if (by[TO_CUTOFF] != 0) filter.cutoffHz = std::clamp(filter.cutoffHz * std::exp2(by[TO_CUTOFF] * 9.965784f), 20.f, 20000.f);
        filter.driveDb = std::clamp(filter.driveDb + 24 * by[TO_DRIVE], 0.f, 24.f);
        outputDb = std::clamp(outputDb + 48 * by[TO_OUTPUT], -24.f, 24.f);
        for (std::size_t m = 0; m < MODULES; ++m) levelDb[m] = std::clamp(levelDb[m] + (HIGHEST_LEVEL - LOWEST_LEVEL) * by[std::size_t(LEVEL_TARGETS[m])], LOWEST_LEVEL, HIGHEST_LEVEL);
    }
};

// What the sound goes through. Only this decides the latency; a module that is left out costs nothing.
struct Path {
    bool pitch = true, warp = true, flanger = false;
    bool table = false;                                          // the wavetable of the flanger
    bool followers = true;                                       // a follower moves something: the sound is known in advance for it
    bool quick = false;                                          // about half the latency, less precise lows
    int shape = 0, order = 0;                                    // indexes in ROUTES and ORDERS, see Route.h
    bool operator==(const Path &) const = default;
};

class Engine {
public:
    // `soft`: the sound comes in with a short fade, for changes made while it plays.
    void prepare(double sampleRate, int channels, Path path = {}, bool soft = false) {
        path_ = path; soft_ = soft ? 1.f : 0.f;
        ch_ = std::clamp(channels, 1, 2);
        Q_ = 16 * (sampleRate < 60000 ? 1 : sampleRate < 120000 ? 2 : 4);
        if (path.pitch) pitch_.prepare(sampleRate, ch_, path.quick ? PitchShifter::quick() : PitchShifter::Reach{});
        if (path.warp) warp_.prepare(sampleRate, ch_, path.quick); else warp_.rest();
        filter_.prepare(sampleRate, ch_);
        if (path.flanger) flanger_.prepare(sampleRate, ch_);
        if (path.flanger && path.table) table_.prepare(sampleRate, ch_, Q_);
        ticksPerSecond_ = sampleRate / Q_;
        mods_.prepare(sampleRate, ch_, Q_);
        sampleRate_ = sampleRate; busy_ = quiet_ = 0;
        early_ = path.followers ? mods_.lag() : 0;
        lag_ = {path.pitch ? pitch_.latency() / Q_ : 0, path.warp ? warp_.latency() / Q_ : 0, (filter_.latency() + Q_ - 1) / Q_, path.flanger && path.table ? table_.latency() / Q_ : 0};
        round_.prepare(ch_, lag_[FILTER_MODULE] * Q_ - filter_.latency(), Q_);
        plain_.prepare(ch_, filter_.latency(), Q_); dry_.prepare(ch_, lag_[PITCH_MODULE] * Q_, Q_);

        // Where each module stands in time. Shorter branches wait before their first module, so that all meet again in time.
        route_ = Route::make(path.shape, path.order, {path.pitch, path.warp, true, path.flanger});
        at_ = {}; total_ = length(route_.root); settle(route_.root, 0);
        // The followers know what they answer a little late: if a module needs it sooner, the sound waits.
        int lead = 0;
        if (path.followers) { if (path.warp) lead = std::max(lead, early_ - warp_.frameLag() - at_[WARP_MODULE]); lead = std::max(lead, early_ + blocks(0.008) - at_[FILTER_MODULE]); if (path.flanger) lead = std::max(lead, early_ + blocks(Flanger::SMOOTHING) - at_[FLANGER_MODULE]); }
        lead_.prepare(ch_, lead * Q_, Q_); total_ += lead; for (auto &at : at_) at += lead;

        asked_.assign(std::size_t(total_ + early_ + blocks(0.012) + 1), {});
        settings_.assign(asked_.size(), {}); moves_.assign(asked_.size(), {});
        for (auto *set : {&in_, &out_, &work_, &sum_[0], &sum_[1], &branch_[0], &branch_[1]}) for (auto &v : *set) v.assign(std::size_t(Q_), 0.f);
        fill_ = 0; tick_ = 0; first_ = true;
    }
    // What the modulators do to the sound being heard now, for the display.
    std::array<std::atomic<float>, SOURCES> shownSource{};
    std::array<std::atomic<float>, TARGETS> shownMove{};
    const Modulators &modulators() const { return mods_; }
    void setSends(const Sends &s) { sends_ = s; }

    int latency() const { return Q_ + total_ * Q_; }
    const Path &path() const { return path_; }
    void setCurves(const WarpTable &a, const WarpTable &b) { warp_.setCurves(a, b); }
    const SpectralWarp &warp() const { return warp_; }
    void setTeeth(const ToothTable &a, const ToothTable &b) { flanger_.setTeeth(a, b); }
    void setTable(std::shared_ptr<const WaveTable> &t) { table_.setTable(t); }     // the one it replaces comes back
    std::atomic<float> shownTurn{0.f};                           // of the flanger, in teeth

    // `clock`: place in the project of the first frame.
    void process(float *const *x, int frames, const Settings &s, const Clock &clock = {}) {
        for (int done = 0; done < frames;) {
            const int n = std::min(frames - done, Q_ - fill_);
            const float fade = float(1 / (0.005 * sampleRate_));
            for (int c = 0; c < ch_; ++c) for (int i = 0; i < n; ++i) {
                float &v = x[c][done + i];
                in_[std::size_t(c)][std::size_t(fill_ + i)] = !std::isfinite(v) ? 0.f : soft_ > 0 ? v * (1 - std::max(0.f, soft_ - fade * float(i))) : v;
                v = out_[std::size_t(c)][std::size_t(fill_ + i)];
            }
            fill_ += n; done += n;
            if (soft_ > 0) soft_ = std::max(0.f, soft_ - fade * float(n));
            if (fill_ == Q_) {
                Clock c = clock; const double off = (done - Q_) / sampleRate_;
                c.seconds += off; c.beats += off * c.bpm / 60;
                run(s, c); fill_ = 0;
            }
        }
    }

private:
    using Block = std::array<std::vector<float>, 2>;

    struct Asked { Settings s; Clock clock; };
    struct Moves { std::array<float, SOURCES> source{}; std::array<float, TARGETS> by{}; };

    int length(int n) const {                                    // blocks the sound takes through this part of the route
        const auto &x = route_.node[std::size_t(n)];
        if (x.kind == Route::ONE) return lag_[std::size_t(x.module)];
        int all = 0;
        for (int i = 0; i < x.count; ++i) { const int one = length(x.child[std::size_t(i)]); all = x.kind == Route::SERIES ? all + one : std::max(all, one); }
        return all;
    }
    void settle(int n, int at) {                                 // `at`: age of the sound that enters this part
        const auto &x = route_.node[std::size_t(n)];
        if (x.kind == Route::ONE) { at_[std::size_t(x.module)] = at; return; }
        const int longest = length(n);
        for (int i = 0; i < x.count; ++i) {
            const int c = x.child[std::size_t(i)], one = length(c);
            if (x.kind == Route::SERIES) { settle(c, at); at += one; }
            else { wait_[std::size_t(c)].prepare(ch_, (longest - one) * Q_, Q_); settle(c, at + longest - one); }
        }
    }

    int blocks(double seconds) const { return int(seconds * ticksPerSecond_ + 0.5); }
    std::size_t place(int ticks) const { const auto size = std::int64_t(asked_.size()); return std::size_t((tick_ - ticks + size) % size); }
    // Settings of the sound that came in so many blocks ago, as moved by the modulators.
    const Settings &ago(int ticks) const { return settings_[place(std::max(ticks, early_))]; }
    static float gain(float db) { return db <= LOWEST_LEVEL ? 0.f : std::pow(10.f, db / 20.f); }

    struct Ease { float from = 0, now = 0; };                    // a setting over one block, without steps
    void ease(Ease &e, float to) {
        if (first_) e.now = to;
        e.from = e.now; e.now += ease_ * (to - e.now);
        if (std::fabs(to - e.now) < 1e-5f) e.now = to;
    }
    // f(sample, channel, place in the block from 0 to 1)
    template <class F> void each(F &&f) const { for (int c = 0; c < ch_; ++c) for (int i = 0; i < Q_; ++i) f(i, c, float(i) / float(Q_)); }

    void run(const Settings &newest, const Clock &clock) {
        if (first_) std::fill(asked_.begin(), asked_.end(), Asked{newest, clock});
        asked_[place(0)] = {newest, clock};
        ease_ = float(1 - std::exp(-1.0 / (0.01 * ticksPerSecond_)));

        // The modulators answer for the sound that came in `early_` blocks ago.
        const float *in[2] = {in_[0].data(), in_[ch_ > 1 ? 1 : 0].data()};
        mods_.listen(in, newest.mod);
        const Asked &then = asked_[place(early_)];
        Settings moved = then.s; Moves m;
        mods_.values(moved.mod, then.clock, m.source);
        for (std::size_t i = 0; i < SOURCES; ++i) {
            const float v = m.source[i] * moved.mod.depth(int(i));
            for (std::size_t t = 0; t < TARGETS; ++t) m.by[t] += v * sends_[i][t];
        }
        moved.move(m.by);
        if (first_) { std::fill(settings_.begin(), settings_.end(), moved); std::fill(moves_.begin(), moves_.end(), m); }
        settings_[place(early_)] = moved; moves_[place(early_)] = m;

        // Silence in, silence out: once everything has died away, the sound part sleeps.
        bool loud = false;
        for (int c = 0; c < ch_; ++c) for (const float v : in_[std::size_t(c)]) loud = loud || std::fabs(v) > 1e-8f;
        if (loud) quiet_ = 0;
        asleep_ = quiet_ > total_ + blocks(0.6);
        busy_ = warp_.idle(newest.warp) && warp_.idle(moved.warp) ? std::max(0, busy_ - 1) : total_ + lag_[WARP_MODULE] / 4 + 1;

        float *x[2] = {out_[0].data(), out_[1].data()};
        lead_.process(in, x);
        through(route_.root, x, 0, false);
        ease(level_, gain(ago(total_ - blocks(0.01)).outputDb));
        each([&](int k, int c, float t) { x[c][k] *= level_.from + (level_.now - level_.from) * t; });
        if (!loud) {
            for (int c = 0; c < ch_; ++c) for (int i = 0; i < Q_; ++i) loud = loud || std::fabs(x[c][i]) > 1e-7f;
            quiet_ = loud ? 0 : std::min(quiet_ + 1, 1 << 30);
        }
        const Moves &show = moves_[place(std::max(total_, early_))];
        for (std::size_t i = 0; i < SOURCES; ++i) shownSource[i].store(show.source[i], std::memory_order_relaxed);
        for (std::size_t t = 0; t < TARGETS; ++t) shownMove[t].store(show.by[t], std::memory_order_relaxed);
        first_ = false; ++tick_;
    }

    void through(int n, float *const *x, std::size_t depth, bool beside) {
        const Route::Node &r = route_.node[std::size_t(n)];
        if (r.kind == Route::ONE) switch (r.module) {
            case PITCH_MODULE: return pitch(x);
            case WARP_MODULE: return warp(x);
            case FLANGER_MODULE: return flanger(x);
            default: return filter(x, beside);
        }
        if (r.kind == Route::SERIES) { for (int i = 0; i < r.count; ++i) through(r.child[std::size_t(i)], x, depth, false); return; }
        // Side by side: the mean of the branches, so that modules that do nothing give the sound back at its own level.
        Block &sum = sum_[depth]; float *y[2] = {branch_[depth][0].data(), branch_[depth][1].data()};
        for (auto &v : sum) std::fill(v.begin(), v.end(), 0.f);
        float n0 = 0, n1 = 0;
        for (int i = 0; i < r.count; ++i) {
            const int c = r.child[std::size_t(i)]; const Route::Node &b = route_.node[std::size_t(c)];
            wait_[std::size_t(c)].process(x, y);
            through(c, y, depth + 1, true);
            const bool alone = b.kind == Route::ONE && b.module == FILTER_MODULE;        // switched off, it leaves its branch silent
            const float w0 = alone ? on_.from : 1.f, w1 = alone ? on_.now : 1.f;
            each([&](int k, int ch, float t) { sum[std::size_t(ch)][std::size_t(k)] += (w0 + (w1 - w0) * t) * y[ch][k]; });
            n0 += w0; n1 += w1;
        }
        each([&](int k, int ch, float t) { x[ch][k] = sum[std::size_t(ch)][std::size_t(k)] / (n0 + (n1 - n0) * t); });
    }

    // Each module reads the settings its sound came in with, plus the time their smoothing takes.
    void pitch(float *const *x) {
        const int at = at_[PITCH_MODULE], heard = at + lag_[PITCH_MODULE], known = std::max({at, early_, blocks(0.012)});
        // Glide: two smoothing steps in a row, 12 ms at least so that stepped automation stays smooth. These 12 ms are made up for.
        const Settings &s = asked_[place(known - blocks(0.012))].s;
        const float want = s.pitchOn ? s.semitones : 0.f;
        const double k = 1 - std::exp(-1.0 / (std::max(0.006, 0.0004 * double(s.glideMs)) * ticksPerSecond_));
        if (first_) { g1_ = g2_ = want; }
        g1_ += k * (want - g1_); g2_ += k * (g1_ - g2_);
        if (std::fabs(g2_ - want) < 1e-4 && std::fabs(g1_ - want) < 1e-4) g1_ = g2_ = want;

        float *wet[2] = {work_[0].data(), work_[1].data()};
        if (asleep_) for (auto &v : work_) std::fill(v.begin(), v.end(), 0.f);
        else pitch_.process(x, wet, float(g2_) + (ago(known).pitchOn ? 60 * moves_[place(known)].by[TO_PITCH] : 0.f), known - at);
        dry_.process(x, x);
        const Settings &now = ago(heard - blocks(0.01));
        ease(mix_, now.pitchOn ? std::clamp(now.pitchMix, 0.f, 1.f) : 0.f); ease(levels_[PITCH_MODULE], gain(now.levelDb[PITCH_MODULE]));
        const Ease l = levels_[PITCH_MODULE];
        each([&](int i, int c, float t) { x[c][i] = (l.from + (l.now - l.from) * t) * (x[c][i] + (mix_.from + (mix_.now - mix_.from) * t) * (wet[c][i] - x[c][i])); });
    }

    // The warp starts as soon as a setting asks for it, before that sound arrives, and rests when nothing does.
    void warp(float *const *x) {
        const int at = at_[WARP_MODULE], heard = at + lag_[WARP_MODULE];
        float *wet[2] = {work_[0].data(), work_[1].data()};
        if (asleep_) for (auto &v : work_) std::fill(v.begin(), v.end(), 0.f);
        else warp_.process(x, wet, ago(at + warp_.frameLag()).warp, ago(heard).warp, busy_ > 0);
        ease(levels_[WARP_MODULE], gain(ago(heard - blocks(0.01)).levelDb[WARP_MODULE]));
        const Ease l = levels_[WARP_MODULE];
        each([&](int i, int c, float t) { x[c][i] = (l.from + (l.now - l.from) * t) * wet[c][i]; });
    }

    void flanger(float *const *x) {
        const int at = at_[FLANGER_MODULE];
        if (!asleep_) { const Clock &c = asked_[place(at)].clock; flanger_.process(x, Q_, ago(at - blocks(Flanger::SMOOTHING)).flanger, c.seconds, c.playing); }
        shownTurn.store(flanger_.turned(), std::memory_order_relaxed);
        if (path_.table && !asleep_) {
            const Settings &now = ago(at); TableSettings t = now.table;
            t.timeMs = now.flanger.timeMs; t.phaser = now.flanger.phaser; t.mix = now.flanger.on ? now.flanger.mix : 0.f;
            table_.process(x, t);
        }
        ease(levels_[FLANGER_MODULE], gain(ago(at + lag_[FLANGER_MODULE] - blocks(0.01)).levelDb[FLANGER_MODULE]));
        const Ease l = levels_[FLANGER_MODULE];
        each([&](int i, int c, float t) { x[c][i] *= l.from + (l.now - l.from) * t; });
    }

    // `alone`: the only module of a branch beside others; the branch fades with its switch, instead of letting the sound through.
    void filter(float *const *x, bool alone) {
        const int at = at_[FILTER_MODULE];
        const Settings &now = ago(at - blocks(0.01));
        ease(on_, now.filterOn ? 1.f : 0.f); ease(levels_[FILTER_MODULE], gain(now.levelDb[FILTER_MODULE]));
        const Ease l = levels_[FILTER_MODULE], on = alone ? Ease{1, 1} : on_;
        float *plain[2] = {work_[0].data(), work_[1].data()};
        plain_.process(x, plain);                                // unfiltered path, equally late
        if ((on_.from > 0 || on_.now > 0) && !asleep_) filter_.process(x, Q_, ago(at - blocks(0.008)).filter);
        each([&](int i, int c, float t) { x[c][i] = plain[c][i] + (on.from + (on.now - on.from) * t) * ((l.from + (l.now - l.from) * t) * x[c][i] - plain[c][i]); });
        round_.process(x, x);
    }

    Modulators mods_;
    Sends sends_{};
    PitchShifter pitch_;
    SpectralWarp warp_;
    LadderFilter filter_;
    Flanger flanger_;
    TableFilter table_;
    int ch_ = 2, Q_ = 16, fill_ = 0, busy_ = 0, early_ = 0, total_ = 0;
    long long tick_ = 0;
    double ticksPerSecond_ = 3000, sampleRate_ = 48000, g1_ = 0, g2_ = 0;
    Path path_;
    Route route_;
    std::array<int, MODULES> lag_{}, at_{};                      // in blocks: delay of each module, and age of the sound that enters it
    int quiet_ = 0;                                              // blocks since the last sound, in or out
    Ease mix_, level_, on_;
    std::array<Ease, MODULES> levels_;
    float soft_ = 0, ease_ = 0;
    bool first_ = true, asleep_ = false;
    Block in_, out_, work_;
    std::array<Block, 2> sum_, branch_;                          // [depth]: branches inside a branch
    Line lead_, dry_, plain_, round_;                            // round_: makes the filter's delay a whole number of blocks
    std::array<Line, Route::NODES> wait_;                        // before each branch, so that all meet again in time
    std::vector<Asked> asked_;                                   // as set by the user
    std::vector<Settings> settings_;                             // as moved by the modulators
    std::vector<Moves> moves_;
};

} // namespace undertow
