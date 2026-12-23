// Loads the finished VST3 the way a DAW does and checks it.
//   undertow_host Undertow.vst3 in.wav out.wav [picture.png]
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "plugin/Editor.h"

using namespace juce;

static int failures = 0;
static void check(bool ok, const String &what) { std::cout << (ok ? "ok    " : "FAIL  ") << what << std::endl; failures += !ok; }

static AudioProcessorParameter *find(AudioPluginInstance &p, const String &name) {
    for (auto *q : p.getParameters()) if (q->getName(64) == name) return q;
    return nullptr;
}

template <class T> static void collect(Component &c, Array<T *> &found) { if (auto *t = dynamic_cast<T *>(&c)) found.add(t); for (auto *k : c.getChildren()) collect(*k, found); }

// Presses, drags and releases the mouse on a component, positions from 0 to 1.
static void drag(Component &c, Point<float> from, Point<float> to, int clicks = 1) {
    const auto size = c.getLocalBounds().toFloat().getBottomRight();
    auto event = [&](Point<float> p) { return MouseEvent(Desktop::getInstance().getMainMouseSource(), p * size, ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &c, &c, Time(), from * size, Time(), clicks, clicks == 1); };
    c.mouseDown(event(from));
    if (clicks == 1) for (int i = 1; i <= 8; ++i) c.mouseDrag(event(from + (to - from) * (float(i) / 8)));
    c.mouseUp(event(to));
    if (clicks == 2) c.mouseDoubleClick(event(to));
}

