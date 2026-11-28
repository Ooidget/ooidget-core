// layout.arrange: a wrapping row or column that chooses its breaks, its order within the freedom `place` declares, and
// its sizes, as the arrangement of least cost (the Layout chapter's "Arranged rows"). Exact and bounded: for each order,
// the breaks by dynamic programming over (position, lines, height); costs in integer millionths; fixed tie-breaks; no
// cut-off but the count of orders, so the page and the window choose the same arrangement.
#include "Layout.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>

namespace ooidget::layout {

namespace {
using detail::Run;
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr int64_t kNever = std::numeric_limits<int64_t>::max() / 4;
constexpr double kGrowth = 0.125;   // (a flex item's growth past its preferred size costs an eighth of shrinking as far)

// round half to even to a multiple of step (the default rounding mode)
double quantise(double v, double step) { return std::nearbyint(v / step) * step; }
// a weighted term as an integer number of millionths, half to even; past what a cost can hold, the largest
int64_t micro(double v)
{
    if (!(v == v)) return kNever;
    const double m = v * 1e6;
    return m >= 1e15 ? (int64_t)1e15 : m <= -1e15 ? -(int64_t)1e15 : (int64_t)std::nearbyint(m);
}

// the importance an item without one ranks at: above the most important (1 when none has one)
double absentImportance(const std::vector<Item>& items)
{
    double top = 0;
    bool ranked = false;
    for (const Item& it : items)
        if (it.importance) {
            top = ranked ? std::max(top, *it.importance) : *it.importance;
            ranked = true;
        }
    return ranked ? top + 1 : 1;
}

// the lines' starts over n blocks: 0, then each break, then n
std::vector<size_t> startsOf(const std::vector<size_t>& breaks, size_t n)
{
    std::vector<size_t> starts{ 0 };
    starts.insert(starts.end(), breaks.begin(), breaks.end());
    starts.push_back(n);
    return starts;
}

// the next combination of choices, each below its count(k), the last counting fastest; false past the last one
template <class Count> bool nextCombination(std::vector<size_t>& choice, Count count)
{
    for (size_t k = choice.size(); k-- > 0;) {
        if (++choice[k] < count(k)) return true;
        choice[k] = 0;
    }
    return false;
}

// An item as the search sees it, its numbers on the step
struct Unit {
    double base, least, max, flex, mm, cross, crossOwn, pref, prefW;
    std::optional<double> aspect;
    bool stretched, growFree;   // (growFree: flex and no prefer.size - growing is what it asked for, only shrinking costs)
};

// The boundary between two neighbouring blocks: a hard rule and the costs of breaking there or not
struct Boundary {
    bool always = false, avoid = false;
    double costKept = 0, costBroken = 0;
};

struct Block {
    std::vector<size_t> items;
    Place::Pin pin = Place::Pin::None;
    std::vector<std::pair<bool, size_t>> moves;
    bool movable = false;
};

struct LineEval {
    bool ok = false, wide = false;
    int64_t cost = 0;
    double lc = 0, length = 0;
    std::vector<double> sizes;   // (per item of the line, in its order)
    std::vector<int> choice;   // (per item of the line: its variant)
};

class Search {
public:
    Search(const Container& L, double w, double h, const std::vector<Item>& items, const Arranged* held = nullptr) : L_(L), items_(items), held_(held)
    {
        const Arrange& A = L.arrange;
        step_ = A.step;
        const Sides& pad = L.pad;
        inner_ = { pad[3], pad[0], w - pad[1] - pad[3], h - pad[0] - pad[2] };
        row_ = L.dir == Dir::Auto ? detail::autoRow(L, inner_[2], inner_[3], items) : L.dir != Dir::Column;
        main_ = quantise(row_ ? inner_[2] : inner_[3], step_);
        cross_ = quantise(row_ ? inner_[3] : inner_[2], step_);
        gap_ = quantise(row_ ? L.colGap : L.rowGap, step_);
        lineGap_ = quantise(row_ ? L.rowGap : L.colGap, step_);
        area_ = std::max(1.0, main_ * cross_);
        // (each item's variants: its presentations to choose from - those of this orientation - or itself)
        const double absent = absentImportance(items);
        variants_.resize(items.size());
        opts_.resize(items.size());
        infoCost_.resize(items.size());
        for (size_t i = 0; i < items.size(); ++i) addVariants(i, A.info * (1 + (items[i].importance ? *items[i].importance : absent)));
        makeBlocks();
    }

    Arranged run()
    {
        Arranged out;
        const auto orders = makeOrders();
        out.ordersTried = orders.size();
        struct Best {
            int64_t cost = kNever;
            size_t lines = 0, order = 0;
            std::vector<size_t> breaks, options;
        } best;
        for (size_t o = 0; o < orders.size(); ++o) {
            const auto& [seq, moved] = orders[o];
            std::vector<size_t> breaks, options;
            size_t k = 0;
            const int64_t penalty = micro(L_.arrange.order * 0.05 * (double)moved);
            const int64_t c = breaksOf(seq, breaks, options, k, best.cost >= kNever ? kNever : best.cost - penalty);
            if (c >= kNever) continue;
            const int64_t total = c + penalty;
            if (total < best.cost || (total == best.cost && k < best.lines)) best = { total, k, o, breaks, options };
        }
        if (best.cost >= kNever) return out;
        out.cost = best.cost;
        out.orderIndex = best.order;
        out.lineEvaluations = evaluations_;
        // (while the host resizes: the held arrangement, while it stands and costs no more than a line hold short)
        std::vector<size_t> seq, breaks;
        std::vector<std::vector<int>> choices;
        int64_t heldCost = 0;
        if (held_ && heldOf(orders, seq, breaks, choices, heldCost) && heldCost <= best.cost + micro(L_.arrange.fill * L_.arrange.hold / std::max(1.0, main_))) {
            out.cost = heldCost;
            layOut(seq, breaks, choices, out);
            return out;
        }
        const auto& order = orders[best.order].first;
        choicesOf(order, best.breaks, best.options, choices);
        layOut(order, best.breaks, choices, out);
        return out;
    }

private:
    Unit unitOf(const Item& it) const
    {
        const int a = row_ ? 0 : 1;
        const Sides& m = it.margin;
        Unit u{};
        u.mm = quantise(row_ ? m[3] + m[1] : m[0] + m[2], step_);
        const double cm = quantise(row_ ? m[0] + m[2] : m[3] + m[1], step_);
        u.crossOwn = quantise(it.size[1 - a], step_);
        u.cross = u.crossOwn + cm;
        u.max = it.max ? quantise(*it.max, step_) : kInf;
        const double raw = quantise(it.basis ? *it.basis : it.size[a], step_);
        u.least = it.min ? quantise(*it.min, step_) : std::min(raw, u.max);
        u.base = std::clamp(raw, u.least, std::max(u.least, u.max));
        u.flex = it.flex;
        u.pref = it.prefer.size ? quantise(*it.prefer.size, step_) : u.base;
        u.prefW = it.prefer.weight;
        u.growFree = !it.prefer.size && it.flex > 0;
        u.aspect = it.prefer.aspect;
        u.stretched = detail::effectiveAlign(it.align, L_) == Align::Stretch;
        return u;
    }

