// Segment selection ("sel-*"): the output is made of intact pieces of the varispeed signal.
//
// At -48 semitones, playing everything at varispeed speed takes 16 times the original duration.
// For a shorter output, a phase vocoder overlaps all of it, which blurs transients, fine temporal
// detail and phase relations. These engines keep pieces at their true varispeed speed instead and
// leave the rest out. An optimal path (dynamic programming) decides what to keep and where to jump:
//   - the level contour of the source is followed, attacks stay close to their original time;
//   - jumps go between similar-sounding moments, or land just before an attack that masks them;
//   - playback only moves forward: nothing is repeated;
//   - all channels share the same cuts, so the stereo image is that of the varispeed.
// Three independent strategies weigh these goals differently and join the pieces differently:
//   sel-transient  attacks first; short joins, hard entry just before an attack
//   sel-tonal      long pieces, long joins; every frequency band is phase-aligned on its own
//   sel-texture    long pieces, long joins, faithful level and spectrum; attacks are not favoured
// With durationFactor = 1 / pitch ratio the result is the varispeed itself.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <numbers>
#include "core/Fft.h"
#include "core/Parallel.h"
#include "pitch/Engines.h"

namespace epe {
namespace {

constexpr double PI = std::numbers::pi;
constexpr int HOP = 480;         // 10 ms at 48 kHz: grid of the path
constexpr int FFT = 2048;
constexpr int BANDS = 24;

struct Strategy {
    double jump, dissim, attack, above;   // path costs: per jump, per 6 dB of difference, attack reward, too loud
    int minRun, maxLag;                   // shortest piece and largest delay, in 10 ms frames
    double joinMs, tailMs;                // crossfade; fade-out of the old piece under an attack
    double maxShiftMs;                    // waveform alignment range
    bool alignPerBand;                    // align the whole signal, or each frequency band on its own
    double maxRamp;                       // largest level step spread over a piece, dB
    double hardAbove;                     // attack strength (dB) from which the join is a hard entry
};

Strategy strategyOf(Selection m) {
    switch (m) {
        case Selection::Transient: return {5.0, 3.0, 5.0, 0.4, 16, 80, 60, 100, 15, false, 15, 5};
        case Selection::Tonal:     return {8.0, 5.0, 3.0, 0.8, 35, 150, 250, 250, 45, true, 24, 12};
        default:                   return {5.0, 6.0, 0.4, 1.0, 25, 150, 160, 160, 15, false, 15, 8};
    }
}

struct Features {
    int frames = 0;
    std::vector<float> bands;      // dB, frames x BANDS
    std::vector<double> level;     // dB, weighted towards detail (+3 dB/octave)
    std::vector<double> onset;     // rise into this frame, mean dB over bands, >= 0
    const float *at(int f) const { return &bands[std::size_t(f) * BANDS]; }
};

Features analyse(const AudioBuffer &v, double topHz, const ProgressFn &progress) {
    Features F;
    const long n = long(v.numFrames());
    F.frames = int(n / HOP) + 1;
    F.bands.assign(std::size_t(F.frames) * BANDS, 0.f);
    F.level.assign(std::size_t(F.frames), 0.0);
    F.onset.assign(std::size_t(F.frames), 0.0);
    std::vector<int> bandOf(FFT / 2, -1);
    const double lo = 30.0, binHz = v.sampleRate / FFT;
    for (int k = 1; k < FFT / 2; ++k) {
        const double b = BANDS * std::log(k * binHz / lo) / std::log(topHz / lo);
        if (b < BANDS) bandOf[std::size_t(k)] = std::max(0, int(b));
    }
    std::vector<double> win(FFT);
    for (int i = 0; i < FFT; ++i) win[std::size_t(i)] = 0.5 - 0.5 * std::cos(2 * PI * (i + 0.5) / FFT);
    std::vector<double> lin(F.bands.size(), 0.0), lev(F.level.size(), 0.0);
    std::atomic<int> done{0};
    for (const auto &x : v.channels) parallelFor(std::size_t(F.frames), 128, [&](std::size_t from, std::size_t to) {
        std::vector<std::complex<double>> z(FFT);
        for (int f = int(from); f < int(to); ++f) {
            const long s = long(f) * HOP - FFT / 2;
            for (int i = 0; i < FFT; ++i) {
                const long p = s + i;
                z[std::size_t(i)] = (p >= 0 && p < n) ? x[std::size_t(p)] * win[std::size_t(i)] : 0.0;
            }
            fft(z);
            for (int k = 1; k < FFT / 2; ++k) {
                const int b = bandOf[std::size_t(k)];
                if (b < 0) continue;
                const double e = std::norm(z[std::size_t(k)]);
                lin[std::size_t(f) * BANDS + std::size_t(b)] += e;
                lev[std::size_t(f)] += e * k * binHz / 1000.0;
            }
        }
        if (progress) progress(double(done += int(to - from)) / double(F.frames) / double(v.numChannels()));
    });
    const double floorB = 1e-7 * *std::max_element(lin.begin(), lin.end()) + 1e-30;
    const double floorL = 1e-7 * *std::max_element(lev.begin(), lev.end()) + 1e-30;
    for (std::size_t i = 0; i < lin.size(); ++i) F.bands[i] = float(10 * std::log10(lin[i] + floorB));
    for (std::size_t i = 0; i < lev.size(); ++i) F.level[i] = 10 * std::log10(lev[i] + floorL);
    for (int f = 2; f < F.frames; ++f) {
        double up = 0;
        for (int b = 0; b < BANDS; ++b) up += std::max(0.f, F.at(f)[b] - F.at(f - 2)[b]);
        F.onset[std::size_t(f)] = up / BANDS;
    }
    // An attack must stand out from its surroundings: subtract the usual activity around it (+-0.5 s),
    // so that a rough texture or the beating of a low tone is not read as a series of attacks.
    // Regular pulses (a low tone heard cycle by cycle after the pitch-down) are not attacks either:
    // `pulse` goes to 1 where the rises repeat periodically, 30 to 300 ms apart.
    std::vector<double> pulse(F.onset.size(), 0.0);
    parallelFor(std::size_t(F.frames), 64, [&](std::size_t from, std::size_t to) { for (int f = int(from); f < int(to); ++f) {
        const int a = std::max(0, f - 50), b = std::min(F.frames, f + 51);
        if (b - a < 64) continue;
        double mean = 0, e = 1e-9, best = 0;
        for (int i = a; i < b; ++i) mean += F.onset[std::size_t(i)] / (b - a);
        for (int i = a; i < b; ++i) e += std::pow(F.onset[std::size_t(i)] - mean, 2) / (b - a);
        for (int lag = 3; lag <= 30; ++lag) {
            double c = 0;
            for (int i = a; i + lag < b; ++i) c += (F.onset[std::size_t(i)] - mean) * (F.onset[std::size_t(i + lag)] - mean);
            best = std::max(best, c / (b - a - lag) / e);
        }
        pulse[std::size_t(f)] = std::clamp((best - 0.5) / 0.25, 0.0, 1.0);
    } });
    std::vector<double> sum(F.onset.size() + 1, 0.0);
    for (std::size_t f = 0; f < F.onset.size(); ++f) sum[f + 1] = sum[f] + F.onset[f];
    for (int f = 0; f < F.frames; ++f) {
        const int a = std::max(0, f - 50), b = std::min(F.frames, f + 51);
        const double usual = (sum[std::size_t(b)] - sum[std::size_t(a)]) / (b - a);
        F.onset[std::size_t(f)] = std::max(0.0, F.onset[std::size_t(f)] - 2.0 * usual) * (1.0 - pulse[std::size_t(f)]);
    }
    return F;
}

struct Segment {
    long outStart; long src; bool attack;
    long lastAttack = 0;          // latest attack inside the piece, samples from its start
};

std::vector<Segment> planPath(const Features &F, long outFrames, double speed /* varispeed frames per output frame */,
                              const Strategy &P0, const ProgressFn &progress) {
    const double LEAD = 5, LAG = P0.maxLag;  // output frames (10 ms): allowed advance / delay
    const double JUMP = P0.jump, DISSIM = P0.dissim;
    constexpr int BEAM = 160;
    const int up = std::max(1, int(std::ceil(LEAD * speed))), down = int(std::ceil(LAG * speed));
    const int S = up + down + 1;             // state s: frame j = nominal + up - s
    const double INF = std::numeric_limits<double>::infinity();

    // Target level: loud moments of the stretch of source this output frame stands for.
    std::vector<double> pre(std::size_t(F.frames) + 1, 0.0);
    for (int f = 0; f < F.frames; ++f) pre[std::size_t(f) + 1] = pre[std::size_t(f)] + std::pow(10.0, F.level[std::size_t(f)] / 10.0);
    auto target = [&](long n) {
        const double c = double(n) * speed, w = std::max(2.0, 2.0 * speed);
        const long a = std::clamp(long(c - w), 0L, long(F.frames) - 1), b = std::clamp(long(c + w) + 1, a + 1, long(F.frames));
        return 10 * std::log10((pre[std::size_t(b)] - pre[std::size_t(a)]) / double(b - a) + 1e-30);
    };
    double loudest = -300;
    for (long n = 0; n < outFrames; ++n) loudest = std::max(loudest, target(n));
    auto jumpCost = [&](int i, int j) {      // leaving at i (would have played i), landing on j
        const float *a = F.at(i), *b = F.at(j);
        double d = 0, w = 0;
        const float top = std::max(*std::max_element(a, a + BANDS), *std::max_element(b, b + BANDS));
        for (int k = 0; k < BANDS; ++k) {
            const double m = std::max(0.0, 1.0 + (std::max(a[k], b[k]) - top) / 40.0);   // audible bands only
            d += m * std::fabs(a[k] - b[k]); w += m;
        }
        d /= w;
        const double o = std::max(j + 1 < F.frames ? F.onset[std::size_t(j) + 1] : 0.0, j + 2 < F.frames ? F.onset[std::size_t(j) + 2] : 0.0);
        return JUMP + DISSIM * (1.0 - 0.7 * std::min(1.0, o / 8.0)) * d / 6.0;
    };

    std::vector<double> cost(std::size_t(S), INF), next;
    std::vector<int> run(std::size_t(S), 1 << 20), nextRun;   // frames since the last jump
    std::vector<int> base(std::size_t(outFrames), 0);
    std::vector<std::vector<int>> back(static_cast<std::size_t>(outFrames));
    base[0] = up;                            // nominal frame + up
    for (int s = 0; s < S; ++s) if (base[0] - s == 0) cost[std::size_t(s)] = 0;
    for (long n = 1; n < outFrames; ++n) {
        if (progress && n % 16 == 0) progress(double(n) / double(outFrames));
        base[std::size_t(n)] = int(std::lround(double(n) * speed)) + up;
        const int B = base[std::size_t(n)], P = base[std::size_t(n - 1)];
        next.assign(std::size_t(S), INF);
        nextRun.assign(std::size_t(S), 0);
        auto &bk = back[std::size_t(n)];
        bk.assign(std::size_t(S), -1);
        const double T = target(n);
        std::vector<int> best;
        for (int s = 0; s < S; ++s) if (cost[std::size_t(s)] < INF && run[std::size_t(s)] >= P0.minRun) best.push_back(s);
        const std::size_t keep = std::min<std::size_t>(BEAM, best.size());
        std::partial_sort(best.begin(), best.begin() + long(keep), best.end(),
                          [&](int x, int y) { return cost[std::size_t(x)] < cost[std::size_t(y)]; });
        best.resize(keep);
        parallelFor(std::size_t(S), 32, [&](std::size_t first, std::size_t last) { for (int s = int(first); s < int(last); ++s) {
            const int j = B - s;
            if (j < 0 || j >= F.frames) continue;
            double c = INF; int from = -1; bool cont = false;
            const int sp = P - (j - 1);      // previous state if playback simply continues
            if (sp >= 0 && sp < S) { c = cost[std::size_t(sp)]; from = sp; cont = c < INF; }
            for (int q : best) {
                const int i = P - q + 1;
                if (j <= i || i >= F.frames) continue;
                if (cost[std::size_t(q)] + JUMP >= c) break;   // sorted: no better jump left
                const double k = cost[std::size_t(q)] + jumpCost(i, j);
                if (k < c) { c = k; from = q; cont = false; }
            }
            if (from < 0 || c == INF) continue;
            const double lev = F.level[std::size_t(j)] - T;
            const double lag = (double(n) * speed - double(j)) / speed;   // output frames, > 0 = late
            // Losing a loud moment is the worst outcome. A piece ringing on longer than the original is
            // natural at this speed, so being too loud has a limited price.
            c += lev < 0 ? -lev / 10.0 * (1.0 + 2.0 * std::clamp(1.0 + (T - loudest) / 30.0, 0.0, 1.0))
                         : P0.above * std::min(lev, 6.0) / 10.0;
            c += 0.4 * (lag / LAG) * (lag / LAG);
            if (cont) {                      // attack played through: worth more when loud and on time
                const double loud = std::clamp(1.0 + lev / 20.0, 0.0, 1.5);
                const double sync = std::exp(-0.5 * (lag / 6.0) * (lag / 6.0));
                c -= P0.attack * std::min(1.0, F.onset[std::size_t(j)] / 9.0) * loud * sync;
            }
            next[std::size_t(s)] = c; bk[std::size_t(s)] = from;
            nextRun[std::size_t(s)] = cont ? run[std::size_t(from)] + 1 : 1;
        } });
        cost.swap(next); run.swap(nextRun);
        if (*std::min_element(cost.begin(), cost.end()) == INF) { outFrames = n; break; }
    }
    long n = outFrames - 1;
    int s = int(std::min_element(cost.begin(), cost.end()) - cost.begin());
    if (cost[std::size_t(s)] == INF && n > 0) { --n; s = 0; }
    std::vector<int> path(std::size_t(n) + 1, 0);
    for (; n > 0; --n) { path[std::size_t(n)] = base[std::size_t(n)] - s; s = back[std::size_t(n)][std::size_t(s)]; }
    std::vector<Segment> seg{{0, 0, false}};
    for (std::size_t k = 1; k < path.size(); ++k) {
        if (path[k] != path[k - 1] + 1) {
            const int j = path[k];
            const double o = std::max(j + 1 < F.frames ? F.onset[std::size_t(j) + 1] : 0.0, j + 2 < F.frames ? F.onset[std::size_t(j) + 2] : 0.0);
            seg.push_back({long(k) * HOP, long(j) * HOP, o > P0.hardAbove});
        }
        if (F.onset[std::size_t(path[k])] > 5.0) seg.back().lastAttack = long(k) * HOP - seg.back().outStart;
    }
    return seg;
}

using Channels = std::vector<std::vector<double>>;

// Exact start of every piece after waveform alignment, and the level correction of the joins.
struct Joins { std::vector<long> src; std::vector<double> norm; };

Joins alignJoins(const Channels &x, const std::vector<Segment> &seg, long outN, double sr, const Strategy &S, double maxShiftMs,
                 const std::vector<long> &start = {}) {
    const long vN = long(x[0].size()), join = long(S.joinMs * sr / 1000);
    const std::size_t ch = x.size(), m = seg.size();
    auto at = [&](std::size_t c, long p) { return p >= 0 && p < vN ? x[c][std::size_t(p)] : 0.0; };
    Joins J{std::vector<long>(m, 0), std::vector<double>(std::size_t(outN), 1.0)};
    const long range = long(maxShiftMs * sr / 1000), coarse = std::max(1L, range / 60);
    for (std::size_t k = 1; k < m; ++k) {
        J.src[k] = start.empty() ? seg[k].src : start[k];
        if (seg[k].attack) continue;
        const long prev = J.src[k - 1] + seg[k].outStart - seg[k - 1].outStart;
        auto corr = [&](long d) {        // summed over channels, so opposite phases do not cancel
            double a = 0, e0 = 1e-30, e1 = 1e-30;
            for (std::size_t c = 0; c < ch; ++c)
                for (long i = 0; i < join; i += 6) {
                    const double p = at(c, prev + i), q = at(c, J.src[k] + d + i);
                    a += p * q; e0 += p * p; e1 += q * q;
                }
            return a / std::sqrt(e0 * e1);
        };
        double bestR = -2; long bestD = 0;
        for (long d = -range; d <= range; d += coarse) if (const double r = corr(d); r > bestR) { bestR = r; bestD = d; }
        for (long step = coarse / 2; step >= 1; step /= 2)
            for (long d : {bestD - step, bestD + step}) if (const double r = corr(d); r > bestR) { bestR = r; bestD = d; }
        J.src[k] += bestD;
        const double rho = std::max(0.0, bestR);
        for (long i = 0; i < join && seg[k].outStart + i < outN; ++i) {
            const double t = 0.5 * PI * (double(i) + 0.5) / double(join);
            J.norm[std::size_t(seg[k].outStart + i)] /= std::sqrt(1.0 + rho * std::sin(2 * t));
        }
    }
    return J;
}

// Plays the pieces of one frequency band and adds them to out. Cuts are shared by all channels.
// Every piece has its own fade-in and fade-out, so pieces shorter than a join stay continuous.
//
// A piece decays at varispeed speed (up to 16x slower than the original), so a long decay cut into
// pieces would step down at every join. The step is measured in each band and spread over the
// piece as a straight line in dB, which is the shape of a natural decay. It starts after the last
// attack of the piece, so attacks keep their level.
void renderBand(const Channels &x, const std::vector<Segment> &seg, const Joins &J, long outN, double sr,
                const Strategy &S, Channels &out) {
    const long vN = long(x[0].size()), join = long(S.joinMs * sr / 1000), tail = long(S.tailMs * sr / 1000), hard = long(0.005 * sr);
    const std::size_t ch = x.size(), m = seg.size();
    auto at = [&](std::size_t c, long p) { return p >= 0 && p < vN ? x[c][std::size_t(p)] : 0.0; };
    std::vector<double> cum(std::size_t(vN) + 1, 0.0);
    for (long i = 0; i < vN; ++i) {
        double e = 0;
        for (std::size_t c = 0; c < ch; ++c) e += x[c][std::size_t(i)] * x[c][std::size_t(i)];
        cum[std::size_t(i) + 1] = cum[std::size_t(i)] + e;
    }
    const double floor = 1e-9 * cum.back() / double(vN) + 1e-24;
    auto level = [&](long a, long b) {
        a = std::clamp(a, 0L, vN - 1); b = std::clamp(b, a + 1, vN);
        return 10 * std::log10((cum[std::size_t(b)] - cum[std::size_t(a)]) / double(b - a) + floor);
    };
    const long W = long(0.2 * sr);
    for (std::size_t k = 0; k < m; ++k) {
        const long a = seg[k].outStart, b = k + 1 < m ? seg[k + 1].outStart : outN;
        const long fi = k ? (seg[k].attack ? hard : join) : 0;
        const long fo = k + 1 < m ? (seg[k + 1].attack ? tail : join) : 0;
        const long end = J.src[k] + b - a;
        double slope = 0;                                    // dB over the ramp
        if (k + 1 == m) slope = std::clamp(level(vN - W, vN) - level(end - W, end), -40.0, 0.0);   // end like the source
        else if (const long next = J.src[k + 1]; seg[k + 1].attack)
            slope = std::clamp(level(next - W, next) - level(end - W, end), -S.maxRamp, 0.0);
        else slope = std::clamp(level(next - W / 2, next + W / 2) - level(end - W / 2, end + W / 2), -S.maxRamp, 6.0);
        const long from = std::min(b - a, seg[k].lastAttack ? seg[k].lastAttack + long(0.03 * sr) : 0L), span = b - a - from;
        slope = std::clamp(slope, -0.2 * 1000.0 * double(span) / sr, 0.2 * 1000.0 * double(span) / sr);
        const double perSample = span > 0 ? slope / 20.0 * std::log(10.0) / double(span) : 0.0;
        for (long t = a; t < std::min(outN, b + fo); ++t) {
            double g = J.norm[std::size_t(t)];
            if (t - a < fi) g *= std::sin(0.5 * PI * (double(t - a) + 0.5) / double(fi));
            if (t >= b) g *= std::cos(0.5 * PI * (double(t - b) + 0.5) / double(fo));
            const long i = std::min(t - a, b - a) - from;
            if (i > 0) g *= std::exp(perSample * double(i));
            for (std::size_t c = 0; c < ch; ++c) out[c][std::size_t(t)] += g * at(c, J.src[k] + t - a);
        }
    }
}

// Splits into `count` bands that sum back exactly to the input (raised-cosine crossovers on a log
// frequency axis, zero phase), and hands each band over with its index.
template <class F>
void forEachBand(const AudioBuffer &v, int count, double lowHz, double highHz, const ProgressFn &progress, F &&use) {
    std::size_t n = 1;
    while (n < v.numFrames() + 48000) n <<= 1;
    const std::size_t ch = v.numChannels();
    std::vector<std::vector<std::complex<double>>> spec;      // two real channels per transform
    for (std::size_t c = 0; c < ch; c += 2) {
        std::vector<std::complex<double>> z(n);
        for (std::size_t i = 0; i < v.numFrames(); ++i) z[i] = {v.channels[c][i], c + 1 < ch ? v.channels[c + 1][i] : 0.0};
        fft(z); spec.push_back(std::move(z));
    }
    const double octave = std::log2(highHz / lowHz) / (count - 1);
    auto step = [&](double f, int edge) {                      // 0 -> 1 across the crossover below band `edge`
        if (edge <= 0) return 1.0;
        if (edge >= count) return 0.0;
        const double u = std::clamp((std::log2(std::max(f, 1e-9) / lowHz) / octave - (edge - 1)) / 0.6 + 0.5, 0.0, 1.0);
        return 0.5 - 0.5 * std::cos(PI * u);
    };
    std::atomic<int> halves{0};
    auto half = [&] { const int h = ++halves; if (progress) progress(0.5 * h / count); };
    auto work = [&](int b) {
        std::vector<std::vector<double>> band(ch, std::vector<double>(v.numFrames()));
        std::vector<std::complex<double>> z;
        for (std::size_t p = 0; p < spec.size(); ++p) {
            z.assign(n, 0.0);
            parallelFor(n, 1 << 14, [&](std::size_t from, std::size_t to) {
                for (std::size_t k = from; k < to; ++k) {
                    const double f = double(std::min(k, n - k)) * v.sampleRate / double(n);
                    const double g = step(f, b) - step(f, b + 1);
                    if (g > 0) z[k] = std::conj(spec[p][k]) * g;    // inverse transform through conjugation
                }
            });
            fft(z);
            parallelFor(v.numFrames(), 1 << 15, [&](std::size_t from, std::size_t to) {
                for (std::size_t i = from; i < to; ++i) {
                    band[2 * p][i] = z[i].real() / double(n);
                    if (2 * p + 1 < ch) band[2 * p + 1][i] = -z[i].imag() / double(n);
                }
            });
        }
        std::vector<std::complex<double>>().swap(z);
        half();
        use(b, band, b ? lowHz * std::exp2(octave * (b - 1)) : lowHz / 2);
        half();
    };
    // Several bands at once when they fit in memory; otherwise one after the other, each on all cores.
    const double each = 16.0 * double(n) + 8.0 * double(ch * v.numFrames());
    if (each * std::min<double>(count, parallelWorkers()) < 1.5e9)
        parallelFor(std::size_t(count), 1, [&](std::size_t from, std::size_t to) { for (std::size_t b = from; b < to; ++b) work(int(b)); });
    else
        for (int b = 0; b < count; ++b) work(b);
}

// The three strategies are usually compared on the same sound: keep the last varispeed render.
const AudioBuffer &cachedVarispeed(const AudioBuffer &in, const PitchSettings &s) {
    static thread_local AudioBuffer key, value;
    static thread_local double st = 0;
    if (st != s.semitones || key.sampleRate != in.sampleRate || key.channels != in.channels) {
        value = makeVarispeedEngine()->process(in, s); key = in; st = s.semitones;
    }
    return value;
}

} // namespace

class SelectionEngine final : public IPitchEngine {
public:
    explicit SelectionEngine(Selection m) : mode_(m) {}
    std::string id() const override {
        return mode_ == Selection::Transient ? "sel-transient" : mode_ == Selection::Tonal ? "sel-tonal" : "sel-texture";
    }
    std::string description() const override {
        return mode_ == Selection::Transient ? "Varispeed pieces, attacks first: short joins, hard entry before attacks"
             : mode_ == Selection::Tonal     ? "Varispeed pieces, long joins with every band phase-aligned on its own"
                                             : "Varispeed pieces for textures and tails: long joins, faithful level and spectrum";
    }
    std::string library() const override { return "built-in"; }
    bool preservesDuration() const override { return true; }
    std::string report() const override { return report_; }

