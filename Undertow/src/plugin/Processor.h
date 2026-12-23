#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "dsp/Engine.h"

class UndertowProcessor final : public juce::AudioProcessor, private juce::AudioProcessorValueTreeState::Listener, private juce::AsyncUpdater, private juce::Timer {
public:
    UndertowProcessor();
    ~UndertowProcessor() override;

    void prepareToPlay(double sampleRate, int blockSize) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout &layout) const override;
    void processBlock(juce::AudioBuffer<float> &audio, juce::MidiBuffer &) override { run(audio, false); }
    void processBlockBypassed(juce::AudioBuffer<float> &audio, juce::MidiBuffer &) override { run(audio, true); }
    using AudioProcessor::processBlock;
    using AudioProcessor::processBlockBypassed;

    juce::AudioProcessorEditor *createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Undertow"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.45 + undertow::SpectralWarp::blurSeconds(*blur_ / 100.f) + 0.001 * *flangerTime_ * (16 + 6.9 / (1.001 - 0.0098 * std::fabs(flangerFeedback_->load()))); }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String &) override {}
    void getStateInformation(juce::MemoryBlock &data) override;
    void setStateInformation(const void *data, int size) override;

    juce::AudioProcessorValueTreeState state;
    undertow::WarpShape curve(int which) const;                  // what is drawn: 0 and 1 = the curves of the warp, A and B; 2 and 3 = the teeth of the flanger; 4 and 5 = the drawn table
    void setCurve(int which, const undertow::WarpShape &shape);
    int curvesVersion() const { return version_; }
    enum { DRAWN = int(undertow::WaveTable::BUILT_IN.size()), LOADED };
    int tableKind() const;                                       // below DRAWN: number of a built-in table
    void chooseTable(int kind);                                  // LOADED: back to the last file
    juce::String loadTable(const juce::File &);                  // a wavetable, a single cycle or any sound; returns what went wrong
    std::shared_ptr<const undertow::WaveTable> table() const;    // the one in use
    juce::String loadedName() const;                             // empty: no file yet
    undertow::Sends sends() const;                               // how much each modulator moves each setting
    void setSends(const undertow::Sends &sends);
    const undertow::Engine &engine() const { return engine_; }
    void changePath();                                           // takes modules in or out as the switches ask; message thread
    void closeDoor() { leaving_ = true; }                        // fades out, ready for changePath()
    int blocks() const { return blocks_; }                       // grows while sound is processed
    const undertow::SpectralWarp &warp() const { return engine_.warp(); }
    float level() { return level_.exchange(0.f); }               // loudest output since the last call

private:
    void run(juce::AudioBuffer<float> &audio, bool bypassed);
    // The modules in the path, and so the latency, only change between two blocks, after a short fade.
    undertow::Path wanted() const;
    void parameterChanged(const juce::String &, float) override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override { if (rate_ > 0 && !(wanted() == engine_.path())) { closeDoor(); startTimer(30); } }
    void timerCallback() override { stopTimer(); changePath(); }
    double rate_ = 0;
    std::atomic<bool> leaving_{false};
    float door_ = 1;
    std::atomic<float> *value(const char *id) const { return state.getRawParameterValue(id); }

    undertow::Engine engine_;
    juce::CriticalSection drawing_;                              // guards the drawn curves; the sound never takes it
    static std::array<undertow::WarpShape, 6> usualCurves();
    std::array<undertow::WarpShape, 6> curves_{usualCurves()};
    int kind_ = 0;
    std::shared_ptr<const undertow::WaveTable> table_, loaded_;
    undertow::Sends sends_{}, nextSends_{};
    std::vector<std::atomic<float> *> mod_;                      // settings of the modulators, in the order of readModulators()
    std::atomic<int> blocks_{0};
    void readModulators(undertow::ModSettings &) const;
    juce::SpinLock handover_;                                    // the sound only tries this one
    std::array<undertow::WarpTable, 2> tables_;
    std::array<undertow::ToothTable, 2> teeth_{undertow::ToothTable(undertow::ToothTable::classic()), undertow::ToothTable(undertow::ToothTable::peaks())};
    bool fresh_ = false;
    std::shared_ptr<const undertow::WaveTable> nextTable_;       // on its way to the sound; then the one it replaced, freed here and not there
    bool newTable_ = false;
    std::atomic<int> version_{0};
    std::atomic<float> level_{0.f};
    std::atomic<float> *pitchOn_, *pitch_, *glide_, *mix_, *warpOn_, *amount_, *morph_, *blur_, *follow_, *window_, *filterOn_, *cutoff_, *resonance_, *drive_, *slope_, *output_, *latency_, *route_, *order_;
    std::atomic<float> *flangerOn_, *flangerTime_, *flangerFeedback_, *flangerPhaser_, *flangerMorph_, *flangerSpin_, *flangerWidth_, *flangerMix_, *tableOn_, *tablePosition_, *tableTune_, *tableAmount_, *tableGlide_;
    std::array<std::atomic<float> *, undertow::MODULES> levels_;
};
