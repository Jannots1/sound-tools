#pragma once
#include "plugin/Processor.h"
#include <deque>

// Large flat surfaces to play with the mouse, one per module; their order is the order of the sound, drag one by its name to move it.
//   drag = move, Shift = fine, double-click = default value, wheel = small steps, click on a value = type it

class Bound {                                                    // a parameter and its automation gestures
public:
    Bound(juce::AudioProcessorValueTreeState &s, const juce::String &id, std::function<void()> changed)
        : param(*s.getParameter(id)), attachment(param, [f = std::move(changed)](float) { f(); }) {}
    float position() const { return param.getValue(); }           // 0 to 1
    float value() const { return param.convertFrom0to1(param.getValue()); }
    juce::String text() const { return param.getCurrentValueAsText(); }
    void begin() { attachment.beginGesture(); }
    void end() { attachment.endGesture(); }
    void move(float position) { attachment.setValueAsPartOfGesture(param.convertFrom0to1(juce::jlimit(0.f, 1.f, position))); }
    void set(float position) { attachment.setValueAsCompleteGesture(param.convertFrom0to1(juce::jlimit(0.f, 1.f, position))); }
    void type(const juce::String &t) { set(param.getValueForText(t)); }
    void reset() { set(param.getDefaultValue()); }

    juce::RangedAudioParameter &param;
private:
    juce::ParameterAttachment attachment;
};

class ValueBox final : public juce::Label {                      // shows a value; click to type another one
public:
    ValueBox(Bound &b, float height, juce::Justification where);
    void refresh() { if (!isBeingEdited()) setText(bound_.text(), juce::dontSendNotification); }
private:
    void textWasEdited() override { bound_.type(getText()); refresh(); }
    Bound &bound_;
};

class Strip final : public juce::Component, public juce::SettableTooltipClient {                     // flat horizontal slider
public:
    Strip(juce::AudioProcessorValueTreeState &s, const juce::String &id, const juce::String &name, juce::Colour colour);
    void paint(juce::Graphics &) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseDoubleClick(const juce::MouseEvent &) override { bound_.reset(); }
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override;
    void setMove(float by) { if (std::fabs(by - move_) > 0.002f || (by == 0 && move_ != 0)) { move_ = by; repaint(); } }     // what the modulators add
private:
    float move_ = 0;
    juce::String name_;
    juce::Colour colour_;
    Bound bound_;
    ValueBox box_;
    float at_ = 0, last_ = 0;
};

class Switch final : public juce::Component, public juce::SettableTooltipClient {     // on/off, or a choice
public:
    Switch(juce::AudioProcessorValueTreeState &s, const juce::String &id, juce::Colour colour, juce::StringArray names, std::function<void()> changed = {});
    bool on() const { return bound_.position() > 0.5f; }
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &) override;
private:
    juce::Colour colour_;
    juce::StringArray names_;                                    // empty: round on/off light
    Bound bound_;
};

class PitchField final : public juce::Component {
public:
    explicit PitchField(juce::AudioProcessorValueTreeState &s);
    void setActive(bool on) { active_ = on; repaint(); }
    void setMove(float by) { if (by != move_) { move_ = by; repaint(); } }
    void paint(juce::Graphics &) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override { bound_.end(); }
    void mouseDoubleClick(const juce::MouseEvent &) override { bound_.reset(); }
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override;
private:
    float yOf(float semitones) const;
    float snapped(float position, const juce::ModifierKeys &) const;
    Bound bound_;
    ValueBox box_;
    bool active_ = true;
    float at_ = 0, last_ = 0, move_ = 0;
};

class Push final : public juce::Component {                      // flat button
public:
    Push(juce::String name, std::function<void()> click) : name_(std::move(name)), click_(std::move(click)) { setMouseCursor(juce::MouseCursor::PointingHandCursor); setTitle(name_); }
    void setName(const juce::String &name) { if (name != name_) { name_ = name; setTitle(name); repaint(); } }
    void setLit(bool lit, juce::Colour c) { if (lit != lit_) { lit_ = lit; colour_ = c; repaint(); } }
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &) override { click_(); }
private:
    juce::String name_;
    std::function<void()> click_;
    bool lit_ = false;
    juce::Colour colour_;
};

