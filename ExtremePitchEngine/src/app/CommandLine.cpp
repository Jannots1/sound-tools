#include "app/CommandLine.h"

#include <chrono>
#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include "analysis/Loudness.h"
#include "app/Benchmark.h"
#include "app/TestSignals.h"
#include "core/AudioFile.h"
#include "pitch/IPitchEngine.h"
#include "reconstruction/SpectralReconstruction.h"

namespace fs = std::filesystem;

namespace epe {
namespace {

const char *USAGE = R"(Extreme Pitch Engine - offline extreme pitch-down (phase 1: pitch engines and benchmark)

Usage:
  epe engines
      List the pitch engines built into this executable.
  epe process <input.wav> <output.wav> --engine <id> --semitones <st>
              [--duration <factor>] [--highs <0-100>] [--layers] [--seed <n>]
      Pitch one file down. Output: 32-bit float WAV, same sample rate as the input.
      --duration: output / input duration, 1 (default) up to the varispeed factor (4 / 8 / 16).
      --highs: rebuild the empty octaves from the recording itself (48 kHz input).
               0 = natural slope, 100 = spectral balance of the source.
      --layers: also write <output>_base.wav and <output>_highs.wav; their sum is the output.
  epe bench <corpus_dir> <out_dir> [--semitones -24,-36,-48] [--engines id,id,...]
              [--durations 1,2,4] [--highs 0,40] [--no-level-match]
      Render every WAV of the corpus (sub-folders = categories) with every engine and pitch.
      Writes level-matched 48 kHz float WAV files, results.csv and info.txt.
      --highs adds renders with rebuilt highs (suffix -h0, -h40) to the plain ones.
  epe gen-signals <dir>
      Write the synthetic test signals (48 kHz float).
  epe convert <input.wav> <output.wav>
      Convert to 48 kHz 32-bit float (high-quality sinc resampler).
  epe --version
)";

std::vector<std::string> splitList(const std::string &s) {
    std::vector<std::string> out; std::string item; std::istringstream in(s);
    while (std::getline(in, item, ',')) if (!item.empty()) out.push_back(item);
    return out;
}

double toNumber(const std::string &s, const std::string &what) {
    std::size_t used = 0; double v = 0;
    try { v = std::stod(s, &used); } catch (...) { used = 0; }
    if (used != s.size()) throw std::invalid_argument("invalid " + what + ": " + s);
    return v;
}

fs::path toPath(const std::string &s) { return fs::path(std::u8string(s.begin(), s.end())); }

struct Args {
    std::vector<std::string> positional;
    std::vector<std::pair<std::string, std::string>> options;   // --name value ("" for flags)
    bool has(const std::string &n) const { for (auto &o : options) if (o.first == n) return true; return false; }
    std::string get(const std::string &n, const std::string &def = "") const {
        for (auto &o : options) if (o.first == n) return o.second;
        return def;
    }
};

Args parse(const std::vector<std::string> &a, std::size_t from, const std::vector<std::string> &flags) {
    Args r;
    for (std::size_t i = from; i < a.size(); ++i) {
        if (a[i].rfind("--", 0) == 0 && a[i].size() > 2 && !std::isdigit(static_cast<unsigned char>(a[i][2]))) {
            const std::string name = a[i].substr(2);
            bool isFlag = false; for (auto &f : flags) if (f == name) isFlag = true;
            if (isFlag) r.options.emplace_back(name, "");
            else {
                if (i + 1 >= a.size()) throw std::invalid_argument("missing value after --" + name);
                r.options.emplace_back(name, a[++i]);
            }
        } else r.positional.push_back(a[i]);
    }
    return r;
}

double checkedSemitones(double st) {
    if (!(st < 0) || st < -60) throw std::invalid_argument("semitones must be negative (at least -60)");
    if (st > -24 || st < -48) std::cerr << "note: the project targets -24 to -48 semitones\n";
    return st;
}

int cmdProcess(const Args &a) {
    if (a.positional.size() != 2 || !a.has("engine") || !a.has("semitones")) { std::cerr << USAGE; return 2; }
    auto engine = createEngine(a.get("engine"));
    if (!engine) { std::cerr << "unknown engine: " << a.get("engine") << " (see: epe engines)\n"; return 2; }
    PitchSettings s;
    s.semitones = checkedSemitones(toNumber(a.get("semitones"), "semitones"));
    s.durationFactor = toNumber(a.get("duration", "1"), "duration");
    if (s.durationFactor < 1 || s.durationFactor > 1 / pitchRatio(s.semitones) + 1e-9) throw std::invalid_argument("duration must be between 1 and the varispeed factor");
    s.seed = static_cast<unsigned long>(toNumber(a.get("seed", "1"), "seed"));
    AudioBuffer in = readWav(toPath(a.positional[0]));
    if (std::fabs(in.sampleRate - 48000.0) > 0.5)
        std::cerr << "note: input is " << in.sampleRate << " Hz; the engine is designed for 48 kHz (see: epe convert)\n";
    const auto t0 = std::chrono::steady_clock::now();
    AudioBuffer out = engine->process(in, s);
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::string highs;
    if (a.has("highs")) {
        ReconstructionSettings r;
        r.brightness = toNumber(a.get("highs"), "highs");
        if (r.brightness < 0 || r.brightness > 100) throw std::invalid_argument("highs must be between 0 and 100");
        auto res = reconstructHighs(out, in, s.semitones, r);
        highs = res.report;
        for (std::size_t c = 0; c < out.numChannels(); ++c)
            for (std::size_t i = 0; i < out.numFrames(); ++i) out.channels[c][i] = res.base.channels[c][i] + res.highs.channels[c][i];
        if (a.has("layers")) {
            const fs::path p = toPath(a.positional[1]);
            for (auto [suffix, layer] : {std::pair{"_base", &res.base}, {"_highs", &res.highs}}) {
                fs::path q = p; q.replace_filename(p.stem()); q += suffix; q += p.extension();
                writeWavFloat32(q, *layer);
            }
        }
    } else if (a.has("layers")) throw std::invalid_argument("--layers needs --highs");
    writeWavFloat32(toPath(a.positional[1]), out);
    std::cout << engine->id() << ": " << in.durationSeconds() << " s -> " << out.durationSeconds() << " s in "
              << sec << " s, peak " << peakDbfs(out) << " dBFS\n";
    if (!highs.empty()) std::cout << highs << "\n";
    if (!engine->report().empty()) std::cout << engine->report() << "\n";
    if (peakDbfs(out) > 0) std::cout << "warning: output peaks above 0 dBFS (float file: not clipped, lower the level before use)\n";
    return 0;
}

int cmdBench(const Args &a) {
    if (a.positional.size() != 2) { std::cerr << USAGE; return 2; }
    BenchmarkOptions o;
    o.corpus = toPath(a.positional[0]); o.out = toPath(a.positional[1]);
    if (a.has("semitones")) {
        o.semitones.clear();
        for (auto &s : splitList(a.get("semitones"))) o.semitones.push_back(checkedSemitones(toNumber(s, "semitones")));
    }
    if (a.has("durations")) {
        o.durations.clear();
        for (auto &s : splitList(a.get("durations"))) o.durations.push_back(toNumber(s, "duration"));
    }
    if (a.has("highs")) for (auto &s : splitList(a.get("highs"))) o.highs.push_back(toNumber(s, "highs"));
    if (a.has("engines")) o.engines = splitList(a.get("engines"));
    o.levelMatch = !a.has("no-level-match");
    o.seed = static_cast<unsigned long>(toNumber(a.get("seed", "1"), "seed"));
    return runBenchmark(o, std::cout);
}

} // namespace

