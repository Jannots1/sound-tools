#include "plugin/Processor.h"
#include "plugin/Editor.h"

using namespace juce;

namespace {

NormalisableRange<float> logRange(float lo, float hi) {
    return {lo, hi,
            [](float a, float b, float t) { return a * std::pow(b / a, t); },
            [](float a, float b, float v) { return std::log(v / a) / std::log(b / a); },
            [](float a, float b, float v) { return jlimit(a, b, v); }};
}

AudioProcessorValueTreeState::ParameterLayout layout() {
    using F = AudioParameterFloat;
    using A = AudioParameterFloatAttributes;
    auto text = [](auto fn) { return A().withStringFromValueFunction([fn](float v, int) { return fn(v); }); };
    auto percent = text([](float v) { return String(roundToInt(v)) + " %"; }).withValueFromStringFunction([](const String &s) { return s.getFloatValue(); });
    NormalisableRange<float> glide(0.f, 5000.f, 0.f); glide.setSkewForCentre(400.f);

    // What changes the path or the latency is left out of the automation; Mix, Amount and the levels do the same job smoothly.
    const auto still = AudioParameterBoolAttributes().withAutomatable(false);
    AudioProcessorValueTreeState::ParameterLayout l;
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"latency", 1}, "Latency", StringArray{"Full", "Short"}, 0, AudioParameterChoiceAttributes().withAutomatable(false)));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"route", 1}, "Routing", StringArray(undertow::ROUTES.data(), undertow::SHAPES), 0, AudioParameterChoiceAttributes().withAutomatable(false)));
    StringArray orders; const char *const modules[] = {"Pitch", "Warp", "Filter", "Flanger"};
    for (const auto &o : undertow::ORDERS) orders.add(String(modules[o[0]]) + ", " + modules[o[1]] + ", " + modules[o[2]] + ", " + modules[o[3]]);
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"order", 1}, "Order", orders, undertow::USUAL_ORDER, AudioParameterChoiceAttributes().withAutomatable(false)));
    const auto loudness = text([](float v) { return v <= undertow::LOWEST_LEVEL + 0.05f ? String("silent") : (v > 0.04f ? "+" : "") + String(std::fabs(v) < 0.05f ? 0.f : v, 1) + " dB"; })
                          .withValueFromStringFunction([](const String &s) { return s.containsIgnoreCase("silent") || s.containsIgnoreCase("inf") ? undertow::LOWEST_LEVEL : s.getFloatValue(); });
    NormalisableRange<float> levels(undertow::LOWEST_LEVEL, undertow::HIGHEST_LEVEL);
    for (const auto *m : modules) l.add(std::make_unique<F>(ParameterID{String(m).toLowerCase() + "_level", 1}, String(m) + " Level", levels, 0.f, loudness));
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"pitch_on", 1}, "Pitch On", true, still));
    l.add(std::make_unique<F>(ParameterID{"pitch", 1}, "Pitch", NormalisableRange<float>(undertow::PitchShifter::LOWEST, undertow::PitchShifter::HIGHEST, 0.01f), 0.f,
                              text([](float v) { return (v > 0.004f ? "+" : "") + String(std::fabs(v) < 0.005f ? 0.f : v, 2) + " st"; })));
    l.add(std::make_unique<F>(ParameterID{"glide", 1}, "Glide", glide, 0.f, text([](float v) { return v < 1000 ? String(roundToInt(v)) + " ms" : String(v / 1000, 2) + " s"; })
                              .withValueFromStringFunction([](const String &s) { return s.getFloatValue() * (s.containsIgnoreCase("s") && !s.containsIgnoreCase("ms") ? 1000.f : 1.f); })));
    l.add(std::make_unique<F>(ParameterID{"pitch_mix", 1}, "Pitch Mix", NormalisableRange<float>(0.f, 100.f), 100.f, percent));
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"warp_on", 1}, "Warp On", false, still));
    l.add(std::make_unique<F>(ParameterID{"warp_amount", 1}, "Warp Amount", NormalisableRange<float>(0.f, 100.f), 100.f, percent));
    l.add(std::make_unique<F>(ParameterID{"warp_morph", 1}, "Warp Morph", NormalisableRange<float>(0.f, 100.f), 0.f,
                              text([](float v) { return v <= 0 ? String("A") : v >= 100 ? String("B") : String(v, 1) + " %"; })
                              .withValueFromStringFunction([](const String &s) { return s.trim().equalsIgnoreCase("B") ? 100.f : s.getFloatValue(); })));
    l.add(std::make_unique<F>(ParameterID{"warp_blur", 1}, "Warp Blur", NormalisableRange<float>(0.f, 100.f), 0.f,
                              text([](float v) { const float s = undertow::SpectralWarp::blurSeconds(v / 100); return s < 1 ? String(roundToInt(s * 1000)) + " ms" : String(s, 1) + " s"; })
                              .withValueFromStringFunction([](const String &s) { return 100 * std::sqrt(jmax(0.f, s.getFloatValue() * (s.containsIgnoreCase("ms") ? 0.001f : 1.f)) / undertow::SpectralWarp::blurSeconds(1)); })));
    l.add(std::make_unique<F>(ParameterID{"warp_follow", 1}, "Warp Follow", NormalisableRange<float>(-100.f, 100.f), 0.f, text([](float v) { return (v > 0.5f ? "+" : "") + String(roundToInt(v)) + " %"; })));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"warp_window", 1}, "Warp Window", StringArray{"Texture", "Tone"}, 0));
    using Flange = undertow::FlangerSettings;
    const auto signedPercent = text([](float v) { return (v > 0.5f ? "+" : "") + String(roundToInt(v)) + " %"; }).withValueFromStringFunction([](const String &s) { return s.getFloatValue(); });
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"flanger_on", 1}, "Flanger On", false, still));
    l.add(std::make_unique<F>(ParameterID{"flanger_time", 1}, "Flanger Time", logRange(Flange::SHORTEST, Flange::LONGEST), 2.f, text([](float v) { return String(v, v < 10 ? 2 : 1) + " ms"; })));
    l.add(std::make_unique<F>(ParameterID{"flanger_feedback", 1}, "Flanger Feedback", NormalisableRange<float>(-100.f, 100.f), 0.f, signedPercent));
    l.add(std::make_unique<F>(ParameterID{"flanger_phaser", 1}, "Flanger Phaser", NormalisableRange<float>(0.f, 100.f), 0.f, percent));
    l.add(std::make_unique<F>(ParameterID{"flanger_morph", 1}, "Flanger Morph", NormalisableRange<float>(0.f, 100.f), 0.f,
                              text([](float v) { return v <= 0 ? String("A") : v >= 100 ? String("B") : String(v, 1) + " %"; })
                              .withValueFromStringFunction([](const String &s) { return s.trim().equalsIgnoreCase("B") ? 100.f : s.getFloatValue(); })));
    l.add(std::make_unique<F>(ParameterID{"flanger_spin", 1}, "Flanger Spin", NormalisableRange<float>(-1.f, 1.f), 0.f,
                              text([](float v) { const float hz = Flange::spinHz(v); return (hz > 0.0005f ? "+" : "") + String(std::fabs(hz) < 0.0005f ? 0.f : hz, std::fabs(hz) < 1 ? 2 : 1) + " Hz"; })
                              .withValueFromStringFunction([](const String &s) { return std::cbrt(s.getFloatValue() / Flange::spinHz(1)); })));
    l.add(std::make_unique<F>(ParameterID{"flanger_width", 1}, "Flanger Width", NormalisableRange<float>(0.f, 100.f), 0.f, percent));
    l.add(std::make_unique<F>(ParameterID{"flanger_mix", 1}, "Flanger Mix", NormalisableRange<float>(0.f, 100.f), 100.f, percent));
    using Table = undertow::TableSettings;
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"table_on", 1}, "Table On", false, still));
    l.add(std::make_unique<F>(ParameterID{"table_morph", 1}, "Table Position", NormalisableRange<float>(0.f, 100.f), 0.f, text([](float v) { return String(v, 1) + " %"; })));
    l.add(std::make_unique<F>(ParameterID{"table_tune", 1}, "Table Tune", NormalisableRange<float>(Table::LOWEST, Table::HIGHEST), -4.f, text([](float v) { return (v > 0.004f ? "+" : "") + String(std::fabs(v) < 0.005f ? 0.f : v, 2) + " oct"; })));
    l.add(std::make_unique<F>(ParameterID{"table_amount", 1}, "Table Amount", NormalisableRange<float>(0.f, 100 * Table::DEEPEST), 100.f, percent));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"table_glide", 1}, "Table Transition", StringArray{"Fade", "Glide"}, 1));
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"filter_on", 1}, "Filter On", true));
    l.add(std::make_unique<F>(ParameterID{"cutoff", 1}, "Cutoff", logRange(20.f, 20000.f), 20000.f,
                              text([](float v) { return v < 1000 ? String(v, v < 100 ? 1 : 0) + " Hz" : String(v / 1000, 2) + " kHz"; })
                              .withValueFromStringFunction([](const String &s) { return s.getFloatValue() * (s.containsIgnoreCase("k") ? 1000.f : 1.f); })));
    l.add(std::make_unique<F>(ParameterID{"resonance", 1}, "Resonance", NormalisableRange<float>(0.f, 100.f), 0.f, percent));
    l.add(std::make_unique<F>(ParameterID{"drive", 1}, "Drive", NormalisableRange<float>(0.f, 24.f), 0.f, text([](float v) { return String(v, 1) + " dB"; })));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"slope", 1}, "Slope", StringArray{"24 dB/oct", "12 dB/oct"}, 0));
    l.add(std::make_unique<F>(ParameterID{"output", 1}, "Output", NormalisableRange<float>(-24.f, 24.f), 0.f, text([](float v) { return (v > 0.04f ? "+" : "") + String(v, 1) + " dB"; })));

    // Modulators.
    auto hertz = text([](float v) { return v < 1000 ? String(v, v < 10 ? 2 : v < 100 ? 1 : 0) + " Hz" : String(v / 1000, 2) + " kHz"; })
                 .withValueFromStringFunction([](const String &s) { return s.getFloatValue() * (s.containsIgnoreCase("k") ? 1000.f : 1.f); });
    auto time = text([](float v) { return v < 1000 ? String(v, v < 10 ? 1 : 0) + " ms" : String(v / 1000, 2) + " s"; })
                .withValueFromStringFunction([](const String &s) { return s.getFloatValue() * (s.containsIgnoreCase("s") && !s.containsIgnoreCase("ms") ? 1000.f : 1.f); });
    const StringArray lengths{"8 bars", "4 bars", "2 bars", "1 bar", "1/2", "1/4 D", "1/2 T", "1/4", "1/8 D", "1/4 T", "1/8", "1/8 T", "1/16", "1/16 T", "1/32"};
    jassert(lengths.size() == int(undertow::DIVISIONS.size()));
    NormalisableRange<float> attack(0.f, 500.f), release(1.f, 5000.f); attack.setSkewForCentre(30.f); release.setSkewForCentre(250.f);
    auto cycle = [&](const String &id, const String &name, float hz) {
        l.add(std::make_unique<F>(ParameterID{id + "_rate", 1}, name + " Rate", logRange(0.01f, 30.f), hz, hertz));
        l.add(std::make_unique<AudioParameterChoice>(ParameterID{id + "_sync", 1}, name + " Sync", StringArray{"Free", "Tempo"}, 0));
        l.add(std::make_unique<AudioParameterChoice>(ParameterID{id + "_length", 1}, name + " Length", lengths, 7));
    };
    for (int i = 1; i <= undertow::LFOS; ++i) {
        const String id = "lfo" + String(i), name = "LFO " + String(i);
        cycle(id, name, i == 1 ? 1.f : 0.2f);
        l.add(std::make_unique<AudioParameterChoice>(ParameterID{id + "_shape", 1}, name + " Shape", StringArray{"Sine", "Tri", "Up", "Down", "Square"}, 0));
        l.add(std::make_unique<F>(ParameterID{id + "_phase", 1}, name + " Phase", NormalisableRange<float>(0.f, 360.f), 0.f, text([](float v) { return String(roundToInt(v)) + String::fromUTF8("\xc2\xb0"); })));
        l.add(std::make_unique<F>(ParameterID{id + "_depth", 1}, name + " Depth", NormalisableRange<float>(0.f, 100.f), 100.f, percent));
    }
    for (int i = 1; i <= undertow::RANDOMS; ++i) {
        const String id = "random" + String(i), name = "Random " + String(i);
        cycle(id, name, i == 1 ? 2.f : 0.3f);
        l.add(std::make_unique<F>(ParameterID{id + "_smooth", 1}, name + " Smooth", NormalisableRange<float>(0.f, 100.f), 100.f, percent));
        l.add(std::make_unique<F>(ParameterID{id + "_depth", 1}, name + " Depth", NormalisableRange<float>(0.f, 100.f), 100.f, percent));
    }
    const float low[] = {20, 40, 200, 2500}, high[] = {20000, 200, 2500, 16000};
    for (int i = 1; i <= undertow::FOLLOWERS; ++i) {
        const String id = "follower" + String(i), name = "Follower " + String(i);
        l.add(std::make_unique<AudioParameterChoice>(ParameterID{id + "_listen", 1}, name + " Listens To", StringArray{"Level", "Bright", "Noise", "Hits"}, 0));
        l.add(std::make_unique<F>(ParameterID{id + "_low", 1}, name + " Low", logRange(20.f, 20000.f), low[i - 1], hertz));
        l.add(std::make_unique<F>(ParameterID{id + "_high", 1}, name + " High", logRange(20.f, 20000.f), high[i - 1], hertz));
        l.add(std::make_unique<F>(ParameterID{id + "_sens", 1}, name + " Sensitivity", NormalisableRange<float>(-24.f, 48.f), 0.f, text([](float v) { return (v > 0.04f ? "+" : "") + String(v, 1) + " dB"; })));
        l.add(std::make_unique<F>(ParameterID{id + "_attack", 1}, name + " Attack", attack, 5.f, time));
        l.add(std::make_unique<F>(ParameterID{id + "_release", 1}, name + " Release", release, 120.f, time));
        l.add(std::make_unique<F>(ParameterID{id + "_depth", 1}, name + " Depth", NormalisableRange<float>(0.f, 100.f), 100.f, percent));
    }
    return l;
}