// A line drawn with the mouse, in two versions, A and B.
//   drag a point = move it (Ctrl = up and down only), drag elsewhere = bend the line, double-click = add or remove a point, right-click = shapes
class CurveField : public juce::Component, public juce::SettableTooltipClient {
public:
    CurveField(UndertowProcessor &, int first, const char *id, juce::Colour colour);      // first: number of its version A in the processor
    void setActive(bool on) { active_ = on; repaint(); }
    void edit(int which) { which_ = which; reload(); }
    int edited() const { return which_; }
    virtual void refresh() { if (version_ != processor_.curvesVersion()) reload(); }       // called by the window's timer; a project may have been loaded
    void shapes();
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseMove(const juce::MouseEvent &) override;
    void mouseExit(const juce::MouseEvent &) override { hover_ = -1; repaint(); }
    void mouseDoubleClick(const juce::MouseEvent &) override;
protected:
    using Points = std::vector<undertow::WarpPoint>;
    virtual juce::StringArray shapeNames() const = 0;
    virtual Points shape(int number) const = 0;
    virtual float home(bool last) const = 0;                     // height of the first and of the last point at rest
    virtual void loaded() {}
    virtual void wake() { if (!active_) Bound(processor_.state, id_ + "_on", [] {}).set(1.f); }        // drawing is asking to hear it
    juce::Point<float> toScreen(float x, float y) const { return {x * float(getWidth()), (1 - y) * float(getHeight())}; }
    juce::Path line(const std::function<float(float)> &) const;
    void drawPoints(juce::Graphics &) const;
    int lit() const { return held_ >= 0 ? held_ : hover_; }
    UndertowProcessor &processor_;
    Bound morph_;
    juce::Colour colour_;
    std::array<undertow::WarpShape, 2> shape_;
    int which_ = 0;
    bool active_ = true;
private:
    void reload();
    void commit();
    void choose(int number);
    int pointAt(juce::Point<float>) const;
    const juce::String id_;
    int first_, version_ = -1, held_ = -1, hover_ = -1, bent_ = -1;
    float bendAt_ = 0;
    bool changed_ = false;
    juce::Point<float> at_, last_;
};

// The curve of the warp: input frequency across, output frequency up.
class WarpField final : public CurveField {
public:
    explicit WarpField(UndertowProcessor &);
    void setMove(float amount, float morph) { if (amount != moveAmount_ || morph != moveMorph_) { moveAmount_ = amount; moveMorph_ = morph; repaint(); } }
    void refresh() override;
    void paint(juce::Graphics &) override;
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override { amount_.set(amount_.position() + w.deltaY * (e.mods.isShiftDown() ? 0.01f : 0.08f)); }
private:
    juce::StringArray shapeNames() const override { return {"Straight line", "Mirror", "Squeeze to the middle", "Stretch from the middle", "Steps", "Random"}; }
    Points shape(int number) const override;
    float home(bool last) const override { return last ? 1.f : 0.f; }
    Bound amount_;
    std::array<std::array<float, undertow::SpectralWarp::SHOWN>, 2> seen_{};
    float moveAmount_ = 0, moveMorph_ = 0;
    bool alive_ = false;
};

// One tooth of the flanger, every tooth has this shape: place in the tooth across, level up.
class ToothField final : public CurveField {
public:
    explicit ToothField(UndertowProcessor &);
    void setMove(float morph) { if (morph != moveMorph_) { moveMorph_ = morph; repaint(); } }
    void paint(juce::Graphics &) override;
    const undertow::ToothTable &table(int which) const { return table_[std::size_t(which)]; }
    std::function<void()> changed;
private:
    juce::StringArray shapeNames() const override { return {"Flanger", "Peaks", "Notches", "Two notches", "Ramp up", "Ramp down", "Steps", "Random", "Flat: no teeth"}; }
    Points shape(int number) const override;
    float home(bool) const override { return 1.f; }
    void loaded() override;
    std::array<undertow::ToothTable, 2> table_;
    float moveMorph_ = 0;
};