int runCommandLine(const std::vector<std::string> &args) {
    try {
        if (args.size() < 2) { std::cout << USAGE; return 2; }
        const std::string cmd = args[1];
        if (cmd == "--version") { std::cout << "epe " << EPE_VERSION << "\n"; return 0; }
        if (cmd == "--help" || cmd == "help") { std::cout << USAGE; return 0; }
        if (cmd == "engines") {
            for (auto &id : engineIds()) {
                auto e = createEngine(id);
                std::cout << id << "\t" << e->description() << " [" << e->library() << "]\n";
            }
            return 0;
        }
        if (cmd == "process") return cmdProcess(parse(args, 2, {"layers"}));
        if (cmd == "bench") return cmdBench(parse(args, 2, {"no-level-match"}));
        if (cmd == "gen-signals") {
            auto a = parse(args, 2, {});
            if (a.positional.size() != 1) { std::cerr << USAGE; return 2; }
            for (auto &p : writeTestSignals(toPath(a.positional[0]))) std::cout << p.string() << "\n";
            return 0;
        }
        if (cmd == "convert") {
            auto a = parse(args, 2, {});
            if (a.positional.size() != 2) { std::cerr << USAGE; return 2; }
            writeWavFloat32(toPath(a.positional[1]), convertTo48k(readWav(toPath(a.positional[0]))));
            return 0;
        }
        std::cerr << "unknown command: " << cmd << "\n" << USAGE;
        return 2;
    } catch (const std::exception &e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}

} // namespace epe
