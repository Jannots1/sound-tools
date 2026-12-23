#include "plugin/Editor.h"

using namespace juce;

namespace {

const Colour BACK(0xff17191c), CARD(0xff212429), FIELD(0xff2a2e34), LINE(0xff3b4048), TEXT(0xffe9e6df), DIM(0xff9aa0a8);
const Colour PITCH(0xffe8734a), WARP(0xff9d8cf0), FILTER(0xff4fb3a5), MOD(0xffe6c14f), FLANGER(0xff5fa8e6);
const Colour COLOURS[] = {PITCH, WARP, FILTER, FLANGER};                 // in the order of undertow::Module
const char *const NAMES[] = {"Pitch", "Warp", "Low-pass filter", "Wavetable flanger"};

Font plain(float height, bool bold = false) { return Font(FontOptions(height, bold ? Font::bold : Font::plain)); }
Colour shade(Colour c, bool active) { return active ? c : c.withSaturation(0.f).withMultipliedAlpha(0.5f); }

String hertz(float f) { return f < 1000 ? String(f, f < 100 ? 1 : 0) + " Hz" : String(f / 1000, 2) + " kHz"; }
constexpr int JOINT = 24;                                        // between two cards
constexpr int PANEL = 296;                                       // height of the modulation panel, with its margin
const std::initializer_list<std::pair<float, const char *>> MARKS{{50.f, "50"}, {100.f, "100"}, {200.f, "200"}, {500.f, "500"}, {1000.f, "1k"}, {2000.f, "2k"}, {5000.f, "5k"}, {10000.f, "10k"}};

// Response of the ladder, without its curves (small signals).
double ladderDb(double f, double fc, double resonance, bool twoPole) {
    const double k = 4.15 * std::pow(resonance, 0.85), above = std::max(0.0, std::log2(fc / 10000.0));
    const std::complex<double> s(0, f / (fc * std::exp2(2 * above * above))), p = 1.0 / (1.0 + s);
    const auto h = (1 + 0.5 * k) * (twoPole ? p * p : p * p * p * p) / (1.0 + k * p * p * p * p);
    return 20 * std::log10(std::abs(h) + 1e-9);
}

} // namespace

ValueBox::ValueBox(Bound &b, float height, Justification where) : bound_(b) {
    setFont(plain(height, height > 20));
    setJustificationType(where);
    setEditable(true, false, false);
    setBorderSize({});
    setColour(Label::textColourId, TEXT);
    setColour(Label::textWhenEditingColourId, TEXT);
    setColour(Label::outlineWhenEditingColourId, Colours::transparentBlack);
    setColour(TextEditor::focusedOutlineColourId, DIM);
    setColour(TextEditor::highlightColourId, LINE);
    setMouseCursor(MouseCursor::IBeamCursor);
    refresh();
}

// ---------------------------------------------------------------------------------------------- Strip

Strip::Strip(AudioProcessorValueTreeState &s, const String &id, const String &name, Colour colour)
    : name_(name), colour_(colour), bound_(s, id, [this] { box_.refresh(); repaint(); }), box_(bound_, 14, Justification::centredRight) {
    addAndMakeVisible(box_);
    setMouseCursor(MouseCursor::LeftRightResizeCursor);
}
void Strip::resized() { box_.setBounds(getWidth() / 2, 0, getWidth() / 2, 18); }
void Strip::paint(Graphics &g) {
    g.setColour(DIM); g.setFont(plain(14));
    g.drawText(name_, 0, 0, getWidth() * 58 / 100, 18, Justification::centredLeft);
    auto r = getLocalBounds().toFloat().withTrimmedTop(22);
    g.setColour(FIELD); g.fillRect(r);
    const float zero = bound_.param.getNormalisableRange().start < 0 ? bound_.param.convertTo0to1(0.f) : 0.f, p = bound_.position();
    g.setColour(colour_.withAlpha(0.55f));
    g.fillRect(r.withX(r.getX() + r.getWidth() * jmin(zero, p)).withWidth(r.getWidth() * std::fabs(p - zero)));
    g.setColour(colour_);
    g.fillRect(r.withX(r.getX() + (r.getWidth() - 3) * p).withWidth(3));
    if (move_ != 0) {                                            // where the modulators have it right now
        const float to = jlimit(0.f, 1.f, p + move_), a = r.getX() + (r.getWidth() - 3) * jmin(p, to), b = r.getX() + (r.getWidth() - 3) * jmax(p, to);
        g.setColour(MOD.withAlpha(0.35f)); g.fillRect(Rectangle<float>(a, r.getBottom() - 4, b - a + 3, 4));
        g.setColour(MOD); g.fillRect(r.withX(r.getX() + (r.getWidth() - 3) * to).withWidth(3));
    }
}
void Strip::mouseDown(const MouseEvent &e) { bound_.begin(); at_ = bound_.position(); last_ = e.position.x; if (!e.mods.isShiftDown() && e.position.y > 20) { at_ = e.position.x / float(getWidth()); bound_.move(at_); } }
void Strip::mouseDrag(const MouseEvent &e) { at_ = jlimit(0.f, 1.f, at_ + (e.position.x - last_) / float(getWidth()) * (e.mods.isShiftDown() ? 0.1f : 1.f)); last_ = e.position.x; bound_.move(at_); }
void Strip::mouseUp(const MouseEvent &) { bound_.end(); }
void Strip::mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &w) { bound_.set(bound_.position() + w.deltaY * (e.mods.isShiftDown() ? 0.01f : 0.08f)); }

// --------------------------------------------------------------------------------------------- Switch

Switch::Switch(AudioProcessorValueTreeState &s, const String &id, Colour colour, StringArray names, std::function<void()> changed)
    : colour_(colour), names_(std::move(names)), bound_(s, id, [this, f = std::move(changed)] { repaint(); if (f) f(); }) {
    setMouseCursor(MouseCursor::PointingHandCursor);
    setTitle(bound_.param.getName(40));
}
void Switch::paint(Graphics &g) {
    auto r = getLocalBounds().toFloat();
    if (names_.isEmpty()) {
        r = r.withSizeKeepingCentre(16, 16);
        g.setColour(on() ? colour_ : LINE); g.fillEllipse(r);
        if (!on()) { g.setColour(CARD); g.fillEllipse(r.reduced(2.5f)); }
        return;
    }
    g.setFont(plain(14));
    const int n = names_.size(), now = roundToInt(bound_.position() * float(n - 1));
    for (int i = 0; i < n; ++i) {
        const auto part = r.withWidth(r.getWidth() / float(n)).translated(r.getWidth() * float(i) / float(n), 0);
        g.setColour(i == now ? colour_.withAlpha(0.55f) : FIELD); g.fillRect(part);
        g.setColour(i == now ? TEXT : DIM); g.drawText(names_[i], part, Justification::centred);
    }
}
void Switch::mouseDown(const MouseEvent &e) {
    const int n = names_.size();
    if (n <= 2) bound_.set(on() ? 0.f : 1.f);
    else bound_.set(float(jlimit(0, n - 1, int(e.position.x * float(n) / float(getWidth())))) / float(n - 1));
}

// ----------------------------------------------------------------------------------------- PitchField

PitchField::PitchField(AudioProcessorValueTreeState &s) : bound_(s, "pitch", [this] { box_.refresh(); repaint(); }), box_(bound_, 40, Justification::centredRight) {
    addAndMakeVisible(box_);
    setMouseCursor(MouseCursor::UpDownResizeCursor);
}
float PitchField::yOf(float st) const { return 14 + (float(getHeight()) - 28) * (1 - bound_.param.convertTo0to1(st)); }
void PitchField::resized() { box_.setBounds(getWidth() - 214, 14, 200, 46); }
void PitchField::paint(Graphics &g) {
    const auto r = getLocalBounds().toFloat();
    const Colour c = shade(PITCH, active_);
    g.setColour(FIELD); g.fillRect(r);
    const float y0 = yOf(0), y = yOf(bound_.value());
    g.setGradientFill(ColourGradient(c.withMultipliedAlpha(0.12f), 0, y0, c.withMultipliedAlpha(0.6f), 0, y + (std::fabs(y - y0) < 1 ? 1.f : 0.f), false));
    g.fillRect(Rectangle<float>(0, jmin(y0, y), r.getWidth(), std::fabs(y - y0)));
    g.setFont(plain(13));
    for (int st = -48; st <= 12; ++st) {
        const float ly = yOf(float(st));
        const bool octave = st % 12 == 0;
        g.setColour(octave ? DIM.withAlpha(st == 0 ? 0.9f : 0.45f) : LINE);
        g.fillRect(Rectangle<float>(0, ly - 0.5f, octave ? r.getWidth() : (st % 6 == 0 ? 18.f : 9.f), 1));
        if (octave) { g.setColour(TEXT.withAlpha(0.75f)); g.drawText((st > 0 ? "+" : "") + String(st), Rectangle<float>(8, st == 12 ? ly + 2 : ly - 17, 40, 15), Justification::centredLeft); }
    }
    g.setColour(c); g.fillRect(Rectangle<float>(0, y - 2, r.getWidth(), 4));
    if (move_ != 0) { g.setColour(MOD.withAlpha(active_ ? 1.f : 0.4f)); g.fillRect(Rectangle<float>(0, yOf(jlimit(-48.f, 12.f, bound_.value() + 60 * move_)) - 1.5f, r.getWidth(), 3)); }
}
float PitchField::snapped(float p, const ModifierKeys &m) const {
    if (!m.isCommandDown()) return p;                            // Ctrl: whole semitones
    return bound_.param.convertTo0to1(std::round(bound_.param.convertFrom0to1(jlimit(0.f, 1.f, p))));
}
void PitchField::mouseDown(const MouseEvent &e) { bound_.begin(); at_ = bound_.position(); last_ = e.position.y; }
void PitchField::mouseDrag(const MouseEvent &e) {
    at_ = jlimit(0.f, 1.f, at_ - (e.position.y - last_) / (float(getHeight()) - 28) * (e.mods.isShiftDown() ? 0.05f : 1.f)); last_ = e.position.y;
    bound_.move(snapped(at_, e.mods));
}
void PitchField::mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &w) {
    const float step = e.mods.isShiftDown() ? 0.05f : 1.f, d = w.deltaY + w.deltaX;
    if (d != 0) bound_.set(bound_.param.convertTo0to1(jlimit(-48.f, 12.f, bound_.value() + (d > 0 ? step : -step))));
}

// ------------------------------------------------------------------------------------------ WarpField

void Push::paint(Graphics &g) {
    g.setColour(lit_ ? colour_.withAlpha(0.55f) : FIELD); g.fillAll();
    g.setColour(lit_ ? TEXT : DIM); g.setFont(plain(14)); g.drawText(name_, getLocalBounds(), Justification::centred);
}

CurveField::CurveField(UndertowProcessor &p, int first, const char *id, Colour colour)
    : processor_(p), morph_(p.state, String(id) + "_morph", [this] { repaint(); }), colour_(colour), id_(id), first_(first) { setMouseCursor(MouseCursor::CrosshairCursor); }