// The wavetable of the flanger: all its frames, one behind the other, and the shape heard now.
//   drag = travel through the frames, right-click = other tables, drop a sound file on it = load it; a drawn table is edited like the other lines
class TableField final : public CurveField, public juce::FileDragAndDropTarget {
public:
    explicit TableField(UndertowProcessor &);
    void setMove(float by) { if (by != move_) { move_ = by; repaint(); } }
    bool drawn() const { return processor_.tableKind() == UndertowProcessor::DRAWN; }
    void tables();                                               // the list
    void load(const juce::File &);
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseMove(const juce::MouseEvent &e) override { if (drawn()) CurveField::mouseMove(e); }
    void mouseDoubleClick(const juce::MouseEvent &e) override { if (drawn()) CurveField::mouseDoubleClick(e); else morph_.reset(); }
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override { morph_.set(morph_.position() + w.deltaY * (e.mods.isShiftDown() ? 0.01f : 0.08f)); }
    bool isInterestedInFileDrag(const juce::StringArray &) override { return true; }
    void filesDropped(const juce::StringArray &files, int, int) override { load(juce::File(files[0])); }
    std::function<void()> changed;
private:
    juce::StringArray shapeNames() const override { return {"Low-pass", "High-pass", "Band", "Three peaks", "Comb", "Stairs", "Random"}; }
    Points shape(int number) const override;
    float home(bool) const override { return 1.f; }
    void loaded() override;
    void wake() override { for (const auto *id : {"flanger_on", "table_on"}) if (Bound b(processor_.state, id, [] {}); b.position() < 0.5f) b.set(1.f); }
    void tell() { processor_.updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true)); }
    Bound glide_;
    std::shared_ptr<const undertow::WaveTable> table_;
    std::vector<undertow::WaveTable::Levels> slice_;
    std::unique_ptr<juce::FileChooser> chooser_;
    float move_ = 0, from_ = 0;
    bool moving_ = false;
    juce::Point<float> last_;
};

// What the flanger does to the spectrum.  drag across = time, up and down = feedback
class FlangerField final : public juce::Component {
public:
    FlangerField(UndertowProcessor &, const ToothField &);
    void setActive(bool on) { active_ = on; repaint(); }
    void setMove(const std::array<float, 7> &by, float turn) { if (by != move_ || turn != turn_) { move_ = by; turn_ = turn; repaint(); } }      // time, feedback, phaser, morph, then position, tune, amount of the table
    void paint(juce::Graphics &) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override { time_.end(); feedback_.end(); }
    void mouseDoubleClick(const juce::MouseEvent &) override { time_.reset(); feedback_.reset(); }
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override;
private:
    UndertowProcessor &processor_;
    const ToothField &tooth_;
    Bound time_, feedback_, phaser_, morph_, width_, mix_, tableOn_, position_, tune_, amount_, glide_;
    ValueBox timeBox_, feedbackBox_;
    std::array<float, 7> move_{};
    float turn_ = 0;
    bool active_ = true;
    juce::Point<float> at_, last_;
};

class FilterField final : public juce::Component {
public:
    explicit FilterField(juce::AudioProcessorValueTreeState &s);
    void setActive(bool on) { active_ = on; repaint(); }
    void setMove(float cutoff, float resonance) { if (cutoff != moveCutoff_ || resonance != moveResonance_) { moveCutoff_ = cutoff; moveResonance_ = resonance; repaint(); } }
    void paint(juce::Graphics &) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override { cutoff_.end(); resonance_.end(); }
    void mouseDoubleClick(const juce::MouseEvent &) override { cutoff_.reset(); resonance_.reset(); }
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override;
private:
    Bound cutoff_, resonance_, slope_;
    ValueBox cutoffBox_, resonanceBox_;
    float moveCutoff_ = 0, moveResonance_ = 0;
    bool active_ = true;
    juce::Point<float> at_, last_;
};

// ---- Modulation panel: a row of sources, then the chosen one: its picture, its settings, what it moves.

