#include "app/CommandLine.h"

#include <chrono>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include "analysis/Loudness.h"
#include "app/Benchmark.h"
#include "app/ProgressBar.h"
#include "app/TestSignals.h"
#include "core/AudioFile.h"
#include "pitch/IPitchEngine.h"
#include "pitch/SourceSound.h"
#include "reconstruction/SpectralReconstruction.h"

namespace fs = std::filesystem;

namespace epe {
namespace {

const char *USAGE = R"(Extreme Pitch Engine - offline extreme pitch-down

Easiest: drag one or more WAV files onto the epe.exe icon and answer the questions.

Usage:
  epe <file.wav> [more files]
      Same as dragging the files onto the icon: asks for the settings, writes next to each file.
  epe engines
      List the pitch engines built into this executable.
  epe process <input.wav> <output.wav> --engine <id> --semitones <st>
              [--duration <factor>] [--highs <0-100>] [--layers] [--convert] [--seed <n>]
      Pitch one file down. Output: 48 kHz 32-bit float WAV.
      Recordings above 48 kHz are used as they are: their real ultrasonic content comes down.
      --duration: output / input duration, 1 (default) up to the varispeed factor (4 / 8 / 16).
      --highs: rebuild the empty octaves from the recording itself.
               0 = natural slope, 100 = spectral balance of the source.
      --layers: also write <output>_base.wav and <output>_highs.wav; their sum is the output.
      --convert: convert to 48 kHz first, which discards the ultrasonic content (for comparisons).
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

std::string toUtf8(const fs::path &p) { const auto u = p.u8string(); return std::string(u.begin(), u.end()); }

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
    if (a.has("highs") && !(toNumber(a.get("highs"), "highs") >= 0 && toNumber(a.get("highs"), "highs") <= 100))
        throw std::invalid_argument("highs must be between 0 and 100");
    if (a.has("layers") && !a.has("highs")) throw std::invalid_argument("--layers needs --highs");
    const AudioBuffer file = readWav(toPath(a.positional[0]));
    const SourceSound sound = prepareSource(file, a.has("convert"));
    if (!sound.report().empty()) std::cout << sound.report() << "\n" << std::flush;
    const AudioBuffer &in = sound.play, &donor = sound.donorSound();
    const double semitones = s.semitones;
    s = sound.forEngine(s);
    const bool withHighs = a.has("highs");
    const double lengthened = engine->preservesDuration() ? s.durationFactor : 1 / pitchRatio(s.semitones);
    const double engineCost = engine->estimatedSeconds(in.numFrames(), in.numChannels(), s);
    const double highsCost = withHighs ? reconstructionSeconds(std::size_t(double(in.numFrames()) * lengthened), donor.numFrames(), in.numChannels(), sound.donorSemitones(semitones)) : 0;
    const auto t0 = std::chrono::steady_clock::now();
    ProgressBar bar(std::cout, outputIsWindow(), toUtf8(toPath(a.positional[0]).filename()));
    Stages stages([&](double f) { bar.set(f); }, engineCost + highsCost);
    s.progress = stages.next(engineCost);
    AudioBuffer out = engine->process(in, s);
    std::string highs;
    if (withHighs) {
        ReconstructionSettings r;
        r.progress = stages.next(highsCost);
        r.brightness = toNumber(a.get("highs"), "highs");
        AudioBuffer original;
        if (r.brightness > 0) { original = sound.atOriginalSpeed(); r.balance = &original; }
        r.balanceFromHz = sound.brightFromHz(semitones);
        r.sourceSlow = sound.donorSlow;
        auto res = reconstructHighs(out, donor, sound.donorSemitones(semitones), r);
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
    }
    writeWavFloat32(toPath(a.positional[1]), out);
    bar.finish();
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << engine->id() << ": " << file.durationSeconds() << " s -> " << out.durationSeconds() << " s in "
              << sec << " s, peak " << peakDbfs(out) << " dBFS\n";
    if (!highs.empty()) std::cout << highs << "\n";
    if (!engine->report().empty()) std::cout << engine->report() << "\n";
    if (peakDbfs(out) > 0) std::cout << "warning: output peaks above 0 dBFS (float file: not clipped, lower the level before use)\n";
    return 0;
}

// Asks until `accept` returns true. An empty answer, or the end of the input, takes the default.
std::string ask(const std::string &question, const std::string &def, const std::function<bool(const std::string &)> &accept) {
    for (;;) {
        std::cout << question << " [" << def << "]: " << std::flush;
        std::string line;
        if (!std::getline(std::cin, line)) { std::cout << "\n"; return def; }
        std::string v;
        for (char c : line) if (!std::isspace(static_cast<unsigned char>(c))) v += char(std::tolower(static_cast<unsigned char>(c)));
        if (v.empty()) return def;
        if (accept(v)) return v;
        std::cout << "  Not understood, please try again.\n";
    }
}

bool numberBetween(const std::string &s, double lo, double hi) {
    try { const double v = toNumber(s, "number"); return v >= lo && v <= hi; } catch (const std::exception &) { return false; }
}

// Files dropped on the icon: a few questions, then one render next to each file.
int cmdDropped(const std::vector<std::string> &files) {
    std::cout << "Extreme Pitch Engine " << EPE_VERSION << "\n\n";
    for (auto &f : files) std::cout << "  " << toUtf8(toPath(f).filename()) << "\n";
    std::cout << "\nPress Enter to accept the value in [brackets].\n\n";

    std::string st = ask("How many semitones down? 24 to 48", "48",
                         [](const std::string &v) { return numberBetween(v[0] == '-' ? v.substr(1) : v, 24, 48); });
    if (st[0] == '-') st.erase(0, 1);
    std::ostringstream most;
    most << std::floor(10 / pitchRatio(-toNumber(st, "semitones"))) / 10;
    const double longest = toNumber(most.str(), "length");
    const std::string len = ask("Length? 1 = same as the original, up to " + most.str() + " = times longer, v = varispeed (tape)", "1",
                                [&](const std::string &v) { return v == "v" || numberBetween(v, 1, longest); });
    std::string engine = "varispeed";
    if (len != "v") {
        const std::string kind = ask("Kind of sound? 1 = impacts and crackles, 2 = ringing or tonal, 3 = steady texture", "1",
                                     [](const std::string &v) { return v == "1" || v == "2" || v == "3"; });
        engine = kind == "1" ? "sel-transient" : kind == "2" ? "sel-tonal" : "sel-texture";
    }
    const std::string highs = ask("Highs? 0 = natural, 100 = as bright as the original, n = none", "0",
                                  [](const std::string &v) { return v == "n" || numberBetween(v, 0, 100); });

    int failed = 0, number = 0;
    for (auto &f : files) {
        const fs::path in = toPath(f);
        const std::string name = toUtf8(in.stem()) + "_-" + st + "st_" + (len == "v" ? "varispeed" : "x" + len)
                               + (len == "v" ? "" : "_" + engine.substr(4)) + (highs == "n" ? "" : "_highs" + highs);
        fs::path out = in.parent_path() / toPath(name + ".wav");
        for (int i = 2; fs::exists(out); ++i) out = in.parent_path() / toPath(name + "_" + std::to_string(i) + ".wav");   // never overwrite
        std::cout << "\n";
        if (files.size() > 1) std::cout << "File " << ++number << " of " << files.size() << ": ";
        std::cout << toUtf8(in.filename()) << "\n" << std::flush;
        try {
            std::vector<std::string> a{"epe", "process", f, toUtf8(out), "--engine", engine, "--semitones", "-" + st};
            if (len != "v") { a.push_back("--duration"); a.push_back(len); }
            if (highs != "n") { a.push_back("--highs"); a.push_back(highs); }
            if (cmdProcess(parse(a, 2, {"layers", "convert"}))) throw std::runtime_error("could not process the file");
            std::cout << "Saved: " << toUtf8(out) << "\n";
        } catch (const std::exception &e) { std::cout << "error: " << e.what() << "\n"; ++failed; }
    }
    std::cout << "\n==== ALL DONE: " << files.size() - std::size_t(failed) << " of " << files.size() << (files.size() > 1 ? " files" : " file") << " written ====\n"
              << (outputIsWindow() ? "\a" : "") << "\nPress Enter to close." << std::flush;
    std::string line; std::getline(std::cin, line);
    std::cout << "\n";
    return failed ? 1 : 0;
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
        if (args.size() < 2) {                       // also a double click on the icon: keep the window open
            std::cout << USAGE << "\nPress Enter to close." << std::flush;
            std::string line; std::getline(std::cin, line);
            return 2;
        }
        const std::string cmd = args[1];
        std::error_code ec;
        if (fs::is_regular_file(toPath(cmd), ec)) return cmdDropped({args.begin() + 1, args.end()});
        if (cmd == "--version") { std::cout << "epe " << EPE_VERSION << "\n"; return 0; }
        if (cmd == "--help" || cmd == "help") { std::cout << USAGE; return 0; }
        if (cmd == "engines") {
            for (auto &id : engineIds()) {
                auto e = createEngine(id);
                std::cout << id << "\t" << e->description() << " [" << e->library() << "]\n";
            }
            return 0;
        }
        if (cmd == "process") return cmdProcess(parse(args, 2, {"layers", "convert"}));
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