const char *const CURVE_IDS[] = {"curveA", "curveB", "toothA", "toothB", "shapeA", "shapeB"};
const char *const PATH_IDS[] = {"pitch_on", "warp_on", "flanger_on", "table_on", "latency", "route", "order"};

} // namespace

UndertowProcessor::UndertowProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", AudioChannelSet::stereo()).withOutput("Output", AudioChannelSet::stereo())),
      state(*this, nullptr, "undertow", layout()),
      pitchOn_(value("pitch_on")), pitch_(value("pitch")), glide_(value("glide")), mix_(value("pitch_mix")),
      warpOn_(value("warp_on")), amount_(value("warp_amount")), morph_(value("warp_morph")), blur_(value("warp_blur")), follow_(value("warp_follow")), window_(value("warp_window")), filterOn_(value("filter_on")),
      cutoff_(value("cutoff")), resonance_(value("resonance")), drive_(value("drive")), slope_(value("slope")), output_(value("output")), latency_(value("latency")), route_(value("route")), order_(value("order")), levels_{value("pitch_level"), value("warp_level"), value("filter_level"), value("flanger_level")},
      flangerOn_(value("flanger_on")), flangerTime_(value("flanger_time")), flangerFeedback_(value("flanger_feedback")), flangerPhaser_(value("flanger_phaser")), flangerMorph_(value("flanger_morph")),
      flangerSpin_(value("flanger_spin")), flangerWidth_(value("flanger_width")), flangerMix_(value("flanger_mix")),
      tableOn_(value("table_on")), tablePosition_(value("table_morph")), tableTune_(value("table_tune")), tableAmount_(value("table_amount")), tableGlide_(value("table_glide")) {
    chooseTable(0);
    for (const auto *id : PATH_IDS) state.addParameterListener(id, this);
    auto add = [&](const String &id, std::initializer_list<const char *> names) { for (const auto *n : names) mod_.push_back(state.getRawParameterValue(id + n)); };
    for (int i = 1; i <= undertow::LFOS; ++i) add("lfo" + String(i), {"_rate", "_sync", "_length", "_shape", "_phase", "_depth"});
    for (int i = 1; i <= undertow::RANDOMS; ++i) add("random" + String(i), {"_rate", "_sync", "_length", "_smooth", "_depth"});
    for (int i = 1; i <= undertow::FOLLOWERS; ++i) add("follower" + String(i), {"_listen", "_low", "_high", "_sens", "_attack", "_release", "_depth"});
}

