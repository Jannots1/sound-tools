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
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <numbers>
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
    int alignBands;                       // 1 = whole signal, more = each band aligned on its own
    double hardAbove;                     // attack strength (dB) from which the join is a hard entry
};

Strategy strategyOf(Selection m) {
    switch (m) {
        case Selection::Transient: return {5.0, 3.0, 5.0, 0.4, 16, 80, 60, 100, 15, 1, 5};
        case Selection::Tonal:     return {8.0, 5.0, 3.0, 0.8, 35, 150, 250, 250, 25, 10, 12};
        default:                   return {5.0, 6.0, 0.4, 1.0, 25, 150, 160, 160, 15, 1, 8};
    }
}

void fft(std::vector<std::complex<double>> &a) {   // in-place radix-2
    const std::size_t n = a.size();
    static thread_local std::vector<std::complex<double>> tw;   // exact twiddles of the largest size used
    if (tw.size() < n / 2 || tw.size() % (n / 2)) {
        tw.resize(n / 2);
        for (std::size_t k = 0; k < n / 2; ++k) tw[k] = std::polar(1.0, -2 * PI * double(k) / double(n));
    }
    const std::size_t full = tw.size() * 2;
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const std::size_t st = full / len;
        for (std::size_t i = 0; i < n; i += len) {
            for (std::size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * tw[k * st];
                a[i + k] = u + v; a[i + k + len / 2] = u - v;
            }
        }
    }
}

struct Features {
    int frames = 0;
    std::vector<float> bands;      // dB, frames x BANDS
    std::vector<double> level;     // dB, weighted towards detail (+3 dB/octave)
    std::vector<double> onset;     // rise into this frame, mean dB over bands, >= 0
    const float *at(int f) const { return &bands[std::size_t(f) * BANDS]; }
};

Features analyse(const AudioBuffer &v, double topHz) {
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
    std::vector<std::complex<double>> z(FFT);
    for (const auto &x : v.channels)
        for (int f = 0; f < F.frames; ++f) {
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
    std::vector<double> sum(F.onset.size() + 1, 0.0);
    for (std::size_t f = 0; f < F.onset.size(); ++f) sum[f + 1] = sum[f] + F.onset[f];
    for (int f = 0; f < F.frames; ++f) {
        const int a = std::max(0, f - 50), b = std::min(F.frames, f + 51);
        const double usual = (sum[std::size_t(b)] - sum[std::size_t(a)]) / (b - a);
        F.onset[std::size_t(f)] = std::max(0.0, F.onset[std::size_t(f)] - 2.0 * usual);
    }
    return F;
}

struct Segment { long outStart; long src; bool attack; };

std::vector<Segment> planPath(const Features &F, long outFrames, double speed /* varispeed frames per output frame */,
                              const Strategy &P0) {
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
        for (int s = 0; s < S; ++s) {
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
        }
        cost.swap(next); run.swap(nextRun);
        if (*std::min_element(cost.begin(), cost.end()) == INF) { outFrames = n; break; }
    }
    long n = outFrames - 1;
    int s = int(std::min_element(cost.begin(), cost.end()) - cost.begin());
    if (cost[std::size_t(s)] == INF && n > 0) { --n; s = 0; }
    std::vector<int> path(std::size_t(n) + 1, 0);
    for (; n > 0; --n) { path[std::size_t(n)] = base[std::size_t(n)] - s; s = back[std::size_t(n)][std::size_t(s)]; }
    std::vector<Segment> seg{{0, 0, false}};
    for (std::size_t k = 1; k < path.size(); ++k)
        if (path[k] != path[k - 1] + 1) {
            const int j = path[k];
            const double o = std::max(j + 1 < F.frames ? F.onset[std::size_t(j) + 1] : 0.0, j + 2 < F.frames ? F.onset[std::size_t(j) + 2] : 0.0);
            seg.push_back({long(k) * HOP, long(j) * HOP, o > P0.hardAbove});
        }
    return seg;
}