void CurveField::reload() {
    version_ = processor_.curvesVersion();
    for (int i = 0; i < 2; ++i) shape_[std::size_t(i)] = processor_.curve(first_ + i);
    held_ = hover_ = bent_ = -1;
    loaded(); repaint();
}
void CurveField::commit() {
    wake();
    processor_.setCurve(first_ + which_, shape_[std::size_t(which_)]); version_ = processor_.curvesVersion(); changed_ = true;
    loaded(); repaint();
}
Path CurveField::line(const std::function<float(float)> &fn) const {
    Path p; const float w = float(getWidth());
    for (float x = 0; x <= w + 1; x += 1.5f) { const auto q = toScreen(x / w, fn(jmin(1.f, x / w))); if (x == 0) p.startNewSubPath(q); else p.lineTo(q); }
    return p;
}
void CurveField::drawPoints(Graphics &g) const {
    const auto r = getLocalBounds().toFloat(); const auto &points = shape_[std::size_t(which_)].points;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto q = toScreen(points[i].x, points[i].y);
        const auto dot = Rectangle<float>(14, 14).withCentre({jlimit(8.f, r.getWidth() - 8, q.x), jlimit(8.f, r.getHeight() - 8, q.y)});
        g.setColour(int(i) == lit() ? shade(colour_, active_) : FIELD); g.fillEllipse(dot);
        g.setColour(TEXT.withAlpha(active_ ? 1.f : 0.5f)); g.drawEllipse(dot, 2.5f);
    }
}
int CurveField::pointAt(Point<float> at) const {
    const auto &pts = shape_[std::size_t(which_)].points;
    int best = -1; float near = 13;
    for (std::size_t i = 0; i < pts.size(); ++i) if (const float d = toScreen(pts[i].x, pts[i].y).getDistanceFrom(at); d < near) { near = d; best = int(i); }
    return best;
}
WarpField::WarpField(UndertowProcessor &p) : CurveField(p, 0, "warp", WARP), amount_(p.state, "warp_amount", [this] { repaint(); }) { edit(0); }
void WarpField::refresh() {
    CurveField::refresh();
    bool alive = false;
    for (std::size_t i = 0; i < seen_[0].size(); ++i) for (int s = 0; s < 2; ++s) {
        const float v = (s ? processor_.warp().shownOut : processor_.warp().shownIn)[i].load(std::memory_order_relaxed);
        float &now = seen_[std::size_t(s)][i];
        now = jlimit(0.f, 1.f, jmap(Decibels::gainToDecibels(std::sqrt(v), -90.f), -84.f, -12.f, 0.f, 1.f));
        alive = alive || now > 0;
    }
    if (alive || alive_) repaint();
    alive_ = alive;
}
void WarpField::paint(Graphics &g) {
    const auto r = getLocalBounds().toFloat();
    const Colour c = shade(WARP, active_);
    g.setColour(FIELD); g.fillRect(r);
    g.setFont(plain(13));
    for (const auto &[hz, name] : MARKS) {
        const float u = std::log2(hz / undertow::WARP_LOW) / undertow::WARP_OCTAVES, x = r.getWidth() * u, y = r.getHeight() * (1 - u);
        g.setColour(LINE); g.fillRect(Rectangle<float>(x, 0, 1, r.getHeight())); g.fillRect(Rectangle<float>(0, y, r.getWidth(), 1));
        g.setColour(TEXT.withAlpha(0.75f));
        g.drawText(name, Rectangle<float>(x + 5, r.getBottom() - 20, 40, 15), Justification::centredLeft);
        if (hz < 10000 && hz > 50) g.drawText(name, Rectangle<float>(6, y - 17, 40, 15), Justification::centredLeft);
    }
    const float bar = r.getWidth() / float(seen_[0].size()), row = r.getHeight() / float(seen_[0].size());
    g.setColour(c.withMultipliedAlpha(0.35f));                   // sound coming in, along the bottom; going out, along the left
    for (std::size_t i = 0; i < seen_[0].size(); ++i) {
        const float in = seen_[0][i] * r.getHeight() * 0.22f, out = seen_[1][i] * r.getWidth() * 0.22f;
        g.fillRect(Rectangle<float>(float(i) * bar, r.getHeight() - in, bar, in));
        g.fillRect(Rectangle<float>(0, r.getHeight() - float(i + 1) * row, out, row));
    }
    g.setColour(DIM.withAlpha(0.5f)); g.drawLine(0, r.getHeight(), r.getWidth(), 0, 1);
    const auto &mine = shape_[std::size_t(which_)], &other = shape_[std::size_t(1 - which_)];
    const float amount = jlimit(0.f, 1.f, amount_.position() + moveAmount_), morph = jlimit(0.f, 1.f, morph_.position() + moveMorph_);
    auto heard = [&](float x) { const float y = shape_[0].at(x) * (1 - morph) + shape_[1].at(x) * morph; return x + amount * (y - x); };
    g.setColour(c.withMultipliedAlpha(0.3f)); g.strokePath(line([&](float x) { return other.at(x); }), PathStrokeType(1.5f));
    g.setColour(c); g.strokePath(line(heard), PathStrokeType(4, PathStrokeType::curved));
    g.setColour(TEXT.withAlpha(active_ ? 0.9f : 0.5f)); g.strokePath(line([&](float x) { return mine.at(x); }), PathStrokeType(1.5f));
    drawPoints(g);
    if (lit() >= 0 && lit() < int(mine.points.size())) {
        auto hz = [](float u) { return undertow::WARP_LOW * std::exp2(u * undertow::WARP_OCTAVES); };
        const auto &p = mine.points[std::size_t(lit())];
        g.setFont(plain(20, true)); g.setColour(TEXT);
        const auto where = p.y > 0.8f && p.x > 0.4f ? Rectangle<float>(r.getWidth() - 270, r.getHeight() - 54, 256, 28) : Rectangle<float>(r.getWidth() - 270, 12, 256, 28);
        g.drawText(hertz(hz(p.x)) + String::fromUTF8("  \xe2\x86\x92  ") + hertz(hz(p.y)), where, Justification::centredRight);
    }
}
void CurveField::mouseMove(const MouseEvent &e) { if (const int now = pointAt(e.position); now != hover_) { hover_ = now; repaint(); } }
void CurveField::mouseDown(const MouseEvent &e) {
    if (e.mods.isPopupMenu()) { shapes(); return; }
    auto &w = shape_[std::size_t(which_)];
    last_ = e.position; held_ = pointAt(e.position); bent_ = -1;
    if (held_ >= 0) { at_ = {w.points[std::size_t(held_)].x, w.points[std::size_t(held_)].y}; return; }
    const float x = jlimit(0.f, 1.f, e.position.x / float(getWidth()));
    bent_ = int(w.segment(x));
    const auto &a = w.points[std::size_t(bent_)], &b = w.points[std::size_t(bent_) + 1];
    const float t = b.x > a.x ? jlimit(0.12f, 0.88f, (x - a.x) / (b.x - a.x)) : 0.5f;
    bendAt_ = 4 * t * (1 - t);
}
void CurveField::mouseDrag(const MouseEvent &e) {
    if (held_ < 0 && bent_ < 0) return;
    auto &pts = shape_[std::size_t(which_)].points;
    const float k = e.mods.isShiftDown() ? 0.1f : 1.f, dx = k * (e.position.x - last_.x) / float(getWidth()), dy = -k * (e.position.y - last_.y) / float(getHeight());
    last_ = e.position;
    if (held_ >= 0) {
        const auto i = std::size_t(held_);
        if (!e.mods.isCommandDown()) at_.x += dx;
        at_.y += dy;
        if (i > 0 && i + 1 < pts.size()) pts[i].x = jlimit(pts[i - 1].x, pts[i + 1].x, at_.x);   // two points on one vertical: a jump
        pts[i].y = jlimit(0.f, 1.f, at_.y);
    } else
        pts[std::size_t(bent_)].bend = jlimit(-1.f, 1.f, pts[std::size_t(bent_)].bend + dy / bendAt_);
    commit();
}
void CurveField::mouseUp(const MouseEvent &e) {
    held_ = bent_ = -1; hover_ = pointAt(e.position);
    if (changed_) processor_.updateHostDisplay(AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));   // the project has changed
    changed_ = false; repaint();
}
void CurveField::mouseDoubleClick(const MouseEvent &e) {
    if (e.mods.isPopupMenu()) return;
    auto &w = shape_[std::size_t(which_)];
    const int i = pointAt(e.position);
    if (i == 0 || i == int(w.points.size()) - 1) w.points[std::size_t(i)].y = home(i > 0);
    else if (i > 0) { w.points.erase(w.points.begin() + i); w.points[std::size_t(i - 1)].bend = 0; }
    else if (w.points.size() < 64) {
        const float x = jlimit(0.f, 1.f, e.position.x / float(getWidth())), y = jlimit(0.f, 1.f, 1 - e.position.y / float(getHeight()));
        const auto s = w.segment(x);
        w.points[s].bend = 0;
        w.points.insert(w.points.begin() + long(s) + 1, {x, y, 0});
    }
    commit(); mouseUp(e);
}
void CurveField::shapes() {
    PopupMenu m; const auto names = shapeNames();
    for (int i = 0; i < names.size(); ++i) m.addItem(i + 1, names[i]);
    m.addSeparator(); m.addItem(100, which_ ? "Copy from A" : "Copy from B");
    m.showMenuAsync(PopupMenu::Options().withParentComponent(getTopLevelComponent()).withMousePosition(), [self = SafePointer<CurveField>(this)](int i) { if (self && i > 0) self->choose(i); });
}
void CurveField::choose(int number) {
    shape_[std::size_t(which_)].points = number == 100 ? shape_[std::size_t(1 - which_)].points : shape(number);
    commit(); changed_ = false;
    processor_.updateHostDisplay(AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
}
CurveField::Points WarpField::shape(int number) const {
    Points pts; Random dice;
    switch (number) {
        case 2: return {{0, 1, 0}, {1, 0, 0}};
        case 3: return {{0, 0.35f, 0}, {1, 0.65f, 0}};
        case 4: return {{0, 0, 0}, {0.35f, 0, 0}, {0.65f, 1, 0}, {1, 1, 0}};
        case 5: for (int i = 0; i < 6; ++i) { const float a = float(i) / 6, b = float(i + 1) / 6, y = (a + b) / 2; pts.push_back({a, y, 0}); pts.push_back({b, y, 0}); } return pts;
        case 6: for (int i = 0; i < 6; ++i) pts.push_back({i == 0 ? 0.f : i == 5 ? 1.f : (float(i) + dice.nextFloat() * 0.8f - 0.4f) / 5, 0.1f + 0.8f * dice.nextFloat(), dice.nextFloat() * 0.3f - 0.15f}); return pts;
        default: return {{0, 0, 0}, {1, 1, 0}};
    }
}

// ----------------------------------------------------------------------------------------- the flanger

ToothField::ToothField(UndertowProcessor &p) : CurveField(p, 2, "flanger", FLANGER) { edit(0); }
void ToothField::loaded() { for (std::size_t i = 0; i < 2; ++i) table_[i] = undertow::ToothTable(shape_[i]); if (changed) changed(); }
CurveField::Points ToothField::shape(int number) const {
    Points pts; Random dice;
    switch (number) {
        case 2: return undertow::ToothTable::peaks().points;
        case 3: return {{0, 1, 0}, {0.38f, 1, 0}, {0.5f, 0, 0}, {0.62f, 1, 0}, {1, 1, 0}};
        case 4: return {{0, 1, 0.1f}, {0.25f, 0, 0.1f}, {0.5f, 0.6f, 0.1f}, {0.75f, 0, 0.1f}, {1, 1, 0}};
        case 5: return {{0, 0.05f, 0}, {0.88f, 1, 0}, {1, 0.05f, 0}};
        case 6: return {{0, 0.05f, 0}, {0.12f, 1, 0}, {1, 0.05f, 0}};
        case 7: for (int i = 0; i < 4; ++i) { const float y = i == 0 ? 1.f : i == 1 ? 0.1f : i == 2 ? 0.55f : 0.02f; pts.push_back({float(i) / 4, y, 0}); pts.push_back({float(i + 1) / 4, y, 0}); } return pts;
        case 8: for (int i = 0; i < 6; ++i) pts.push_back({float(i) / 5, i % 5 == 0 ? 1.f : dice.nextFloat(), dice.nextFloat() * 0.3f - 0.15f}); return pts;
        case 9: return {{0, 1, 0}, {1, 1, 0}};
        default: return undertow::ToothTable::classic().points;
    }
}
void ToothField::paint(Graphics &g) {
    const Colour c = shade(FLANGER, active_);
    g.setColour(FIELD); g.fillAll();
    g.setColour(LINE); for (float v : {0.25f, 0.5f, 0.75f}) { g.fillRect(Rectangle<float>(0, toScreen(0, v).y, float(getWidth()), 1)); g.fillRect(Rectangle<float>(toScreen(v, 0).x, 0, 1, float(getHeight()))); }
    undertow::FlangerForm form; form.c = undertow::ToothTable::taps(table_[0], table_[1], jlimit(0.f, 1.f, morph_.position() + moveMorph_));
    auto heard = line([&](float x) { return jmin(1.05f, form.at(double(x))); });
    Path area(heard); area.lineTo(float(getWidth()) + 2, float(getHeight())); area.lineTo(0, float(getHeight())); area.closeSubPath();
    g.setColour(c.withMultipliedAlpha(0.3f)); g.fillPath(area);
    g.strokePath(line([&](float x) { return shape_[std::size_t(1 - which_)].at(x); }), PathStrokeType(1.5f));
    g.setColour(c); g.strokePath(heard, PathStrokeType(3, PathStrokeType::curved));
    g.setColour(TEXT.withAlpha(active_ ? 0.9f : 0.5f)); g.strokePath(line([&](float x) { return shape_[std::size_t(which_)].at(x); }), PathStrokeType(1.5f));
    drawPoints(g);
}

TableField::TableField(UndertowProcessor &p) : CurveField(p, 4, "table", FLANGER), glide_(p.state, "table_glide", [this] { loaded(); repaint(); }) { edit(0); }
void TableField::loaded() {
    table_ = processor_.table();
    slice_.resize(std::size_t(table_->frames() == 1 ? 2 : jlimit(22, 30, table_->frames())));
    for (std::size_t i = 0; i < slice_.size(); ++i) table_->at(float(i) / float(slice_.size() - 1), glide_.position() > 0.5f, slice_[i]);
    if (changed) changed();
}
CurveField::Points TableField::shape(int number) const {
    Points pts; Random dice;
    switch (number) {
        case 2: return {{0, 0, 0}, {0.35f, 0.15f, 0}, {0.6f, 1, 0}, {1, 1, 0}};
        case 3: return {{0, 0.05f, 0}, {0.35f, 0.1f, 0}, {0.5f, 1, 0}, {0.65f, 0.1f, 0}, {1, 0.05f, 0}};
        case 4: return {{0, 0.2f, 0}, {0.28f, 0.2f, 0}, {0.34f, 1, 0}, {0.42f, 0.2f, 0}, {0.55f, 0.2f, 0}, {0.6f, 0.9f, 0}, {0.66f, 0.15f, 0}, {0.75f, 0.15f, 0}, {0.79f, 0.8f, 0}, {0.84f, 0.1f, 0}, {1, 0, 0}};
        case 5: for (int i = 0; i <= 14; ++i) pts.push_back({float(i) / 14, i % 2 ? 0.25f : 1.f, 0}); return pts;
        case 6: for (int i = 0; i < 5; ++i) { const float y = 1 - float(i) / 4.5f; pts.push_back({float(i) / 5, y, 0}); pts.push_back({float(i + 1) / 5, y, 0}); } return pts;
        case 7: for (int i = 0; i < 9; ++i) pts.push_back({i == 0 ? 0.f : i == 8 ? 1.f : (float(i) + dice.nextFloat() * 0.8f - 0.4f) / 8, dice.nextFloat(), 0}); return pts;
        default: return {{0, 1, 0}, {0.4f, 0.9f, 0}, {0.5f, 1, 0}, {0.78f, 0.05f, 0}, {1, 0, 0}};
    }
}
void TableField::paint(Graphics &g) {
    const auto r = getLocalBounds().toFloat(); const Colour c = shade(FLANGER, active_);
    g.setColour(FIELD); g.fillAll();
    undertow::WaveTable::Levels now; const float at = jlimit(0.f, 1.f, morph_.position() + move_);
    table_->at(at, glide_.position() > 0.5f, now);
    auto high = [](const undertow::WaveTable::Levels &l, float x) { return 1 - l[std::size_t(jlimit(0, undertow::WaveTable::CELLS - 1, int(x * undertow::WaveTable::CELLS)))] / undertow::WaveTable::FLOOR; };
    if (drawn()) {
        g.setColour(LINE); for (float v : {0.25f, 0.5f, 0.75f}) { g.fillRect(Rectangle<float>(0, toScreen(0, v).y, r.getWidth(), 1)); g.fillRect(Rectangle<float>(toScreen(v, 0).x, 0, 1, r.getHeight())); }
        const auto heard = line([&](float x) { return high(now, x); });
        Path area(heard); area.lineTo(r.getWidth() + 2, r.getHeight()); area.lineTo(0, r.getHeight()); area.closeSubPath();
        g.setColour(c.withMultipliedAlpha(0.3f)); g.fillPath(area);
        g.strokePath(line([&](float x) { return shape_[std::size_t(1 - which_)].at(x); }), PathStrokeType(1.5f));
        g.setColour(c); g.strokePath(heard, PathStrokeType(3, PathStrokeType::curved));
        g.setColour(TEXT.withAlpha(active_ ? 0.9f : 0.5f)); g.strokePath(line([&](float x) { return shape_[std::size_t(which_)].at(x); }), PathStrokeType(1.5f));
        drawPoints(g); return;
    }
    // In relief: the first frame in front, the last one behind, up and to the right.
    const float left = 10, wide = r.getWidth() * 0.72f, right = r.getWidth() - 20 - wide, base = r.getHeight() - 9, tall = r.getHeight() * 0.42f, rise = r.getHeight() - 18 - tall;
    auto sheet = [&](const undertow::WaveTable::Levels &l, float depth, bool closed) {
        Path p; const float x0 = left + right * depth, y0 = base - rise * depth;
        for (float x = 0; x <= wide; x += 1.5f) { const Point<float> q{x0 + x, y0 - tall * high(l, x / wide)}; if (x == 0) p.startNewSubPath(q); else p.lineTo(q); }
        if (closed) { p.lineTo(x0 + wide, y0); p.lineTo(x0, y0); p.closeSubPath(); }
        return p;
    };
    auto lit = [&] { g.setColour(c.withMultipliedAlpha(0.4f)); g.fillPath(sheet(now, at, true)); g.setColour(TEXT.withAlpha(active_ ? 1.f : 0.5f)); g.strokePath(sheet(now, at, false), PathStrokeType(2.5f, PathStrokeType::curved)); };
    bool done = false;
    for (std::size_t i = slice_.size(); i-- > 0;) {
        const float depth = float(i) / float(slice_.size() - 1);
        if (!done && depth <= at) { lit(); done = true; if (depth == at) continue; }
        g.setColour(FIELD.withAlpha(0.55f)); g.fillPath(sheet(slice_[i], depth, true));
        g.setColour(c.withMultipliedAlpha(0.35f + 0.4f * (1 - depth))); g.strokePath(sheet(slice_[i], depth, false), PathStrokeType(1.2f));
    }
    g.setColour(TEXT.withAlpha(active_ ? 0.9f : 0.5f)); g.strokePath(sheet(now, at, false), PathStrokeType(1.2f, PathStrokeType::curved));      // seen through what stands in front
}
void TableField::mouseDown(const MouseEvent &e) {
    if (drawn()) return CurveField::mouseDown(e);
    if (e.mods.isPopupMenu()) { tables(); return; }
    wake(); morph_.begin(); moving_ = true; from_ = morph_.position(); last_ = e.position;
}
void TableField::mouseDrag(const MouseEvent &e) {
    if (!moving_) { if (drawn()) CurveField::mouseDrag(e); return; }
    from_ = jlimit(0.f, 1.f, from_ + ((e.position.x - last_.x) / float(getWidth()) - (e.position.y - last_.y) / float(getHeight())) * (e.mods.isShiftDown() ? 0.1f : 1.f));
    last_ = e.position; morph_.move(from_);
}
void TableField::mouseUp(const MouseEvent &e) { if (moving_) { morph_.end(); moving_ = false; } else if (drawn()) CurveField::mouseUp(e); }
void TableField::tables() {
    PopupMenu m; const int now = Bound(processor_.state, "table_on", [] {}).position() > 0.5f ? processor_.tableKind() : -1;
    m.addItem(1, "Off", true, now < 0); m.addSeparator();
    for (int i = 0; i < UndertowProcessor::DRAWN; ++i) m.addItem(10 + i, undertow::WaveTable::BUILT_IN[std::size_t(i)], true, now == i);
    m.addSeparator(); m.addItem(10 + UndertowProcessor::DRAWN, "Two shapes drawn by hand", true, now == UndertowProcessor::DRAWN);
    m.addSeparator(); if (const auto name = processor_.loadedName(); name.isNotEmpty()) m.addItem(10 + UndertowProcessor::LOADED, name, true, now == UndertowProcessor::LOADED);
    m.addItem(2, "Load a wavetable, or any sound...");
    m.showMenuAsync(PopupMenu::Options().withParentComponent(getTopLevelComponent()).withMousePosition(), [self = SafePointer<TableField>(this)](int i) {
        if (!self || i == 0) return;
        if (i == 1) { Bound(self->processor_.state, "table_on", [] {}).set(0.f); return; }
        if (i >= 10) { self->processor_.chooseTable(i - 10); self->wake(); self->tell(); return; }
        const File last(self->processor_.state.state.getProperty("tableFolder").toString().isNotEmpty() ? File(self->processor_.state.state.getProperty("tableFolder").toString()) : File::getSpecialLocation(File::userDocumentsDirectory));
        self->chooser_ = std::make_unique<FileChooser>("Load a wavetable, or any sound", last, "*.wav;*.flac;*.aif;*.aiff;*.ogg");
        self->chooser_->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [self](const FileChooser &f) { if (self && f.getResult().existsAsFile()) self->load(f.getResult()); });
    });
}
void TableField::load(const File &file) {
    if (const auto wrong = processor_.loadTable(file); wrong.isNotEmpty()) { NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon, "Undertow", wrong, this); return; }
    processor_.state.state.setProperty("tableFolder", file.getParentDirectory().getFullPathName(), nullptr);
    wake(); tell();
}