UndertowProcessor::~UndertowProcessor() {
    for (const auto *id : PATH_IDS) state.removeParameterListener(id, this);
    cancelPendingUpdate(); stopTimer();
}

undertow::Path UndertowProcessor::wanted() const {
    undertow::Path p;
    p.pitch = *pitchOn_ > 0.5f; p.warp = *warpOn_ > 0.5f; p.flanger = *flangerOn_ > 0.5f; p.table = p.flanger && *tableOn_ > 0.5f; p.quick = *latency_ > 0.5f; p.followers = false;
    if (p.pitch || p.warp || p.flanger) { p.shape = roundToInt(route_->load()); p.order = roundToInt(order_->load()); }       // the filter alone has only one way
    const auto all = sends();
    for (std::size_t i = undertow::LFOS + undertow::RANDOMS; i < all.size(); ++i) for (const float v : all[i]) p.followers = p.followers || v != 0;
    return p;
}

void UndertowProcessor::changePath() {
    if (rate_ > 0 && !(wanted() == engine_.path())) {
        suspendProcessing(true);
        engine_.prepare(rate_, getMainBusNumOutputChannels(), wanted(), true);
        suspendProcessing(false);
        setLatencySamples(engine_.latency());
    }
    leaving_ = false;
}

void UndertowProcessor::readModulators(undertow::ModSettings &m) const {
    auto at = mod_.begin();
    auto next = [&] { return (*at++)->load(std::memory_order_relaxed); };
    for (auto &l : m.lfo) { l.hz = next(); l.sync = next() > 0.5f; l.division = roundToInt(next()); l.shape = roundToInt(next()); l.phase = next() / 360.f; l.depth = next() / 100.f; }
    for (auto &r : m.random) { r.hz = next(); r.sync = next() > 0.5f; r.division = roundToInt(next()); r.smooth = next() / 100.f; r.depth = next() / 100.f; }
    for (auto &f : m.follower) {
        f.listen = roundToInt(next()); f.low = next(); f.high = next();
        if (f.low > f.high) std::swap(f.low, f.high);
        f.sensitivityDb = next(); f.attackMs = next(); f.releaseMs = next(); f.depth = next() / 100.f;
    }
}

