#include "reconstruction/SpectralReconstruction.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numbers>
#include <stdexcept>
#include "core/Fft.h"
#include "core/Parallel.h"
#include "core/ProcessingSettings.h"
#include "pitch/Resampler.h"

namespace epe {
namespace {

using Channels = std::vector<std::vector<double>>;
constexpr double PI = std::numbers::pi;
constexpr int HOP = 64;                    // matching grid, 1.33 ms at the comparison speed
constexpr int BANDS = 9, FINE = 4;         // spectral shape; fine envelope points per frame
constexpr int DIM = 3 * (BANDS + 2) + FINE + 2;
constexpr double JUMP = 100.0;             // cost of leaving a piece
constexpr double NATURAL = -6.0;           // dB per octave added to the source's own slope (measured, see README)
constexpr double REUSE = 40.0;             // cost per frame of a moment just heard, fading out over MEMORY
constexpr double MEMORY = 2.0;             // output seconds
constexpr long WINDOW = 3000;              // source frames searched at a time (4 s around the same moment)

double at(const std::vector<double> &x, long i) { return i >= 0 && i < long(x.size()) ? x[std::size_t(i)] : 0.0; }

// Centred smoothing with a triangular window of about `length` samples.
std::vector<double> smooth(const std::vector<double> &x, long length) {
    const long n = long(x.size()), h = std::max(1L, length / 2);
    std::vector<double> y = x, c(std::size_t(n) + 1, 0.0);
    for (int pass = 0; pass < 2; ++pass) {
        for (long i = 0; i < n; ++i) c[std::size_t(i) + 1] = c[std::size_t(i)] + y[std::size_t(i)];
        const long l = pass ? (h - 1) / 2 : h / 2, r = h - l;          // the two passes cancel their half-sample offsets
        for (long i = 0; i < n; ++i)
            y[std::size_t(i)] = std::max(0.0, c[std::size_t(std::min(n, i + r))] - c[std::size_t(std::max(0L, i - l))]) / double(h);
    }
    return y;
}

std::vector<double> power(const Channels &x) {
    std::vector<double> e(x[0].size(), 0.0);
    for (const auto &c : x) for (std::size_t i = 0; i < e.size(); ++i) e[i] += c[i] * c[i];
    return e;
}

double loudReference(std::vector<double> v) {                          // mean of the loudest 2 % of frames
    const std::size_t k = std::min(v.size(), std::max<std::size_t>(3, v.size() / 50));
    std::partial_sort(v.begin(), v.begin() + long(k), v.end(), std::greater<>());
    double s = 0;
    for (std::size_t i = 0; i < k; ++i) s += v[i] / double(k);
    return s + 1e-30;
}

struct Features { long frames = 0; std::vector<float> v; std::vector<float> norm; std::vector<double> rise; };

// What a listener would use to tell two instants apart, below the junction at top/2.
Features analyse(const Channels &x, double top, double sr) {
    constexpr int N = 256;
    const long n = long(x[0].size()), T = n / HOP + 1;
    std::vector<double> lev(static_cast<std::size_t>(T)), B(std::size_t(T) * BANDS, 0.0), win(N);
    for (int i = 0; i < N; ++i) win[std::size_t(i)] = 0.5 - 0.5 * std::cos(2 * PI * i / N);
    double edge[BANDS + 1];
    for (int k = 0; k <= BANDS; ++k) edge[k] = top / 16 * std::pow(8 * 0.95, double(k) / BANDS);
    double weight[BANDS][N / 2];
    for (int k = 0; k < BANDS; ++k)
        for (int b = 0; b < N / 2; ++b)
            weight[k][b] = std::max(0.0, 1.0 - std::fabs(b * sr / N - std::sqrt(edge[k] * edge[k + 1])) / std::max(200.0, (edge[k + 1] - edge[k]) / 1.2));
    for (const auto &c : x) parallelFor(std::size_t(T), 256, [&](std::size_t from, std::size_t to) {
        std::vector<std::complex<double>> z(N);
        for (long t = long(from); t < long(to); ++t) {
            for (int i = 0; i < N; ++i) z[std::size_t(i)] = at(c, t * HOP - N / 2 + i) * win[std::size_t(i)];
            fft(z);
            for (int k = 0; k < BANDS; ++k)
                for (int b = 0; b < N / 2; ++b) B[std::size_t(t * BANDS + k)] += weight[k][b] * std::norm(z[std::size_t(b)]);
        }
    });
    std::vector<double> mean(std::size_t(T), 0.0);
    for (long t = 0; t < T; ++t) for (int k = 0; k < BANDS; ++k) mean[std::size_t(t)] += B[std::size_t(t * BANDS + k)] / BANDS;
    const double ref = loudReference(mean);

    const auto env = smooth(power(bandFilter(x, top / 4, top / 2, sr)), 32);
    std::vector<double> E(std::size_t(T) * FINE), em(std::size_t(T), 0.0);
    for (long t = 0; t < T; ++t)
        for (int i = 0; i < FINE; ++i) { const double e = at(env, t * HOP - 24 + 16 * i); E[std::size_t(t * FINE + i)] = e; em[std::size_t(t)] += e / FINE; }
    const double eref = loudReference(em);

    auto db = [](double e, double r) { return std::max(-60.0, 10 * std::log10(e / r + 1e-12)); };
    std::vector<double> L(B.size()), fine(E.size()), shape(static_cast<std::size_t>(T), 0.0), fmean(static_cast<std::size_t>(T), 0.0);
    for (std::size_t i = 0; i < B.size(); ++i) L[i] = db(B[i], ref);
    for (std::size_t i = 0; i < E.size(); ++i) fine[i] = db(E[i], eref);
    Features F; F.frames = T; F.v.assign(std::size_t(T) * DIM, 0.f); F.norm.assign(std::size_t(T), 0.f); F.rise.assign(std::size_t(T), 0.0);
    for (long t = 0; t < T; ++t) {
        double p = 0, m = 0;
        for (int k = 0; k < BANDS; ++k) { p += std::pow(10.0, L[std::size_t(t * BANDS + k)] / 10) / BANDS; m += L[std::size_t(t * BANDS + k)] / BANDS; }
        lev[std::size_t(t)] = 10 * std::log10(p); shape[std::size_t(t)] = m;
        for (int i = 0; i < FINE; ++i) fmean[std::size_t(t)] += fine[std::size_t(t * FINE + i)] / FINE;
        if (t) F.rise[std::size_t(t)] = std::clamp((shape[std::size_t(t)] - shape[std::size_t(t - 1)]) / 6.0, 0.0, 1.0);
    }
    for (long t = 0; t < T; ++t) {
        float *o = &F.v[std::size_t(t) * DIM];
        int d = 0;
        for (auto [off, w] : {std::pair{-2L, 0.6}, {0L, 1.0}, {2L, 0.6}}) {
            const long u = std::clamp(t + off, 0L, T - 1);
            for (int k = 0; k < BANDS; ++k) o[d++] = float(w * (L[std::size_t(u * BANDS + k)] - shape[std::size_t(u)]) / 3.0);
            o[d++] = float(w * 0.525 * lev[std::size_t(u)]);
            o[d++] = float(w * 0.8 * (u ? lev[std::size_t(u)] - lev[std::size_t(u - 1)] : 0.0));
        }
        for (int i = 0; i < FINE; ++i) o[d++] = float(fine[std::size_t(t * FINE + i)] - fmean[std::size_t(t)]);
        o[d++] = float(t ? fmean[std::size_t(t)] - fmean[std::size_t(t - 1)] : 0.0);
        o[d++] = float(t + 1 < T ? fmean[std::size_t(t + 1)] - fmean[std::size_t(t)] : 0.0);
        float s = 0; for (int i = 0; i < DIM; ++i) s += o[i] * o[i];
        F.norm[std::size_t(t)] = s;
    }
    return F;
}

// Best source frame for every frame of x. Continuing a piece is free, any jump costs the same (less
// on an attack), so the optimum is found exactly with one minimum per frame.
//
// A moment heard a short while ago costs more (`memory` frames, fading out), otherwise the same crackle
// comes back again and again like a stutter. What was played is read from the best path so far, LAG
// frames back, where the candidate paths have normally merged. Steady tones are exempt: there a return
// is inaudible, and a needless change of piece is not.
std::vector<long> matchPath(const Features &X, const Features &D, const std::vector<float> &tonal, double memory,
                            const ProgressFn &progress) {
    constexpr long LAG = 48, STEP = 8;
    const long nT = X.frames, nD = D.frames, W = std::min(WINDOW, nD);
    const double INF = std::numeric_limits<double>::infinity();
    std::vector<double> cost(std::size_t(nD), INF), next(std::size_t(nD), INF);
    std::vector<long> from(std::size_t(nT), 0), lowOf(std::size_t(nT), 0);
    std::vector<std::uint8_t> jumped(std::size_t(nT) * std::size_t((W + 7) / 8), 0);
    std::vector<long> heard(std::size_t(nD), std::numeric_limits<long>::min() / 2);
    auto previous = [&](long t, long q) {
        const long k = q - lowOf[std::size_t(t)];
        const bool j = jumped[std::size_t(t) * std::size_t((W + 7) / 8) + std::size_t(k / 8)] >> (k % 8) & 1;
        return j ? from[std::size_t(t)] : q - 1;
    };
    long low = 0;
    auto windowStart = [&](long t) { return std::clamp(long(double(t) / double(nT) * double(nD)) - W / 2, 0L, nD - W); };
    constexpr long BATCH = 64;                         // distances are computed ahead, on all cores
    std::vector<float> distance(std::size_t(BATCH) * std::size_t(W));
    for (long t = 0; t < nT; ++t) {
        if (t % BATCH == 0) parallelFor(std::size_t(std::min(BATCH, nT - t)), 1, [&](std::size_t from, std::size_t to) {
            for (std::size_t r = from; r < to; ++r) {
                const std::size_t u = std::size_t(t) + r;
                const float *a = &X.v[u * DIM];
                const long first = windowStart(long(u));
                for (long k = 0; k < W; ++k) {
                    const float *b = &D.v[std::size_t(first + k) * DIM];
                    float dot = 0;
                    for (int i = 0; i < DIM; ++i) dot += a[i] * b[i];
                    distance[r * std::size_t(W) + std::size_t(k)] = X.norm[u] + D.norm[std::size_t(first + k)] - 2 * dot;
                }
            }
        });
        if (progress && t % 256 == 0) progress(double(t) / double(nT));
        if (t >= LAG && t % STEP == 0) {
            long q = low;
            for (long i = low; i < low + W; ++i) if (cost[std::size_t(i)] < cost[std::size_t(q)]) q = i;
            for (long u = t - 1; u > t - LAG - STEP && u > 0; q = previous(u--, q))
                if (u <= t - LAG) for (long i = std::max(0L, q - 1); i <= std::min(nD - 1, q + 1); ++i) heard[std::size_t(i)] = std::max(heard[std::size_t(i)], u);
        }
        const long prevLow = low;
        low = windowStart(t);
        lowOf[std::size_t(t)] = low;
        long m = prevLow;
        if (t) for (long q = prevLow; q < prevLow + W; ++q) if (cost[std::size_t(q)] < cost[std::size_t(m)]) m = q;
        from[std::size_t(t)] = m;
        const double jump = t ? cost[std::size_t(m)] + JUMP * (1.0 - 0.7 * X.rise[std::size_t(t)]) : 0.0;
        const float *away = &distance[std::size_t(t % BATCH) * std::size_t(W)];
        std::uint8_t *bits = &jumped[std::size_t(t) * std::size_t((W + 7) / 8)];
        double lowest = INF;
        for (long q = low; q < low + W; ++q) {
            const double keep = t && q > prevLow && q - 1 < prevLow + W ? cost[std::size_t(q - 1)] : INF;
            const bool j = !(keep <= jump);
            if (j) bits[(q - low) / 8] = std::uint8_t(bits[(q - low) / 8] | (1u << ((q - low) % 8)));
            next[std::size_t(q)] = (j ? jump : keep) + double(away[q - low])
                + REUSE * (1.0 - tonal[std::size_t(q)]) * std::max(0.0, 1.0 - double(t - heard[std::size_t(q)]) / memory);
            lowest = std::min(lowest, next[std::size_t(q)]);
        }
        for (long q = low; q < low + W; ++q) next[std::size_t(q)] -= lowest;    // keep numbers small over long files
        cost.swap(next);
    }
    long q = low;
    for (long i = low; i < low + W; ++i) if (cost[std::size_t(i)] < cost[std::size_t(q)]) q = i;
    std::vector<long> path(static_cast<std::size_t>(nT));
    for (long t = nT - 1; t >= 0; --t) {
        path[std::size_t(t)] = q;
        q = previous(t, q);
    }
    return path;
}

// 0: noise, crackles, impacts. 1: steady partials. Per frame, from how well the fine detail of the
// spectrum above top/4 is kept from one 85 ms block to the next.
std::vector<float> tonality(const Channels &x, double top, double sr) {
    constexpr int N = 4096, STEP = N / 4, W = 20;
    const long n = long(x[0].size()), T = n / HOP + 1, M = n / STEP + 6;
    const int k0 = int(top / 4 * N / sr), K = int(top * N / sr) - k0;
    std::vector<std::vector<double>> detail(static_cast<std::size_t>(M), std::vector<double>(std::size_t(K), 0.0));
    std::vector<std::complex<double>> z(N);
    for (long m = 0; m < M; ++m) {                    // block m is centred on (m - 2) * STEP
        std::vector<double> P(std::size_t(K), 0.0), sum(std::size_t(K) + 1, 0.0);
        for (const auto &c : x) {
            for (int i = 0; i < N; ++i) z[std::size_t(i)] = at(c, (m - 2) * STEP - N / 2 + i) * (0.5 - 0.5 * std::cos(2 * PI * i / N));
            fft(z);
            for (int k = 0; k < K; ++k) P[std::size_t(k)] += std::norm(z[std::size_t(k + k0)]);
        }
        for (int k = 0; k < K; ++k) { P[std::size_t(k)] = std::log(P[std::size_t(k)] + 1e-20); sum[std::size_t(k) + 1] = sum[std::size_t(k)] + P[std::size_t(k)]; }
        for (int k = 0; k < K; ++k) {
            const int a = std::max(0, k - W), b = std::min(K, k + W + 1);
            detail[std::size_t(m)][std::size_t(k)] = P[std::size_t(k)] - (sum[std::size_t(b)] - sum[std::size_t(a)]) / (b - a);
        }
    }
    std::vector<float> r(static_cast<std::size_t>(T));
    for (long t = 0; t < T; ++t) {
        const long m = std::clamp((t * HOP + STEP / 2) / STEP, 0L, M - 5);      // blocks centred 2 steps before and after t
        double ab = 0, aa = 1e-12, bb = 1e-12;
        const auto &a = detail[std::size_t(m)], &b = detail[std::size_t(m + 4)];
        for (std::size_t k = 0; k < a.size(); ++k) { ab += a[k] * b[k]; aa += a[k] * a[k]; bb += b[k] * b[k]; }
        r[std::size_t(t)] = float(std::clamp((ab / std::sqrt(aa * bb) - 0.3) / 0.5, 0.0, 1.0));
    }
    return r;
}

// Rough cost of each stage, in seconds on a test machine.
struct Costs {
    int octaves; double donor, start, post;                      // post: per octave
    double analysis = 0, match = 0, graft = 0;                   // of the current octave
    double outFrames, sourceFrames, channels, ratio;
    Costs(double out, double source, double ch, double K, int n)
        : octaves(n), donor(0.3 + 0.8e-6 * source * ch), start(ch * (0.5 + 1.0e-6 * out)), post(ch * (0.2 + 0.45e-6 * out)),
          outFrames(out), sourceFrames(source), channels(ch), ratio(K) {}
    void setOctave(int j) {
        const double n = outFrames * std::exp2(j + 1) / ratio;   // samples to match
        analysis = 0.35e-6 * n * channels; graft = 0.65e-6 * n * channels;
        match = 1.8e-8 * n / HOP * std::min(double(WINDOW), sourceFrames / HOP);
    }
    double total() {
        double s = donor + start;
        for (int j = 0; j < octaves; ++j) { setOctave(j); s += analysis + match + graft + post; }
        return s;
    }
};

struct Donor { Channels octave, below; Features features; std::vector<float> tonal; };   // prepared once, used for every octave

Donor prepareDonor(const Channels &src, double top, double sr) {
    return {bandFilter(src, top / 2, top, sr), bandFilter(src, 0.35 * top, top / 2, sr), analyse(src, top, sr), tonality(src, top, sr)};
}

// Octave top/2 .. top for x, whose content ends at top/2.
Channels graftOctave(const Channels &x, const Donor &D, double top, double sr, double speed, const Costs &cost, Stages &stages) {
    const long n = long(x[0].size()), nS = long(D.octave[0].size());
    const std::size_t ch = x.size();
    stages.next(cost.analysis);
    const Features seen = analyse(x, top, sr);
    const auto path = matchPath(seen, D.features, D.tonal, MEMORY * sr / (HOP * speed), stages.next(cost.match));
    stages.next(cost.graft);
    const Channels ref = bandFilter(x, 0.35 * top, top / 2, sr);
    Channels out(ch, std::vector<double>(std::size_t(n), 0.0)), under = out;
    constexpr long FADE = 128;
    const long T = long(path.size());
    for (long t0 = 0; t0 < T;) {
        long t1 = t0 + 1;
        while (t1 < T && path[std::size_t(t1)] == path[std::size_t(t1 - 1)] + 1) ++t1;
        const long a = t0 * HOP, b = t1 * HOP, shift = path[std::size_t(t0)] * HOP - a;
        for (long i = std::max(0L, a - FADE / 2); i < std::min(n, b + FADE / 2); ++i) {
            double w = 1.0;
            if (t0 && i < a + FADE / 2) w *= std::sin(0.5 * PI * (double(i - a + FADE / 2) + 0.5) / FADE);
            if (t1 < T && i >= b - FADE / 2) w *= std::cos(0.5 * PI * (double(i - b + FADE / 2) + 0.5) / FADE);
            const long p = i + shift;
            if (p < 0 || p >= nS) continue;
            for (std::size_t c = 0; c < ch; ++c) {
                out[c][std::size_t(i)] += w * D.octave[c][std::size_t(p)];
                under[c][std::size_t(i)] += w * D.below[c][std::size_t(p)];
            }
        }
        t0 = t1;
    }
    // Level: what the piece had below the junction must match what x has there, channel by channel.
    for (std::size_t c = 0; c < ch; ++c) {
        auto square = [](const std::vector<double> &v) { auto e = v; for (double &s : e) s *= s; return e; };
        const auto ex = smooth(square(ref[c]), 320), eu = smooth(square(under[c]), 320);
        const double floor = 1e-7 * *std::max_element(ex.begin(), ex.end()) + 1e-30;
        for (long i = 0; i < n; ++i)
            out[c][std::size_t(i)] *= std::clamp(std::sqrt((ex[std::size_t(i)] + 0.01 * floor) / (eu[std::size_t(i)] + floor)), 0.0316, 2.818);
    }
    // Fine envelope (2 ms): halfway between the piece's own and that of the sound underneath.
    const auto pr = power(ref), po = power(out);
    std::vector<double> r1, r2, o1, o2;
    parallelFor(4, 1, [&](std::size_t from, std::size_t to) {
        for (std::size_t j = from; j < to; ++j) {
            if (j == 0) r1 = smooth(pr, 96);
            if (j == 1) r2 = smooth(pr, 1024);
            if (j == 2) o1 = smooth(po, 96);
            if (j == 3) o2 = smooth(po, 1024);
        }
    });
    parallelFor(std::size_t(n), 1 << 14, [&](std::size_t from, std::size_t to) { for (std::size_t k = from; k < to; ++k) {
        const double want = (r1[k] + 1e-14) / (r2[k] + 1e-13), have = (o1[k] + 1e-14) / (o2[k] + 1e-13);
        const double g = std::clamp(std::pow(want / have, 0.25), 0.1, 3.0);
        for (std::size_t c = 0; c < ch; ++c) out[c][k] *= g;
    } });
    applyCurve(out, sr, [&](double f) { return NATURAL * std::log2(std::max(f, 0.375 * top) / (0.375 * top)); });
    return out;
}

double energy(const Channels &x) {
    double s = 0;
    for (const auto &c : x) for (double v : c) s += v * v;
    return s;
}

Channels resampleAll(const Channels &x, double step, std::size_t n, const ProgressFn &progress = {}) {
    ResamplerQuality q; q.zeroCrossings = 96;
    Channels y;
    for (const auto &c : x) {
        ProgressFn part;
        if (progress) part = [&, done = double(y.size())](double f) { progress((done + f) / double(x.size())); };
        y.push_back(resample(c, step, n, q, part));
    }
    return y;
}

} // namespace

double reconstructionSeconds(std::size_t outputFrames, std::size_t sourceFrames, std::size_t channels, double semitones) {
    const double K = 1.0 / pitchRatio(semitones);
    return Costs(double(outputFrames), double(sourceFrames), double(channels), K, int(std::ceil(std::log2(K) - 0.05))).total();
}

double contentTopHz(const AudioBuffer &s) {
    constexpr int N = 2048;
    const long n = long(s.numFrames());
    std::vector<double> P(N / 2, 0.0);
    std::vector<std::complex<double>> z(N);
    for (const auto &c : s.channels)
        for (long t = 0; t < n; t += N / 2) {
            for (int i = 0; i < N; ++i) z[std::size_t(i)] = at(c, t + i) * (0.5 - 0.5 * std::cos(2 * PI * i / N));
            fft(z);
            for (int k = 0; k < N / 2; ++k) P[std::size_t(k)] += std::norm(z[std::size_t(k)]);
        }
    auto level = [&](double a, double b) {          // loudest 200 Hz zone between a and b, dB
        double best = 0;
        for (double f = a; f < b; f += 200) {
            double e = 0; int m = 0;
            for (int k = int(f * N / s.sampleRate); k <= int((f + 200) * N / s.sampleRate) && k < N / 2; ++k, ++m) e += P[std::size_t(k)];
            best = std::max(best, m ? e / m : 0.0);
        }
        return 10 * std::log10(best + 1e-30);
    };
    const double limit = std::min(20000.0, 0.42 * s.sampleRate);
    for (double f = 6000; f < limit; f += 250)
        if (level(f - 3000, f) - level(f + 500, 0.48 * s.sampleRate) > 35) return f;
    return limit;
}

// Brightness: lifts everything above `from`, octave by octave, part of the way to the balance of the
// original. The same curve goes to both layers, so real and rebuilt highs stay one sound.
static void brighten(ReconstructionResult &R, const AudioBuffer &original, double from, double brightness) {
    const double amount = std::clamp(brightness, 0.0, 100.0) / 100.0, sr = 48000;
    if (amount <= 0 || from <= 0 || from > 19000) return;
    Channels full = R.base.channels;
    for (std::size_t c = 0; c < full.size(); ++c) for (std::size_t i = 0; i < full[c].size(); ++i) full[c][i] += R.highs.channels[c][i];
    const double body = energy(bandFilter(full, 0, from, sr)), originalBody = energy(bandFilter(original.channels, 0, from, sr));
    std::vector<double> centre{std::log2(from)}, lift{0.0};
    for (double lo = from; lo < 19000; lo *= 2) {
        const double hi = std::min(20000.0, 2 * lo);
        const double want = body * energy(bandFilter(original.channels, lo, hi, sr)) / (originalBody + 1e-30);
        lift.push_back(std::clamp(10 * std::log10((want + 1e-30) / (energy(bandFilter(full, lo, hi, sr)) + 1e-30)), 0.0, 60.0));
        centre.push_back(std::log2(std::sqrt(lo * hi)));
    }
    auto curve = [&](double f) {
        const double u = std::log2(std::max(f, 1.0));
        if (u <= centre.front()) return 0.0;
        for (std::size_t i = 1; i < centre.size(); ++i)
            if (u < centre[i]) return amount * (lift[i - 1] + (lift[i] - lift[i - 1]) * (u - centre[i - 1]) / (centre[i] - centre[i - 1]));
        return amount * lift.back();
    };
    applyCurve(R.base.channels, sr, curve);
    applyCurve(R.highs.channels, sr, curve);
}

ReconstructionResult reconstructHighs(const AudioBuffer &pitched, const AudioBuffer &source, double semitones,
                                      const ReconstructionSettings &S) {
    if (std::fabs(source.sampleRate - 48000) > 0.5 || std::fabs(pitched.sampleRate - 48000) > 0.5)
        throw std::runtime_error("spectral reconstruction works at 48 kHz (see: epe convert)");
    if (pitched.numChannels() != source.numChannels()) throw std::runtime_error("spectral reconstruction: channel count mismatch");
    const double sr = 48000, K = 1.0 / pitchRatio(semitones);
    const std::size_t N = pitched.numFrames(), ch = pitched.numChannels();
    ReconstructionResult R;
    const double top = contentTopHz(source), junction = top / K;
    R.sourceTopHz = top * S.sourceSlow; R.junctionHz = junction;
    const int octaves = std::max(0, int(std::ceil(std::log2(20000.0 / junction) - 0.05)));
    R.base = AudioBuffer(ch, N, sr);
    R.base.channels = octaves ? bandFilter(pitched.channels, 0, junction, sr) : pitched.channels;
    R.highs = AudioBuffer(ch, N, sr);
    if (energy(source.channels) <= 0 || energy(R.base.channels) <= 0) { R.report = "nothing to rebuild"; return R; }
    if (!octaves) { R.report = "highs: all real, nothing to rebuild"; brighten(R, S.balance ? *S.balance : source, S.balanceFromHz, S.brightness); return R; }

    Costs cost(double(N), double(source.numFrames()), double(ch), K, octaves);
    Stages stages(S.progress, cost.total());
    stages.next(cost.donor);
    const Donor donor = prepareDonor(source.channels, top, sr);
    // x: the sound so far, sped up so that its content ends at top/2.
    double speed = K / 2;
    Channels x = resampleAll(R.base.channels, speed, std::size_t(std::llround(double(N) / speed)), stages.next(cost.start));
    const double baseEnergy = energy(R.base.channels);
    for (int j = 0; j < octaves; ++j) {
        cost.setOctave(j);
        const Channels h = graftOctave(x, donor, top, sr, speed, cost, stages);
        const Channels layer = resampleAll(h, 1.0 / speed, N, stages.next(cost.post));
        for (std::size_t c = 0; c < ch; ++c) for (std::size_t i = 0; i < N; ++i) R.highs.channels[c][i] += layer[c][i];
        if (j + 1 < octaves) {
            for (std::size_t c = 0; c < ch; ++c) for (std::size_t i = 0; i < x[c].size(); ++i) x[c][i] += h[c][i];
            x = resampleAll(x, 0.5, 2 * x[0].size());
            speed /= 2;
        }
    }
    brighten(R, S.balance ? *S.balance : source, S.balanceFromHz > 0 ? S.balanceFromHz : junction, S.brightness);
    char text[200];
    std::snprintf(text, sizeof text, "highs: source content up to %.1f kHz, %d octaves rebuilt above %.0f Hz, highs %.1f dB relative to the base",
                  R.sourceTopHz / 1000, octaves, junction, 10 * std::log10(energy(R.highs.channels) / baseEnergy + 1e-30));
    R.report = text;
    return R;
}

} // namespace epe