FlangerField::FlangerField(UndertowProcessor &p, const ToothField &tooth)
    : processor_(p), tooth_(tooth), time_(p.state, "flanger_time", [this] { timeBox_.refresh(); repaint(); }), feedback_(p.state, "flanger_feedback", [this] { feedbackBox_.refresh(); repaint(); }),
      phaser_(p.state, "flanger_phaser", [this] { repaint(); }), morph_(p.state, "flanger_morph", [this] { repaint(); }), width_(p.state, "flanger_width", [this] { repaint(); }), mix_(p.state, "flanger_mix", [this] { repaint(); }),
      tableOn_(p.state, "table_on", [this] { repaint(); }), position_(p.state, "table_morph", [this] { repaint(); }), tune_(p.state, "table_tune", [this] { repaint(); }), amount_(p.state, "table_amount", [this] { repaint(); }), glide_(p.state, "table_glide", [this] { repaint(); }),
      timeBox_(time_, 40, Justification::centredRight), feedbackBox_(feedback_, 18, Justification::centredRight) {
    addAndMakeVisible(timeBox_); addAndMakeVisible(feedbackBox_);
    setMouseCursor(MouseCursor::CrosshairCursor);
}
void FlangerField::resized() { timeBox_.setBounds(getWidth() - 214, 10, 200, 46); feedbackBox_.setBounds(getWidth() - 94, 56, 80, 22); }
void FlangerField::paint(Graphics &g) {
    const auto r = getLocalBounds().toFloat(); const float w = r.getWidth(), h = r.getHeight();
    const Colour c = shade(FLANGER, active_);
    g.setColour(FIELD); g.fillRect(r); g.setFont(plain(13));
    for (const auto &[hz, name] : MARKS) {
        const float x = w * std::log2(hz / undertow::WARP_LOW) / undertow::WARP_OCTAVES;
        g.setColour(LINE); g.fillRect(Rectangle<float>(x, 0, 1, h));
        g.setColour(TEXT.withAlpha(0.75f)); g.drawText(name, Rectangle<float>(x + 5, h - 20, 40, 15), Justification::centredLeft);
    }
    const double sr = processor_.getSampleRate() > 0 ? processor_.getSampleRate() : 48000.0;
    undertow::FlangerSettings s;
    s.timeMs = time_.param.convertFrom0to1(jlimit(0.f, 1.f, time_.position() + move_[0])); s.feedback = jlimit(-1.f, 1.f, feedback_.value() / 100 + 2 * move_[1]);
    s.phaser = jlimit(0.f, 1.f, phaser_.position() + move_[2]); s.morph = jlimit(0.f, 1.f, morph_.position() + move_[3]);
    const auto form = undertow::FlangerForm::make(s, tooth_.table(0), tooth_.table(1), sr);
    const double turn = double(turn_) + 0.25 * double(width_.position());         // the left channel
    undertow::TableForm table; const bool shaped = tableOn_.position() > 0.5f;
    if (shaped) {
        undertow::TableSettings t; undertow::WaveTable::Levels work; auto moved = [&](Bound &b, std::size_t i) { return b.param.convertFrom0to1(jlimit(0.f, 1.f, b.position() + move_[i])); };
        t.position = moved(position_, 4) / 100; t.tune = moved(tune_, 5); t.depth = moved(amount_, 6) / 100; t.glide = glide_.position() > 0.5f; t.timeMs = s.timeMs; t.phaser = s.phaser;
        table.set(*processor_.table(), t, sr, work);
    }
    auto yOf = [&](float gain) { return jlimit(0.f, h, h * jmap(20 * std::log10(gain + 1e-6f), 24.f, -42.f, 0.f, 1.f)); };
    Path top, bottom; std::vector<Point<float>> low;                              // where the teeth are finer than the screen: from their lowest to their highest point
    double before = -1;
    for (float x = 0; x <= w; x += 1) {
        const double turns = form.turns(6.283185307179586 * 20 * std::exp2(double(x / w) * 9.965784) / sr); if (before < 0) before = turns;
        const int n = jlimit(1, 40, int((turns - before) * 24) + 1); float most = 0, least = 100;
        for (int i = 1; i <= n; ++i) { const float v = form.at(before + (turns - before) * i / n - turn); most = jmax(most, v); least = jmin(least, v); }
        if (shaped) { const float v = table.at(0.5 * (before + turns)); most *= v; least *= v; }
        before = turns;
        if (x == 0) top.startNewSubPath(x, yOf(most)); else top.lineTo(x, yOf(most));
        low.push_back({x, yOf(least)});
    }
    Path area(top); area.lineTo(w, h); area.lineTo(0, h); area.closeSubPath();
    g.setColour(c.withMultipliedAlpha(0.22f)); g.fillPath(area);
    Path band(top); for (auto i = low.rbegin(); i != low.rend(); ++i) band.lineTo(*i); band.closeSubPath();
    g.setColour(c); g.fillPath(band); g.strokePath(top, PathStrokeType(2, PathStrokeType::curved));
    g.setColour(FIELD.withAlpha(0.75f)); g.fillRect(Rectangle<float>(w - 190, 12, 182, 68));
    g.setColour(DIM); g.setFont(plain(14)); g.drawText("Feedback", Rectangle<float>(w - 190, 56, 100, 22), Justification::centredRight);
    // The handle: across, the distance between two teeth; up and down, the feedback.
    const Point<float> at{jlimit(9.f, w - 9, w * float(std::log2(1000 / double(time_.value()) / 20) / 9.965784)), jlimit(9.f, h - 9, h * (1 - feedback_.position()))};
    g.setColour(BACK.withAlpha(0.6f)); g.fillEllipse(Rectangle<float>(18, 18).withCentre(at));
    g.setColour(TEXT.withAlpha(active_ ? 1.f : 0.5f)); g.drawEllipse(Rectangle<float>(14, 14).withCentre(at), 2.5f);
}
void FlangerField::mouseDown(const MouseEvent &e) {
    if (!active_) Bound(processor_.state, "flanger_on", [] {}).set(1.f);
    time_.begin(); feedback_.begin(); at_ = {time_.position(), feedback_.position()}; last_ = e.position;
}
void FlangerField::mouseDrag(const MouseEvent &e) {
    const float k = e.mods.isShiftDown() ? 0.1f : 1.f;
    at_.x = jlimit(0.f, 1.f, at_.x - k * (e.position.x - last_.x) / float(getWidth()) * undertow::WARP_OCTAVES / undertow::FlangerSettings::SPREAD);
    at_.y = jlimit(0.f, 1.f, at_.y - k * (e.position.y - last_.y) / float(getHeight()));
    if (e.position.x != last_.x) time_.move(at_.x);
    if (e.position.y != last_.y) feedback_.move(at_.y);
    last_ = e.position;
}
void FlangerField::mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &w) {
    if (e.mods.isCommandDown()) feedback_.set(feedback_.position() + w.deltaY * 0.08f);
    else time_.set(time_.position() - (w.deltaY + w.deltaX) * (e.mods.isShiftDown() ? 0.01f : 0.05f));
}

