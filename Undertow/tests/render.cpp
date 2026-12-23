// Runs the engine on raw 32-bit float files, without any host.
//   undertow_render in.f32 out.f32 channels rate semitones[:end] cutoff[:end] resonance drive_db poles block
//                   [curveA curveB amount[:end] morph[:end] blur tone] [name=value ...]
// Curves are written "x y bend; x y bend; ...", from x = 0 (20 Hz) to x = 1 (20 kHz).
// Interleaved samples. The latency is removed. A second value after ':' is reached linearly over the file.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>
#include "dsp/Engine.h"

int main(int argc, char **argv) {
    if (argc < 11) { std::puts("undertow_render in.f32 out.f32 channels rate semitones[:end] cutoff[:end] resonance drive_db poles block"); return 2; }
    std::ifstream f(argv[1], std::ios::binary | std::ios::ate);
    if (!f) { std::puts("cannot read the input"); return 1; }
    std::vector<float> data(std::size_t(f.tellg()) / 4);
    f.seekg(0); f.read(reinterpret_cast<char *>(data.data()), std::streamsize(data.size() * 4));
    const int ch = std::atoi(argv[3]), block = std::atoi(argv[10]);
    const double rate = std::atof(argv[4]);
    auto range = [&](const char *s, double &a, double &b) { const std::string t = s; const auto p = t.find(':'); a = std::stod(t); b = p == std::string::npos ? a : std::stod(t.substr(p + 1)); };
    double st0, st1, fc0, fc1;
    range(argv[5], st0, st1); range(argv[6], fc0, fc1);
    undertow::Settings s;
    s.filterOn = fc0 > 0; s.filter.resonance = float(std::atof(argv[7])); s.filter.driveDb = float(std::atof(argv[8])); s.filter.twoPole = std::atoi(argv[9]) == 2;
    undertow::WarpShape teeth[2] = {undertow::ToothTable::classic(), undertow::ToothTable::peaks()}; double ms0 = s.flanger.timeMs, ms1 = ms0;
    undertow::WarpShape drawn[2]; std::string what; double at0 = 0, at1 = 0;
    double am0 = 0, am1 = 0, mo0 = 0, mo1 = 0;
    undertow::Engine e;
    undertow::Path path;                                         // pitch=0 and warp=0 leave a module out, followers=0 its look-ahead, quick=1 halves the latency
    for (int i = 11; i < argc; ++i) {
        const std::string t = argv[i];
        for (auto [name, to] : {std::pair{"pitch=", &path.pitch}, {"warp=", &path.warp}, {"flanger=", &path.flanger}, {"followers=", &path.followers}, {"quick=", &path.quick}}) if (t.rfind(name, 0) == 0) *to = t.back() != '0';
        if (t.rfind("table=", 0) == 0) path.flanger = path.table = true;           // table=0..5 (built in), table=drawn with shape.a= and shape.b=, or a raw file with 2048 samples per frame
        if (t.rfind("order=", 0) == 0) path.order = std::atoi(t.c_str() + 6);      // index in ORDERS
        if (t.rfind("shape=", 0) == 0) path.shape = std::atoi(t.c_str() + 6);      // index in ROUTES
    }
    e.prepare(rate, ch, path);
    if (argc > 16) {
        range(argv[13], am0, am1); range(argv[14], mo0, mo1);
        s.warp.blur = float(std::atof(argv[15])); s.warp.tone = std::atoi(argv[16]) != 0;
        e.setCurves(undertow::WarpTable(undertow::WarpShape::from(argv[11])), undertow::WarpTable(undertow::WarpShape::from(argv[12])));
    }
    const std::size_t frames = data.size() / std::size_t(ch), late = std::size_t(e.latency()), total = frames + late;
    std::vector<std::vector<float>> x(std::size_t(ch), std::vector<float>(total, 0.f));
    for (std::size_t i = 0; i < frames; ++i) for (int c = 0; c < ch; ++c) x[std::size_t(c)][i] = data[i * std::size_t(ch) + std::size_t(c)];
    undertow::Clock clock; clock.playing = true;
    undertow::Sends sends{};
    for (int i = 17; i < argc; ++i) {                            // follow=.5 bpm=120 send1.6=.3 lfo1.hz=2 random2.smooth=0 follower3.low=40 ...
        const std::string t = argv[i]; const auto equal = t.find('='), p = t.find('.'); const float v = std::strtof(t.c_str() + equal + 1, nullptr);
        const std::string name = t.substr(0, std::min(equal, p)), key = p < equal ? t.substr(p + 1, equal - p - 1) : "";
        const auto n = std::size_t(name.back() - '1');
        if (name == "teeth") { teeth[key == "b"] = undertow::WarpShape::from(t.substr(equal + 1)); continue; }     // teeth.a="x y bend; ..."
        if (name == "flanger" && key == "ms") { range(t.c_str() + equal + 1, ms0, ms1); continue; }                // flanger.ms=.5[:12] flanger.feedback=.7 ...
        if (name == "flanger" && !key.empty()) { auto &m = s.flanger; (key == "feedback" ? m.feedback : key == "phaser" ? m.phaser : key == "morph" ? m.morph : key == "spin" ? m.spin : key == "width" ? m.width : m.mix) = v; continue; }
        if (name == "table" && key.empty()) { what = t.substr(equal + 1); continue; }
        if (name == "table" && key == "position") { range(t.c_str() + equal + 1, at0, at1); continue; }            // table.position=0[:1] table.tune=-4 table.amount=1 table.glide=1
        if (name == "table") { if (key == "glide") s.table.glide = v > 0; else (key == "tune" ? s.table.tune : s.table.depth) = v; continue; }
        if (name == "shape" && !key.empty()) { drawn[key == "b"] = undertow::WarpShape::from(t.substr(equal + 1)); continue; }
        if (name == "flanger" || name == "pitch" || name == "warp" || name == "followers" || name == "quick" || name == "order" || name == "shape") continue;
        if (name.rfind("level", 0) == 0) { s.levelDb.at(n) = v; continue; }       // level1 to level4: pitch, warp, filter, flanger
        if (name == "follow") s.warp.follow = v;
        else if (name == "bpm") clock.bpm = v;
        else if (name.rfind("send", 0) == 0) sends.at(n).at(std::size_t(std::stoi(key))) = v;
        else if (name.rfind("lfo", 0) == 0) { auto &m = s.mod.lfo.at(n); (key == "hz" ? m.hz : key == "phase" ? m.phase : m.depth) = v; if (key == "shape") { m.shape = int(v); m.depth = 1; } if (key == "division") { m.sync = true; m.division = int(v); m.depth = 1; } }
        else if (name.rfind("random", 0) == 0) { auto &m = s.mod.random.at(n); if (key == "division") { m.sync = true; m.division = int(v); } else (key == "hz" ? m.hz : key == "smooth" ? m.smooth : m.depth) = v; }
        else if (name.rfind("follower", 0) == 0) { auto &m = s.mod.follower.at(n); if (key == "listen") m.listen = int(v); else (key == "low" ? m.low : key == "high" ? m.high : key == "db" ? m.sensitivityDb : key == "attack" ? m.attackMs : key == "release" ? m.releaseMs : m.depth) = v; }
        else { std::printf("unknown: %s\n", argv[i]); return 2; }
    }
    e.setSends(sends); e.setTeeth(undertow::ToothTable(teeth[0]), undertow::ToothTable(teeth[1]));
    if (!what.empty()) {
        std::shared_ptr<const undertow::WaveTable> table;
        if (what == "drawn") table = undertow::WaveTable::drawn(drawn[0], drawn[1]);
        else if (what.size() < 3) table = undertow::WaveTable::builtIn(std::atoi(what.c_str()));
        else { std::ifstream in(what, std::ios::binary | std::ios::ate); if (!in) { std::puts("cannot read the table"); return 1; } std::vector<float> w(std::size_t(in.tellg()) / 4); in.seekg(0); in.read(reinterpret_cast<char *>(w.data()), std::streamsize(w.size() * 4)); table = undertow::WaveTable::read(what, w, 2048, true); }
        e.setTable(table);
    }
    double worst = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < total; i += std::size_t(block)) {
        const double t = std::min(1.0, double(i) / double(frames));
        s.semitones = float(st0 + (st1 - st0) * t);
        s.warp.amount = float(am0 + (am1 - am0) * t); s.warp.morph = float(mo0 + (mo1 - mo0) * t);
        s.table.position = float(at0 + (at1 - at0) * t);
        s.flanger.timeMs = float(ms0 * std::pow(ms1 / ms0, t));
        if (s.filterOn) s.filter.cutoffHz = float(fc0 * std::pow(fc1 / fc0, t));
        float *p[2] = {x[0].data() + i, x[std::size_t(ch - 1)].data() + i};
        const auto a = std::chrono::steady_clock::now();
        const int n = int(std::min(std::size_t(block), total - i));
        clock.seconds = double(i) / rate; clock.beats = clock.seconds * clock.bpm / 60;
        e.process(p, n, s, clock);
        worst = std::max(worst, std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count() / (block / rate));
    }
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    for (std::size_t i = 0; i < frames; ++i) for (int c = 0; c < ch; ++c) data[i * std::size_t(ch) + std::size_t(c)] = x[std::size_t(c)][i + late];
    std::ofstream(argv[2], std::ios::binary).write(reinterpret_cast<const char *>(data.data()), std::streamsize(data.size() * 4));
    std::printf("latency %zu samples (%.0f ms), load %.1f%% of one core, worst block %.0f%%\n", late, 1000.0 * double(late) / rate, 100 * sec / (double(total) / rate), 100 * worst);
    return 0;
}