bool UndertowProcessor::isBusesLayoutSupported(const BusesLayout &l) const {
    const auto out = l.getMainOutputChannelSet();
    return out == l.getMainInputChannelSet() && (out == AudioChannelSet::mono() || out == AudioChannelSet::stereo());
}

void UndertowProcessor::prepareToPlay(double sampleRate, int) {
    rate_ = sampleRate; leaving_ = false; door_ = 1;
    engine_.prepare(sampleRate, getMainBusNumOutputChannels(), wanted());
    setLatencySamples(engine_.latency());
}

void UndertowProcessor::run(AudioBuffer<float> &audio, bool bypassed) {
    ScopedNoDenormals quick;
    for (int c = getMainBusNumInputChannels(); c < audio.getNumChannels(); ++c) audio.clear(c, 0, audio.getNumSamples());
    if (audio.getNumChannels() == 0 || audio.getNumSamples() == 0) return;
    undertow::Settings s;
    s.pitchOn = !bypassed && *pitchOn_ > 0.5f;
    s.semitones = *pitch_; s.glideMs = *glide_; s.pitchMix = *mix_ / 100.f;
    s.warp.on = !bypassed && *warpOn_ > 0.5f;
    s.warp.amount = *amount_ / 100.f; s.warp.morph = *morph_ / 100.f; s.warp.blur = *blur_ / 100.f; s.warp.follow = *follow_ / 100.f; s.warp.tone = *window_ > 0.5f;
    if (const SpinLock::ScopedTryLockType free(handover_); free.isLocked() && fresh_) { engine_.setCurves(tables_[0], tables_[1]); engine_.setTeeth(teeth_[0], teeth_[1]); engine_.setSends(nextSends_); if (newTable_) { engine_.setTable(nextTable_); newTable_ = false; } fresh_ = false; }
    readModulators(s.mod);
    if (bypassed) for (auto &m : s.mod.lfo) m.depth = 0;
    if (bypassed) for (auto &m : s.mod.random) m.depth = 0;
    if (bypassed) for (auto &m : s.mod.follower) m.depth = 0;
    undertow::Clock clock;
    if (auto *head = getPlayHead()) if (const auto place = head->getPosition()) {
        clock.playing = place->getIsPlaying(); clock.seconds = place->getTimeInSeconds().orFallback(0); clock.bpm = place->getBpm().orFallback(120);
        clock.beats = place->getPpqPosition().orFallback(clock.seconds * clock.bpm / 60);
    }
    s.flanger.on = !bypassed; s.flanger.timeMs = *flangerTime_; s.flanger.feedback = *flangerFeedback_ / 100.f; s.flanger.phaser = *flangerPhaser_ / 100.f; s.flanger.morph = *flangerMorph_ / 100.f;
    s.flanger.spin = *flangerSpin_; s.flanger.width = *flangerWidth_ / 100.f; s.flanger.mix = *flangerMix_ / 100.f;
    s.table.position = *tablePosition_ / 100.f; s.table.tune = *tableTune_; s.table.depth = *tableAmount_ / 100.f; s.table.glide = *tableGlide_ > 0.5f;
    s.filterOn = !bypassed && *filterOn_ > 0.5f;
    s.filter.cutoffHz = *cutoff_; s.filter.resonance = *resonance_ / 100.f; s.filter.driveDb = *drive_; s.filter.twoPole = *slope_ > 0.5f;
    if (!bypassed) for (std::size_t m = 0; m < levels_.size(); ++m) s.levelDb[m] = *levels_[m];
    s.outputDb = bypassed ? 0.f : output_->load();
    engine_.process(audio.getArrayOfWritePointers(), audio.getNumSamples(), s, clock);
    if (const float to = leaving_ ? 0.f : 1.f; to < 1 || door_ < 1) {    // closes before the path changes; what comes after starts from silence
        const float from = door_, step = float(1 / (0.005 * rate_));
        door_ = jlimit(0.f, 1.f, from + (to > from ? step : -step) * float(audio.getNumSamples()));
        for (int c = 0; c < audio.getNumChannels(); ++c) for (int i = 0; i < audio.getNumSamples(); ++i) audio.getWritePointer(c)[i] *= jlimit(0.f, 1.f, from + (to > from ? step : -step) * float(i));
    }
    ++blocks_;
    const float peak = audio.getMagnitude(0, audio.getNumSamples());
    if (peak > level_.load()) level_ = peak;
}