    // item i's variants, each one's I weighted by `weight`: the presentation it is held to, else those of this orientation
    // (all of them when none is), else itself
    void addVariants(size_t i, double weight)
    {
        const Arrange& A = L_.arrange;
        const Item& it = items_[i];
        const int forced = it.shown >= 0 && it.shown < (int)it.presentations.size() ? it.shown : -1;
        if (forced < 0 && !it.presentations.empty()) {
            for (size_t k = 0; k < it.presentations.size(); ++k) {
                const unsigned char o = it.presentations[k].orientations;
                if (!o || !A.orientation || (o & A.orientation)) addVariant(i, weight, (int)k);
            }
            if (variants_[i].empty())
                for (size_t k = 0; k < it.presentations.size(); ++k) addVariant(i, weight, (int)k);
        } else if (forced >= 0) {
            Item v = sizingOf(it);
            opts_[i].push_back(unitOf(v));
            infoCost_[i].push_back(weight * (1 - it.presentations[(size_t)forced].info));
            variants_[i].push_back(std::move(v));
        } else addVariant(i, weight, -1);
    }
    // (variants hold sizes only - what a line lays out - each with its presentation's sizes on; k -1: none, itself)
    void addVariant(size_t i, double weight, int k)
    {
        const Item& it = items_[i];
        Item v = sizingOf(it);
        if (k >= 0) applyPresentation(v, it.presentations[(size_t)k], k, row_);
        opts_[i].push_back(unitOf(v));
        infoCost_[i].push_back(weight * (1 - (k >= 0 ? it.presentations[(size_t)k].info : 1)));
        variants_[i].push_back(std::move(v));
    }

    void makeBlocks()
    {
        std::vector<size_t> blockOf = groupBlocks();
        std::map<std::string, size_t> byId;
        for (size_t i = 0; i < items_.size(); ++i)
            if (!items_[i].id.empty()) byId.emplace(items_[i].id, i);
        for (size_t b = 0; b < blocks_.size(); ++b) linkBlock(b, byId, blockOf);
        idIndex_ = std::move(byId);
        blockOf_ = std::move(blockOf);
    }
    // the blocks: one per item, a group's items together in its first one's; each item's block
    std::vector<size_t> groupBlocks()
    {
        std::map<std::string, size_t> byGroup;
        std::vector<size_t> blockOf(items_.size());
        for (size_t i = 0; i < items_.size(); ++i) {
            const std::string& g = items_[i].group;
            if (!g.empty())
                if (const auto f = byGroup.find(g); f != byGroup.end()) {
                    blocks_[f->second].items.push_back(i);
                    blockOf[i] = f->second;
                    continue;
                }
            if (!g.empty()) byGroup[g] = blocks_.size();
            blockOf[i] = blocks_.size();
            blocks_.push_back({ { i } });
        }
        return blockOf;
    }
    // block b's pin (its first item's that has one), the moves its items' place.before and place.after name, and
    // whether it may move
    void linkBlock(size_t b, const std::map<std::string, size_t>& byId, const std::vector<size_t>& blockOf)
    {
        Block& B = blocks_[b];
        for (const size_t i : B.items)
            if (B.pin == Place::Pin::None) B.pin = items_[i].place.pin;
        const auto add = [&](const std::vector<std::string>& ids, bool after) {
            for (const auto& id : ids)
                if (const auto f = byId.find(id); f != byId.end() && blockOf[f->second] != b) B.moves.push_back({ after, blockOf[f->second] });
        };
        for (const size_t i : B.items) add(items_[i].place.before, false);
        for (const size_t i : B.items) add(items_[i].place.after, true);
        B.movable = !B.moves.empty() && B.pin != Place::Pin::Start && B.pin != Place::Pin::End;
    }

    // the orders, at most `orders`, each with how many blocks `place` moved
    std::vector<std::pair<std::vector<size_t>, size_t>> makeOrders() const
    {
        std::vector<size_t> starts, middle, ends, movable;
        for (size_t b = 0; b < blocks_.size(); ++b) {
            if (blocks_[b].movable) movable.push_back(b);
            else (blocks_[b].pin == Place::Pin::Start ? starts : blocks_[b].pin == Place::Pin::End ? ends : middle).push_back(b);
        }
        std::vector<size_t> fixed(starts);
        fixed.insert(fixed.end(), middle.begin(), middle.end());
        fixed.insert(fixed.end(), ends.begin(), ends.end());
        const size_t cap = (size_t)L_.arrange.orders;
        std::vector<std::pair<std::vector<size_t>, size_t>> out;
        std::set<std::vector<size_t>> seen;
        std::vector<size_t> choice(movable.size(), 0);
        for (size_t taken = 0; out.size() < cap && taken < 4 * cap; ++taken) {
            size_t moved = 0;
            std::vector<size_t> s = orderOf(fixed, movable, choice, moved);
            if (seen.insert(s).second) out.push_back({ std::move(s), moved });
            // (the next combination: the last movable block counts fastest)
            if (!nextCombination(choice, [&](size_t k) { return blocks_[movable[k]].moves.size() + 1; })) break;
        }
        return out;
    }
    // one order: the fixed blocks, each movable one at its array position, then each moved as its choice says (choice[k]:
    // 0 unmoved, else its move choice[k] - 1); `moved` how many were
    std::vector<size_t> orderOf(const std::vector<size_t>& fixed, const std::vector<size_t>& movable, const std::vector<size_t>& choice, size_t& moved) const
    {
        std::vector<size_t> s(fixed);
        for (const size_t m : movable) {   // (at its array position: after the last placed block before it in array order)
            size_t at = 0;
            for (size_t p = 0; p < s.size(); ++p)
                if (s[p] < m) at = p + 1;
            s.insert(s.begin() + (std::ptrdiff_t)clampAt(s, at), m);
        }
        for (size_t k = 0; k < movable.size(); ++k) {
            if (choice[k] == 0) continue;
            const auto [after, target] = blocks_[movable[k]].moves[choice[k] - 1];
            s.erase(std::find(s.begin(), s.end(), movable[k]));
            const size_t t = (size_t)(std::find(s.begin(), s.end(), target) - s.begin());
            s.insert(s.begin() + (std::ptrdiff_t)clampAt(s, after ? t + 1 : t), movable[k]);
            ++moved;
        }
        return s;
    }
    // a position in the order s, kept after the blocks pinned to its start and before those pinned to its end
    size_t clampAt(const std::vector<size_t>& s, size_t at) const
    {
        const auto isStart = [&](size_t b) { return !blocks_[b].movable && blocks_[b].pin == Place::Pin::Start; };
        const auto isEnd = [&](size_t b) { return !blocks_[b].movable && blocks_[b].pin == Place::Pin::End; };
        size_t lo = 0;
        while (lo < s.size() && isStart(s[lo])) ++lo;
        size_t hi = s.size();
        while (hi > 0 && isEnd(s[hi - 1])) --hi;
        return std::clamp(at, lo, std::max(lo, hi));
    }

    Boundary boundary(size_t left, size_t right) const
    {
        Boundary b;
        const Item& a = items_[blocks_[left].items.back()];
        const Item& z = items_[blocks_[right].items.front()];
        bool alone = false;
        for (const size_t i : blocks_[left].items) alone = alone || items_[i].place.alone;
        for (const size_t i : blocks_[right].items) alone = alone || items_[i].place.alone;
        for (const Break& k : { a.place.breakAfter, z.place.breakBefore }) {
            if (k.kind == Break::Kind::Always) b.always = true;
            else if (k.kind == Break::Kind::Avoid) b.avoid = !alone;
            else if (k.kind == Break::Kind::Cost) (k.cost > 0 ? b.costKept : b.costBroken) += std::abs(k.cost);
        }
        if (b.always) b.avoid = false;
        return b;
    }

    enum class Lines { Ok, Blocked, Wide };
    using Key = std::pair<size_t, int64_t>;   // (a DP state's key: its lines, and their height in steps)
    using States = std::map<Key, size_t>;   // (the states at one position: each key's node)