// ---------------------------------------------------------------------------------------- FilterField

FilterField::FilterField(AudioProcessorValueTreeState &s)
    : cutoff_(s, "cutoff", [this] { cutoffBox_.refresh(); repaint(); }), resonance_(s, "resonance", [this] { resonanceBox_.refresh(); repaint(); }),
      slope_(s, "slope", [this] { repaint(); }), cutoffBox_(cutoff_, 40, Justification::centredRight), resonanceBox_(resonance_, 18, Justification::centredRight) {
    addAndMakeVisible(cutoffBox_); addAndMakeVisible(resonanceBox_);
    setMouseCursor(MouseCursor::CrosshairCursor);
}
void FilterField::resized() { cutoffBox_.setBounds(getWidth() - 214, 14, 200, 46); resonanceBox_.setBounds(getWidth() - 94, 62, 80, 22); }
void FilterField::paint(Graphics &g) {
    const auto r = getLocalBounds().toFloat();
    const Colour c = shade(FILTER, active_);
    g.setColour(FIELD); g.fillRect(r);
    g.setFont(plain(13));
    for (const auto &[hz, name] : MARKS) {
        const float x = r.getWidth() * cutoff_.param.convertTo0to1(hz);
        g.setColour(LINE); g.fillRect(Rectangle<float>(x, 0, 1, r.getHeight()));
        g.setColour(TEXT.withAlpha(0.75f)); g.drawText(name, Rectangle<float>(x + 5, r.getBottom() - 20, 40, 15), Justification::centredLeft);
    }
    const double fc = cutoff_.param.convertFrom0to1(jlimit(0.f, 1.f, cutoff_.position() + moveCutoff_)), res = jlimit(0.f, 1.f, resonance_.position() + moveResonance_);
    const bool two = slope_.position() > 0.5f;
    auto yOf = [&](double db) { return r.getHeight() * float(jmap(db, 30.0, -48.0, 0.0, 1.0)); };
    Path curve;
    for (float x = 0; x <= r.getWidth(); x += 1.5f) {
        const float y = jlimit(-8.f, r.getHeight() + 8, yOf(ladderDb(20.0 * std::pow(1000.0, double(x / r.getWidth())), fc, res, two)));
        if (x == 0) curve.startNewSubPath(x, y); else curve.lineTo(x, y);
    }
    Path area(curve);
    area.lineTo(r.getRight(), r.getBottom() + 10); area.lineTo(0, r.getBottom() + 10); area.closeSubPath();
    g.setGradientFill(ColourGradient(c.withMultipliedAlpha(0.5f), 0, r.getHeight() * 0.2f, c.withMultipliedAlpha(0.08f), 0, r.getHeight(), false));
    g.fillPath(area);
    g.setColour(c); g.strokePath(curve, PathStrokeType(3, PathStrokeType::curved));
    const float x = jlimit(9.f, r.getWidth() - 9, r.getWidth() * cutoff_.position()), y = jlimit(9.f, r.getHeight() - 9, r.getHeight() * (1 - resonance_.position()));
    g.setColour(TEXT.withAlpha(active_ ? 1.f : 0.5f)); g.drawEllipse(x - 7, y - 7, 14, 14, 2.5f);
    g.setColour(DIM); g.setFont(plain(14)); g.drawText("Resonance", Rectangle<float>(r.getWidth() - 190, 62, 100, 22), Justification::centredRight);
}
void FilterField::mouseDown(const MouseEvent &e) { cutoff_.begin(); resonance_.begin(); at_ = {cutoff_.position(), resonance_.position()}; last_ = e.position; }
void FilterField::mouseDrag(const MouseEvent &e) {
    const float k = e.mods.isShiftDown() ? 0.1f : 1.f;
    at_.x = jlimit(0.f, 1.f, at_.x + k * (e.position.x - last_.x) / float(getWidth()));
    at_.y = jlimit(0.f, 1.f, at_.y - k * (e.position.y - last_.y) / float(getHeight()));
    if (e.position.x != last_.x) cutoff_.move(at_.x);
    if (e.position.y != last_.y) resonance_.move(at_.y);
    last_ = e.position;
}
void FilterField::mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &w) {
    if (e.mods.isCommandDown()) resonance_.set(resonance_.position() + w.deltaY * 0.08f);
    else cutoff_.set(cutoff_.position() + (w.deltaY + w.deltaX) * (e.mods.isShiftDown() ? 0.01f : 0.05f));
}

// ------------------------------------------------------------------------------------------- ModPanel

namespace {
const char *const SOURCE_IDS[] = {"lfo1", "lfo2", "random1", "random2", "follower1", "follower2", "follower3", "follower4"};
const char *const SOURCE_NAMES[] = {"LFO 1", "LFO 2", "Random 1", "Random 2", "Follower 1", "Follower 2", "Follower 3", "Follower 4"};
constexpr int CYCLES = undertow::LFOS + undertow::RANDOMS;
void drawTrace(Graphics &g, const std::deque<float> &v, Rectangle<float> r, bool bipolar, float thick) {
    if (v.size() < 2) return;
    Path p; const float dx = r.getWidth() / 89;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const float x = r.getRight() - dx * float(v.size() - 1 - i), u = bipolar ? 0.5f + 0.5f * v[i] : v[i], y = r.getBottom() - r.getHeight() * jlimit(0.f, 1.f, u);
        if (i == 0) p.startNewSubPath(x, y); else p.lineTo(x, y);
    }
    g.strokePath(p, PathStrokeType(thick, PathStrokeType::curved));
}
} // namespace

void SourceTile::paint(Graphics &g) {
    const auto r = getLocalBounds().toFloat();
    g.setColour(lit_ ? MOD.withAlpha(0.28f) : FIELD); g.fillRect(r);
    if (lit_) { g.setColour(MOD); g.fillRect(r.withHeight(2)); }
    g.setColour(MOD.withAlpha(used_ ? 0.95f : 0.35f)); drawTrace(g, trace_, r.reduced(8, 6).withTrimmedTop(17), name_[0] != 'F', 1.5f);
    if (used_) g.fillEllipse(r.getRight() - 15, 9, 6, 6);         // it moves something
    g.setColour(lit_ ? TEXT : DIM); g.setFont(plain(14)); g.drawText(name_, r.withHeight(22).reduced(8, 0), Justification::centredLeft);
}