undertow::WarpShape UndertowProcessor::curve(int which) const {
    const ScopedLock lock(drawing_);
    return curves_[std::size_t(which)];
}

std::array<undertow::WarpShape, 6> UndertowProcessor::usualCurves() {
    return {undertow::WarpShape{}, undertow::WarpShape{}, undertow::ToothTable::classic(), undertow::ToothTable::peaks(),
            undertow::WarpShape{{{0, 1, 0}, {0.42f, 0.8f, 0}, {0.5f, 1, 0}, {0.75f, 0.1f, 0}, {1, 0, 0}}}, undertow::WarpShape{{{0, 0.3f, 0}, {0.55f, 0.35f, 0}, {0.65f, 1, 0}, {0.72f, 0.4f, 0}, {0.84f, 0.95f, 0}, {1, 0.2f, 0}}}};
}

void UndertowProcessor::setCurve(int which, const undertow::WarpShape &shape) {
    const bool tooth = which == 2 || which == 3;
    const undertow::WarpTable table = which < 2 ? undertow::WarpTable(shape) : undertow::WarpTable(); const undertow::ToothTable drawn = tooth ? undertow::ToothTable(shape) : undertow::ToothTable();
    const ScopedLock lock(drawing_);
    curves_[std::size_t(which)] = shape;
    if (which >= 4) { if (kind_ == DRAWN) chooseTable(DRAWN); else ++version_; return; }
    { const SpinLock::ScopedLockType hand(handover_); if (tooth) teeth_[std::size_t(which - 2)] = drawn; else tables_[std::size_t(which)] = table; fresh_ = true; }
    ++version_;
}

