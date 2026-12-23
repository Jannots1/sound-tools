#pragma once
// The way through the four modules: any order, one after the other or side by side.
#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace undertow {

enum Module { PITCH_MODULE, WARP_MODULE, FILTER_MODULE, FLANGER_MODULE, MODULES };

// How the modules in places 1 to 4 are connected: > is "then", + is "side by side".
// With the orders below, these are all the possible connections of four modules in series and in parallel.
constexpr std::array<const char *, 15> ROUTES{
    "1 > 2 > 3 > 4", "(1 + 2) > 3 > 4", "1 > (2 + 3) > 4", "1 > 2 > (3 + 4)", "(1 + 2) > (3 + 4)",
    "(1 + 2 + 3) > 4", "1 > (2 + 3 + 4)", "((1 > 2) + 3) > 4", "1 > ((2 > 3) + 4)", "(1 > 2 > 3) + 4",
    "((1 + 2) > 3) + 4", "(1 > (2 + 3)) + 4", "(1 > 2) + (3 > 4)", "(1 > 2) + 3 + 4", "1 + 2 + 3 + 4"};
constexpr int SHAPES = int(ROUTES.size());

using Order = std::array<int, MODULES>;                          // the module in each place
constexpr std::array<Order, 24> ORDERS = [] {
    std::array<Order, 24> all{}; Order o{0, 1, 2, 3};
    for (auto &one : all) { one = o; std::next_permutation(o.begin(), o.end()); }
    return all;
}();
constexpr int USUAL_ORDER = 1;                                   // pitch, warp, flanger, filter

// The same as a tree. A module that is not present is left out, as if it had never been there.
struct Route {
    enum Kind { ONE, SERIES, PARALLEL };
    struct Node { Kind kind = ONE; int module = 0, count = 0; std::array<int, MODULES> child{}; };
    static constexpr int NODES = 3 * MODULES;                    // room for the chains that are merged into others
    std::array<Node, NODES> node{};
    int size = 0, root = -1;                                     // -1: no module at all

    static Route make(int shape, int order, const std::array<bool, MODULES> &present) {
        Route r;
        const char *text = ROUTES[std::size_t(std::clamp(shape, 0, SHAPES - 1))];
        r.root = r.read(text, ORDERS[std::size_t(std::clamp(order, 0, int(ORDERS.size()) - 1))], present, PARALLEL);
        return r;
    }

private:
    int read(const char *&t, const Order &modules, const std::array<bool, MODULES> &present, Kind kind) {     // a sum of chains, a chain of parts
        Node n; n.kind = kind;
        for (;;) {
            int c;
            if (kind == PARALLEL) c = read(t, modules, present, SERIES);
            else {
                while (*t == ' ') ++t;
                if (*t == '(') { ++t; c = read(t, modules, present, PARALLEL); ++t; }
                else { const int m = modules[std::size_t(*t++ - '1')]; c = -1; if (present[std::size_t(m)]) { c = size++; node[std::size_t(c)] = {ONE, m, 0, {}}; } }
                while (*t == ' ') ++t;
            }
            if (c >= 0) {
                const Node &x = node[std::size_t(c)];
                if (x.kind == kind) for (int i = 0; i < x.count; ++i) n.child[std::size_t(n.count++)] = x.child[std::size_t(i)];    // two chains in a row are one chain
                else n.child[std::size_t(n.count++)] = c;
            }
            if (*t != (kind == PARALLEL ? '+' : '>')) break;
            ++t;
        }
        if (n.count == 0) return -1;
        if (n.count == 1) return n.child[0];
        node[std::size_t(size)] = n; return size++;
    }
};

// A route that is being rearranged by hand; for the window only.
struct RouteTree {
    enum Side { BEFORE, AFTER, BESIDE };
    int module = -1;                                             // -1: a group
    bool beside = false;                                         // the parts are side by side, not one after the other
    std::vector<RouteTree> part;