static void testMouse() {
    UndertowProcessor p; p.setPlayConfigDetails(2, 2, 48000, 512);
    std::unique_ptr<AudioProcessorEditor> window(p.createEditor());
    Array<WarpField *> warp; collect(*window, warp); Array<ListenView *> listen; collect(*window, listen); Array<SendStrip *> sends; collect(*window, sends);
    Array<PitchField *> pitch; collect(*window, pitch); Array<FilterField *> filter; collect(*window, filter);
    check(warp.size() == 1 && listen.size() == 1 && sends.size() == int(undertow::TARGETS) && pitch.size() == 1 && filter.size() == 1, "the window has its surfaces");
    check(p.state.getParameter("warp_on")->getValue() < 0.5f, "the warp is off at first");
    drag(*warp[0], {0.5f, 0.5f}, {0.5f, 0.3f});
    check(p.state.getParameter("warp_on")->getValue() > 0.5f, "mouse: drawing a curve switches the warp on");
    check(p.curve(0).points.size() == 2 && std::fabs(p.curve(0).at(0.5f) - 0.7f) < 0.02f, "mouse: dragging the line bends it, it follows the mouse");
    drag(*warp[0], {0.4f, 0.8f}, {0.4f, 0.8f}, 2);
    check(p.curve(0).points.size() == 3 && std::fabs(p.curve(0).at(0.4f) - 0.2f) < 0.01f, "mouse: a double-click adds a point");
    drag(*warp[0], {0.4f, 0.8f}, {0.6f, 0.1f});
    check(std::fabs(p.curve(0).points[1].x - 0.6f) < 0.01f && std::fabs(p.curve(0).points[1].y - 0.9f) < 0.01f, "mouse: a point can be moved");
    drag(*warp[0], {0.6f, 0.1f}, {0.6f, 0.1f}, 2);
    check(p.curve(0).points.size() == 2, "mouse: a double-click on a point removes it");
    drag(*listen[0], {0.0f, 0.9f}, {0.3f, 0.9f});
    auto at = [&](const char *id) { return p.state.getParameter(id)->getValue(); };
    check(std::fabs(at("follower1_low") - 0.3f) < 0.02f && at("follower1_high") > 0.99f, "mouse: the edge of a follower's part can be dragged");
    drag(*listen[0], {0.6f, 0.9f}, {0.5f, 0.9f});
    check(std::fabs(at("follower1_low") - 0.2f) < 0.02f && std::fabs(at("follower1_high") - 0.9f) < 0.02f, "mouse: the whole part can be dragged");
    drag(*sends[int(undertow::TO_CUTOFF)], {0.5f, 0.8f}, {0.25f, 0.8f});
    check(std::fabs(p.sends()[4][undertow::TO_CUTOFF] + 0.5f) < 0.03f, "mouse: a follower can be connected to the cutoff");
    drag(*pitch[0], {0.5f, 0.3f}, {0.5f, 0.5f}); drag(*filter[0], {0.9f, 0.9f}, {0.6f, 0.5f});
    auto &editor = dynamic_cast<UndertowEditor &>(*window); Array<RouteView *> route; collect(*window, route);
    auto spot = [&](int m, float across, float down) { const auto c = editor.card(m); return Point<float>((float(c.getX()) + across * float(c.getWidth())) / float(editor.getWidth()), (float(c.getY()) + down) / float(editor.getHeight())); };
    auto grab = [&](int m) { return Point<float>(float(editor.card(m).getX() + 60) / float(editor.getWidth()), float(editor.card(m).getY() + 20) / float(editor.getHeight())); };
    auto order = [&] { return p.state.getParameter("order")->getCurrentValueAsText(); }; auto shape = [&] { return p.state.getParameter("route")->getCurrentValueAsText(); };
    drag(editor, grab(undertow::FILTER_MODULE), spot(undertow::PITCH_MODULE, 0.1f, 300));
    check(order() == "Filter, Pitch, Warp, Flanger" && shape() == "1 > 2 > 3 > 4" && editor.card(undertow::FILTER_MODULE).getX() < editor.card(undertow::PITCH_MODULE).getX(), "mouse: a module dropped on the left of another goes before it, its card follows");
    drag(editor, grab(undertow::PITCH_MODULE), spot(undertow::FLANGER_MODULE, 0.9f, 200));
    check(order() == "Filter, Warp, Flanger, Pitch" && shape() == "1 > 2 > 3 > 4", "mouse: dropped on the right, it goes after it");
    drag(editor, grab(undertow::PITCH_MODULE), spot(undertow::WARP_MODULE, 0.5f, 200));
    check(order() == "Filter, Warp, Pitch, Flanger" && shape() == "1 > (2 + 3) > 4", "mouse: dropped in the middle, it goes beside it (parallel)");
    drag(editor, grab(undertow::FILTER_MODULE), spot(undertow::PITCH_MODULE, 0.9f, 200));
    check(shape() == "(1 + (2 > 3)) > 4" || (order() == "Pitch, Filter, Warp, Flanger" && shape() == "((1 > 2) + 3) > 4"), "mouse: after one of two parallel modules, it stays in that branch: " + shape() + " with " + order());
    drag(editor, grab(undertow::WARP_MODULE), {0.5f, 0.01f}); check(shape() == "((1 > 2) + 3) > 4", "mouse: dropped nowhere, nothing changes");
    Array<Joint *> joints; collect(*window, joints);
    if (joints.size() == 3) { drag(*joints[2], {0.5f, 0.5f}, {0.5f, 0.5f}); check(shape() == "(1 > 2) + 3 + 4", "mouse: the sign between two cards puts them side by side: " + shape()); drag(*joints[2], {0.5f, 0.5f}, {0.5f, 0.5f}); check(shape() == "(1 > 2) + (3 > 4)", "mouse: and one after the other: " + shape()); }
    else check(false, "there is a sign between the cards");
    if (route.size() == 2) {                                     // the small one opens the other, which chooses
        auto *menu = route[0]->isVisible() ? route[1] : route[0], *button = route[0]->isVisible() ? route[0] : route[1];
        drag(*button, {0.5f, 0.5f}, {0.5f, 0.5f}); check(menu->isVisible(), "mouse: the routes open");
        drag(*menu, {0.5f, 0.84f}, {0.5f, 0.84f});
        check(p.state.getParameter("route")->getCurrentValueAsText() == "(1 > 2) + (3 > 4)" && menu->isVisible(), "mouse: a route is chosen, the others stay in reach");
    } else check(false, "the window shows the route");
    Array<ToothField *> tooth; collect(*window, tooth); Array<FlangerField *> flanger; collect(*window, flanger);
    check(tooth.size() == 1 && flanger.size() == 1 && at("flanger_on") < 0.5f, "the flanger has its surfaces and is off at first");
    drag(*tooth[0], {0.75f, 0.35f}, {0.75f, 0.75f});
    check(at("flanger_on") > 0.5f && p.curve(2).at(0.75f) < 0.4f && p.curve(0).points.size() == 2 && std::fabs(p.curve(0).at(0.25f) - 0.25f) < 0.4f, "mouse: drawing a tooth switches the flanger on");
    const float time = at("flanger_time"); drag(*flanger[0], {0.4f, 0.5f}, {0.6f, 0.2f});
    check(at("flanger_time") < time - 0.15f && at("flanger_feedback") > 0.75f, "mouse: the teeth can be moved and sharpened");
    Array<TableField *> table; collect(*window, table);
    check(table.size() == 1 && at("table_on") < 0.5f, "the wavetable has its surface and is off at first");
    drag(*table[0], {0.2f, 0.5f}, {0.7f, 0.5f});
    check(at("table_on") > 0.5f && std::fabs(at("table_morph") - 0.5f) < 0.02f, "mouse: dragging the wavetable switches it on and travels through it");
    p.chooseTable(UndertowProcessor::DRAWN); editor.timerCallback();
    drag(*table[0], {0.5f, 0.0f}, {0.5f, 0.6f});
    check(std::fabs(p.curve(4).at(0.5f) - 0.4f) < 0.02f && std::fabs(at("table_morph") - 0.5f) < 0.02f && p.table()->frames() == 2, "mouse: a point of a drawn table can be moved");
    check(at("pitch") < 0.75f && at("cutoff") < 0.75f && at("resonance") > 0.3f, "mouse: pitch and filter surfaces");
}