ShapeView::ShapeView(AudioProcessorValueTreeState &s, int source, const SourceTile &tile) : source_(source), tile_(tile) {
    if (source < undertow::LFOS) {
        shape_ = std::make_unique<Bound>(s, String(SOURCE_IDS[source]) + "_shape", [this] { repaint(); });
        phase_ = std::make_unique<Bound>(s, String(SOURCE_IDS[source]) + "_phase", [this] { repaint(); });
    }
}
void ShapeView::paint(Graphics &g) {
    const auto r = getLocalBounds().toFloat(), in = r.reduced(14, 16);
    g.setColour(FIELD); g.fillRect(r);
    g.setColour(LINE); g.fillRect(r.withSizeKeepingCentre(r.getWidth(), 1));
    if (!shape_) { g.setColour(MOD); drawTrace(g, tile_.trace(), in, true, 2.5f); return; }
    Path p;
    for (float x = 0; x <= in.getWidth(); x += 1) {
        const float y = in.getCentreY() - 0.5f * in.getHeight() * undertow::Modulators::wave(roundToInt(shape_->value()), double(2 * x / in.getWidth()) + double(phase_->position()) + 1e-6);
        if (x == 0) p.startNewSubPath(in.getX(), y); else p.lineTo(in.getX() + x, y);
    }
    g.setColour(MOD); g.strokePath(p, PathStrokeType(2.5f, PathStrokeType::mitered));
    if (!tile_.trace().empty()) { g.setColour(TEXT); g.fillEllipse(Rectangle<float>(9, 9).withCentre({r.getRight() - 9, in.getCentreY() - 0.5f * in.getHeight() * tile_.trace().back()})); }
}

ListenView::ListenView(UndertowProcessor &p, std::function<void(int)> choose) : processor_(p), choose_(std::move(choose)) {
    for (int i = 0; i < undertow::FOLLOWERS; ++i) {
        low_[std::size_t(i)] = std::make_unique<Bound>(p.state, String(SOURCE_IDS[CYCLES + i]) + "_low", [this] { repaint(); });
        high_[std::size_t(i)] = std::make_unique<Bound>(p.state, String(SOURCE_IDS[CYCLES + i]) + "_high", [this] { repaint(); });
    }
}
void ListenView::refresh() {
    const auto &shown = processor_.engine().modulators().shown;
    for (std::size_t i = 0; i < seen_.size(); ++i) seen_[i] = jlimit(0.f, 1.f, jmap(Decibels::gainToDecibels(std::sqrt(shown[i].load(std::memory_order_relaxed)), -100.f), -96.f, -12.f, 0.f, 1.f));
    if (isShowing()) repaint();
}
void ListenView::paint(Graphics &g) {
    const auto r = getLocalBounds().toFloat();
    g.setColour(FIELD); g.fillRect(r);
    const float a = r.getWidth() * low_[std::size_t(which_)]->position(), b = r.getWidth() * high_[std::size_t(which_)]->position(), bar = r.getWidth() / float(seen_.size());
    g.setColour(MOD.withAlpha(0.14f)); g.fillRect(Rectangle<float>(a, 0, jmax(2.f, b - a), r.getHeight()));
    for (std::size_t i = 0; i < seen_.size(); ++i) {
        const float x = (float(i) + 0.5f) * bar, h = seen_[i] * (r.getHeight() - 78);
        g.setColour(x >= a && x <= b ? MOD.withAlpha(0.8f) : DIM.withAlpha(0.35f)); g.fillRect(Rectangle<float>(float(i) * bar, r.getHeight() - h, bar, h));
    }
    g.setFont(plain(13));
    for (const auto &[hz, name] : MARKS) { g.setColour(TEXT.withAlpha(0.75f)); g.drawText(name, Rectangle<float>(r.getWidth() * std::log2(hz / undertow::WARP_LOW) / undertow::WARP_OCTAVES - 20, r.getBottom() - 18, 40, 15), Justification::centred); }
    g.setColour(MOD); g.fillRect(Rectangle<float>(a - 1, 0, 2, r.getHeight())); g.fillRect(Rectangle<float>(b - 1, 0, 2, r.getHeight()));
    for (int f = 0; f < undertow::FOLLOWERS; ++f) {
        const auto t = tab(f);
        g.setColour(f == which_ ? MOD : LINE); g.fillRect(t);
        g.setColour(f == which_ ? BACK : TEXT); g.drawText(String(f + 1), t.reduced(5, 0), Justification::centredLeft);
        if (f == which_ && t.getWidth() > 130) g.drawText(low_[std::size_t(f)]->text() + " - " + high_[std::size_t(f)]->text(), t.reduced(5, 0), Justification::centredRight);
    }
}
int ListenView::edgeAt(float x) const {
    const float a = float(getWidth()) * low_[std::size_t(which_)]->position(), b = float(getWidth()) * high_[std::size_t(which_)]->position();
    if (std::fabs(x - a) < 8 && std::fabs(x - a) <= std::fabs(x - b)) return -1;
    return std::fabs(x - b) < 8 ? 1 : 0;
}
void ListenView::mouseMove(const MouseEvent &e) { setMouseCursor(edgeAt(e.position.x) ? MouseCursor::LeftRightResizeCursor : MouseCursor::DraggingHandCursor); }
void ListenView::mouseDown(const MouseEvent &e) {
    if (edgeAt(e.position.x) == 0) for (int f = 0; f < undertow::FOLLOWERS; ++f) if (f != which_ && tab(f).contains(e.position)) { choose_(f); break; }
    auto &lo = *low_[std::size_t(which_)], &hi = *high_[std::size_t(which_)];
    lo.begin(); hi.begin(); dragging_ = true;
    grip_ = edgeAt(e.position.x); last_ = e.position.x; a_ = lo.position(); b_ = hi.position();
}
void ListenView::mouseDrag(const MouseEvent &e) {
    if (!dragging_) return;
    const float d = (e.position.x - last_) / float(getWidth()) * (e.mods.isShiftDown() ? 0.1f : 1.f);
    last_ = e.position.x;
    if (grip_ <= 0) a_ += d;
    if (grip_ >= 0) b_ += d;
    const float least = 0.02f;
    if (grip_ < 0) low_[std::size_t(which_)]->move(jmin(a_, high_[std::size_t(which_)]->position() - least));
    else if (grip_ > 0) high_[std::size_t(which_)]->move(jmax(b_, low_[std::size_t(which_)]->position() + least));
    else { const float in = a_ < 0 ? -a_ : b_ > 1 ? 1 - b_ : 0.f; low_[std::size_t(which_)]->move(a_ + in); high_[std::size_t(which_)]->move(b_ + in); }
}
void ListenView::mouseUp(const MouseEvent &) { if (dragging_) { low_[std::size_t(which_)]->end(); high_[std::size_t(which_)]->end(); } dragging_ = false; }
void ListenView::mouseDoubleClick(const MouseEvent &) {
    if (dragging_) { low_[std::size_t(which_)]->end(); high_[std::size_t(which_)]->end(); dragging_ = false; }
    low_[std::size_t(which_)]->set(0); high_[std::size_t(which_)]->set(1);
}

SendStrip::SendStrip(String name, float range, String unit, std::function<void(float, bool)> changed) : name_(std::move(name)), unit_(std::move(unit)), range_(range), changed_(std::move(changed)) {
    setMouseCursor(MouseCursor::LeftRightResizeCursor); setTitle(name_);
}
void SendStrip::paint(Graphics &g) {
    const auto r = getLocalBounds().toFloat();
    const auto bar = r.withTrimmedTop(19);
    g.setFont(plain(14)); g.setColour(value_ != 0 ? TEXT : DIM); g.drawText(name_, r.withHeight(17), Justification::centredLeft);
    const float v = value_ * range_;
    if (value_ != 0) { g.setColour(TEXT); g.drawText((v > 0 ? "+" : "") + String(v, std::fabs(v) < 10 && range_ < 100 ? 1 : 0) + unit_, r.withHeight(17), Justification::centredRight); }
    g.setColour(FIELD); g.fillRect(bar);
    const float mid = bar.getCentreX(), x = mid + value_ * bar.getWidth() / 2;
    g.setColour(MOD.withAlpha(0.55f)); g.fillRect(bar.withX(jmin(mid, x)).withWidth(std::fabs(x - mid)));
    g.setColour(LINE); g.fillRect(bar.withX(mid - 0.5f).withWidth(1));
    if (value_ != 0) { g.setColour(MOD); g.fillRect(bar.withX(jlimit(bar.getX(), bar.getRight() - 3, x - 1.5f)).withWidth(3)); }
}
void SendStrip::mouseDrag(const MouseEvent &e) {
    at_ = jlimit(-1.f, 1.f, at_ + 2 * (e.position.x - last_) / float(getWidth()) * (e.mods.isShiftDown() ? 0.1f : 1.f)); last_ = e.position.x;
    set(std::fabs(at_) < 0.012f && !e.mods.isShiftDown() ? 0.f : at_, false);
}