int UndertowProcessor::tableKind() const { const ScopedLock lock(drawing_); return kind_; }
std::shared_ptr<const undertow::WaveTable> UndertowProcessor::table() const { const ScopedLock lock(drawing_); return table_; }
String UndertowProcessor::loadedName() const { const ScopedLock lock(drawing_); return loaded_ ? String::fromUTF8(loaded_->name.c_str()) : String(); }

void UndertowProcessor::chooseTable(int kind) {
    const ScopedLock lock(drawing_);
    kind_ = kind == LOADED && !loaded_ ? 0 : jlimit(0, int(LOADED), kind);
    table_ = kind_ == LOADED ? loaded_ : kind_ == DRAWN ? undertow::WaveTable::drawn(curves_[4], curves_[5]) : undertow::WaveTable::builtIn(kind_);
    { const SpinLock::ScopedLockType hand(handover_); nextTable_ = table_; newTable_ = fresh_ = true; }
    ++version_;
}

String UndertowProcessor::loadTable(const File &file) {
    AudioFormatManager files; files.registerBasicFormats();
    const std::unique_ptr<AudioFormatReader> reader(files.createReaderFor(file));
    if (!reader || reader->lengthInSamples < 16) return "This file cannot be read as sound: " + file.getFileName();
    AudioBuffer<float> sound(1, int(jmin(reader->lengthInSamples, int64(1) << 23)));
    if (!reader->read(&sound, 0, sound.getNumSamples(), 0, true, false)) return "This file cannot be read as sound: " + file.getFileName();
    MemoryBlock head; if (FileInputStream in(file); in.openedOk()) in.readIntoMemoryBlock(head, 8192);
    const int cycle = undertow::WaveTable::cycleOf(static_cast<const char *>(head.getData()), head.getSize(), std::size_t(sound.getNumSamples()));
    auto made = undertow::WaveTable::read(file.getFileNameWithoutExtension().toStdString(), std::vector<float>(sound.getReadPointer(0), sound.getReadPointer(0) + sound.getNumSamples()), cycle, cycle > 0);
    const ScopedLock lock(drawing_);
    loaded_ = std::move(made); chooseTable(LOADED);
    return {};
}