    static RouteTree of(int shape, int order) { const Route r = Route::make(shape, order, {true, true, true, true}); return of(r, r.root); }
    // Shape and order once `m` has been taken out and put back before, after or beside `target`.
    static std::array<int, 2> moved(int shape, int order, int m, int target, Side side) {
        if (m == target) return {shape, order};
        RouteTree t = of(shape, order); t.take(m); t.put(m, target, side); t.tidy();
        const std::string wanted = t.key(); std::vector<int> leaves; t.list(leaves);
        std::array<int, 2> best{shape, order}; int least = 99;
        for (int s = 0; s < SHAPES; ++s) for (int o = 0; o < int(ORDERS.size()); ++o) {      // the same connections can be written in several ways: the one closest to what is on screen
            int off = 0; for (std::size_t i = 0; i < leaves.size(); ++i) off += ORDERS[std::size_t(o)][i] != leaves[i];
            if (off < least && of(s, o).key() == wanted) { least = off; best = {s, o}; }
        }
        return best;
    }
    // Are two modules side by side, or one after the other?
    bool together(int a, int b) const { for (const auto &p : part) if (p.has(a) && p.has(b)) return p.together(a, b); return beside; }
    std::string key() const {                                    // the same text for the same connections
        if (module >= 0) return std::to_string(module);
        std::vector<std::string> all; for (const auto &p : part) all.push_back(p.key());
        if (beside) std::sort(all.begin(), all.end());
        std::string s = "("; for (const auto &one : all) s += (s.size() > 1 ? beside ? "+" : ">" : "") + one;
        return s + ")";
    }

private:
    static RouteTree of(const Route &r, int n) {
        const auto &x = r.node[std::size_t(n)]; RouteTree t;
        if (x.kind == Route::ONE) t.module = x.module;
        t.beside = x.kind == Route::PARALLEL;
        for (int i = 0; i < x.count; ++i) t.part.push_back(of(r, x.child[std::size_t(i)]));
        return t;
    }
    bool has(int m) const { return module == m || std::any_of(part.begin(), part.end(), [m](const RouteTree &p) { return p.has(m); }); }
    void list(std::vector<int> &out) const { if (module >= 0) out.push_back(module); for (const auto &p : part) p.list(out); }
    void take(int m) { part.erase(std::remove_if(part.begin(), part.end(), [m](const RouteTree &p) { return p.module == m; }), part.end()); for (auto &p : part) p.take(m); }
    void put(int m, int target, Side side) {
        if (module == target) {
            RouteTree a, b; a.module = target; b.module = m; module = -1; beside = side == BESIDE;
            part = side == BEFORE ? std::vector<RouteTree>{b, a} : std::vector<RouteTree>{a, b};
        } else for (auto &p : part) p.put(m, target, side);
    }
    void tidy() {                                                // no empty group, no group of one, no group inside one of its kind
        std::vector<RouteTree> next;
        for (auto &p : part) {
            p.tidy();
            if (p.module < 0 && p.part.empty()) continue;
            if (p.module < 0 && p.beside == beside) next.insert(next.end(), p.part.begin(), p.part.end()); else next.push_back(p);
        }
        part = std::move(next);
        if (part.size() == 1) { const RouteTree only = part[0]; *this = only; }
    }
};

// Delays the sound by a fixed number of samples, block by block.
class Line {
public:
    void prepare(int channels, int samples, int block) {
        ch_ = channels; delay_ = samples; Q_ = block; at_ = 0;
        size_ = (samples + block - 1) / block * block + block;
        for (auto &v : data_) v.assign(samples > 0 ? std::size_t(size_) : 0, 0.f);
    }
    void process(const float *const *in, float *const *out) {    // in and out may be the same
        for (int c = 0; c < ch_; ++c) {
            if (delay_ == 0) { if (in[c] != out[c]) std::copy(in[c], in[c] + Q_, out[c]); continue; }
            float *d = data_[std::size_t(c)].data();
            std::copy(in[c], in[c] + Q_, d + at_);
            const int from = (at_ - delay_ + size_) % size_, first = std::min(Q_, size_ - from);
            std::copy(d + from, d + from + first, out[c]); std::copy(d, d + (Q_ - first), out[c] + first);
        }
        at_ = (at_ + Q_) % size_;
    }
private:
    int ch_ = 1, delay_ = 0, Q_ = 16, size_ = 16, at_ = 0;
    std::array<std::vector<float>, 2> data_;
};

} // namespace undertow