    // a line of blocks seq[i, j) a break rule forbids: a boundary inside it that must break, or one at its end that must not
    static bool breakBlocked(const std::vector<size_t>& seq, const std::vector<Boundary>& bounds, size_t i, size_t j)
    {
        for (size_t b = i + 1; b < j; ++b)
            if (bounds[b - 1].always) return true;
        return j < seq.size() && bounds[j - 1].avoid;
    }

    // a line of blocks seq[i, j): the lines it can be, one for each candidate height, each item showing the presentation
    // that is cheapest at that height; Blocked by a break rule, Wide when even the least sizes pass main
    Lines evalLines(const std::vector<size_t>& seq, const std::vector<Boundary>& bounds, size_t i, size_t j)
    {
        const size_t first = used_;
        if (breakBlocked(seq, bounds, i, j)) return Lines::Blocked;
        lineOf(seq, i, j);
        const size_t n = line_.size();
        if (leastLength() > main_ && j - i > 1) return Lines::Wide;
        choice_.assign(n, 0);
        if (std::all_of(line_.begin(), line_.end(), [&](size_t k) { return opts_[k].size() == 1; })) {   // (no presentation to choose: one line)
            evalWith(seq, bounds, i, j, choice_);
            return used_ > first ? Lines::Ok : Lines::Blocked;
        }
        candidateHeights();
        std::vector<int>& choice = choice_;
        std::vector<int> last;
        const double gaps = gap_ * (double)(n - 1);
        for (const double c : heights_) {
            double width = gaps;
            bool all = cheapestAt(c, width, choice);
            if (all && j - i > 1) all = narrowAt(c, width, choice);
            if (!all || choice == last) continue;   // (the same choices as the height below: the same line)
            last = choice;
            evalWith(seq, bounds, i, j, choice);
        }
        return used_ > first ? Lines::Ok : Lines::Blocked;
    }
    // the line's least length: its gaps, and each item's least size and margins in its narrowest variant
    double leastLength() const
    {
        double least = gap_ * (double)(line_.size() - 1);
        for (const size_t k : line_) {
            double m = kInf;
            for (const Unit& u : opts_[k]) m = std::min(m, u.least + u.mm);
            least += m;
        }
        return least;
    }
    // the line's candidate heights: each cross size its items' variants have, ascending, once
    void candidateHeights()
    {
        heights_.clear();
        for (const size_t k : line_)
            for (const Unit& u : opts_[k]) heights_.push_back(u.cross);
        std::sort(heights_.begin(), heights_.end());
        heights_.erase(std::unique(heights_.begin(), heights_.end()), heights_.end());
    }
    // what the line's item x costs in its variant o at height c: its I, and the room it leaves across unless it stretches
    double valueAt(double c, size_t x, size_t o) const
    {
        const Arrange& A = L_.arrange;
        const Unit& u = opts_[line_[x]][o];
        return infoCost_[line_[x]][o] + (u.stretched || c <= 0 ? 0 : A.fill * (c - u.cross) * u.base / c / std::max(1.0, main_));
    }
    // each item's cheapest variant no taller than c, `width` (its gaps on entry) the line's least length in them; false at
    // the first item that has none
    bool cheapestAt(double c, double& width, std::vector<int>& choice) const
    {
        bool all = true;
        for (size_t x = 0; x < line_.size() && all; ++x) {
            const auto& os = opts_[line_[x]];
            double bestV = kInf;
            int best = -1;
            for (size_t o = 0; o < os.size(); ++o) {
                if (os[o].cross > c) continue;
                const double v = valueAt(c, x, o);
                if (v < bestV) {
                    bestV = v;
                    best = (int)o;
                }
            }
            all = best >= 0;
            choice[x] = best;
            if (all) width += os[(size_t)best].least + os[(size_t)best].mm;
        }
        return all;
    }
    // (too wide at this height: narrow the item whose narrower presentation costs least for the width it frees, until the
    // line fits; false when none can narrow)
    bool narrowAt(double c, double& width, std::vector<int>& choice) const
    {
        const size_t n = line_.size();
        while (width > main_) {
            double bestRate = kInf;
            size_t bx = n, bo = 0;
            for (size_t x = 0; x < n; ++x) {
                const auto& os = opts_[line_[x]];
                const Unit& now = os[(size_t)choice[x]];
                for (size_t o = 0; o < os.size(); ++o) {
                    const double freed = (now.least + now.mm) - (os[o].least + os[o].mm);
                    if (os[o].cross > c || freed <= 0) continue;
                    const double rate = (valueAt(c, x, o) - valueAt(c, x, (size_t)choice[x])) / freed;
                    if (rate < bestRate) {
                        bestRate = rate;
                        bx = x;
                        bo = o;
                    }
                }
            }
            if (bx == n) return false;
            const auto& os = opts_[line_[bx]];
            width -= (os[(size_t)choice[bx]].least + os[(size_t)choice[bx]].mm) - (os[bo].least + os[bo].mm);
            choice[bx] = (int)bo;
        }
        return true;
    }

    // the line's item x in its variant choice[x]
    const Unit& unitAt(const std::vector<int>& choice, size_t x) const { return opts_[line_[x]][(size_t)choice[x]]; }