ModPanel::ModPanel(UndertowProcessor &p) : processor_(p) {
    auto &s = p.state;
    for (int i = 0; i < undertow::SOURCES; ++i) {
        const auto I = std::size_t(i);
        const String id = SOURCE_IDS[i];
        tiles_[I] = std::make_unique<SourceTile>(SOURCE_NAMES[i], [this, i] { choose(i); });
        addAndMakeVisible(*tiles_[I]);
        auto strip = [&](const char *key, const char *name, const char *tip) { auto c = std::make_unique<Strip>(s, id + key, name, MOD); c->setTooltip(tip); controls_[I].push_back(std::move(c)); };
        auto choice = [&](const char *key, StringArray names, const char *tip) { auto c = std::make_unique<Switch>(s, id + key, MOD, std::move(names)); c->setTooltip(tip); controls_[I].push_back(std::move(c)); };
        if (i < CYCLES) {
            choice("_sync", {"Free", "Tempo"}, "Tempo: the length follows the project");
            strip("_rate", "Rate", ""); strip("_length", "Length", "");
            sync_[I] = std::make_unique<Bound>(s, id + "_sync", [this] { resized(); });
            if (i < undertow::LFOS) { choice("_shape", {"Sine", "Tri", "Up", "Down", "Square"}, ""); strip("_phase", "Phase", ""); }
            else strip("_smooth", "Smooth", "0 % = steps, 100 % = always moving");
            shapes_[I] = std::make_unique<ShapeView>(s, i, *tiles_[I]);
            addChildComponent(*shapes_[I]);
        } else {
            choice("_listen", {"Level", "Bright", "Noise", "Hits"}, "What it measures in its part of the spectrum.  Level: how loud.  Bright: where the energy sits, low or high.  Noise: steady tone or noise.  Hits: a pulse on each attack");
            strip("_sens", "Sensitivity", ""); strip("_attack", "Attack", ""); strip("_release", "Release", "");
        }
        strip("_depth", "Depth", "Scales everything this source moves; can be automated");
        for (auto &c : controls_[I]) addChildComponent(*c);
    }
    listen_ = std::make_unique<ListenView>(p, [this](int f) { choose(CYCLES + f); });
    addChildComponent(*listen_);
    struct Info { const char *name; float range; const char *unit; };
    static const Info info[] = {{"Pitch", 60, " st"}, {"Pitch Mix", 100, " %"}, {"Warp Amount", 100, " %"}, {"Warp Morph", 100, " %"}, {"Warp Blur", 100, " %"}, {"Warp Follow", 200, " %"}, {"Cutoff", 9.97f, " oct"}, {"Resonance", 100, " %"}, {"Drive", 24, " dB"}, {"Output", 48, " dB"}, {"Pitch Level", 72, " dB"}, {"Warp Level", 72, " dB"}, {"Filter Level", 72, " dB"},
                                {"Flanger Time", 8.97f, " oct"}, {"Flanger Feedback", 200, " %"}, {"Flanger Phaser", 100, " %"}, {"Flanger Morph", 100, " %"}, {"Flanger Spin", 200, " %"}, {"Flanger Mix", 100, " %"}, {"Flanger Level", 72, " dB"}, {"Table Position", 100, " %"}, {"Table Tune", 9, " oct"}, {"Table Amount", 200, " %"}};
    static_assert(sizeof info / sizeof *info == undertow::TARGETS);
    for (std::size_t t = 0; t < strips_.size(); ++t) {
        strips_[t] = std::make_unique<SendStrip>(info[t].name, info[t].range, info[t].unit, [this, t](float v, bool done) {
            sends_[std::size_t(which_)][t] = v; processor_.setSends(sends_); reload();
            if (done) processor_.updateHostDisplay(AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
        });
        addAndMakeVisible(*strips_[t]);
    }
    reload(); choose(CYCLES);
}
void ModPanel::reload() {
    version_ = processor_.curvesVersion(); sends_ = processor_.sends();
    for (std::size_t t = 0; t < strips_.size(); ++t) strips_[t]->show(sends_[std::size_t(which_)][t]);
    for (std::size_t i = 0; i < tiles_.size(); ++i) tiles_[i]->setUsed(std::any_of(sends_[i].begin(), sends_[i].end(), [](float v) { return v != 0; }));
}
void ModPanel::choose(int source) {
    which_ = source;
    for (int i = 0; i < undertow::SOURCES; ++i) {
        tiles_[std::size_t(i)]->setLit(i == source);
        for (auto &c : controls_[std::size_t(i)]) c->setVisible(i == source);
        if (i < CYCLES) shapes_[std::size_t(i)]->setVisible(i == source);
    }
    listen_->setVisible(source >= CYCLES);
    if (source >= CYCLES) listen_->edit(source - CYCLES);
    reload(); resized(); repaint();
}
void ModPanel::refresh(bool live) {
    if (version_ != processor_.curvesVersion()) reload();
    if (!live) return;
    for (std::size_t i = 0; i < tiles_.size(); ++i) tiles_[i]->push(processor_.engine().shownSource[i].load(std::memory_order_relaxed));
    if (which_ < CYCLES) shapes_[std::size_t(which_)]->repaint(); else listen_->refresh();
}
void ModPanel::paint(Graphics &g) { g.fillAll(CARD); }
void ModPanel::resized() {
    auto r = getLocalBounds().reduced(14, 14);
    auto row = r.removeFromTop(48); r.removeFromTop(12);
    const int gap = 8, each = (row.getWidth() - gap * (undertow::SOURCES - 1)) / undertow::SOURCES;
    for (auto &t : tiles_) { t->setBounds(row.removeFromLeft(each)); row.removeFromLeft(gap); }
    const int wide = r.getWidth() - 40;
    const auto picture = r.removeFromLeft(wide * 24 / 100); r.removeFromLeft(20);
    auto mid = r.removeFromLeft(wide * 16 / 100); r.removeFromLeft(20);
    listen_->setBounds(picture); for (auto &v : shapes_) v->setBounds(picture);
    for (int i = 0; i < undertow::SOURCES; ++i) {
        auto &list = controls_[std::size_t(i)];
        const bool cycle = i < CYCLES, tempo = cycle && sync_[std::size_t(i)]->position() > 0.5f;
        auto column = mid; int n = 0;
        for (std::size_t c = 0; c < list.size(); ++c) {
            const bool hidden = cycle && ((c == 1 && tempo) || (c == 2 && !tempo));
            if (hidden) { list[c]->setBounds({}); continue; }
            auto box = column.withY(mid.getY() + mid.getHeight() * n / 5).withHeight(mid.getHeight() / 5 - 7); ++n;
            list[c]->setBounds(dynamic_cast<Switch *>(list[c].get()) ? box.withSizeKeepingCentre(box.getWidth(), jmin(26, box.getHeight())) : box);
        }
    }
    static const int column[] = {0, 0, 1, 1, 1, 1, 4, 4, 4, 4, 0, 1, 4, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3}, line[] = {0, 1, 0, 1, 2, 3, 0, 1, 2, 4, 2, 4, 3, 0, 1, 2, 3, 4, 3, 4, 0, 1, 2};
    static_assert(sizeof column == sizeof(int) * undertow::TARGETS && sizeof line == sizeof column);
    const int each5 = (r.getWidth() - 56) / 5;
    for (std::size_t t = 0; t < strips_.size(); ++t) strips_[t]->setBounds(r.getX() + column[t] * (each5 + 14), r.getY() + r.getHeight() * line[t] / 5, each5, r.getHeight() / 5 - 7);
}

// ------------------------------------------------------------------------------------------ RouteView

namespace {
Point<int> units(const undertow::Route &r, int n) {              // size of a part of the route, in modules
    const auto &x = r.node[std::size_t(n)]; Point<int> all{1, 1};
    if (x.kind == undertow::Route::ONE) return all;
    all = {0, 0};
    for (int i = 0; i < x.count; ++i) { const auto one = units(r, x.child[std::size_t(i)]); if (x.kind == undertow::Route::SERIES) all = {all.x + one.x, jmax(all.y, one.y)}; else all = {jmax(all.x, one.x), all.y + one.y}; }
    return all;
}
void drawRoute(Graphics &g, const undertow::Route &r, int n, Rectangle<float> area, Colour wire, float strength, const std::array<bool, undertow::MODULES> &on) {
    const auto &x = r.node[std::size_t(n)]; const float middle = area.getCentreY();
    if (x.kind == undertow::Route::ONE) {
        const auto box = Rectangle<float>(jmin(14.f, area.getWidth() - 3), jmin(9.f, area.getHeight() - 2)).withCentre(area.getCentre());
        g.setColour(wire); g.fillRect(area.getX(), middle - 0.5f, area.getWidth(), 1.f);
        g.setColour(on[std::size_t(x.module)] ? COLOURS[x.module].withMultipliedAlpha(strength) : FIELD); g.fillRect(box);
        if (!on[std::size_t(x.module)]) { g.setColour(wire); g.drawRect(box, 1); }
        return;
    }
    const auto all = units(r, n); const bool beside = x.kind == undertow::Route::PARALLEL; const float in = beside ? 4.f : 0.f;
    if (beside) { g.setColour(wire); g.fillRect(area.getX(), middle - 0.5f, in, 1.f); g.fillRect(area.getRight() - in, middle - 0.5f, in, 1.f); area = area.reduced(in, 0); }
    const auto whole = area; float first = 0, last = 0;
    for (int i = 0; i < x.count; ++i) {
        const int c = x.child[std::size_t(i)]; const auto one = units(r, c);
        const auto part = beside ? area.removeFromTop(whole.getHeight() * float(one.y) / float(all.y)) : area.removeFromLeft(whole.getWidth() * float(one.x) / float(all.x));
        drawRoute(g, r, c, part, wire, strength, on);
        if (i == 0) first = part.getCentreY(); last = part.getCentreY();
    }
    if (beside) { g.setColour(wire); g.fillRect(whole.getX() - 0.5f, first - 0.5f, 1.f, last - first + 1); g.fillRect(whole.getRight() - 0.5f, first - 0.5f, 1.f, last - first + 1); }
}
} // namespace

RouteView::RouteView(AudioProcessorValueTreeState &s, RouteView *menu)
    : menu_(menu), route_(s, "route", [this] { repaint(); }), order_(s, "order", [this] { repaint(); }), pitchOn_(s, "pitch_on", [this] { repaint(); }), warpOn_(s, "warp_on", [this] { repaint(); }), filterOn_(s, "filter_on", [this] { repaint(); }), flangerOn_(s, "flanger_on", [this] { repaint(); }) {
    setMouseCursor(MouseCursor::PointingHandCursor); setTitle("Routing");
}
int RouteView::cellAt(Point<int> p) const { for (int s = 0; s < undertow::SHAPES; ++s) if (cell(s).contains(p)) return s; return -1; }
void RouteView::mouseDown(const MouseEvent &e) {
    if (menu_) { menu_->setVisible(!menu_->isVisible()); menu_->toFront(false); }
    else if (const int s = cellAt(e.getPosition()); s >= 0) route_.set(float(s) / float(undertow::SHAPES - 1));       // stays open, to compare by ear
}
String RouteView::getTooltip() {
    const int s = menu_ ? roundToInt(route_.value()) : cellAt(getMouseXYRelative());
    return s < 0 ? String() : String(undertow::ROUTES[std::size_t(s)]) + (menu_ ? "   (> then, + side by side).  Click for the other routes, drag a module by its name to change the order" : "");
}
void RouteView::paint(Graphics &g) {
    const std::array<bool, undertow::MODULES> on{pitchOn_.position() > 0.5f, warpOn_.position() > 0.5f, filterOn_.position() > 0.5f, flangerOn_.position() > 0.5f};
    const int now = menu_ && preview_[0] >= 0 ? preview_[0] : roundToInt(route_.value()), order = menu_ && preview_[0] >= 0 ? preview_[1] : roundToInt(order_.value());
    if (!menu_) { g.fillAll(BACK); g.setColour(LINE); g.drawRect(getLocalBounds(), 1); }
    for (int s = menu_ ? now : 0; s < (menu_ ? now + 1 : undertow::SHAPES); ++s) {
        const auto r = cell(s).toFloat(); const bool lit = s == now;
        g.setColour(lit && !menu_ ? LINE.brighter(0.15f) : FIELD); g.fillRect(r);
        const auto route = undertow::Route::make(s, order, {true, true, true, true});
        drawRoute(g, route, route.root, r.reduced(6, menu_ ? 1.f : 5.f), lit ? TEXT : DIM.withAlpha(0.7f), lit ? 1.f : 0.75f, on);
    }
}

// --------------------------------------------------------------------------------------------- Editor

int UndertowEditor::nameAt(Point<int> p) const {
    for (int m = 0; m < undertow::MODULES; ++m) if (card_[std::size_t(m)].withHeight(42).withTrimmedLeft(40).contains(p)) return m;
    return -1;
}
std::array<Rectangle<int>, 3> UndertowEditor::zones(int module) const {
    auto r = card_[std::size_t(module)]; const int edge = r.getWidth() * 27 / 100;
    const auto left = r.removeFromLeft(edge), right = r.removeFromRight(edge);
    return {left, right, r};                                     // in the order of RouteTree::Side
}
void UndertowEditor::aim(Point<int> p) {
    int target = -1, side = 0;
    for (int m = 0; m < undertow::MODULES; ++m) if (const auto r = card_[std::size_t(m)]; m != moved_ && r.expanded(JOINT / 2, 30).contains(p)) {
        target = m; const auto z = zones(m); side = p.x < z[2].getX() ? undertow::RouteTree::BEFORE : p.x >= z[2].getRight() ? undertow::RouteTree::AFTER : undertow::RouteTree::BESIDE;
    }
    if (target == target_ && side == side_) return;
    target_ = target; side_ = side; repaint();
    route_.preview(target < 0 ? std::array<int, 2>{-1, -1} : undertow::RouteTree::moved(roundToInt(shape_.value()), roundToInt(order_.value()), moved_, target_, undertow::RouteTree::Side(side_)));
}
void UndertowEditor::connect(int module, int target, undertow::RouteTree::Side side) {
    const auto [shape, order] = undertow::RouteTree::moved(roundToInt(shape_.value()), roundToInt(order_.value()), module, target, side);
    if (shape != roundToInt(shape_.value())) shape_.set(float(shape) / float(undertow::SHAPES - 1));
    if (order != roundToInt(order_.value())) order_.set(float(order) / float(undertow::ORDERS.size() - 1));
}
void UndertowEditor::joinCards() {
    const auto tree = undertow::RouteTree::of(roundToInt(shape_.value()), roundToInt(order_.value())); const auto &order = undertow::ORDERS[std::size_t(roundToInt(order_.value()))];
    for (std::size_t i = 0; i < joints_.size(); ++i) if (joints_[i]) joints_[i]->set(tree.together(order[i], order[i + 1]));
}
void Joint::set(bool beside) {
    beside_ = beside; repaint();
    setTooltip(beside ? "These two are side by side (parallel).  Click: one after the other" : "One after the other (series).  Click: side by side.   A module can also be dragged by its name onto another");
}
void Joint::paint(Graphics &g) {
    const auto r = getLocalBounds().toFloat(); const auto m = r.getCentre();
    g.setColour(beside_ ? LINE : FIELD); g.fillRect(r); g.setColour(TEXT);
    if (beside_) { g.fillRect(Rectangle<float>(10, 2.5f).withCentre({m.x, m.y - 4})); g.fillRect(Rectangle<float>(10, 2.5f).withCentre({m.x, m.y + 4})); }
    else { Path p; p.startNewSubPath(m.x - 3, m.y - 6); p.lineTo(m.x + 3.5f, m.y); p.lineTo(m.x - 3, m.y + 6); g.strokePath(p, PathStrokeType(2.5f)); }
}
void UndertowEditor::mouseMove(const MouseEvent &e) { if (e.eventComponent == this) setMouseCursor(nameAt(e.getPosition()) >= 0 ? MouseCursor::DraggingHandCursor : MouseCursor::NormalCursor); }
void UndertowEditor::mouseDown(const MouseEvent &e) {
    if (e.eventComponent != &routes_ && e.eventComponent != &route_) routes_.setVisible(false);      // a click anywhere else closes the routes
    if (e.eventComponent != this) return;
    moved_ = nameAt(e.getPosition()); target_ = -1; repaint();
}
void UndertowEditor::mouseDrag(const MouseEvent &e) { if (e.eventComponent == this && moved_ >= 0) aim(e.getPosition()); }
void UndertowEditor::mouseUp(const MouseEvent &e) {
    if (e.eventComponent != this || moved_ < 0) return;
    const int m = std::exchange(moved_, -1), t = std::exchange(target_, -1);
    route_.preview({-1, -1}); repaint();
    if (t >= 0) connect(m, t, undertow::RouteTree::Side(side_));
}
void UndertowEditor::paintOverChildren(Graphics &g) {            // while a card is dragged: the three places of the card under the mouse
    if (moved_ < 0) return;
    g.setColour(BACK.withAlpha(0.55f)); g.fillRect(card_[std::size_t(moved_)]);
    if (target_ < 0) return;
    const auto z = zones(target_); const char *const says[] = {"before", "after", "side by side"};
    for (int s = 0; s < 3; ++s) {
        const auto r = z[std::size_t(s)].reduced(3); const bool lit = s == side_;
        g.setColour(BACK.withAlpha(lit ? 0.35f : 0.7f)); g.fillRect(r); g.setColour(COLOURS[moved_].withAlpha(lit ? 0.55f : 0.12f)); g.fillRect(r);
        if (lit) { g.setColour(COLOURS[moved_]); g.drawRect(r, 3); }
        g.setColour(TEXT.withAlpha(lit ? 1.f : 0.6f));
        g.setFont(plain(lit ? 19.f : 16.f, true)); g.drawFittedText(s == 2 ? "Parallel" : "Series", r.withSizeKeepingCentre(r.getWidth() - 8, 26).translated(0, -13), Justification::centred, 1);
        g.setFont(plain(14)); g.drawFittedText(says[s], r.withSizeKeepingCentre(r.getWidth() - 8, 22).translated(0, 11), Justification::centred, 1);
    }
}

UndertowEditor::UndertowEditor(UndertowProcessor &p)
    : AudioProcessorEditor(p), processor_(p), pitch_(p.state), warp_(p), filter_(p.state), tooth_(p), table_(p), flanger_(p, tooth_), mods_(p),
      glide_(p.state, "glide", "Glide", PITCH), mix_(p.state, "pitch_mix", "Mix", PITCH),
      amount_(p.state, "warp_amount", "Amount", WARP), morph_(p.state, "warp_morph", "Morph", WARP), blur_(p.state, "warp_blur", "Blur", WARP), follow_(p.state, "warp_follow", "Follow", WARP), drive_(p.state, "drive", "Drive", FILTER), output_(p.state, "output", "Output", DIM),
      pitchLevel_(p.state, "pitch_level", "Level", PITCH), warpLevel_(p.state, "warp_level", "Level", WARP), filterLevel_(p.state, "filter_level", "Level", FILTER),
      phaser_(p.state, "flanger_phaser", "Phaser", FLANGER), teeth_(p.state, "flanger_morph", "Morph", FLANGER), spin_(p.state, "flanger_spin", "Spin", FLANGER), width_(p.state, "flanger_width", "Width", FLANGER), flangerMix_(p.state, "flanger_mix", "Mix", FLANGER), flangerLevel_(p.state, "flanger_level", "Level", FLANGER),
      position_(p.state, "table_morph", "Position", FLANGER), tune_(p.state, "table_tune", "Tune", FLANGER), tableAmount_(p.state, "table_amount", "Amount", FLANGER),
      pitchOn_(p.state, "pitch_on", PITCH, {}, [this] { pitch_.setActive(pitchOn_.on()); }),
      warpOn_(p.state, "warp_on", WARP, {}, [this] { warp_.setActive(warpOn_.on()); }),
      filterOn_(p.state, "filter_on", FILTER, {}, [this] { filter_.setActive(filterOn_.on()); }),
      flangerOn_(p.state, "flanger_on", FLANGER, {}, [this] { flanger_.setActive(flangerOn_.on()); tooth_.setActive(flangerOn_.on()); }),
      window_(p.state, "warp_window", WARP, {"Texture", "Tone"}), slope_(p.state, "slope", FILTER, {"24 dB", "12 dB"}), latency_(p.state, "latency", DIM, {"Full", "Short"}), transition_(p.state, "table_glide", FLANGER, {"Fade", "Glide"}),
      curveA_("A", [this] { editCurve(0); }), curveB_("B", [this] { editCurve(1); }), shapes_("Shapes", [this] { warp_.shapes(); }),
      toothA_("A", [this] { editTooth(0); }), toothB_("B", [this] { editTooth(1); }), toothShapes_("Shapes", [this] { tooth_.shapes(); }),
      showMods_("Modulation", [this] { mods_.setVisible(!mods_.isVisible()); showMods_.setLit(mods_.isVisible(), MOD); setSize(getWidth(), getHeight() + (mods_.isVisible() ? PANEL : -PANEL)); resized(); }),
      teethTab_("Teeth", [this] { showTable(false); }), tableTab_("Wavetable", [this] { showTable(true); }), tableName_("Off", [this] { table_.tables(); }),
      shapeA_("A", [this] { editShape(0); }), shapeB_("B", [this] { editShape(1); }), tableShapes_("Shapes", [this] { table_.shapes(); }),
      routes_(p.state, nullptr), route_(p.state, &routes_), order_(p.state, "order", [this] { resized(); repaint(); }), shape_(p.state, "route", [this] { joinCards(); }) {
    setLookAndFeel(&look_);
    for (Component *c : std::initializer_list<Component *>{&pitch_, &warp_, &filter_, &glide_, &mix_, &amount_, &morph_, &blur_, &follow_, &drive_, &output_, &mods_, &showMods_, &pitchOn_, &warpOn_, &filterOn_, &window_, &slope_, &latency_, &route_, &pitchLevel_, &warpLevel_, &filterLevel_, &curveA_, &curveB_, &shapes_, &flanger_, &tooth_, &flangerOn_, &phaser_, &teeth_, &spin_, &width_, &flangerMix_, &flangerLevel_, &toothA_, &toothB_, &toothShapes_, &teethTab_, &tableTab_}) addAndMakeVisible(c);
    for (Component *c : std::initializer_list<Component *>{&table_, &position_, &tune_, &tableAmount_, &transition_, &tableName_, &shapeA_, &shapeB_, &tableShapes_}) addChildComponent(c);
    for (std::size_t i = 0; i < joints_.size(); ++i) {
        joints_[i] = std::make_unique<Joint>([this, i] {
            const int shape = roundToInt(shape_.value()), order = roundToInt(order_.value()), a = undertow::ORDERS[std::size_t(order)][i], b = undertow::ORDERS[std::size_t(order)][i + 1];
            connect(b, a, undertow::RouteTree::of(shape, order).together(a, b) ? undertow::RouteTree::AFTER : undertow::RouteTree::BESIDE);
        });
        addAndMakeVisible(*joints_[i]);
    }
    addChildComponent(routes_); addMouseListener(this, true);
    tooth_.changed = table_.changed = [this] { flanger_.repaint(); };
    pitch_.setActive(pitchOn_.on()); warp_.setActive(warpOn_.on()); filter_.setActive(filterOn_.on()); flanger_.setActive(flangerOn_.on()); tooth_.setActive(flangerOn_.on());
    if (*p.state.getRawParameterValue("flanger_morph") >= 100.f) tooth_.edit(1);
    toothA_.setLit(tooth_.edited() == 0, FLANGER); toothB_.setLit(tooth_.edited() == 1, FLANGER);
    if (*p.state.getRawParameterValue("table_morph") >= 100.f) table_.edit(1);
    shapeA_.setLit(table_.edited() == 0, FLANGER); shapeB_.setLit(table_.edited() == 1, FLANGER);
    showTable(*p.state.getRawParameterValue("table_on") > 0.5f || !flangerOn_.on());
    if (*p.state.getRawParameterValue("warp_morph") >= 100.f) warp_.edit(1);
    curveA_.setLit(warp_.edited() == 0, WARP); curveB_.setLit(warp_.edited() == 1, WARP);
    setResizable(true, true);
    setResizeLimits(1480, 560, 2560, 1500);
    setSize(1640, 620 + PANEL);
    showMods_.setLit(true, MOD);
    follow_.setTooltip("Each frequency decides for itself.  +: loud ones reach the curve and come home as they fade.  -: they start at home and drift to the curve");
    window_.setTooltip("Texture: friction, impacts, noise.  Tone: voices, metal, drones");
    latency_.setTooltip("Full: the finest sound.  Short: about half the delay, dense chords and deep lows a little less clean.  Pitch or Warp switched off: no delay for that part");
    tooth_.setTooltip("The shape of every tooth.  Drag a point, bend the line, double-click to add or remove a point");
    phaser_.setTooltip("0 %: a delay, teeth evenly spaced (flanger).  100 %: all-pass stages, a few teeth far apart (phaser)");
    spin_.setTooltip("The teeth climb (+) or fall (-) for ever, their spacing stays");
    width_.setTooltip("Moves the teeth of the left and the right apart");
    table_.setTooltip("A wavetable used as a filter: each frame is a shape for the spectrum.  Drag to travel through it, right-click for other tables, drop a .wav on it to load it");
    position_.setTooltip("Place in the wavetable.  Move it with an LFO: Modulation, Table Position");
    tune_.setTooltip("Moves the shape along the spectrum.  At 0 each tooth has the level of its own harmonic.  The shape also follows Time");
    tableAmount_.setTooltip("0 %: flat.  Above 100 % the peaks and the hollows are exaggerated");
    transition_.setTooltip("Between two shapes.  Fade: one goes down while the other comes up.  Glide: the peaks travel from one to the other");
    startTimerHz(30);
}
UndertowEditor::~UndertowEditor() { setLookAndFeel(nullptr); }

void UndertowEditor::editCurve(int which) {                      // shows that curve and lets it be heard
    warp_.edit(which);
    curveA_.setLit(which == 0, WARP); curveB_.setLit(which == 1, WARP);
    Bound(processor_.state, "warp_morph", [] {}).set(float(which));
}

void UndertowEditor::editTooth(int which) {
    tooth_.edit(which);
    toothA_.setLit(which == 0, FLANGER); toothB_.setLit(which == 1, FLANGER);
    Bound(processor_.state, "flanger_morph", [] {}).set(float(which));
}

void UndertowEditor::editShape(int which) {
    table_.edit(which);
    shapeA_.setLit(which == 0, FLANGER); shapeB_.setLit(which == 1, FLANGER);
    Bound(processor_.state, "table_morph", [] {}).set(float(which));
}

void UndertowEditor::showTable(bool shown) {
    tableShown_ = shown; const bool drawn = table_.drawn();
    teethTab_.setLit(!shown, FLANGER); tableTab_.setLit(shown, FLANGER);
    for (Component *c : std::initializer_list<Component *>{&tooth_, &phaser_, &teeth_, &spin_, &width_, &toothA_, &toothB_, &toothShapes_}) c->setVisible(!shown);
    for (Component *c : std::initializer_list<Component *>{&table_, &position_, &tune_, &tableAmount_, &transition_, &tableName_}) c->setVisible(shown);
    for (Component *c : std::initializer_list<Component *>{&shapeA_, &shapeB_, &tableShapes_}) c->setVisible(shown && drawn);
}

void UndertowEditor::timerCallback() {
    still_ = processor_.blocks() == blocks_ ? still_ + 1 : 0; blocks_ = processor_.blocks();
    const bool live = still_ < 10;
    auto by = [&](undertow::Target t) { return live ? processor_.engine().shownMove[t].load(std::memory_order_relaxed) : 0.f; };
    pitch_.setMove(by(undertow::TO_PITCH)); mix_.setMove(by(undertow::TO_PITCH_MIX));
    warp_.setMove(by(undertow::TO_WARP_AMOUNT), by(undertow::TO_WARP_MORPH));
    amount_.setMove(by(undertow::TO_WARP_AMOUNT)); morph_.setMove(by(undertow::TO_WARP_MORPH)); blur_.setMove(by(undertow::TO_WARP_BLUR)); follow_.setMove(by(undertow::TO_WARP_FOLLOW));
    filter_.setMove(by(undertow::TO_CUTOFF), by(undertow::TO_RESONANCE)); drive_.setMove(by(undertow::TO_DRIVE)); pitchLevel_.setMove(by(undertow::TO_PITCH_LEVEL)); warpLevel_.setMove(by(undertow::TO_WARP_LEVEL)); filterLevel_.setMove(by(undertow::TO_FILTER_LEVEL)); output_.setMove(by(undertow::TO_OUTPUT));
    phaser_.setMove(by(undertow::TO_FLANGER_PHASER)); teeth_.setMove(by(undertow::TO_FLANGER_MORPH)); spin_.setMove(by(undertow::TO_FLANGER_SPIN)); flangerMix_.setMove(by(undertow::TO_FLANGER_MIX)); flangerLevel_.setMove(by(undertow::TO_FLANGER_LEVEL));
    tooth_.setMove(by(undertow::TO_FLANGER_MORPH)); tooth_.refresh();
    table_.setMove(by(undertow::TO_TABLE_POSITION)); position_.setMove(by(undertow::TO_TABLE_POSITION)); tune_.setMove(by(undertow::TO_TABLE_TUNE)); tableAmount_.setMove(by(undertow::TO_TABLE_AMOUNT)); table_.refresh();
    const bool tableOn = *processor_.state.getRawParameterValue("table_on") > 0.5f; table_.setActive(tableOn && flangerOn_.on());
    tableName_.setName(!tableOn ? String::fromUTF8("Off  \xe2\x96\xbe") : String::fromUTF8(processor_.table()->name.c_str()) + String::fromUTF8("  \xe2\x96\xbe")); tableTab_.setName(tableOn ? String::fromUTF8("Wavetable \xe2\x80\xa2") : String("Wavetable"));
    if (tableShown_ && shapeA_.isVisible() != table_.drawn()) { showTable(true); resized(); }
    flanger_.setMove({by(undertow::TO_FLANGER_TIME), by(undertow::TO_FLANGER_FEEDBACK), by(undertow::TO_FLANGER_PHASER), by(undertow::TO_FLANGER_MORPH), by(undertow::TO_TABLE_POSITION), by(undertow::TO_TABLE_TUNE), by(undertow::TO_TABLE_AMOUNT)}, live ? processor_.engine().shownTurn.load(std::memory_order_relaxed) : 0.f);
    if (mods_.isVisible()) mods_.refresh(live);
    warp_.refresh();
    if (const int late = roundToInt(1000 * processor_.getLatencySamples() / jmax(1.0, processor_.getSampleRate())); late != late_) { late_ = late; repaint(lateText_); }
    const float now = processor_.level(), next = jmax(now, level_ * 0.88f);
    if (std::fabs(next - level_) > 1e-5f) { level_ = next; repaint(meter_); }
}

void UndertowEditor::paint(Graphics &g) {
    g.fillAll(BACK);
    g.setColour(TEXT); g.setFont(plain(20, true)); g.drawText("Undertow", 20, 12, 200, 28, Justification::centredLeft);
    for (int m = 0; m < undertow::MODULES; ++m) {
        const auto r = card_[std::size_t(m)];
        g.setColour(CARD); g.fillRect(r);
        if (m == moved_) { g.setColour(COLOURS[m]); g.drawRect(r, 2); }
        g.setColour(DIM.withAlpha(0.6f)); for (int i = 0; i < 6; ++i) g.fillRect(r.getX() + 5 + 4 * (i % 2), r.getY() + 14 + 6 * (i / 2), 2, 2);        // a grip
        g.setColour(TEXT); g.setFont(plain(16, true)); g.drawText(NAMES[m], r.getX() + 42, r.getY() + 8, 170, 26, Justification::centredLeft);
    }
    g.setColour(DIM); g.setFont(plain(14)); g.drawText("Route", route_.getX() - 48, route_.getY(), 44, route_.getHeight(), Justification::centredLeft);
    g.setColour(DIM); g.setFont(plain(14)); g.drawText("Latency", latency_.getX() - 62, latency_.getY(), 56, 26, Justification::centredLeft);
    if (late_ > 0) g.drawText(String(late_) + " ms", lateText_, Justification::centredLeft);
    g.setColour(FIELD); g.fillRect(meter_);
    const float db = Decibels::gainToDecibels(level_, -60.f), w = jlimit(0.f, 1.f, jmap(db, -60.f, 6.f, 0.f, 1.f));
    g.setColour(level_ > 1.f ? PITCH : FILTER); g.fillRect(meter_.toFloat().withWidth(float(meter_.getWidth()) * w));
}

void UndertowEditor::resized() {
    auto r = getLocalBounds().reduced(16, 0);
    auto top = r.removeFromTop(52);
    output_.setBounds(top.removeFromRight(230).withSizeKeepingCentre(230, 36));
    top.removeFromRight(24);
    meter_ = top.removeFromRight(jmin(200, top.getWidth() - 742)).withSizeKeepingCentre(jmin(200, top.getWidth()), 8);
    showMods_.setBounds(Rectangle<int>(140, 13, 104, 26)); latency_.setBounds(Rectangle<int>(330, 13, 110, 26)); lateText_ = {450, 13, 60, 26}; route_.setBounds(566, 9, 156, 34); routes_.setBounds(566, 48, 760, 250);
    r.removeFromBottom(16);
    if (mods_.isVisible()) { mods_.setBounds(r.removeFromBottom(PANEL - 12)); r.removeFromBottom(12); }
    const int wide = r.getWidth() - 3 * JOINT;
    const int share[] = {17, 32, 23, 28};
    const auto &order = undertow::ORDERS[std::size_t(roundToInt(order_.value()))];
    for (std::size_t i = 0; i < order.size(); ++i) { const int m = order[i]; card_[std::size_t(m)] = i + 1 < order.size() ? r.removeFromLeft(wide * share[m] / 100) : r; if (const auto gap = r.removeFromLeft(JOINT); i < joints_.size() && joints_[i]) joints_[i]->setBounds(gap.withHeight(42).reduced(2, 7)); }
    joinCards();
    auto place = [](Rectangle<int> c, Component &light, Component &level, Component &field, std::initializer_list<Component *> row) {
        level.setBounds(c.withHeight(42).reduced(14, 3).removeFromRight(96));
        light.setBounds(c.removeFromTop(42).removeFromLeft(42).reduced(8));
        c = c.reduced(14, 0); c.removeFromBottom(14);
        auto low = c.removeFromBottom(40); c.removeFromBottom(12);
        field.setBounds(c);
        const int gap = 14, each = (low.getWidth() - gap * (int(row.size()) - 1)) / int(row.size());
        for (auto *w : row) { w->setBounds(low.removeFromLeft(each)); low.removeFromLeft(gap); }
    };
    place(card_[0], pitchOn_, pitchLevel_, pitch_, {&glide_, &mix_});
    place(card_[1], warpOn_, warpLevel_, warp_, {&amount_, &morph_, &blur_, &follow_});
    place(card_[2], filterOn_, filterLevel_, filter_, {&drive_, &slope_});
    // The flanger: its teeth on top, the drawing of one tooth and the settings below.
    auto c = card_[3]; flangerLevel_.setBounds(c.withHeight(42).reduced(14, 3).removeFromRight(96));
    flangerOn_.setBounds(c.removeFromTop(42).removeFromLeft(42).reduced(8));
    c = c.reduced(14, 0); c.removeFromBottom(14);
    auto low = c.removeFromBottom(jlimit(144, 220, c.getHeight() * 2 / 5)); c.removeFromBottom(8); auto tabs = c.removeFromBottom(26); c.removeFromBottom(10); flanger_.setBounds(c);
    teethTab_.setBounds(tabs.removeFromLeft(62)); tableTab_.setBounds(tabs.removeFromLeft(100));
    auto pick = tabs; toothShapes_.setBounds(pick.removeFromRight(60)); pick.removeFromRight(8); toothB_.setBounds(pick.removeFromRight(34)); toothA_.setBounds(pick.removeFromRight(34));
    pick = tabs; pick.removeFromLeft(12);
    if (table_.drawn()) { tableShapes_.setBounds(pick.removeFromRight(56)); pick.removeFromRight(6); shapeB_.setBounds(pick.removeFromRight(28)); shapeA_.setBounds(pick.removeFromRight(28)); pick.removeFromRight(6); }
    tableName_.setBounds(pick);
    const auto draw = low.removeFromLeft(low.getWidth() * 48 / 100); tooth_.setBounds(draw); table_.setBounds(draw); low.removeFromLeft(14);
    const int half = (low.getWidth() - 12) / 2; Component *const grid[][4] = {{&phaser_, &teeth_, &spin_, &width_}, {&position_, &tune_, &tableAmount_, &transition_}};
    for (const auto &page : grid) for (int i = 0; i < 4; ++i) page[i]->setBounds(low.getX() + i % 2 * (half + 12), low.getY() + i / 2 * (low.getHeight() + 12) / 3, half, 40);
    transition_.setBounds(transition_.getBounds().withTrimmedTop(6).withHeight(28));
    flangerMix_.setBounds(low.getX(), low.getBottom() - 40, low.getWidth(), 40);
    auto head = card_[1].withHeight(42).reduced(14, 8); head.removeFromRight(110);
    shapes_.setBounds(head.removeFromRight(62)); head.removeFromRight(10);
    curveB_.setBounds(head.removeFromRight(36)); curveA_.setBounds(head.removeFromRight(36));
    head.removeFromRight(10); window_.setBounds(head.removeFromRight(120));
}