// Sound files as wavetables: read right, heard, kept in the project.
static void testTable(double sr) {
    const File file = File::createTempFile(".wav");
    auto write = [&](int length, auto &&wave) {
        file.deleteFile(); AudioBuffer<float> b(1, length); for (int i = 0; i < length; ++i) b.setSample(0, i, float(wave(i)));
        WavAudioFormat wav; std::unique_ptr<OutputStream> stream = file.createOutputStream();
        if (auto writer = wav.createWriterFor(stream, AudioFormatWriterOptions{}.withSampleRate(44100).withNumChannels(1).withBitsPerSample(24))) writer->writeFromAudioSampleBuffer(b, 0, length);
    };
    const double turn = MathConstants<double>::twoPi / 2048;
    write(4 * 2048, [&](int i) { return 0.5 * std::sin(turn * i * (1 << (2 * (i / 2048)))); });         // harmonics 1, 4, 16, 64
    UndertowProcessor a, b; const String wrong = a.loadTable(file); const auto table = a.table();
    auto top = [](const undertow::WaveTable::Frame &f) { return int(std::max_element(f.begin(), f.end()) - f.begin()) + 1; };
    check(wrong.isEmpty() && a.tableKind() == UndertowProcessor::LOADED && table->frames() == 4 && top(table->data()[0]) == 1 && top(table->data()[2]) == 16 && top(table->data()[3]) == 64, "a wavetable file: its frames are found, each with its harmonics");
    MemoryBlock project; a.getStateInformation(project); b.setStateInformation(project.getData(), int(project.getSize()));
    check(b.tableKind() == UndertowProcessor::LOADED && b.table()->data() == table->data() && b.table()->name == table->name, "a saved project keeps the table itself (" + String(int(project.getSize()) / 1024) + " kB)");
    a.chooseTable(2); check(a.table()->name == "Wandering peaks" && a.loadedName().isNotEmpty(), "a built-in table can be chosen, the loaded one stays in reach");
    write(600, [&](int i) { return i < 300 ? 0.5 : -0.5; }); a.loadTable(file); check(a.table()->frames() == 1 && top(a.table()->data()[0]) == 1, "a single cycle is a table of one frame");
    Random dice(1); write(60000, [&](int) { return dice.nextFloat() - 0.5; }); a.loadTable(file); check(a.table()->frames() > 40, "any other sound is cut in frames");
    file.replaceWithText("not a sound"); check(a.loadTable(file).isNotEmpty() && a.table()->frames() > 40, "an unreadable file is refused, the table stays");
    file.deleteFile();

    // A sound at harmonic 16 of the table, 500 Hz: loud on the frame that has only that one, and following an LFO.
    UndertowProcessor p; p.setStateInformation(project.getData(), int(project.getSize()));
    auto set = [&](const char *id, float v) { p.state.getParameter(id)->setValueNotifyingHost(p.state.getParameter(id)->convertTo0to1(v)); };
    set("pitch_on", 0); set("flanger_on", 1); set("table_on", 1); set("table_glide", 0); p.setCurve(2, undertow::WarpShape::from("0 1 0; 1 1 0"));
    p.setPlayConfigDetails(2, 2, sr, 512); p.prepareToPlay(sr, 512); AudioBuffer<float> part(2, 512); MidiBuffer midi; double phase = 0;
    auto play = [&](double seconds) { float low = 9, high = 0; for (int n = int(seconds * sr / 512); n > 0; --n) { for (int i = 0; i < 512; ++i) { const float v = 0.25f * float(std::sin(phase)); phase += MathConstants<double>::twoPi * 500 / sr; part.setSample(0, i, v); part.setSample(1, i, v); } p.processBlock(part, midi); const float now = part.getMagnitude(0, 512); low = jmin(low, now); high = jmax(high, now); } return Decibels::gainToDecibels(high / low); };
    auto level = [&](float position) { set("table_morph", position); play(0.3); play(0.05); return Decibels::gainToDecibels(part.getMagnitude(0, 512) / 0.25f); };
    const float first = level(0), third = level(66.667f), last = level(100);
    check(third > first + 30 && third > last + 30, "the position chooses the frame: " + String(first, 1) + ", " + String(third, 1) + ", " + String(last, 1) + " dB");
    undertow::Sends sends{}; sends[0][undertow::TO_TABLE_POSITION] = 0.33f; p.setSends(sends); set("table_morph", 33); set("lfo1_rate", 2); play(0.3);
    const float swing = play(1); check(swing > 30, "an LFO travels through the table: the sound moves by " + String(swing, 0) + " dB");
}