    // the line of blocks seq[i, j) (line_ its items) with each item's variant chosen: its cost (E, S, P and I, weighted)
    // and its sizes, written to the pool's next slot - kept (used_ moved on) when the line may stand
    void evalWith(const std::vector<size_t>& seq, const std::vector<Boundary>& bounds, size_t i, size_t j, const std::vector<int>& choice)
    {
        ++evaluations_;
        if (used_ == pool_.size()) pool_.emplace_back();
        LineEval& r = pool_[used_];
        r.ok = false;
        r.choice = choice;
        const size_t n = line_.size();
        const double gaps = gap_ * (double)(n - 1);
        double least = gaps, bases = gaps, I = 0;
        for (size_t x = 0; x < n; ++x) {
            const Unit& u = unitAt(choice, x);
            least += u.least + u.mm;
            bases += u.base + u.mm;
            I += infoCost_[line_[x]][(size_t)choice[x]];
        }
        if (least > main_ && j - i > 1) return;
        r.ok = true;
        auto& sz = r.sizes;
        sz.resize(n);
        if (bases <= main_) grow(choice, sz, gaps);
        else shrink(choice, sz, bases, least);
        onStep(choice, sz);

        double lc = 0, used = gaps;
        for (size_t x = 0; x < n; ++x) {
            lc = std::max(lc, unitAt(choice, x).cross);
            used += sz[x] + unitAt(choice, x).mm;
        }
        r.lc = lc;
        r.length = used;
        double E = std::max(0.0, main_ - used) + (used > main_ ? 2 * (used - main_) : 0), S = 0;
        itemTerms(choice, sz, lc, E, S);
        const double P = placeTerm(seq, bounds, i, j);
        const Arrange& A = L_.arrange;
        r.cost = micro(A.fill * E / std::max(1.0, main_)) + micro(A.size * S) + micro(A.order * P) + micro(I);
        ++used_;
    }
    // (Growing, as published: the free length shared by flex, an item clamped by its least or max size frozen and the
    // rest shared again)
    void grow(const std::vector<int>& choice, std::vector<double>& sz, double gaps)
    {
        const size_t n = line_.size();
        for (size_t x = 0; x < n; ++x) sz[x] = unitAt(choice, x).base;
        frozen_.assign(n, 0);
        for (size_t x = 0; x < n; ++x) frozen_[x] = unitAt(choice, x).flex == 0;
        base_.resize(n);
        for (size_t round = 0; round <= n; ++round)
            if (!growRound(choice, sz, gaps)) break;
    }
    // one round of growing: false when it was the last
    bool growRound(const std::vector<int>& choice, std::vector<double>& sz, double gaps)
    {
        const size_t n = line_.size();
        double length = gaps, total = 0;
        size_t open = 0;
        for (size_t x = 0; x < n; ++x) {
            length += sz[x] + unitAt(choice, x).mm;
            if (!frozen_[x]) {
                ++open;
                total += unitAt(choice, x).flex;
            }
        }
        const double free = main_ - length;
        if (!open || free <= 0 || total <= 0) return false;
        for (size_t x = 0; x < n; ++x) base_[x] = sz[x];
        bool clamped = false;
        for (size_t x = 0; x < n; ++x) {
            if (frozen_[x]) continue;
            const Unit& u = unitAt(choice, x);
            const double want = base_[x] + free * u.flex / total;
            sz[x] = std::min(u.max, std::max(u.least, want));
            if (sz[x] != want) {
                frozen_[x] = 1;
                clamped = true;
            }
        }
        if (!clamped) return false;
        for (size_t x = 0; x < n; ++x)
            if (!frozen_[x]) sz[x] = base_[x];
        return true;
    }
    // (shrunk: each gives of what it has above its least size, in proportion)
    void shrink(const std::vector<int>& choice, std::vector<double>& sz, double bases, double least) const
    {
        const size_t n = line_.size();
        const double over = bases - main_;
        double give = 0;
        for (size_t x = 0; x < n; ++x) give += unitAt(choice, x).base - unitAt(choice, x).least;
        for (size_t x = 0; x < n; ++x) {
            const Unit& u = unitAt(choice, x);
            sz[x] = least > main_ ? u.least : give > 0 ? std::max(u.least, u.base - over * (u.base - u.least) / give) : u.base;
        }
    }
    // (on the step: what rounding took or gave goes to the last item that grows)
    void onStep(const std::vector<int>& choice, std::vector<double>& sz) const
    {
        const size_t n = line_.size();
        double sumRaw = 0, sumQ = 0;
        size_t last = n;
        for (size_t x = 0; x < n; ++x) {
            sumRaw += sz[x];
            sz[x] = quantise(sz[x], step_);
            sumQ += sz[x];
            if (unitAt(choice, x).flex > 0) last = x;
        }
        if (last < n) sz[last] += quantise(sumRaw, step_) - sumQ;
    }
    // the items' terms on a line lc across: E gains the room each leaves across unless it stretches, S each one's size
    // and aspect against those it prefers
    void itemTerms(const std::vector<int>& choice, const std::vector<double>& sz, double lc, double& E, double& S) const
    {
        for (size_t x = 0; x < line_.size(); ++x) {
            const Unit& u = unitAt(choice, x);
            if (!u.stretched && lc > 0) E += (lc - u.cross) * sz[x] / lc;
            if (u.pref > 0) {
                const double d = (sz[x] - u.pref) / u.pref;
                S += u.prefW * d * d * (u.growFree && d > 0 ? kGrowth : 1);
            }
            if (u.aspect && *u.aspect > 0) {
                const double c = u.stretched ? lc - (u.cross - u.crossOwn) : u.crossOwn;
                if (c > 0 && sz[x] > 0) {
                    const double ratio = row_ ? sz[x] / c : c / sz[x], d = (ratio - *u.aspect) / *u.aspect;
                    S += u.prefW * d * d;
                }
            }
        }
    }
    // the line's P: the place wishes of its items it does not meet, and its boundaries' costs of being kept or broken
    double placeTerm(const std::vector<size_t>& seq, const std::vector<Boundary>& bounds, size_t i, size_t j) const
    {
        double P = 0;
        for (size_t b = i; b < j; ++b)
            for (const size_t k : blocks_[seq[b]].items) {
                const Place& p = items_[k].place;
                if (b != i) P += p.lineStart;
                if (b != j - 1) P += p.lineEnd;
                if (!p.with.empty())
                    if (const auto f = idIndex_.find(p.with); f != idIndex_.end() && std::find(line_.begin(), line_.end(), f->second) == line_.end()) P += 1;
            }
        for (size_t b = i + 1; b < j; ++b) P += bounds[b - 1].costKept;
        if (j < seq.size()) P += bounds[j - 1].costBroken;
        return P;
    }

    // the terms of the whole arrangement: the area below or past its k lines of height units x step, the lines, the proportions
    int64_t wholeOf(size_t k, int64_t units) const
    {
        const Arrange& A = L_.arrange;
        const double aspect = A.targetAspect && *A.targetAspect > 0 ? *A.targetAspect : (cross_ > 0 ? main_ / cross_ : 0);
        const double h = (double)units * step_;
        const double below = h < cross_ ? (cross_ - h) * main_ : 2 * (h - cross_) * main_;
        double shape = 0;
        if (A.targetWeight != 0 && main_ > 0 && h > 0 && aspect > 0) {
            const double d = row_ ? std::log(main_ / h) - std::log(aspect) : std::log(h / main_) - std::log(aspect);
            shape = d * d;
        }
        return micro(A.fill * below / area_) + micro(A.lines * (double)(k - 1)) + micro(A.targetWeight * shape);
    }

