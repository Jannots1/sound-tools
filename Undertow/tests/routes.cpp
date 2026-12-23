// Plays through every route: the 15 connections of the four modules, in the 24 orders, in both latencies.
//   A click must come out in time, the latency must be the one of the longest way, a sound must keep its level, and a
//   follower that turns the level of a module down must do it on the sound it answers to.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <algorithm>
#include <string>
#include "dsp/Engine.h"
using namespace undertow;

constexpr double SR = 48000;
using Sound = std::array<std::vector<float>, 2>;

static Settings neutral() { Settings s; s.warp.on = true; s.filter.cutoffHz = 20000; s.flanger.mix = 0; s.mod.follower[0] = {LEVEL, 50, 200, 20, 0, 20, 1}; return s; }

static int play(Sound &x, const Path &path, const Settings &s, const Sends &sends = {}) {      // latency removed
    Engine e; e.prepare(SR, 2, path); e.setSends(sends);
    const std::size_t n = x[0].size(), late = std::size_t(e.latency());
    for (auto &v : x) v.resize(n + late, 0.f);
    for (std::size_t i = 0; i < n + late; i += 256) { float *p[2] = {x[0].data() + i, x[1].data() + i}; Clock c; c.seconds = double(i) / SR; c.playing = true; e.process(p, int(std::min<std::size_t>(256, n + late - i)), s, c); }
    for (auto &v : x) v.erase(v.begin(), v.begin() + long(late));
    return int(late);
}

static int longest(const char *&t, const Order &order, const std::array<int, MODULES> &lag, bool sum) {        // read straight from the text of the route
    int all = 0;
    for (;; ++t) {
        int one;
        if (sum) one = longest(t, order, lag, false);
        else { while (*t == ' ') ++t; if (*t == '(') { ++t; one = longest(t, order, lag, true); ++t; } else one = lag[std::size_t(order[std::size_t(*t++ - '1')])]; while (*t == ' ') ++t; }
        all = sum ? std::max(all, one) : all + one;
        if (*t != (sum ? '+' : '>')) return all;
    }
}

// Every module put before, after and beside every other, from every route.
static bool moves() {
    int tried = 0, wrong = 0; std::vector<std::string> kinds;
    auto positions = [](const std::string &key, int m) { return key.find(char('0' + m)); };
    for (int s = 0; s < SHAPES; ++s) for (int o = 0; o < int(ORDERS.size()); ++o) {
        const auto tree = RouteTree::of(s, o); const std::string key = tree.key();
        if (std::find(kinds.begin(), kinds.end(), key) != kinds.end()) continue;
        kinds.push_back(key);
        for (int m = 0; m < MODULES; ++m) for (int t = 0; t < MODULES; ++t) if (t != m) for (const auto side : {RouteTree::BEFORE, RouteTree::AFTER, RouteTree::BESIDE}) {
            const auto [s2, o2] = RouteTree::moved(s, o, m, t, side); const auto now = RouteTree::of(s2, o2); const std::string text = now.key(); ++tried;
            const bool beside = now.together(m, t), first = positions(text, m) < positions(text, t);
            bool ok = side == RouteTree::BESIDE ? beside : !beside && first == (side == RouteTree::BEFORE);
            for (int a = 0; a < MODULES; ++a) for (int b = 0; b < MODULES; ++b) if (a != b && a != m && b != m) ok = ok && now.together(a, b) == tree.together(a, b);      // the others stay as they were
            wrong += !ok;
        }
    }
    std::printf("%d different routes, %d moves by hand, %d wrong\n", int(kinds.size()), tried, wrong);
    return wrong == 0;
}