undertow::Sends UndertowProcessor::sends() const { const ScopedLock lock(drawing_); return sends_; }

void UndertowProcessor::setSends(const undertow::Sends &sends) {
    const ScopedLock lock(drawing_);
    sends_ = sends;
    { const SpinLock::ScopedLockType hand(handover_); nextSends_ = sends; fresh_ = true; }
    ++version_;
    triggerAsyncUpdate();                                        // followers may need the sound in advance
}

void UndertowProcessor::getStateInformation(MemoryBlock &data) {
    auto tree = state.copyState();
    for (int i = 0; i < 6; ++i) tree.setProperty(CURVE_IDS[i], String(curve(i).text()), nullptr);
    {                                                            // the project keeps the table itself, not the way to the file
        const ScopedLock lock(drawing_);
        tree.setProperty("table", kind_, nullptr); tree.removeProperty("tableName", nullptr); tree.removeProperty("tableData", nullptr);
        if (loaded_) {
            MemoryOutputStream packed; { GZIPCompressorOutputStream zip(packed); for (const auto &f : loaded_->data()) zip.write(f.data(), f.size()); }
            tree.setProperty("tableName", String::fromUTF8(loaded_->name.c_str()), nullptr); tree.setProperty("tableData", packed.getMemoryBlock().toBase64Encoding(), nullptr);
        }
    }
    String list;                                                 // "source target amount" for each connection
    const auto all = sends();
    for (std::size_t s = 0; s < all.size(); ++s) for (std::size_t t = 0; t < all[s].size(); ++t) if (all[s][t] != 0) list << int(s) << " " << int(t) << " " << String(all[s][t], 5) << ";";
    tree.setProperty("sends", list, nullptr);
    if (const auto xml = tree.createXml()) copyXmlToBinary(*xml, data);
}