// Plays the segments from x (one entry per channel) and adds the result to out. The cuts are
// shared by all channels. Every piece has its own fade-in and fade-out, so pieces shorter than a
// join stay free of discontinuities; the level of each join is corrected by its correlation.
void renderSegments(const std::vector<std::vector<double>> &x, const std::vector<Segment> &seg, long outN,
                    double sr, const Strategy &S, double maxShiftMs, std::vector<std::vector<double>> &out) {
    const long vN = long(x[0].size()), join = long(S.joinMs * sr / 1000), tail = long(S.tailMs * sr / 1000), hard = long(0.005 * sr);
    const std::size_t ch = x.size(), m = seg.size();
    auto at = [&](std::size_t c, long p) { return p >= 0 && p < vN ? x[c][std::size_t(p)] : 0.0; };
    std::vector<long> src(m, 0);
    std::vector<double> norm(std::size_t(outN), 1.0);
    const long range = long(maxShiftMs * sr / 1000), coarse = std::max(1L, range / 60);
    for (std::size_t k = 1; k < m; ++k) {
        src[k] = seg[k].src;
        if (seg[k].attack) continue;
        const long prev = src[k - 1] + seg[k].outStart - seg[k - 1].outStart;
        auto corr = [&](long d) {        // summed over channels, so opposite phases do not cancel
            double a = 0, e0 = 1e-30, e1 = 1e-30;
            for (std::size_t c = 0; c < ch; ++c)
                for (long i = 0; i < join; i += 6) {
                    const double p = at(c, prev + i), q = at(c, src[k] + d + i);
                    a += p * q; e0 += p * p; e1 += q * q;
                }
            return a / std::sqrt(e0 * e1);
        };
        double bestR = -2; long bestD = 0;
        for (long d = -range; d <= range; d += coarse) if (const double r = corr(d); r > bestR) { bestR = r; bestD = d; }
        for (long step = coarse / 2; step >= 1; step /= 2)
            for (long d : {bestD - step, bestD + step}) if (const double r = corr(d); r > bestR) { bestR = r; bestD = d; }
        src[k] += bestD;
        const double rho = std::max(0.0, bestR);
        for (long i = 0; i < join && seg[k].outStart + i < outN; ++i) {
            const double t = 0.5 * PI * (double(i) + 0.5) / double(join);
            norm[std::size_t(seg[k].outStart + i)] /= std::sqrt(1.0 + rho * std::sin(2 * t));
        }
    }
    for (std::size_t k = 0; k < m; ++k) {
        const long a = seg[k].outStart, b = k + 1 < m ? seg[k + 1].outStart : outN;
        const long fi = k ? (seg[k].attack ? hard : join) : 0;
        const long fo = k + 1 < m ? (seg[k + 1].attack ? tail : join) : 0;
        for (long t = a; t < std::min(outN, b + fo); ++t) {
            double g = norm[std::size_t(t)];
            if (t - a < fi) g *= std::sin(0.5 * PI * (double(t - a) + 0.5) / double(fi));
            if (t >= b) g *= std::cos(0.5 * PI * (double(t - b) + 0.5) / double(fo));
            for (std::size_t c = 0; c < ch; ++c) out[c][std::size_t(t)] += g * at(c, src[k] + t - a);
        }
    }
}

// Splits into `count` bands that sum back exactly to the input (raised-cosine crossovers on a log
// frequency axis, zero phase), and hands each band over in turn.
template <class F>
void forEachBand(const AudioBuffer &v, int count, double lowHz, double highHz, F &&use) {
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
    for (int b = 0; b < count; ++b) {
        std::vector<std::vector<double>> band(ch, std::vector<double>(v.numFrames()));
        for (std::size_t p = 0; p < spec.size(); ++p) {
            std::vector<std::complex<double>> z(n);
            for (std::size_t k = 0; k < n; ++k) {
                const double f = double(std::min(k, n - k)) * v.sampleRate / double(n);
                const double g = step(f, b) - step(f, b + 1);
                if (g > 0) z[k] = std::conj(spec[p][k]) * g;    // inverse transform through conjugation
            }
            fft(z);
            for (std::size_t i = 0; i < v.numFrames(); ++i) {
                band[2 * p][i] = z[i].real() / double(n);
                if (2 * p + 1 < ch) band[2 * p + 1][i] = -z[i].imag() / double(n);
            }
        }
        use(band, b ? lowHz * std::exp2(octave * (b - 1)) : lowHz / 2);
    }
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

    AudioBuffer process(const AudioBuffer &in, const PitchSettings &s) override {
        const double K = 1.0 / pitchRatio(s.semitones);
        const AudioBuffer &v = cachedVarispeed(in, s);
        report_ = "whole varispeed, no cut";
        if (s.durationFactor >= K * 0.999) return v;
        const Strategy S = strategyOf(mode_);
        const long outN = std::lround(double(in.numFrames()) * s.durationFactor);
        const double top = 0.5 * in.sampleRate / K;
        const Features F = analyse(v, top);
        const auto seg = planPath(F, outN / HOP + 1, K / s.durationFactor, S);
        AudioBuffer out(v.numChannels(), std::size_t(outN), in.sampleRate);
        if (S.alignBands <= 1) renderSegments(v.channels, seg, outN, in.sampleRate, S, S.maxShiftMs, out.channels);
        else forEachBand(v, S.alignBands, 50.0, top * 0.7, [&](const std::vector<std::vector<double>> &band, double lowHz) {
            renderSegments(band, seg, outN, in.sampleRate, S, std::min(S.maxShiftMs, 1000.0 / lowHz), out.channels);
        });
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
    Selection mode_;
    std::string report_;
};

std::unique_ptr<IPitchEngine> makeSelectionEngine(Selection m) { return std::make_unique<SelectionEngine>(m); }

} // namespace epe