int main() {
    if (!moves()) return 1;
    struct Job { int shape, order; bool quick; };
    std::vector<Job> jobs;
    for (int q = 0; q < 2; ++q) for (int s = 0; s < SHAPES; ++s) for (int o = 0; o < int(ORDERS.size()); ++o) if (q == 0 || o % 5 == s % 5) jobs.push_back({s, o, q == 1});
    int table = 0;                                               // delay of the wavetable of the flanger, in half of the routes
    std::array<std::array<int, MODULES>, 2> lag{};
    for (int q = 0; q < 2; ++q) {
        Path p; p.followers = false; p.quick = q == 1; Sound x; auto alone = [&](bool pitch, bool warp) { p.pitch = pitch; p.warp = warp; for (auto &v : x) v.assign(256, 0.f); return play(x, p, neutral()); };
        const int none = alone(false, false);
        p.flanger = p.table = true; table = alone(false, false) - none; p.flanger = p.table = false;
        lag[std::size_t(q)] = {alone(true, false) - none, alone(false, true) - none, none - 16, 0};
    }
    std::atomic<std::size_t> next{0}; std::mutex print; int failures = 0; double early = 0, late = 0, quietest = 1, loudest = 0; int click = 0;
    auto work = [&] {
        for (std::size_t j; (j = next++) < jobs.size();) {
            const Job job = jobs[j]; Path path; path.flanger = true; path.table = (job.shape + job.order) % 2 != 0; path.quick = job.quick; path.shape = job.shape; path.order = job.order;
            char text[200] = ""; auto fail = [&](const char *what, double v) { std::snprintf(text + std::strlen(text), sizeof text - std::strlen(text), "  %s %.2f", what, v); };
            // a click
            Sound x; for (auto &v : x) { v.assign(std::size_t(SR * 0.3), 0.f); v[9600] = 0.5f; }
            path.followers = false;
            const int got = play(x, path, neutral()); const char *t = ROUTES[std::size_t(job.shape)];
            auto delays = lag[job.quick]; if (path.table) delays[FLANGER_MODULE] = table;
            const int want = 16 + longest(t, ORDERS[std::size_t(job.order)], delays, true);
            int top = 0; for (int i = 0; i < int(x[0].size()); ++i) if (std::fabs(x[0][std::size_t(i)]) > std::fabs(x[0][std::size_t(top)])) top = i;
            top -= 9600; if (std::abs(top) > 2) fail("click off by", top);
            if (got != want) fail("latency off by", got - want);
            // a 100 Hz burst turns down each module in turn, under a steady 3 kHz tone
            path.followers = true; std::array<double, MODULES> times{}, levels{};
            for (std::size_t m = 0; m < MODULES; ++m) {
                const auto n = std::size_t(SR * 0.45);
                for (auto &v : x) { v.resize(n); for (std::size_t i = 0; i < n; ++i) { const double s = double(i) / SR; v[i] = float(0.02 * std::sin(18849.5559 * s) + (s > 0.25 && s < 0.35 ? 0.3 * std::sin(628.3185 * s) : 0)); } }
                Sends sends{}; sends[LFOS + RANDOMS][std::size_t(LEVEL_TARGETS[m])] = -0.3f;
                play(x, path, neutral(), sends);
                auto level = [&](double s) { std::complex<double> z = 0; for (int i = 0; i < 96; ++i) { const auto k = std::size_t(s * SR) + std::size_t(i) - 48; z += double(x[0][k]) * std::polar(1.0 - std::cos(6.2831853 * i / 96), -18849.5559 * double(k) / SR); } return std::abs(z) / 48; };
                const double before = level(0.22), after = level(0.32); levels[m] = 20 * std::log10(after / before); times[m] = 99;
                for (double s = 0.2; s < 0.32; s += 0.0002) if (level(s) < (before + after) / 2) { times[m] = 1000 * (s - 0.25); break; }
                if (before < 0.0185 || before > 0.0215) fail("level", before / 0.02);
                if (times[m] < -8 || times[m] > 2) fail("follower late by (ms)", times[m]);
                if (levels[m] > -1.8) fail("follower only moves (dB)", levels[m]);
                const std::lock_guard<std::mutex> lock(print); quietest = std::min(quietest, before / 0.02); loudest = std::max(loudest, before / 0.02); early = std::min(early, times[m]); late = std::max(late, times[m] - 0.0);
            }
            const std::lock_guard<std::mutex> lock(print); click = std::max(click, std::abs(top));
            if (*text) { ++failures; std::printf("FAIL  %s, order %d%s:%s\n", ROUTES[std::size_t(job.shape)], job.order, job.quick ? ", short" : "", text); }
        }
    };
    std::vector<std::thread> pool; for (unsigned i = 0; i < std::max(2u, std::thread::hardware_concurrency() / 2); ++i) pool.emplace_back(work);
    for (auto &t : pool) t.join();
    std::printf("%d routes: click within %d samples, level %.3f to %.3f, followers %.1f to %+.1f ms around their sound, %d failed\n", int(jobs.size()), click, quietest, loudest, early, late, failures);
    return failures ? 1 : 0;
}