void UndertowProcessor::setStateInformation(const void *data, int size) {
    const auto xml = getXmlFromBinary(data, size);
    if (!xml || !xml->hasTagName(state.state.getType())) return;
    const auto tree = ValueTree::fromXml(*xml);
    const auto usual = usualCurves();
    for (int i = 0; i < 6; ++i) setCurve(i, tree.hasProperty(CURVE_IDS[i]) ? undertow::WarpShape::from(tree[CURVE_IDS[i]].toString().toStdString()) : usual[std::size_t(i)]);
    std::shared_ptr<const undertow::WaveTable> loaded;
    if (MemoryBlock packed; packed.fromBase64Encoding(tree["tableData"].toString())) {
        constexpr std::size_t ONE = undertow::WaveTable::HARMONICS; std::vector<undertow::WaveTable::Frame> frames; frames.resize(undertow::WaveTable::MOST);
        MemoryInputStream in(packed, false); GZIPDecompressorInputStream zip(in); const int got = zip.read(frames.data(), int(frames.size() * ONE));
        if (got >= int(ONE)) { frames.resize(std::size_t(got) / ONE); loaded = undertow::WaveTable::make(tree["tableName"].toString().toStdString(), std::move(frames)); }
    }
    { const ScopedLock lock(drawing_); loaded_ = loaded; chooseTable(int(tree.getProperty("table", 0))); }
    undertow::Sends read{};
    for (const auto &one : StringArray::fromTokens(tree["sends"].toString(), ";", "")) {
        const auto n = StringArray::fromTokens(one, " ", "");
        if (n.size() == 3 && isPositiveAndBelow(n[0].getIntValue(), undertow::SOURCES) && isPositiveAndBelow(n[1].getIntValue(), int(undertow::TARGETS)))
            read[std::size_t(n[0].getIntValue())][std::size_t(n[1].getIntValue())] = jlimit(-1.f, 1.f, n[2].getFloatValue());
    }
    setSends(read);
    state.replaceState(tree);
}

AudioProcessorEditor *UndertowProcessor::createEditor() { return new UndertowEditor(*this); }

AudioProcessor *JUCE_CALLTYPE createPluginFilter() { return new UndertowProcessor(); }