    double estimatedSeconds(std::size_t frames, std::size_t channels, const PitchSettings &s) const override {
        return costs(frames, channels, s).total();
    }
    AudioBuffer process(const AudioBuffer &in, const PitchSettings &s) override {
        const double K = 1.0 / pitchRatio(s.semitones);
        const Costs cost = costs(in.numFrames(), in.numChannels(), s);
        Stages stages(s.progress, cost.total());
        PitchSettings whole = s;
        whole.progress = stages.next(cost.varispeed);
        const AudioBuffer &v = cachedVarispeed(in, whole);
        report_ = "whole varispeed, no cut";
        if (s.durationFactor >= K * 0.999) return v;
        const Strategy S = strategyOf(mode_);
        const long outN = std::lround(double(in.numFrames()) * s.durationFactor);
        const double top = 0.5 * in.sampleRate / std::max(1.0, K);
        const Features F = analyse(v, top, stages.next(cost.analysis));
        const auto seg = planPath(F, outN / HOP + 1, K / s.durationFactor, S, stages.next(cost.path));
        AudioBuffer out(v.numChannels(), std::size_t(outN), in.sampleRate);
        // Whole signal first (keeps the pulses of low tones together across bands), then, for tonal
        // sounds, each band within half a period of its lowest frequency.
        const ProgressFn bands = stages.next(cost.bands);
        const Joins shared = alignJoins(v.channels, seg, outN, in.sampleRate, S, S.maxShiftMs);
        std::vector<Channels> parts(10, Channels(v.numChannels(), std::vector<double>(std::size_t(outN), 0.0)));
        forEachBand(v, 10, 50.0, top * 0.7, bands, [&](int index, const Channels &band, double lowHz) {
            const Joins own = S.alignPerBand
                ? alignJoins(band, seg, outN, in.sampleRate, S, std::min(10.0, 500.0 / lowHz), shared.src) : Joins{};
            renderBand(band, seg, S.alignPerBand ? own : shared, outN, in.sampleRate, S, parts[std::size_t(index)]);
        });
        for (const auto &part : parts)                        // fixed order: the result does not depend on the threads
            for (std::size_t c = 0; c < part.size(); ++c) for (std::size_t i = 0; i < part[c].size(); ++i) out.channels[c][i] += part[c][i];
        const long tail = std::min<long>(outN, 480);          // short safety fade at the very end
        for (auto &c : out.channels) for (long i = 0; i < tail; ++i) c[std::size_t(outN - 1 - i)] *= double(i) / double(tail);
        const double kept = 100.0 * double(outN) / double(v.numFrames());
        long hard = 0;
        for (auto &g : seg) hard += g.attack;
        char text[160];
        std::snprintf(text, sizeof text, "keeps %.0f%% of the varispeed, %d cuts (%ld before an attack), mean piece %.0f ms", kept,
                      int(seg.size()) - 1, hard, 1000.0 * double(outN) / in.sampleRate / double(seg.size()));
        report_ = text;
        return out;
    }

private:
    struct Costs { double varispeed, analysis, path, bands; double total() const { return varispeed + analysis + path + bands; } };
    static Costs costs(std::size_t frames, std::size_t channels, const PitchSettings &s) {
        const double n = double(frames) / pitchRatio(s.semitones), all = n * double(channels);
        if (s.durationFactor * pitchRatio(s.semitones) >= 0.999) return {0.45e-6 * n, 0, 0, 0};
        return {0.45e-6 * n, 0.08e-6 * all, 0.3e-6 * n, 0.34e-6 * all};
    }
    Selection mode_;
    std::string report_;
};

std::unique_ptr<IPitchEngine> makeSelectionEngine(Selection m) { return std::make_unique<SelectionEngine>(m); }

} // namespace epe