class SourceTile final : public juce::Component {                // name and recent movement of one source
public:
    SourceTile(juce::String name, std::function<void()> click) : name_(std::move(name)), click_(std::move(click)) { setMouseCursor(juce::MouseCursor::PointingHandCursor); setTitle(name_); }
    void setLit(bool lit) { lit_ = lit; repaint(); }
    void setUsed(bool used) { if (used != used_) { used_ = used; repaint(); } }
    void push(float v) { trace_.push_back(v); if (trace_.size() > 90) trace_.pop_front(); repaint(); }
    const std::deque<float> &trace() const { return trace_; }
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &) override { click_(); }
private:
    juce::String name_;
    std::function<void()> click_;
    std::deque<float> trace_;
    bool lit_ = false, used_ = false;
};

class ShapeView final : public juce::Component {                 // an LFO's cycle, or a random movement over the last seconds
public:
    ShapeView(juce::AudioProcessorValueTreeState &s, int source, const SourceTile &tile);
    void paint(juce::Graphics &) override;
private:
    int source_;
    const SourceTile &tile_;
    std::unique_ptr<Bound> shape_, phase_;
};

// The spectrum of the sound coming in and the part each follower listens to.
//   drag the lit part = move it, drag an edge = widen or narrow it, click another part = go to that follower, double-click = whole spectrum
class ListenView final : public juce::Component {
public:
    ListenView(UndertowProcessor &, std::function<void(int)> choose);
    void edit(int follower) { which_ = follower; repaint(); }
    void refresh();
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseMove(const juce::MouseEvent &) override;
    void mouseDoubleClick(const juce::MouseEvent &) override;
private:
    int edgeAt(float x) const;                                   // -1 low edge, 1 high edge, 0 none
    juce::Rectangle<float> tab(int follower) const { return {float(getWidth()) * low_[std::size_t(follower)]->position(), 6.f + 17.f * float(follower), juce::jmax(16.f, float(getWidth()) * (high_[std::size_t(follower)]->position() - low_[std::size_t(follower)]->position())), 14.f}; }
    UndertowProcessor &processor_;
    std::function<void(int)> choose_;
    std::array<std::unique_ptr<Bound>, undertow::FOLLOWERS> low_, high_;
    std::array<float, undertow::Modulators::SHOWN> seen_{};
    int which_ = 0, grip_ = 0;
    bool dragging_ = false;
    float last_ = 0, a_ = 0, b_ = 0;
};

class SendStrip final : public juce::Component {                 // how much the chosen source moves one setting
public:
    SendStrip(juce::String name, float range, juce::String unit, std::function<void(float, bool)> changed);
    void show(float v) { if (v != value_) { value_ = v; repaint(); } }
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &e) override { at_ = value_; last_ = e.position.x; }
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override { changed_(value_, true); }
    void mouseDoubleClick(const juce::MouseEvent &) override { set(0, true); }
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override { set(value_ + w.deltaY * (e.mods.isShiftDown() ? 0.01f : 0.08f), true); }
private:
    void set(float v, bool done) { value_ = juce::jlimit(-1.f, 1.f, v); changed_(value_, done); repaint(); }
    juce::String name_, unit_;
    float range_, value_ = 0, at_ = 0, last_ = 0;
    std::function<void(float, bool)> changed_;
};

class ModPanel final : public juce::Component {
public:
    explicit ModPanel(UndertowProcessor &);
    void choose(int source);
    void refresh(bool live);
    void paint(juce::Graphics &) override;
    void resized() override;
private:
    void reload();
    UndertowProcessor &processor_;
    std::array<std::unique_ptr<SourceTile>, undertow::SOURCES> tiles_;
    std::array<std::unique_ptr<ShapeView>, undertow::LFOS + undertow::RANDOMS> shapes_;
    std::unique_ptr<ListenView> listen_;
    std::array<std::vector<std::unique_ptr<juce::Component>>, undertow::SOURCES> controls_;
    std::array<std::unique_ptr<Bound>, undertow::LFOS + undertow::RANDOMS> sync_;
    std::array<std::unique_ptr<SendStrip>, undertow::TARGETS> strips_;
    undertow::Sends sends_{};
    int which_ = 0, version_ = -1;
};