// Modules switched while the sound plays: right latency, no click, nothing left out of time.
static void testPath(double sr) {
    UndertowProcessor p; p.setPlayConfigDetails(2, 2, sr, 512); p.prepareToPlay(sr, 512);
    AudioBuffer<float> part(2, 512); MidiBuffer midi; double phase = 0; float last = 0, jump = 0, loudest = 0;
    auto play = [&](double seconds) {
        for (int n = int(seconds * sr / 512); n > 0; --n) {
            for (int i = 0; i < 512; ++i) { const float v = 0.5f * float(std::sin(phase)); phase += MathConstants<double>::twoPi * 200 / sr; part.setSample(0, i, v); part.setSample(1, i, v); }
            p.processBlock(part, midi);
            loudest = 0;
            for (int i = 0; i < 512; ++i) { const float v = part.getSample(0, i); jump = jmax(jump, std::fabs(v - last)); loudest = jmax(loudest, std::fabs(v)); last = v; }
        }
    };
    auto set = [&](const char *id, float v) {                    // what the plug-in does on its own when a switch is touched
        p.state.getParameter(id)->setValueNotifyingHost(v);
        p.closeDoor(); play(0.03); p.changePath(); play(0.4);
        return roundToInt(1000 * p.getLatencySamples() / sr);
    };
    play(0.5); jump = 0;
    const int start = roundToInt(1000 * p.getLatencySamples() / sr), both = set("warp_on", 1), quick = set("latency", 1), warp = set("pitch_on", 0), none = set("warp_on", 0);
    undertow::Sends sends{}; sends[4][undertow::TO_CUTOFF] = 0.01f; p.setSends(sends); p.closeDoor(); play(0.03); p.changePath(); play(0.4);
    std::cout << "      latency: pitch " << start << " ms, with warp " << both << ", short " << quick << ", warp alone " << warp << ", filter alone " << none << ", with a follower " << roundToInt(1000 * p.getLatencySamples() / sr) << std::endl;
    check(start == 131 && both == 217 && quick < 110 && warp < 46 && none <= 1, "a module that is switched off takes its latency with it");
    p.setSends({}); set("latency", 0); set("pitch_on", 1); const int row = set("warp_on", 1);
    int least = 999, most = 0; bool steady = true;
    auto look = [&](int ms) { least = jmin(least, ms); most = jmax(most, ms); steady = steady && loudest > 0.45f && loudest < 0.52f; };
    for (int s = 0; s < undertow::SHAPES; ++s) look(set("route", float(s) / float(undertow::SHAPES - 1)));
    check(steady && least == 131 && most == row && row == 217, "every route keeps the level; side by side, only the longest way counts");
    for (int o : {23, 14, 9, 1}) look(set("order", float(o) / 23));
    check(steady, "every order keeps the level");
    p.state.getParameter("flanger_time")->setValueNotifyingHost(0.3f); p.state.getParameter("flanger_feedback")->setValueNotifyingHost(0.8f);
    const int without = roundToInt(1000 * p.getLatencySamples() / sr), with = set("flanger_on", 1);
    check(with == without, "the flanger adds no latency");
    const int row2 = set("route", 0), table = set("table_on", 1); check(table > row2 && table <= row2 + 4 && loudest > 0.001f, "its wavetable adds " + String(table - row2) + " ms"); set("table_on", 0); set("flanger_on", 0);
    std::cout << "      largest step " << jump << ", level " << loudest << std::endl;
    check(jump < 0.02f && loudest > 0.45f, "no click when a module is switched while the sound plays");
}

