#include "app/Benchmark.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include "analysis/Loudness.h"
#include "analysis/Onset.h"
#include "core/AudioFile.h"
#include "pitch/IPitchEngine.h"
#include "pitch/Resampler.h"
#include "reconstruction/SpectralReconstruction.h"

namespace fs = std::filesystem;

namespace epe {
namespace {

std::string u8(const fs::path &p) { auto s = p.u8string(); return std::string(s.begin(), s.end()); }

std::string stLabel(double st) {   // -24 -> m24, -30.5 -> m30p5
    std::ostringstream o; o << std::fabs(st);
    std::string s = o.str();
    std::replace(s.begin(), s.end(), '.', 'p');
    return (st < 0 ? "m" : "p") + s;
}

std::size_t badSamples(const AudioBuffer &b) {
    std::size_t k = 0;
    for (const auto &c : b.channels) for (double v : c) if (!std::isfinite(v)) ++k;
    return k;
}

struct Render {
    std::string engine, library;
    bool preservesDuration = true;
    AudioBuffer audio;
    double duration = 1;
    std::string label, report;
    double seconds = 0, loudness = 0, peak = 0, onsetShiftMs = 0, corr = 1;
    std::size_t bad = 0;
};

} // namespace

AudioBuffer convertTo48k(const AudioBuffer &in) {
    if (std::fabs(in.sampleRate - 48000.0) < 0.5) return in;
    const double step = in.sampleRate / 48000.0;
    const auto n = static_cast<std::size_t>(std::llround(double(in.numFrames()) / step));
    AudioBuffer out(in.numChannels(), n, 48000.0);
    for (std::size_t c = 0; c < in.numChannels(); ++c) out.channels[c] = resample(in.channels[c], step, n);
    return out;
}

int runBenchmark(const BenchmarkOptions &opt, std::ostream &log) {
    std::vector<fs::path> files;
    for (const auto &e : fs::recursive_directory_iterator(opt.corpus)) {
        if (!e.is_regular_file()) continue;
        auto ext = e.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (ext == ".wav") files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());
    if (files.empty()) { log << "no WAV file in " << u8(opt.corpus) << "\n"; return 1; }
    const auto ids = opt.engines.empty() ? engineIds() : opt.engines;
    for (const auto &id : ids) if (!createEngine(id)) { log << "unknown engine: " << id << "\n"; return 1; }

    fs::create_directories(opt.out);
    std::ofstream csv(opt.out / "results.csv");
    csv << "category;file;semitones;engine;library;preserves_duration;input_s;output_s;process_s;"
           "x_realtime;peak_dbfs_raw;loudness_raw_lufs;match_gain_db;onset_shift_ms;stereo_corr_in;"
           "stereo_corr_out;bad_samples;report;render\n";
    {
        std::ofstream info(opt.out / "info.txt");
        info << "Extreme Pitch Engine " << EPE_VERSION << " benchmark\n";
        for (const auto &id : ids) { auto e = createEngine(id); info << id << ": " << e->description() << " | " << e->library() << "\n"; }
        info << "Level matching: K-weighted loudness over blocks within 20 dB of the loudest block; "
                "all renders of one sound and pitch matched to the varispeed render (or their mean), "
                "then one common gain keeps every peak at -1 dBFS or below.\n"
                "onset_shift_ms: first onset of the render minus the expected time (input onset, x duration "
                "factor for varispeed). Negative = pre-echo / smeared attack.\n";
    }

    for (const auto &file : files) {
        AudioBuffer src;
        try { src = readWav(file); } catch (const std::exception &e) { log << "skip: " << e.what() << "\n"; continue; }
        const double srIn = src.sampleRate;
        src = convertTo48k(src);
        const fs::path rel = fs::relative(file, opt.corpus);
        const std::string category = rel.has_parent_path() ? u8(rel.parent_path()) : "uncategorized";
        const std::string stem = u8(file.stem());
        const fs::path dir = opt.out / rel.parent_path() / stem;
        log << "== " << u8(rel) << "  (" << src.numChannels() << " ch, " << std::fixed << std::setprecision(2)
            << src.durationSeconds() << " s" << (srIn != 48000.0 ? ", converted from " + std::to_string(int(srIn)) + " Hz" : "")
            << ")\n";
        writeWavFloat32(dir / (stem + "__source.wav"), src);
        const double inOnset = firstOnsetSeconds(src), inCorr = stereoCorrelation(src);

        for (double st : opt.semitones) {
            std::vector<Render> renders;
            for (const auto &id : ids) for (std::size_t di = 0; di < opt.durations.size(); ++di) {
                auto engine = createEngine(id);
                const double dur = opt.durations[di];
                if (engine->preservesDuration() ? dur >= 1.0 / pitchRatio(st) : di > 0) continue;
                Render r;
                r.engine = id; r.duration = dur;
                r.label = id;
                if (engine->preservesDuration() && opt.durations.size() > 1) { std::ostringstream o; o << "-x" << dur; r.label += o.str(); }
                r.library = engine->library(); r.preservesDuration = engine->preservesDuration();
                PitchSettings s; s.semitones = st; s.durationFactor = dur; s.seed = opt.seed;
                const auto t0 = std::chrono::steady_clock::now();
                try { r.audio = engine->process(src, s); }
                catch (const std::exception &e) { log << "   " << id << ": FAILED " << e.what() << "\n"; continue; }
                r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                r.report = engine->report();
                auto add = [&](Render v) {
                    v.bad = badSamples(v.audio);
                    v.loudness = activeLoudness(v.audio);
                    v.peak = peakDbfs(v.audio);
                    v.corr = stereoCorrelation(v.audio);
                    const double expected = v.preservesDuration ? inOnset * dur : inOnset / pitchRatio(st);
                    v.onsetShiftMs = 1000.0 * (firstOnsetSeconds(v.audio) - expected);
                    renders.push_back(std::move(v));
                };
                add(r);
                for (double h : opt.highs) {
                    ReconstructionSettings rs; rs.brightness = h;
                    const auto t1 = std::chrono::steady_clock::now();
                    auto res = reconstructHighs(r.audio, src, st, rs);
                    Render v = r;
                    v.seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
                    std::ostringstream o; o << r.label << "-h" << h; v.label = o.str(); v.report = res.report;
                    for (std::size_t c = 0; c < v.audio.numChannels(); ++c)
                        for (std::size_t i = 0; i < v.audio.numFrames(); ++i) v.audio.channels[c][i] = res.base.channels[c][i] + res.highs.channels[c][i];
                    add(std::move(v));
                }
            }
            if (renders.empty()) continue;
            double target = 0;
            auto vs = std::find_if(renders.begin(), renders.end(), [](const Render &r) { return r.engine == "varispeed"; });
            if (vs != renders.end()) target = vs->loudness;
            else { for (auto &r : renders) target += r.loudness; target /= double(renders.size()); }
            std::map<std::string, double> gain;
            double maxPeak = -300;
            for (auto &r : renders) {
                gain[r.label] = opt.levelMatch ? target - r.loudness : 0.0;
                maxPeak = std::max(maxPeak, r.peak + gain[r.label]);
            }
            const double common = std::min(0.0, -1.0 - maxPeak);
            for (auto &r : renders) {
                const double g = gain[r.label] + common;
                const double lin = std::pow(10.0, g / 20.0);
                for (auto &c : r.audio.channels) for (double &v : c) v *= lin;
                const fs::path outFile = dir / (stem + "__" + stLabel(st) + "__" + r.label + ".wav");
                writeWavFloat32(outFile, r.audio);
                csv << category << ";" << u8(rel) << ";" << st << ";" << r.label << ";" << r.library << ";"
                    << (r.preservesDuration ? "yes" : "no") << ";" << std::setprecision(3) << src.durationSeconds() << ";"
                    << r.audio.durationSeconds() << ";" << r.seconds << ";" << src.durationSeconds() / r.seconds << ";"
                    << std::setprecision(2) << r.peak << ";" << r.loudness << ";" << g << ";" << r.onsetShiftMs << ";"
                    << inCorr << ";" << r.corr << ";" << r.bad << ";" << r.report << ";" << u8(fs::relative(outFile, opt.out)) << "\n";
                log << "   " << std::setw(4) << st << " st  " << std::left << std::setw(14) << r.label << std::right
                    << std::setprecision(2) << std::setw(7) << r.seconds << " s   onset " << std::setw(7)
                    << r.onsetShiftMs << " ms   stereo corr " << std::setw(5) << r.corr
                    << (r.bad ? "   BAD SAMPLES: " + std::to_string(r.bad) : "") << "\n";
            }
            csv.flush();
        }
    }
    log << "results: " << u8(opt.out / "results.csv") << "\n";
    return 0;
}

} // namespace epe
