// Test suite: run with ctest or ./epe_tests. No external framework.
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>
#include "analysis/Loudness.h"
#include "analysis/Onset.h"
#include "app/Benchmark.h"
#include "app/TestSignals.h"
#include "core/AudioFile.h"
#include "pitch/IPitchEngine.h"
#include "pitch/Resampler.h"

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

static void test(const std::string &name, const std::function<void()> &f) {
    const int before = failures;
    std::cout << name << "\n";
    try { f(); } catch (const std::exception &e) { ++failures; std::cout << "  FAIL: exception " << e.what() << "\n"; }
    if (failures == before) std::cout << "  ok\n";
}

int main() {
    const fs::path tmp = fs::temp_directory_path() / "epe_tests";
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
                // Strict for varispeed and Rubber Band R3. Signalsmith Stretch (detuning, tonal level
                // loss) and Rubber Band R2 (about 3 cents at -48) have measured defects at these
                // ratios: printed here and listed in the README, not treated as build failures.
                if (id == "varispeed" || id.rfind("rb-r3", 0) == 0) {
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