    // the least-cost breaks of one order: the positions where lines start (after the first), and how many lines
    int64_t breaksOf(const std::vector<size_t>& seq, std::vector<size_t>& breaks, std::vector<size_t>& options, size_t& lineCount, int64_t limit)
    {
        const size_t n = seq.size();
        if (n == 0) {
            lineCount = 0;
            return 0;
        }
        const auto bounds = boundsOf(seq);
        used_ = 0;
        evalSpans(seq, bounds);
        const int64_t bound = boundOf(n, limit);
        // (states: at position j, k lines of total height h - each the least cost, and the line that reached it from its
        // parent state; equal costs go to the earlier breaks, then the earlier line options)
        nodes_.clear();
        nodes_.push_back({ 0, SIZE_MAX, 0, 0 });
        std::vector<States> at(n + 1);
        at[0][{ 0, 0 }] = 0;
        for (size_t i = 0; i < n; ++i)
            for (const auto& [key, node] : at[i]) relaxFrom(at, key, node, i, bound);
        size_t bestK = 0, bestNode = 0;
        const int64_t best = bestEnd(at[n], bestK, bestNode);
        lineCount = bestK;
        if (best < kNever) pathOf(nodes_[bestNode], breaks, options);
        return best;
    }
    // every line of blocks seq[i, j) evaluated into the pool, span_ its options' range there
    void evalSpans(const std::vector<size_t>& seq, const std::vector<Boundary>& bounds)
    {
        const size_t n = seq.size();
        span_.assign(n * (n + 1), { 0, 0 });
        for (size_t i = 0; i < n; ++i)
            for (size_t j = i + 1; j <= n; ++j) {
                const size_t first = used_;
                const Lines l = evalLines(seq, bounds, i, j);
                span_[i * (n + 1) + j] = { first, used_ };
                if (l == Lines::Wide) break;   // (a longer line fits no better: least sizes only grow)
            }
    }
    // (a bound: the earlier orders' best, and a greedy arrangement - each line as long as it can be, its first option;
    // with no negative weight, a state that costs more can lead to nothing better and is dropped)
    int64_t boundOf(size_t n, int64_t limit) const
    {
        const Arrange& A = L_.arrange;
        if (!(A.fill >= 0 && A.size >= 0 && A.order >= 0 && A.lines >= 0 && A.targetWeight >= 0 && A.info >= 0)) return kNever;
        int64_t bound = limit;
        size_t i = 0, k = 0;
        int64_t c = 0, units = 0;
        while (i < n) {
            size_t j = n;
            while (j > i && span_[i * (n + 1) + j].first == span_[i * (n + 1) + j].second) --j;
            if (j == i) break;
            const LineEval& e = pool_[span_[i * (n + 1) + j].first];
            units += (int64_t)std::nearbyint((e.lc + (k ? lineGap_ : 0)) / step_);
            c += e.cost;
            ++k;
            i = j;
        }
        if (i == n) bound = std::min(bound, c + wholeOf(k, units));
        return bound;
    }
    // the states that each line from i, in each of its options, reaches from state `node` at `key` (at: the states by
    // position) - each kept where it is the least cost, or as cheap with the earlier breaks
    void relaxFrom(std::vector<States>& at, const Key& key, size_t node, size_t i, int64_t bound)
    {
        const size_t n = at.size() - 1;
        for (size_t j = i + 1; j <= n; ++j) {
            const auto [b, e] = span_[i * (n + 1) + j];
            for (size_t o = b; o < e; ++o) {
                const LineEval& line = pool_[o];
                const int64_t h = key.second + (int64_t)std::nearbyint((line.lc + (key.first ? lineGap_ : 0)) / step_);
                const Node cand{ nodes_[node].cost + line.cost, node, i, o - b };
                if (cand.cost > bound) continue;
                auto [slot, fresh] = at[j].try_emplace(Key{ key.first + 1, h }, nodes_.size());
                if (fresh) {
                    nodes_.push_back(cand);
                    continue;
                }
                const Node& was = nodes_[slot->second];
                if (cand.cost < was.cost || (cand.cost == was.cost && earlier(cand, was))) {
                    nodes_.push_back(cand);
                    slot->second = nodes_.size() - 1;
                }
            }
        }
    }
    // the cheapest end state with the whole's terms, its lines and node; equal costs go to fewer lines, then the earlier breaks
    int64_t bestEnd(const States& ends, size_t& bestK, size_t& bestNode) const
    {
        int64_t best = kNever;
        for (const auto& [key, node] : ends) {
            const Node& st = nodes_[node];
            const int64_t total = st.cost + wholeOf(key.first, key.second);
            if (total < best || (total == best && (key.first < bestK || (key.first == bestK && earlier(st, nodes_[bestNode]))))) {
                best = total;
                bestK = key.first;
                bestNode = node;
            }
        }
        return best;
    }

    std::vector<Boundary> boundsOf(const std::vector<size_t>& seq) const
    {
        std::vector<Boundary> bounds(seq.empty() ? 0 : seq.size() - 1);
        for (size_t b = 0; b + 1 < seq.size(); ++b) bounds[b] = boundary(seq[b], seq[b + 1]);
        return bounds;
    }
    void lineOf(const std::vector<size_t>& seq, size_t i, size_t j)
    {
        line_.clear();
        for (size_t b = i; b < j; ++b)
            for (const size_t k : blocks_[seq[b]].items) line_.push_back(k);
    }
    // each line's variants, from the options the search took
    void choicesOf(const std::vector<size_t>& seq, const std::vector<size_t>& breaks, const std::vector<size_t>& options, std::vector<std::vector<int>>& choices)
    {
        const auto bounds = boundsOf(seq);
        const auto starts = startsOf(breaks, seq.size());
        choices.clear();
        for (size_t l = 0; l + 1 < starts.size(); ++l) {
            used_ = 0;
            evalLines(seq, bounds, starts[l], starts[l + 1]);
            choices.push_back(pool_[options[l]].choice);
        }
    }
    // the held arrangement in this search's terms, if it can stand: an order of the search's, lines that fit and break where
    // they may, each item's presentation among its variants; and its cost
    bool heldOf(const std::vector<std::pair<std::vector<size_t>, size_t>>& orders, std::vector<size_t>& seq, std::vector<size_t>& breaks, std::vector<std::vector<int>>& choices, int64_t& cost)
    {
        const Arranged& h = *held_;
        if (h.lines.empty() || h.shown.size() != items_.size()) return false;
        seq.clear();
        breaks.clear();
        choices.clear();
        if (!heldBlocks(seq, breaks)) return false;
        const auto o = std::find_if(orders.begin(), orders.end(), [&](const auto& x) { return x.first == seq; });
        if (o == orders.end()) return false;
        const auto bounds = boundsOf(seq);
        const auto starts = startsOf(breaks, seq.size());
        cost = micro(L_.arrange.order * 0.05 * (double)o->second);
        int64_t units = 0;
        for (size_t l = 0; l + 1 < starts.size(); ++l) {
            const size_t i = starts[l], j = starts[l + 1];
            if (breakBlocked(seq, bounds, i, j)) return false;
            lineOf(seq, i, j);
            std::vector<int> choice(line_.size());
            if (!heldChoice(choice)) return false;
            used_ = 0;
            evalWith(seq, bounds, i, j, choice);
            if (used_ == 0 || pool_[0].length > main_) return false;
            cost += pool_[0].cost;
            units += (int64_t)std::nearbyint((pool_[0].lc + (l ? lineGap_ : 0)) / step_);
            choices.push_back(std::move(choice));
        }
        cost += wholeOf(starts.size() - 1, units);
        return true;
    }
    // the held lines as this search's blocks in order, and where they break; false unless they hold every item, each
    // block whole
    bool heldBlocks(std::vector<size_t>& seq, std::vector<size_t>& breaks) const
    {
        std::vector<size_t> flat;
        for (const auto& line : held_->lines) {
            if (!seq.empty()) breaks.push_back(seq.size());
            for (size_t x = 0; x < line.size(); ++x) {
                const size_t k = line[x];
                if (k >= items_.size()) return false;
                flat.push_back(k);
                if (x == 0 || blockOf_[line[x - 1]] != blockOf_[k]) seq.push_back(blockOf_[k]);
            }
        }
        std::vector<size_t> expect;
        for (const size_t b : seq) expect.insert(expect.end(), blocks_[b].items.begin(), blocks_[b].items.end());
        return expect == flat && flat.size() == items_.size();
    }
    // each of the line's items in the variant that shows the held presentation; false when one has none
    bool heldChoice(std::vector<int>& choice) const
    {
        for (size_t x = 0; x < line_.size(); ++x) {
            const auto& vs = variants_[line_[x]];
            int v = -1;
            for (size_t c = 0; c < vs.size(); ++c)
                if (vs[c].shown == held_->shown[line_[x]]) {
                    v = (int)c;
                    break;
                }
            if (v < 0) return false;
            choice[x] = v;
        }
        return true;
    }

