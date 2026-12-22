// Test suite: run with ctest -j or ./epe_tests (everything) or ./epe_tests 0 4 (one quarter). No external framework.
#include <algorithm>
#include <cmath>
#include <mutex>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>
#include "analysis/Loudness.h"
#include "analysis/Onset.h"
#include "app/Benchmark.h"
#include "app/CommandLine.h"
#include "app/ProgressBar.h"
#include "app/TestSignals.h"
#include "core/AudioFile.h"
#include "pitch/IPitchEngine.h"
#include "pitch/Resampler.h"
#include "pitch/SourceSound.h"
#include "analysis/Bandwidth.h"
#include "reconstruction/SpectralReconstruction.h"
#include "core/Fft.h"
#include "core/Parallel.h"
#include <atomic>
#include <stdexcept>

using namespace epe;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { ++failures; std::cout << "  FAIL: " << msg << "\n"; } } while (0)

static AudioBuffer sine(double f, double sec, double amp, std::size_t ch = 1) {
    AudioBuffer b(ch, static_cast<std::size_t>(sec * 48000), 48000);
    for (std::size_t c = 0; c < ch; ++c)
        for (std::size_t i = 0; i < b.numFrames(); ++i)
            b.channels[c][i] = amp * std::sin(2 * std::numbers::pi * f * double(i) / 48000.0);
    return b;
}

// Frequency from interpolated rising zero crossings over the middle half of the signal.
static double frequency(const std::vector<double> &x, double sr) {
    std::vector<double> t;
    for (std::size_t i = x.size() / 4; i + 1 < 3 * x.size() / 4; ++i)
        if (x[i] <= 0 && x[i + 1] > 0) t.push_back(double(i) + x[i] / (x[i] - x[i + 1]));
    if (t.size() < 3) return 0;
    return sr * double(t.size() - 1) / (t.back() - t.front());
}

static double rmsMiddle(const std::vector<double> &x) {
    double s = 0; std::size_t n = 0;
    for (std::size_t i = x.size() / 4; i < 3 * x.size() / 4; ++i) { s += x[i] * x[i]; ++n; }
    return std::sqrt(s / double(n));
}

static int part = 0, parts = 1, counter = 0;
static void test(const std::string &name, const std::function<void()> &f) {
    if (counter++ % parts != part) return;
    const int before = failures;
    std::cout << name << "\n";
    try { f(); } catch (const std::exception &e) { ++failures; std::cout << "  FAIL: exception " << e.what() << "\n"; }
    if (failures == before) std::cout << "  ok\n";
}