int main(int argc, char **argv) {
    if (argc < 4) { std::cout << "undertow_host Undertow.vst3 in.wav out.wav [picture.png]\n"; return 2; }
    ScopedJuceInitialiser_GUI gui;
    const File here = File::getCurrentWorkingDirectory();
    VST3PluginFormat format;
    OwnedArray<PluginDescription> found;
    format.findAllTypesForFile(found, here.getChildFile(argv[1]).getFullPathName());
    check(found.size() == 1, "the host finds one plug-in in the file");
    if (found.isEmpty()) return 1;
    AudioFormatManager files; files.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(files.createReaderFor(here.getChildFile(argv[2])));
    if (!reader) { std::cout << "cannot read the input\n"; return 1; }
    const double sr = reader->sampleRate; const int frames = int(reader->lengthInSamples);
    String error;
    auto plug = format.createInstanceFromDescription(*found[0], sr, 512, error);
    check(plug != nullptr, "it loads " + error);
    if (!plug) return 1;
    std::cout << "      " << plug->getName() << " " << found[0]->version << ", " << plug->getParameters().size() << " parameters:";
    for (auto *p : plug->getParameters()) std::cout << " [" << p->getName(64) << " = " << p->getCurrentValueAsText() << "]";
    std::cout << std::endl;
    auto *pitch = find(*plug, "Pitch"), *cutoff = find(*plug, "Cutoff"), *res = find(*plug, "Resonance"), *blur = find(*plug, "Warp Blur"), *morph = find(*plug, "Warp Morph"), *depth = find(*plug, "LFO 1 Depth");
    check(pitch && cutoff && res && pitch->isAutomatable() && cutoff->isAutomatable(), "pitch, cutoff and resonance can be automated");
    if (!pitch || !cutoff || !res || !blur || !morph || !depth) return 1;

    AudioBuffer<float> source(2, frames);
    reader->read(&source, 0, frames, 0, true, true);
    if (reader->numChannels == 1) source.copyFrom(1, 0, source, 0, 0, frames);
    auto render = [&](auto &&automate) {                         // irregular block sizes, latency removed
        plug->setNonRealtime(true); plug->prepareToPlay(sr, 512);
        const int late = plug->getLatencySamples();
        AudioBuffer<float> out(2, frames), block(2, 512); MidiBuffer midi; Random dice(5);
        for (int i = 0; i < frames + late;) {
            const int n = jmin(1 + dice.nextInt(512), frames + late - i);
            AudioBuffer<float> part(block.getArrayOfWritePointers(), 2, 0, n); part.clear();
            for (int c = 0; c < 2; ++c) if (i < frames) part.copyFrom(c, 0, source, c, i, jmin(n, frames - i));
            automate(double(i) / frames);
            plug->processBlock(part, midi);
            for (int k = 0; k < n; ++k) if (const int at = i + k - late; at >= 0) for (int c = 0; c < 2; ++c) out.setSample(c, at, part.getSample(c, k));
            i += n;
        }
        plug->releaseResources();
        return out;
    };
    auto sound = [&](const AudioBuffer<float> &b) { bool fine = b.getMagnitude(0, frames) > 1e-4f; for (int i = 0; i < frames; ++i) fine = fine && std::isfinite(b.getSample(0, i)) && std::fabs(b.getSample(0, i)) < 8; return fine; };

    const auto plain = render([](double) {});
    double d = 0, e = 1e-20;
    for (int i = 0; i < frames; ++i) { d += square(double(plain.getSample(0, i)) - source.getSample(0, i)); e += square(double(source.getSample(0, i))); }
    std::cout << "      latency " << plug->getLatencySamples() << " samples (" << roundToInt(1000 * plug->getLatencySamples() / sr) << " ms), default settings differ from the input by " << String(10 * std::log10(d / e), 1) << " dB\n";
    check(10 * std::log10(d / e) < -25, "with the default settings the sound goes through, in time");
    const auto moving = render([&](double t) { pitch->setValue(float(1 - 0.99 * t)); cutoff->setValue(float(0.95 - 0.5 * t)); res->setValue(0.4f); });
    check(sound(moving), "full pitch and cutoff sweep: clean, finite sound");
    const auto deep = render([&](double) { pitch->setValue(0.f); cutoff->setValue(1.f); res->setValue(0.f); });
    check(sound(deep), "-48 semitones: clean, finite sound");
    auto *warpOn = find(*plug, "Warp On"), *latency = find(*plug, "Latency");
    check(warpOn && latency && !warpOn->isAutomatable() && !latency->isAutomatable(), "the switches that change the latency are not automated");
    if (!warpOn || !latency) return 1;
    warpOn->setValue(1.f);
    const auto cloud = render([&](double t) { pitch->setValue(0.8f); blur->setValue(float(0.6 * t)); morph->setValue(float(t)); });
    check(sound(cloud), "warp blur and morph sweep: clean, finite sound");
    blur->setValue(0.f); morph->setValue(0.f);
    WavAudioFormat wav;
    const File target = here.getChildFile(argv[3]); target.deleteFile();
    if (std::unique_ptr<OutputStream> stream = target.createOutputStream())
        if (auto writer = wav.createWriterFor(stream, AudioFormatWriterOptions{}.withSampleRate(sr).withNumChannels(2).withBitsPerSample(32)))
            writer->writeFromAudioSampleBuffer(deep, 0, frames);

    pitch->setValue(0.4f); cutoff->setValue(0.3f);
    MemoryBlock saved; plug->getStateInformation(saved);
    pitch->setValue(0.9f); cutoff->setValue(0.9f);
    plug->setStateInformation(saved.getData(), int(saved.getSize()));
    check(std::fabs(pitch->getValue() - 0.4f) < 1e-3f && std::fabs(cutoff->getValue() - 0.3f) < 1e-3f, "a saved project brings the settings back");
    if (auto *editor = plug->createEditorIfNeeded()) { check(editor->getWidth() > 300, "its window opens"); delete editor; } else check(false, "its window opens");
    plug.reset();
    {                                                            // the drawn curves travel with the project
        UndertowProcessor a, b; MemoryBlock project;
        undertow::Sends sends{}; sends[0][undertow::TO_CUTOFF] = -0.25f; sends[7][undertow::TO_OUTPUT] = 0.5f; a.setSends(sends);
        const auto drawn = undertow::WarpShape::from("0 0.2 0.1; 0.4 0.9 -0.25; 1 0.3 0");
        a.setCurve(1, drawn); a.setCurve(2, drawn); a.getStateInformation(project); b.setStateInformation(project.getData(), int(project.getSize()));
        check(b.curve(1).text() == drawn.text() && b.curve(1).points.size() == 3 && b.curve(0).points.size() == 2 && b.curve(2).text() == drawn.text() && b.curve(3).text() == undertow::ToothTable::peaks().text(), "a saved project brings the drawn curves back");
        check(std::fabs(b.sends()[0][undertow::TO_CUTOFF] + 0.25f) < 1e-4f && std::fabs(b.sends()[7][undertow::TO_OUTPUT] - 0.5f) < 1e-4f, "a saved project brings the connections of the modulators back");
    }

    testMouse();
    testPath(sr);
    testTable(sr);
    if (argc > 4) {                                              // picture of the window, from the same code
        UndertowProcessor p; p.setPlayConfigDetails(2, 2, sr, 512);
        p.state.getParameter("pitch")->setValueNotifyingHost(p.state.getParameter("pitch")->convertTo0to1(-31.5f));
        p.state.getParameter("cutoff")->setValueNotifyingHost(p.state.getParameter("cutoff")->convertTo0to1(900.f));
        p.state.getParameter("resonance")->setValueNotifyingHost(0.55f);
        p.state.getParameter("warp_on")->setValueNotifyingHost(1.f); p.state.getParameter("latency")->setValueNotifyingHost(1.f);
        p.setCurve(0, undertow::WarpShape::from("0 0 0; 0.33 0.62 0.12; 0.6 0.38 0; 1 0.85 -0.1"));
        p.setCurve(1, undertow::WarpShape::from("0 0.35 0; 1 0.65 0"));
        p.state.getParameter("warp_morph")->setValueNotifyingHost(0.25f);
        undertow::Sends sends{}; sends[0][undertow::TO_WARP_MORPH] = 0.3f; sends[5][undertow::TO_CUTOFF] = 0.35f; sends[5][undertow::TO_PITCH] = -0.1f; sends[5][undertow::TO_OUTPUT] = 0.12f; sends[0][undertow::TO_TABLE_POSITION] = 0.4f; p.setSends(sends);
        p.state.getParameter("follower2_sens")->setValueNotifyingHost(0.75f);
        p.setCurve(2, undertow::WarpShape::from("0 1 0.05; 0.3 0.3 0.05; 0.55 0.02 0.06; 0.78 0.62 -0.05; 1 1 0"));
        for (auto [id, v] : {std::pair{"flanger_on", 1.f}, {"flanger_feedback", 0.68f}, {"flanger_time", 0.4f}, {"flanger_phaser", 0.15f}, {"flanger_spin", 0.68f}, {"flanger_width", 0.3f}, {"table_on", 1.f}, {"table_morph", 0.45f}}) p.state.getParameter(id)->setValueNotifyingHost(v);
        p.prepareToPlay(sr, 512);
        AudioBuffer<float> part(2, 512); MidiBuffer midi;        // some sound, so that the spectra show
        std::unique_ptr<AudioProcessorEditor> editor(p.createEditor());
        auto &window = dynamic_cast<UndertowEditor &>(*editor);
        for (int i = 0, n = 0; i + 512 < jmin(frames, int(3 * sr)); i += 512, ++n) {
            for (int c = 0; c < 2; ++c) part.copyFrom(c, 0, source, c, i, 512);
            p.processBlock(part, midi);
            if (n % 6 == 0) window.timerCallback();
        }
        const auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.5f);
        const File png = here.getChildFile(argv[4]); png.deleteFile();
        { FileOutputStream stream(png); PNGImageFormat().writeImageToStream(image, stream); }
        window.showSource(0); p.chooseTable(UndertowProcessor::DRAWN); window.timerCallback();
        p.state.getParameter("order")->setValueNotifyingHost(14.f / 23); p.state.getParameter("route")->setValueNotifyingHost(7.f / 14);
        Array<RouteView *> routes; collect(*editor, routes); for (auto *r : routes) r->setVisible(true);
        const File second = png.getSiblingFile(png.getFileNameWithoutExtension() + "_lfo.png"); second.deleteFile();
        { FileOutputStream stream(second.getSiblingFile("ui_menu.png")); stream.setPosition(0); stream.truncate(); Array<TableField *> t; collect(*editor, t); for (auto *r : routes) if (r->getWidth() > 400) r->setVisible(false); t[0]->tables(); PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.5f), stream); PopupMenu::dismissAllActiveMenus();
            FileOutputStream third(second.getSiblingFile("ui_drag.png")); third.setPosition(0); third.truncate(); const auto from = window.card(undertow::PITCH_MODULE), to = window.card(undertow::WARP_MODULE);
            auto event = [&](Point<int> q, bool moved) { return MouseEvent(Desktop::getInstance().getMainMouseSource(), q.toFloat(), ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &window, &window, Time(), from.getPosition().toFloat(), Time(), 1, moved); };
            window.mouseDown(event(from.getPosition().translated(60, 20), false)); window.mouseDrag(event(to.getCentre(), true)); PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.5f), third); window.mouseDrag(event({5, 5}, true)); window.mouseUp(event({5, 5}, true)); for (auto *r : routes) r->setVisible(true); }
        FileOutputStream stream(second); PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.5f), stream);
    }
    if (argc > 5) {                                              // every sound file of a folder, as a table
        UndertowProcessor p; int read = 0, all = 0; std::map<int, int> frames; const auto start = Time::getMillisecondCounterHiRes();
        for (const auto &f : File(argv[5]).findChildFiles(File::findFiles, true, "*.wav;*.flac")) { ++all; if (p.loadTable(f).isEmpty()) { ++read; ++frames[p.table()->frames()]; } else std::cout << "      cannot read " << f.getFileName() << "\n"; }
        std::cout << "      " << read << " of " << all << " tables read, " << String((Time::getMillisecondCounterHiRes() - start) / jmax(1, all), 1) << " ms each; frames:"; for (const auto &[n, times] : frames) std::cout << " " << n << " (x" << times << ")"; std::cout << std::endl;
    }
    std::cout << (failures ? "FAILED: " + String(failures) : String("all checks passed")) << std::endl;
    return failures ? 1 : 0;
}