    void layOut(const std::vector<size_t>& seq, const std::vector<size_t>& breaks, const std::vector<std::vector<int>>& choices, Arranged& out)
    {
        const auto bounds = boundsOf(seq);
        const auto starts = startsOf(breaks, seq.size());
        out.boxes.assign(items_.size(), Placed{ {}, 1 });
        out.shown.assign(items_.size(), -1);
        std::vector<Run> runs;
        std::vector<double> gaps;
        double lineAt = 0;
        for (size_t l = 0; l + 1 < starts.size(); ++l) {
            lineOf(seq, starts[l], starts[l + 1]);
            used_ = 0;
            evalWith(seq, bounds, starts[l], starts[l + 1], choices[l]);
            const LineEval e = pool_[0];
            const std::vector<size_t> members(line_);
            runs.clear();
            for (size_t x = 0; x < members.size(); ++x) {
                const Item& it = variants_[members[x]][(size_t)e.choice[x]];
                const Sides& m = it.margin;
                out.shown[members[x]] = it.shown;
                runs.push_back({ &it, row_ ? m[3] + m[1] : m[0] + m[2], row_ ? m[0] + m[2] : m[3] + m[1], e.sizes[x], it.flex, 0, kInf, e.sizes[x], 1, {} });
            }
            gaps.assign(runs.size(), gap_);
            if (!gaps.empty()) gaps.back() = 0;
            detail::placeLine(L_, row_, inner_, main_, e.lc, lineAt, runs.data(), runs.size(), gaps.data());
            for (size_t x = 0; x < members.size(); ++x) out.boxes[members[x]] = { runs[x].rect, 1 };
            out.lines.push_back(members);
            if (e.length > main_) out.fits = false;
            lineAt += e.lc + lineGap_;
        }
        out.height = std::max(0.0, lineAt - lineGap_);
        if (out.height > cross_) out.fits = false;
    }

    const Container& L_;
    const std::vector<Item>& items_;
    const Arranged* held_ = nullptr;   // (while the host resizes: the arrangement shown, in this search's item order)
    std::vector<std::vector<Item>> variants_;   // (per item: its presentations to choose from, or itself)
    std::vector<std::vector<Unit>> opts_;   // (each variant on the step)
    std::vector<std::vector<double>> infoCost_;   // (each variant's I, weighted by arrange.info)
    std::vector<double> heights_;
    std::vector<int> choice_;
    std::vector<Block> blocks_;
    std::vector<size_t> blockOf_;
    std::map<std::string, size_t> idIndex_;
    std::array<double, 4> inner_{};
    bool row_ = true;
    double step_ = 1, main_ = 0, cross_ = 0, gap_ = 0, lineGap_ = 0, area_ = 1;
    size_t evaluations_ = 0;
    struct Node {
        int64_t cost;
        size_t parent, start, option;
    };   // (a DP state: the line from start, its option)
    std::vector<LineEval> pool_;   // (line evaluations, reused: their vectors keep their room)
    size_t used_ = 0;
    std::vector<std::pair<size_t, size_t>> span_;   // (per line i..j: its options in the pool)
    std::vector<Node> nodes_;

    // a state's path: the breaks (line starts after 0) and each line's option, from the first line
    void pathOf(const Node& last, std::vector<size_t>& breaks, std::vector<size_t>& options) const
    {
        breaks.clear();
        options.clear();
        for (const Node* x = &last; x->parent != SIZE_MAX; x = &nodes_[x->parent]) {
            if (x->start > 0) breaks.push_back(x->start);
            options.push_back(x->option);
        }
        std::reverse(breaks.begin(), breaks.end());
        std::reverse(options.begin(), options.end());
    }
    // the tie-break between equal costs: the earlier breaks, then the earlier options
    bool earlier(const Node& a, const Node& b) const
    {
        std::vector<size_t> ba, oa, bb, ob;
        pathOf(a, ba, oa);
        pathOf(b, bb, ob);
        return ba != bb ? ba < bb : oa < ob;
    }
    std::vector<size_t> line_;
    std::vector<char> frozen_;
    std::vector<double> base_;
};
}

// The search, and what gives way when its best does not fit: compact presentations, then optional items, by importance
// ascending (none last), then the whole container scaled down to scaleFloor; past that it scrolls.
namespace {
Arranged restricted(const Arranged& h, const std::vector<size_t>& at);

// the presentations items start in: each its own shown one, -1 for the search to choose
std::vector<int> startingShown(const std::vector<Item>& items)
{
    std::vector<int> shown(items.size());
    for (size_t i = 0; i < items.size(); ++i) shown[i] = items[i].presentations.empty() ? -1 : items[i].shown;
    return shown;
}

// a flow's attempts and what gives way between them: each item's presentation, whether it is kept, and the counters
// every attempt carries on
struct Flow {
    const Container& L;
    double w, h;
    const std::vector<Item>& items;
    const Arranged* held;
    int level = 0;
    size_t evaluated = 0;   // (line evaluations over every attempt)
    size_t n = items.size();
    const Sides& pad = L.pad;
    bool row = L.dir == Dir::Auto ? detail::autoRow(L, w - pad[1] - pad[3], h - pad[0] - pad[2], items) : L.dir != Dir::Column;
    std::vector<int> shown = startingShown(items);
    std::vector<char> kept = std::vector<char>(n, 1);   // (0: an optional item given way)
    bool snapped = std::any_of(items.begin(), items.end(), [](const Item& it) { return !it.snaps.empty(); });
    std::vector<Item> work;   // (an attempt's items: those kept in the flow, in their presentations)
    std::vector<size_t> index;   // (each one's index in items)

    // the kept items laid out at scale k: the result over every item
    Arranged attempt(double k)
    {
        work.clear();
        index.clear();
        for (size_t i = 0; i < n; ++i)
            if (kept[i] && !items[i].outOfFlow()) {
                work.push_back(shown[i] >= 0 ? withPresentation(items[i], shown[i], row) : items[i]);
                index.push_back(i);
            }
        const Arranged held1 = held && std::abs(held->scale - k) < 1e-9 ? restricted(*held, index) : Arranged{};
        Arranged a = Search(L, w / k, h / k, work, held1.lines.empty() ? nullptr : &held1).run();
        return spread(a, k);
    }
    // an attempt's search result a over every item: its boxes (the snapped ones placed) scaled by k, its lines and
    // presentations by item index, and the counters
    Arranged spread(Arranged& a, double k)
    {
        Arranged out;
        out.boxes.assign(n, Placed{ {}, 0 });
        for (size_t j = 0; j < index.size(); ++j) out.boxes[index[j]] = a.boxes[j];
        if (snapped) {   // (snapped where it is laid out, then scaled with the rest)
            for (size_t i = 0; i < n; ++i)
                if (kept[i] && items[i].outOfFlow()) out.boxes[i].fade = 1;
            detail::snapBoxes(L, { pad[3], pad[0], w / k - pad[1] - pad[3], h / k - pad[0] - pad[2] }, items, out.boxes);
        }
        for (auto& b : out.boxes)
            for (auto& v : b.rect) v *= k;
        for (auto& line : a.lines) {
            for (size_t& x : line) x = index[x];
            out.lines.push_back(std::move(line));
        }
        out.cost = a.cost;
        out.orderIndex = a.orderIndex;
        out.ordersTried = a.ordersTried;
        out.lineEvaluations = evaluated += a.lineEvaluations;
        out.height = a.height;
        out.fits = a.fits;
        out.scale = k;
        out.level = level++;
        out.shown.assign(n, -1);
        for (size_t j = 0; j < index.size(); ++j) out.shown[index[j]] = a.shown.empty() ? -1 : a.shown[j];
        return out;
    }

    // (an attempt that cannot fit: its items' least areas, each in its smallest presentation, pass the inner box's - skipped)
    bool hopeless(double k) const
    {
        double need = 0;
        for (size_t i = 0; i < n; ++i) {
            if (!kept[i] || items[i].outOfFlow()) continue;
            Item v = sizingOf(items[i]);
            if (shown[i] >= 0) applyPresentation(v, items[i].presentations[(size_t)shown[i]], shown[i], row);
            if (shown[i] >= 0 || items[i].presentations.empty()) {
                need += leastArea(v);
                continue;
            }
            double least = std::numeric_limits<double>::infinity();
            for (size_t p = 0; p < items[i].presentations.size(); ++p) {
                applyPresentation(v, items[i].presentations[p], (int)p, row);
                least = std::min(least, leastArea(v));
            }
            need += least;
        }
        return need > (w / k - pad[1] - pad[3]) * (h / k - pad[0] - pad[2]);
    }
    double leastArea(const Item& v) const
    {
        const int a = row ? 0 : 1;
        return (v.min ? *v.min : v.basis ? *v.basis : v.size[a]) * v.size[1 - a];
    }