int main(int argc, char **argv) {
    if (argc == 3) { part = std::stoi(argv[1]); parts = std::stoi(argv[2]); }
    const fs::path tmp = fs::temp_directory_path() / ("epe_tests" + std::to_string(part));
    fs::create_directories(tmp);

    test("WAV float32 round trip is exact", [&] {
        AudioBuffer b = sine(997, 0.5, 0.5, 2);
        for (auto &c : b.channels) for (double &v : c) v = double(float(v));
        writeWavFloat32(tmp / "rt.wav", b);
        AudioBuffer r = readWav(tmp / "rt.wav");
        CHECK(r.numChannels() == 2 && r.numFrames() == b.numFrames() && r.sampleRate == 48000, "format");
        double err = 0;
        for (std::size_t c = 0; c < 2; ++c) for (std::size_t i = 0; i < b.numFrames(); ++i)
            err = std::max(err, std::fabs(r.channels[c][i] - b.channels[c][i]));
        CHECK(err == 0.0, "samples differ: " << err);
    });

    test("BS.1770 reference: 1 kHz sine at -20 dBFS (mono) reads -23.0 LUFS", [&] {
        AudioBuffer b = sine(1000, 3.0, std::pow(10.0, -20.0 / 20.0));
        const double l = integratedLoudness(b), a = activeLoudness(b);
        CHECK(std::fabs(l + 23.01) < 0.05, "integrated " << l);
        CHECK(std::fabs(a + 23.01) < 0.05, "active " << a);
    });

    test("Resampler: 48k -> 96k -> 48k keeps a 15 kHz sine to within -100 dB", [&] {
        AudioBuffer b = sine(15000, 1.0, 0.5);
        auto up = resample(b.channels[0], 0.5, b.numFrames() * 2);
        auto back = resample(up, 2.0, b.numFrames());
        double err = 0, ref = 0;
        for (std::size_t i = 12000; i < 36000; ++i) { err += std::pow(back[i] - b.channels[0][i], 2); ref += std::pow(b.channels[0][i], 2); }
        const double db = 10 * std::log10(err / ref);
        CHECK(db < -100, "error " << db << " dB");
    });

    for (const auto &id : engineIds()) {
        for (double st : {-24.0, -36.0, -48.0}) {
            test("engine " + id + " at " + std::to_string(int(st)) + " st: pitch, length, level, finite", [&] {
                auto e = createEngine(id);
                AudioBuffer in = sine(2000, 2.0, 0.25);
                PitchSettings s; s.semitones = st;
                AudioBuffer out = e->process(in, s);
                const double ratio = pitchRatio(st);
                const std::size_t expected = e->preservesDuration() ? in.numFrames()
                    : static_cast<std::size_t>(std::llround(double(in.numFrames()) / ratio));
                CHECK(out.numFrames() == expected, "length " << out.numFrames() << " expected " << expected);
                for (double v : out.channels[0]) if (!std::isfinite(v)) { CHECK(false, "non-finite sample"); break; }
                const double f = frequency(out.channels[0], 48000), target = 2000 * ratio;
                const double cents = 1200 * std::log2(f / target);
                const double g = 20 * std::log10(rmsMiddle(out.channels[0]) / rmsMiddle(in.channels[0]));
                std::cout << "  sine: " << cents << " cents, level " << g << " dB\n";
                // Strict for our own engines. Signalsmith Stretch detunes and loses tonal level at these
                // ratios: printed here and listed in the README, not treated as a build failure.
                if (id.rfind("ss-", 0) != 0) {
                    CHECK(std::fabs(cents) < 2.0, "pitch error " << cents << " cents");
                    CHECK(std::fabs(g) < 1.5, "level change " << g << " dB");
                }
            });
        }
        test("engine " + id + ": time alignment of a noise burst at -36 st (sanity: within 250 ms)", [&] {
            auto e = createEngine(id);
            AudioBuffer in(1, 96000, 48000);
            unsigned long long z = 7;
            for (std::size_t i = 0; i < 4800; ++i) {
                z = z * 6364136223846793005ull + 1442695040888963407ull;
                in.channels[0][24000 + i] = (double((z >> 33) % 20001) / 10000.0 - 1.0) * std::exp(-double(i) / 1000.0);
            }
            PitchSettings s; s.semitones = -36;
            AudioBuffer out = e->process(in, s);
            const double expected = e->preservesDuration() ? 0.5 : 0.5 / pitchRatio(-36);
            const double shift = 1000 * (firstOnsetSeconds(out) - expected);
            std::cout << "  onset shift " << shift << " ms\n";
            CHECK(std::fabs(shift) < 250.0, "onset shift " << shift << " ms");
            if (id.rfind("sel-", 0) == 0) {      // selection must never drop the main event
                const double lost = peakDbfs(createEngine("varispeed")->process(in, s)) - peakDbfs(out);
                CHECK(lost < 6.0, "main event lost: peak " << lost << " dB below the varispeed");
            }
        });
        test("engine " + id + ": identical stereo channels stay identical (correlation > 0.999)", [&] {
            auto e = createEngine(id);
            AudioBuffer in = sine(1500, 1.0, 0.2, 2);
            for (std::size_t i = 0; i < in.numFrames(); i += 4000) { in.channels[0][i] += 0.3; in.channels[1][i] += 0.3; }
            PitchSettings s; s.semitones = -24;
            AudioBuffer out = e->process(in, s);
            const double c = stereoCorrelation(out);
            CHECK(c > 0.999, "correlation " << c);
        });
    }

    for (const std::string id : {"sel-transient", "sel-tonal", "sel-texture"})
        test("engine " + id + ": duration factor, varispeed at full duration, no clicks at the joins", [&] {
            AudioBuffer in(2, 48000, 48000);                  // decaying noise bursts, channels differ
            unsigned long long z = 11;
            for (std::size_t i = 0; i < in.numFrames(); ++i)
                for (auto &c : in.channels) {
                    z = z * 6364136223846793005ull + 1442695040888963407ull;
                    c[i] = 0.3 * (double((z >> 33) % 20001) / 10000.0 - 1.0) * std::exp(-double(i % 7000) / 900.0);
                }
            PitchSettings s; s.semitones = -36;
            const AudioBuffer full = createEngine("varispeed")->process(in, s);
            auto e = createEngine(id);
            s.durationFactor = 8;
            CHECK(e->process(in, s).channels == full.channels, "not the varispeed at full duration");
            for (double d : {1.0, 2.5}) {
                s.durationFactor = d;
                AudioBuffer out = e->process(in, s);
                CHECK(out.numFrames() == std::size_t(std::lround(48000 * d)), "length at x" << d);
                // The varispeed holds nothing above 3 kHz: whatever is there comes from the joins.
                std::vector<double> x = out.channels[0];
                for (std::size_t pass = 0; pass < 2; ++pass) {
                    auto low = resample(resample(x, 6.0, x.size() / 6), 1.0 / 6.0, x.size());   // below 4 kHz
                    for (std::size_t i = 0; i < x.size(); ++i) x[i] -= low[i];
                }
                double hi = 0, all = 0;
                for (std::size_t i = 6000; i + 6000 < x.size(); ++i) { hi += x[i] * x[i]; all += std::pow(out.channels[0][i], 2); }
                const double db = 10 * std::log10(hi / all + 1e-30);
                std::cout << "  x" << d << ": " << e->report() << "; join noise " << db << " dB\n";
                CHECK(db < -60, "clicks: " << db << " dB");
            }
        });

    for (const std::string id : {"sel-transient", "sel-tonal", "sel-texture"})
        test("engine " + id + ": a ringing sound decays smoothly at -48 st, without steps", [&] {
            AudioBuffer in(1, 144000, 48000);                 // inharmonic partials, highs decay faster
            for (int k = 1; k <= 8; ++k)
                for (std::size_t i = 0; i < in.numFrames(); ++i) {
                    const double t = double(i) / 48000;
                    in.channels[0][i] += 0.1 * std::sin(2 * std::numbers::pi * 640 * std::pow(k, 1.4) * t + k) * std::exp(-t * (0.5 + 0.2 * k));
                }
            PitchSettings s; s.semitones = -48;
            const AudioBuffer out = createEngine(id)->process(in, s);
            auto contour = [](const std::vector<double> &x) {  // 200 ms RMS every 50 ms, in dB
                std::vector<double> L;
                for (std::size_t i = 9600; i + 19200 < x.size(); i += 2400) {
                    double e = 0;
                    for (std::size_t j = i; j < i + 9600; ++j) e += x[j] * x[j];
                    L.push_back(10 * std::log10(e / 9600 + 1e-30));
                }
                return L;
            };
            const auto a = contour(in.channels[0]), b = contour(out.channels[0]);
            double mean = 0, dev = 0;
            for (std::size_t i = 0; i < a.size(); ++i) mean += (b[i] - a[i]) / double(a.size());
            for (std::size_t i = 0; i < a.size(); ++i) dev += std::pow(b[i] - a[i] - mean, 2) / double(a.size());
            dev = std::sqrt(dev);
            std::cout << "  deviation from the source's decay: " << dev << " dB\n";
            CHECK(dev < 0.35, "stepped decay: " << dev << " dB");
        });

    // Crackles with highs: noise bursts whose level and decay vary. topHz: brick-wall limit of the content.
    auto crackles = [](double seconds, std::size_t channels, double topHz) {
        AudioBuffer b(channels, std::size_t(seconds * 48000), 48000);
        unsigned long long z = 5;
        auto rnd = [&] { z = z * 6364136223846793005ull + 1442695040888963407ull; return double((z >> 33) % 100001) / 50000.0 - 1.0; };
        for (std::size_t t0 = 2400; t0 + 2400 < b.numFrames(); t0 += 2400 + std::size_t(2000 * (rnd() + 1))) {
            const double amp = 0.1 + 0.15 * (rnd() + 1), tau = 100 + 300 * (rnd() + 1);
            for (std::size_t i = 0; i < 4000 && t0 + i < b.numFrames(); ++i)
                for (auto &c : b.channels) c[t0 + i] += amp * rnd() * std::exp(-double(i) / tau);
        }
        b.channels = bandFilter(b.channels, 0, topHz, 48000, 0.01);
        return b;
    };
    auto bandDb = [](const AudioBuffer &b, double lo, double hi) {
        double e = 0;
        for (const auto &c : bandFilter(b.channels, lo, hi, 48000)) for (double v : c) e += v * v;
        return 10 * std::log10(e + 1e-30);
    };

    test("highs: fills every octave above the junction, leaves the base alone, base + highs is the output", [&] {
        const AudioBuffer in = crackles(1.0, 2, 0);
        for (double st : {-24.0, -31.0, -48.0}) {
            PitchSettings s; s.semitones = st;
            const AudioBuffer low = createEngine("sel-transient")->process(in, s);
            const auto r = reconstructHighs(low, in, st);
            CHECK(r.highs.numFrames() == low.numFrames() && r.base.numFrames() == low.numFrames(), "length");
            for (auto &c : r.highs.channels) for (double v : c) if (!std::isfinite(v)) { CHECK(false, "non-finite sample"); return; }
            const double j = r.junctionHz;
            CHECK(std::fabs(bandDb(r.base, 40, j * 0.8) - bandDb(low, 40, j * 0.8)) < 0.01, "base changed below the junction");
            CHECK(bandDb(r.highs, 20, j * 0.8) < bandDb(r.base, 20, j * 0.8) - 40, "highs leak under the junction");
            double previous = bandDb(r.base, j / 2, j);
            for (double f = j; f < 18000; f *= 2) {        // no empty octave, no octave jumping out
                const double e = bandDb(r.highs, f, std::min(20000.0, 2 * f));
                CHECK(e - previous > -16 && e - previous < 8, "st " << st << ", octave at " << f << " Hz: " << e - previous << " dB from the one below");
                previous = e;
            }
        }
    });

    test("highs: silence stays silent, attacks stay in place", [&] {
        const AudioBuffer in = crackles(1.0, 1, 0);          // nothing before 50 ms
        PitchSettings s; s.semitones = -36;
        const AudioBuffer low = createEngine("varispeed")->process(in, s);
        const auto r = reconstructHighs(low, in, -36);
        const double shift = 1000 * (firstOnsetSeconds(r.highs) - firstOnsetSeconds(low));
        std::cout << "  highs start " << shift << " ms from the base\n";
        CHECK(std::fabs(shift) < 15, "onset shift " << shift << " ms");
        AudioBuffer silent(1, 48000, 48000);
        const auto q = reconstructHighs(silent, in, -36);
        CHECK(peakDbfs(q.highs) < -200, "sound added to silence");
    });

    test("highs: brightness raises the highs, source with a 12 kHz limit is handled", [&] {
        const AudioBuffer in = crackles(1.0, 1, 12000);
        CHECK(std::fabs(contentTopHz(in) - 12000) < 1000, "content limit found at " << contentTopHz(in));
        CHECK(contentTopHz(crackles(1.0, 1, 0)) > 19000, "false limit at " << contentTopHz(crackles(1.0, 1, 0)));
        PitchSettings s; s.semitones = -24;
        const AudioBuffer low = createEngine("varispeed")->process(in, s);
        ReconstructionSettings a, b; b.brightness = 100;
        const auto r0 = reconstructHighs(low, in, -24, a), r1 = reconstructHighs(low, in, -24, b);
        CHECK(std::fabs(r0.junctionHz - 3000) < 250, "junction " << r0.junctionHz);
        CHECK(bandDb(r1.highs, 3000, 12000) > bandDb(r0.highs, 3000, 12000) + 2, "no brighter at 100");
    });

    test("recordings above 48 kHz: the real ultrasonic content is used", [&] {
        // Bursts with content up to `top` over a steady noise floor that covers the whole band.
        auto hires = [](double rate, double top, double floor) {
            AudioBuffer b(1, std::size_t(rate), rate);
            unsigned long x = 1;
            auto noise = [&] { x = (x * 1103515245UL + 12345UL) & 0x7fffffffUL; return double(x >> 8) / 4194304.0 - 1.0; };
            for (std::size_t i = 0; i < b.numFrames(); ++i) b.channels[0][i] = 0.3 * noise() * std::exp(-double(i % std::size_t(rate / 4)) / (0.03 * rate));
            b.channels = bandFilter(b.channels, 0, top, rate);
            for (double &v : b.channels[0]) v += floor * noise();
            return b;
        };
        const AudioBuffer in = hires(192000, 50000, 1e-4);
        CHECK(std::fabs(realBandwidthHz(in) - 50000) < 7000, "content limit found at " << realBandwidthHz(in));
        CHECK(realBandwidthHz(hires(96000, 0, 1e-4)) > 42000, "false limit at " << realBandwidthHz(hires(96000, 0, 1e-4)));
        const SourceSound s = prepareSource(in);
        CHECK(s.highResolution() && s.slow == 4 && s.donorSlow > 2 && s.donorSlow < 3, "prepared: slow " << s.slow << ", donor " << s.donorSlow);
        PitchSettings p; p.semitones = -24;
        CHECK(createEngine("varispeed")->process(s.play, s.forEngine(p)).channels == in.channels, "192 kHz at -24 is not the recording itself");
        p.semitones = -36;
        const AudioBuffer low = createEngine("sel-transient")->process(s.play, s.forEngine(p));
        CHECK(low.numFrames() == 48000 && low.sampleRate == 48000, "x1 length " << low.numFrames());
        ReconstructionSettings r; r.sourceSlow = s.donorSlow;
        const auto res = reconstructHighs(low, s.donorSound(), s.donorSemitones(-36), r);
        CHECK(std::fabs(res.junctionHz - realBandwidthHz(in) / 8) < 600, "junction " << res.junctionHz);
        CHECK(bandDb(res.highs, 8000, 16000) > bandDb(res.base, 8000, 16000) + 20, "nothing rebuilt above the real content");
        // Brightness also reaches the real highs, even when nothing has to be rebuilt.
        const AudioBuffer original = s.atOriginalSpeed();
        ReconstructionSettings b = r; b.brightness = 100; b.balance = &original; b.balanceFromHz = s.brightFromHz(-36);
        const auto bright = reconstructHighs(low, s.donorSound(), s.donorSemitones(-36), b);
        CHECK(bandDb(bright.base, 3500, 5000) >= bandDb(res.base, 3500, 5000), "real highs not brighter");
        // A file converted up from 48 kHz has nothing more to offer: same result as the 48 kHz file.
        const AudioBuffer plain = crackles(1.0, 1, 0);
        AudioBuffer up(1, 192000, 192000); up.channels[0] = resample(plain.channels[0], 0.25, 192000);
        CHECK(!prepareSource(up).highResolution() && prepareSource(up).play.sampleRate == 48000, "converted file taken for a real one, " << realBandwidthHz(up));
        AudioBuffer from96(1, 192000, 192000); from96.channels[0] = resample(hires(96000, 0, 1e-4).channels[0], 0.5, 192000);
        CHECK(realBandwidthHz(from96) > 41000 && realBandwidthHz(from96) < 48000, "96 kHz file converted to 192: " << realBandwidthHz(from96));
        CHECK(!prepareSource(in, true).highResolution() && !prepareSource(plain).highResolution(), "48 kHz path");
    });

    test("highs: the same moment does not stutter", [&] {
        AudioBuffer in(1, 24000, 48000);                      // half a second of noise has to last 8 s
        unsigned long long z = 11;
        for (double &v : in.channels[0]) { z = z * 6364136223846793005ull + 1442695040888963407ull; v = double((z >> 33) % 100001) / 250000.0 - 0.2; }
        const auto h = bandFilter(reconstructHighs(createEngine("varispeed")->process(in, {-48}), in, -48).highs.channels, 2500, 5000, 48000)[0];
        std::vector<double> y, sum{0.0};                      // 12 kHz is enough for this band
        for (std::size_t i = 0; i < h.size(); i += 4) { y.push_back(h[i]); sum.push_back(sum.back() + h[i] * h[i]); }
        // Share of 60 ms windows that come back almost identical within the next second.
        constexpr long W = 720, REACH = 12000;
        int windows = 0, repeats = 0;
        for (long i = 0; i + W + REACH < long(y.size()); i += W / 2) {
            const double e = sum[std::size_t(i + W)] - sum[std::size_t(i)];
            ++windows;
            for (long d = 240; d < REACH; ++d) {
                double dot = 0;
                for (long k = 0; k < W; ++k) dot += y[std::size_t(i + k)] * y[std::size_t(i + d + k)];
                if (std::fabs(dot) > 0.7 * std::sqrt(e * (sum[std::size_t(i + d + W)] - sum[std::size_t(i + d)]))) { ++repeats; break; }
            }
        }
        std::cout << "  " << repeats << " of " << windows << " windows repeated\n";
        CHECK(windows > 200 && repeats < 0.09 * windows, repeats << " of " << windows << " windows repeated");
    });

    test("highs: steady partials stay steady", [&] {
        AudioBuffer in(1, 72000, 48000);
        for (double f : {900.0, 1430.0, 2210.0, 3170.0, 4630.0, 6890.0, 9210.0, 12470.0, 15310.0, 17730.0})
            for (std::size_t i = 0; i < in.numFrames(); ++i)
                in.channels[0][i] += 0.05 * std::sqrt(900 / f) * std::sin(2 * 3.14159265358979 * f * double(i) / 48000) * std::exp(-double(i) / 40000);
        const auto r = reconstructHighs(createEngine("varispeed")->process(in, {-24}), in, -24);
        for (double lo : {5500.0, 11500.0}) {
            const auto y = bandFilter(r.highs.channels, lo, lo * 1.6, 48000)[0];
            std::vector<double> level;                                   // dB every 5 ms over 20 ms
            for (std::size_t i = 48000; i + 960 < 192000; i += 240) { double e = 0; for (std::size_t k = 0; k < 960; ++k) e += y[i + k] * y[i + k]; level.push_back(10 * std::log10(e + 1e-30)); }
            double dev = 0; int n = 0;
            for (std::size_t i = 20; i + 20 < level.size(); ++i, ++n) { double m = 0; for (std::size_t k = i - 20; k <= i + 20; ++k) m += level[k] / 41; dev += (level[i] - m) * (level[i] - m); }
            dev = std::sqrt(dev / n);
            std::cout << "  ripple above " << lo << " Hz: " << dev << " dB\n";
            CHECK(dev < 0.5, "ripple " << dev << " dB above " << lo << " Hz");
        }
    });

    test("highs: very short sound", [&] {
        const AudioBuffer in = crackles(0.12, 1, 0);
        PitchSettings s; s.semitones = -48;
        const auto r = reconstructHighs(createEngine("sel-transient")->process(in, s), in, -48);
        for (double v : r.highs.channels[0]) if (!std::isfinite(v)) { CHECK(false, "non-finite sample"); break; }
    });

    test("parallel loops and transform", [&] {
        for (std::size_t n : {0u, 1u, 7u, 100000u}) {
            std::vector<int> hits(n, 0);
            parallelFor(n, 3, [&](std::size_t a, std::size_t b) { parallelFor(b - a, 1, [&](std::size_t c, std::size_t d) { for (std::size_t i = c; i < d; ++i) ++hits[a + i]; }); });
            CHECK(std::all_of(hits.begin(), hits.end(), [](int h) { return h == 1; }), "each index exactly once, n = " << n);
        }
        bool caught = false;
        try { parallelFor(1000, 1, [](std::size_t a, std::size_t) { if (a > 400) throw std::runtime_error("x"); }); } catch (const std::runtime_error &) { caught = true; }
        CHECK(caught, "exception lost");
        std::atomic<int> after{0};
        parallelFor(1000, 1, [&](std::size_t a, std::size_t b) { after += int(b - a); });
        CHECK(after == 1000, "pool unusable after an exception");
        for (int bits : {0, 3, 9, 14, 15, 18}) {                 // a single tone lands in one bin, and forward twice = reversed input
            const std::size_t n = std::size_t(1) << bits, bin = n / 3;
            std::vector<std::complex<double>> z(n);
            for (std::size_t i = 0; i < n; ++i) z[i] = std::polar(1.0, 2 * std::numbers::pi * double((bin * i) % n) / double(n)) + double(i % 5);
            const auto x = z;
            fft(z);
            if (n > 100) CHECK(std::abs(z[bin]) > 0.9 * double(n), "tone missing, n = " << n);
            fft(z);
            double worst = 0;
            for (std::size_t i = 0; i < n; ++i) worst = std::max(worst, std::abs(z[i] / double(n) - x[(n - i) % n]));
            CHECK(worst < 1e-11, "n = " << n << ", error " << worst);
        }
    });

    test("progress: advances steadily to the end and leaves the sound alone", [&] {
        const AudioBuffer in = crackles(1.0, 2, 0);
        std::mutex m; std::vector<double> seen;
        const ProgressFn listen = [&](double f) { std::lock_guard<std::mutex> l(m); seen.push_back(f); };
        auto check = [&](const std::string &what) {
            std::sort(seen.begin(), seen.end());
            double gap = seen.empty() ? 1.0 : std::max(seen.front(), 1.0 - seen.back());
            for (std::size_t i = 1; i < seen.size(); ++i) gap = std::max(gap, seen[i] - seen[i - 1]);
            CHECK(!seen.empty() && seen.front() >= 0 && seen.back() <= 1, what << ": out of range");
            CHECK(gap < 0.3, what << ": jumps by " << 100 * gap << " points");
            seen.clear();
        };
        for (const std::string id : {"varispeed", "sel-transient", "sel-tonal"}) {
            PitchSettings quiet; quiet.semitones = -36;
            PitchSettings heard = quiet; heard.progress = listen;
            const auto b = createEngine(id)->process(crackles(1.0, 2, 0), heard);
            check(id);
            CHECK(b.channels == createEngine(id)->process(in, quiet).channels, id << ": different sound");
        }
        PitchSettings s; s.semitones = -36;
        const AudioBuffer low = createEngine("varispeed")->process(in, s);
        ReconstructionSettings heard; heard.progress = listen;
        const auto r = reconstructHighs(low, in, -36, heard);
        check("highs");
        CHECK(r.highs.channels == reconstructHighs(low, in, -36).highs.channels, "highs: different sound");
    });

    test("progress bar: what it shows", [&] {
        std::ostringstream shown;
        { ProgressBar bar(shown, true, "x"); bar.set(0.5); bar.set(0.2); bar.finish(); }
        CHECK(shown.str().find("100%  finished in ") != std::string::npos, "no end: " << shown.str());
        shown.str("");
        { ProgressBar bar(shown, true, "x"); bar.set(1.0); std::this_thread::sleep_for(std::chrono::milliseconds(400)); }
        CHECK(shown.str().find("99%") != std::string::npos && shown.str().find("100%") == std::string::npos, "claims success without finish(): " << shown.str());
        shown.str("");
        { ProgressBar bar(shown, false, "x"); bar.set(0.5); bar.finish(); }
        CHECK(shown.str().empty(), "writes although hidden");
        CHECK(duration(7.2) == "8 s" && duration(125) == "2 min 05 s", duration(7.2) << ", " << duration(125));
    });

    test("dropped files: questions, defaults, names, no overwriting", [&] {
        const fs::path dir = tmp / fs::path(u8"dropped \u00e9 & co");
        fs::create_directories(dir);
        AudioBuffer in = crackles(0.4, 2, 0);
        writeWavFloat32(dir / "a sound.wav", in);
        AudioBuffer hires(1, 38400, 96000);
        for (std::size_t i = 0; i < 38400; ++i) hires.channels[0][i] = 0.2 * std::sin(0.05 * double(i)) * std::exp(-double(i) / 9000);
        writeWavFloat32(dir / "hires.wav", hires);
        auto run = [&](const std::vector<std::string> &names, const std::string &answers) {
            std::vector<std::string> args{"epe"};
            for (auto &n : names) { const auto u = (dir / n).u8string(); args.emplace_back(u.begin(), u.end()); }
            std::istringstream typed(answers); std::ostringstream shown;
            auto *i = std::cin.rdbuf(typed.rdbuf()); auto *o = std::cout.rdbuf(shown.rdbuf());
            std::cin.clear();
            const int code = runCommandLine(args);
            std::cin.rdbuf(i); std::cout.rdbuf(o); std::cin.clear();
            return code;
        };
        CHECK(run({"a sound.wav", "hires.wav"}, "") == 0, "defaults");             // Enter everywhere
        CHECK(readWav(dir / "a sound_-48st_x1_transient_highs0.wav").numFrames() == in.numFrames(), "default length");
        CHECK(readWav(dir / "hires_-48st_x1_transient_highs0.wav").sampleRate == 48000, "96 kHz input");
        CHECK(run({"a sound.wav"}, "\n\n\n\n\n") == 0 && fs::exists(dir / "a sound_-48st_x1_transient_highs0_2.wav"), "existing file kept");
        CHECK(run({"a sound.wav"}, "abc\n-24\nV\nn\n\n") == 0, "wrong answer, then varispeed");
        CHECK(readWav(dir / "a sound_-24st_varispeed.wav").numFrames() == 4 * in.numFrames(), "varispeed length");
        CHECK(run({"a sound.wav"}, "24\n9\n2\n2\n30\n\n") == 0, "length out of range, then 2");
        CHECK(readWav(dir / "a sound_-24st_x2_tonal_highs30.wav").numFrames() == 2 * in.numFrames(), "x2 length");
        std::ofstream(dir / "not audio.wav") << "hello";
        CHECK(run({"not audio.wav", "a sound.wav"}, "24\nv\nn\n\n") == 1 && fs::exists(dir / "a sound_-24st_varispeed_2.wav"), "one bad file does not stop the others");
    });

    test("benchmark runs on the synthetic signals (one pitch, all engines)", [&] {
        const fs::path corpus = tmp / "corpus" / "synthetic", out = tmp / "bench";
        fs::remove_all(tmp / "corpus"); fs::remove_all(out);
        auto files = writeTestSignals(corpus);
        CHECK(files.size() == 8, "test signals");
        for (std::size_t i = 2; i < files.size(); ++i) fs::remove(files[i]);   // keep it quick
        BenchmarkOptions o; o.corpus = tmp / "corpus"; o.out = out; o.semitones = {-24};
        std::ostringstream log;
        CHECK(runBenchmark(o, log) == 0, "benchmark failed:\n" << log.str());
        CHECK(fs::exists(out / "results.csv"), "results.csv");
        AudioBuffer r = readWav(out / "synthetic" / "sine_1k" / "sine_1k__m24__varispeed.wav");
        CHECK(peakDbfs(r) <= -0.99, "peak above -1 dBFS");
    });

    std::cout << (failures ? "FAILED: " + std::to_string(failures) + " check(s)\n" : "all tests passed\n");
    return failures ? 1 : 0;
}