// The ways to connect the modules, in their present order. The small one shows the way in use and opens the other, with all of them.
class RouteView final : public juce::Component, public juce::SettableTooltipClient {
public:
    RouteView(juce::AudioProcessorValueTreeState &s, RouteView *menu);
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &e) override;
    juce::String getTooltip() override;
    static constexpr int ACROSS = 5, DOWN = 3;
    void preview(std::array<int, 2> to) { if (to != preview_) { preview_ = to; repaint(); } }        // shape and order to show instead; -1: none
private:
    int cellAt(juce::Point<int>) const;
    juce::Rectangle<int> cell(int shape) const { return menu_ ? getLocalBounds() : juce::Rectangle<int>(8 + shape % ACROSS * (getWidth() - 8) / ACROSS, 8 + shape / ACROSS * (getHeight() - 8) / DOWN, (getWidth() - 8) / ACROSS - 8, (getHeight() - 8) / DOWN - 8); }
    RouteView *menu_;
    std::array<int, 2> preview_{-1, -1};
    Bound route_, order_, pitchOn_, warpOn_, filterOn_, flangerOn_;
};

class Joint final : public juce::Component, public juce::SettableTooltipClient {      // between two cards: one after the other, or side by side
public:
    explicit Joint(std::function<void()> click) : click_(std::move(click)) { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
    void set(bool beside);
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &) override { click_(); }
private:
    std::function<void()> click_;
    bool beside_ = false;
};

class UndertowEditor final : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit UndertowEditor(UndertowProcessor &);
    ~UndertowEditor() override;
    void paint(juce::Graphics &) override;
    void resized() override;
    void showSource(int source) { mods_.choose(source); }
    juce::Rectangle<int> card(int module) const { return card_[std::size_t(module)]; }
    void mouseMove(const juce::MouseEvent &) override;           // a card is moved by its name, onto another one: its left = before it, its right = after it, its middle = beside it
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void timerCallback() override;                               // refreshes the level and the spectra
private:
    UndertowProcessor &processor_;
    juce::LookAndFeel_V4 look_;
    void editCurve(int which);
    void editTooth(int which);
    void editShape(int which);
    void showTable(bool);                                        // lower part of the flanger: one tooth, or the table
    PitchField pitch_;
    WarpField warp_;
    FilterField filter_;
    ToothField tooth_;
    TableField table_;
    FlangerField flanger_;
    ModPanel mods_;
    juce::TooltipWindow tips_{this, 600};
    Strip glide_, mix_, amount_, morph_, blur_, follow_, drive_, output_, pitchLevel_, warpLevel_, filterLevel_, phaser_, teeth_, spin_, width_, flangerMix_, flangerLevel_, position_, tune_, tableAmount_;
    Switch pitchOn_, warpOn_, filterOn_, flangerOn_, window_, slope_, latency_, transition_;
    Push curveA_, curveB_, shapes_, toothA_, toothB_, toothShapes_, showMods_, teethTab_, tableTab_, tableName_, shapeA_, shapeB_, tableShapes_;
    bool tableShown_ = false;
    RouteView routes_, route_;
    Bound order_;
    int nameAt(juce::Point<int>) const;                          // module whose name is there, or -1
    void aim(juce::Point<int>);                                  // finds where the moved card would go
    void connect(int module, int target, undertow::RouteTree::Side);
    void joinCards();
    std::array<juce::Rectangle<int>, 3> zones(int module) const;
    void paintOverChildren(juce::Graphics &) override;
    std::array<std::unique_ptr<Joint>, undertow::MODULES - 1> joints_;
    Bound shape_;
    int moved_ = -1, target_ = -1, side_ = 0;
    float level_ = 0;
    int blocks_ = 0, still_ = 100, late_ = -1;
    std::array<juce::Rectangle<int>, undertow::MODULES> card_;
    juce::Rectangle<int> meter_, lateText_;
};