    // (groups of equal importance, ascending, those with none last; each a list of item indices in array order)
    template <class Wanted> std::vector<std::vector<size_t>> groups(Wanted&& wanted) const
    {
        std::vector<size_t> pick;
        for (size_t i = 0; i < n; ++i)
            if (kept[i] && wanted(i)) pick.push_back(i);
        const auto rank = [&](size_t i) { return items[i].importance ? *items[i].importance : std::numeric_limits<double>::infinity(); };
        std::stable_sort(pick.begin(), pick.end(), [&](size_t a, size_t b) { return rank(a) < rank(b); });
        std::vector<std::vector<size_t>> out;
        for (const size_t i : pick) {
            if (out.empty() || rank(out.back().front()) != rank(i)) out.emplace_back();
            out.back().push_back(i);
        }
        return out;
    }

    // r laid out at scale k unless that is hopeless: whether it fits
    bool fitsAt(double k, Arranged& r) { return !hopeless(k) && (r = attempt(k)).fits; }
    // compact presentations, a group at a time: whether one fits, r the last laid out
    bool compact(Arranged& r)
    {
        for (const auto& g : groups([&](size_t i) {
                 const int c = compactOf(items[i]);
                 return c >= 0 && shown[i] != c;
             })) {
            for (const size_t i : g) shown[i] = compactOf(items[i]);
            if (fitsAt(1, r)) return true;
        }
        return false;
    }
    // optional items given way, a group at a time: whether one fits, r the last laid out
    bool dropOptional(Arranged& r)
    {
        for (const auto& g : groups([&](size_t i) { return items[i].optional; })) {
            for (const size_t i : g) kept[i] = 0;
            if (fitsAt(1, r)) return true;
        }
        return false;
    }
    // the whole scaled down in steps of 2%, above scaleFloor: whether one fits, r the last laid out
    bool scaleDown(Arranged& r)
    {
        const double floor = L.arrange.scaleFloor;
        for (int i = 1; 1 - 0.02 * i > floor + 1e-9; ++i)
            if (fitsAt(1 - 0.02 * i, r)) return true;
        return false;
    }
};
}

static Arranged arrangeFlow(const Container& L, double w, double h, const std::vector<Item>& items, bool fallbacks = true, const Arranged* held = nullptr)
{
    Flow f{ L, w, h, items, held };
    Arranged r = f.attempt(1);
    if (r.fits || !fallbacks) return r;
    if (f.compact(r) || f.dropOptional(r) || f.scaleDown(r)) return r;
    return f.attempt(L.arrange.scaleFloor);
}

namespace {
// a held arrangement over the items at the positions `at` (its indices into the held one's): their lines and presentations
// by position in at; no lines when a line holds an item outside it
Arranged restricted(const Arranged& h, const std::vector<size_t>& at)
{
    Arranged r;
    r.scale = h.scale;
    r.placed = h.placed;
    std::vector<long> pos(h.shown.size(), -1);
    for (size_t j = 0; j < at.size(); ++j)
        if (at[j] < pos.size()) pos[at[j]] = (long)j;
    r.shown.assign(at.size(), -1);
    for (size_t j = 0; j < at.size(); ++j)
        if (at[j] < h.shown.size()) r.shown[j] = h.shown[at[j]];
    for (const auto& line : h.lines) {
        std::vector<size_t> l;
        for (const size_t k : line) {
            if (k >= pos.size() || pos[k] < 0) return Arranged{};
            l.push_back((size_t)pos[k]);
        }
        r.lines.push_back(std::move(l));
    }
    return r;
}
// a docked item's presentation: the one its candidate names, else the first (-1: none, its own sizes)
int presentationNamed(const Item& it, const std::string& id)
{
    for (size_t k = 0; k < it.presentations.size(); ++k)
        if (it.presentations[k].id == id) return (int)k;
    return it.presentations.empty() ? -1 : 0;
}
// the items that have placement candidates - those their pin and the orientation allow, cands[i] item i's
std::vector<size_t> placingOf(const Container& L, const std::vector<Item>& items, std::vector<std::vector<size_t>>& cands)
{
    std::vector<size_t> placing;
    for (size_t i = 0; i < items.size(); ++i) {
        const Item& it = items[i];
        for (size_t c = 0; c < it.placements.size(); ++c) {
            const Placement& p = it.placements[c];
            if (!it.placement.empty() && p.id != it.placement) continue;
            if (p.orientations && L.arrange.orientation && !(p.orientations & L.arrange.orientation)) continue;
            cands[i].push_back(c);
        }
        if (!cands[i].empty()) placing.push_back(i);
    }
    return placing;
}
// a docked item's size in its presentation pr: preferred, else least, else (or with none) its own
Pair dockedSize(const Item& it, const Presentation* pr) { return pr ? (pr->prefer ? *pr->prefer : pr->min ? *pr->min : Pair{ it.size[0], it.size[1] }) : Pair{ it.size[0], it.size[1] }; }
// a container as the flow inside the docked tracks lays out: without its pad
Container unpadded(const Container& L)
{
    Container c = L;
    c.pad = {};
    return c;
}

// one configuration as it is built: the box left inside the tracks taken so far, the items still in the flow, the result
struct Docking {
    double x, y, rw, rh;
    std::vector<Item> flow;
    std::vector<size_t> at;   // (each flow item's index)
    std::vector<int> placed;   // (per item: its candidate taken, -1 none)
    Arranged out;
    double extra = 0;   // (the docked terms, weighted)
};

// arrangeBoxes' configurations and the best of them so far
struct Placements {
    const Container& L;
    double w, h;
    const std::vector<Item>& items;
    const Arranged* held;
    const std::vector<size_t>& placing;
    const std::vector<std::vector<size_t>>& cands;
    size_t n = items.size();
    const Sides& pad = L.pad;
    double innerArea = std::max(1.0, (w - pad[1] - pad[3]) * (h - pad[0] - pad[2]));
    double absent = absentImportance(items);
    Container flowL = unpadded(L);
    std::vector<size_t> cheapest;
    size_t evaluated = 0;   // (line evaluations over every configuration)
    Arranged best;
    bool fitting = false;
    int64_t bestCost = kNever;

    // (one configuration: the docked items in their tracks, the rest arranged in what is left; its cost with the docked terms)
    Arranged configure(const std::vector<size_t>& choice, bool fallbacks, int64_t& cost, bool holding = false) const
    {
        Docking d{ pad[3], pad[0], w - pad[1] - pad[3], h - pad[0] - pad[2], {}, {}, std::vector<int>(n, -1), {}, 0 };
        d.out.boxes.assign(n, Placed{ {}, 0 });
        d.out.shown.assign(n, -1);
        for (size_t p = 0; p < placing.size(); ++p) {
            d.placed[placing[p]] = (int)cands[placing[p]][choice[p]];
            d.extra += L.arrange.order * 0.1 * items[placing[p]].placements[(size_t)d.placed[placing[p]]].rank;
        }
        for (size_t i = 0; i < n; ++i) {
            const Placement* c = d.placed[i] >= 0 ? &items[i].placements[(size_t)d.placed[i]] : nullptr;
            if (!c || c->edge == Placement::Edge::None) inFlow(d, i, c);
            else dock(d, i, *c);
        }
        const Arranged heldFlow = holding ? restricted(*held, d.at) : Arranged{};
        const Arranged f = arrangeFlow(flowL, std::max(0.0, d.rw), std::max(0.0, d.rh), d.flow, fallbacks, heldFlow.lines.empty() ? nullptr : &heldFlow);
        d.out.placed = d.placed;
        merge(d, f);
        cost = d.out.cost = f.cost + micro(d.extra);
        return std::move(d.out);
    }
    // (inline: in the flow, in its presentation when one is named)
    void inFlow(Docking& d, size_t i, const Placement* c) const
    {
        Item f = items[i];
        f.group.clear();
        if (c && !c->presentation.empty()) f.shown = presentationNamed(items[i], c->presentation);
        d.flow.push_back(std::move(f));
        d.at.push_back(i);
    }
    // docked: its track taken from the box left, along the edge its candidate names, and its terms
    void dock(Docking& d, size_t i, const Placement& c) const
    {
        const Item& it = items[i];
        const int k = presentationNamed(it, c.presentation);
        const bool across = c.edge == Placement::Edge::Top || c.edge == Placement::Edge::Bottom;   // (a track along x)
        const size_t a = across ? 0 : 1;   // (the axis along the edge)
        const Presentation* pr = k >= 0 ? &it.presentations[(size_t)k] : nullptr;
        const Pair size = dockedSize(it, pr);
        const double thick = size[1 - a], length = std::max(0.0, across ? d.rw : d.rh);
        const double lo = pr && pr->min ? (*pr->min)[a] : 0, hi = pr && pr->max ? (*pr->max)[a] : length;
        const double along = std::clamp(length, lo, std::max(lo, hi));
        track(d, i, c.edge, along, thick);
        d.out.shown[i] = k;
        d.extra += L.arrange.info * (1 + (it.importance ? *it.importance : absent)) * (1 - (pr ? pr->info : 1));
        d.extra += L.arrange.fill * std::max(0.0, length - along) * thick / innerArea;
        if (const double pref = size[a]; pref > 0) {   // (S: its length along the edge against its preferred one, growth as a flex item's)
            const double dl = (along - pref) / pref;
            d.extra += L.arrange.size * it.prefer.weight * dl * dl * (dl > 0 && it.flex > 0 ? kGrowth : 1);
        }
    }
    // item i's box, `along` x `thick`, in the track at `edge` of the box left, which loses the track and its gap
    void track(Docking& d, size_t i, Placement::Edge edge, double along, double thick) const
    {
        switch (edge) {
        case Placement::Edge::Top:
            d.out.boxes[i] = { { d.x, d.y, along, thick }, 1 };
            d.y += thick + L.rowGap;
            d.rh -= thick + L.rowGap;
            break;
        case Placement::Edge::Bottom:
            d.out.boxes[i] = { { d.x, d.y + d.rh - thick, along, thick }, 1 };
            d.rh -= thick + L.rowGap;
            break;
        case Placement::Edge::Left:
            d.out.boxes[i] = { { d.x, d.y, thick, along }, 1 };
            d.x += thick + L.colGap;
            d.rw -= thick + L.colGap;
            break;
        default:
            d.out.boxes[i] = { { d.x + d.rw - thick, d.y, thick, along }, 1 };
            d.rw -= thick + L.colGap;
            break;
        }
    }
    // the flow's result f in the configuration: its boxes moved into the box left, its lines by item index, its counters
    static void merge(Docking& d, const Arranged& f)
    {
        Arranged& out = d.out;
        for (size_t j = 0; j < d.at.size(); ++j) {
            const auto& r = f.boxes[j].rect;
            out.boxes[d.at[j]] = { { r[0] + d.x, r[1] + d.y, r[2], r[3] }, f.boxes[j].fade };
            out.shown[d.at[j]] = f.shown[j];
        }
        for (const auto& line : f.lines) {
            std::vector<size_t> l;
            for (const size_t k : line) l.push_back(d.at[k]);
            out.lines.push_back(std::move(l));
        }
        out.scale = f.scale;
        out.fits = f.fits;
        out.level = f.level;
        out.height = f.height;
        out.orderIndex = f.orderIndex;
        out.ordersTried = f.ordersTried;
        out.lineEvaluations = f.lineEvaluations;
    }

    // each configuration, at most arrange.placements, without fallbacks: best the cheapest that fits, else the cheapest
    void search()
    {
        std::vector<size_t> choice(placing.size(), 0);
        for (int taken = 0; taken < L.arrange.placements; ++taken) {
            int64_t cost = 0;
            Arranged out = configure(choice, false, cost);
            evaluated += out.lineEvaluations;
            if ((out.fits && (!fitting || cost < bestCost)) || (!out.fits && !fitting && cost < bestCost)) {
                fitting = out.fits;
                bestCost = cost;
                best = std::move(out);
                cheapest = choice;
            }
            // (the next configuration: the last item's candidate counts fastest)
            if (!nextCombination(choice, [&](size_t k) { return cands[placing[k]].size(); })) break;
        }
    }
    // (while the host resizes: the held configuration, its flow held too, while it costs no more than a line hold short)
    // whether it stands, laid out in out
    bool heldStands(Arranged& out)
    {
        if (!held || held->placed.size() != n) return false;
        std::vector<size_t> kept(placing.size());
        if (!heldChoice(kept)) return false;
        const double main = L.dir == Dir::Column ? h - pad[0] - pad[2] : w - pad[1] - pad[3];
        int64_t cost = 0;
        out = configure(kept, !fitting, cost, true);
        evaluated += out.lineEvaluations;
        out.lineEvaluations = evaluated;
        return (out.fits || !fitting) && cost <= bestCost + micro(L.arrange.fill * L.arrange.hold / std::max(1.0, main));
    }
    // the held configuration's candidates as this one's choices; false when one is no longer a candidate
    bool heldChoice(std::vector<size_t>& kept) const
    {
        bool same = true;
        for (size_t p = 0; p < placing.size() && same; ++p) {
            const auto c = std::find(cands[placing[p]].begin(), cands[placing[p]].end(), (size_t)held->placed[placing[p]]);
            same = held->placed[placing[p]] >= 0 && c != cands[placing[p]].end();
            if (same) kept[p] = (size_t)(c - cands[placing[p]].begin());
        }
        return same;
    }
    // the cheapest configuration that fits, else the cheapest laid out again with its fallbacks
    Arranged chosen()
    {
        if (fitting) {
            best.lineEvaluations = evaluated;
            return std::move(best);
        }
        int64_t cost = 0;
        Arranged out = configure(cheapest, true, cost);
        out.lineEvaluations += evaluated;
        return out;
    }
};
}

// Placements: each configuration of the items' candidates (lexicographic, the first such item the most significant, at
// most arrange.placements), the docked items in edge tracks taken from the inner box in item order, the rest arranged in
// what is left without fallbacks; the cheapest that fits, else the cheapest with its fallbacks
Arranged arrangeBoxes(const Container& L, double w, double h, const std::vector<Item>& items, const Arranged* held)
{
    std::vector<std::vector<size_t>> cands(items.size());
    const std::vector<size_t> placing = placingOf(L, items, cands);
    if (placing.empty()) return arrangeFlow(L, w, h, items, true, held);
    Placements p{ L, w, h, items, held, placing, cands };
    p.search();
    if (Arranged out; p.heldStands(out)) return out;
    return p.chosen();
}

}
