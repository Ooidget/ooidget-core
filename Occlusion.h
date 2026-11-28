#pragma once
// Render-only visibility plan. It never edits the core's layout, input or focus tree.
// Unknown paint, host callbacks and compositing dependencies remain conservative.
#include "DrawList.h"
#include <algorithm>
#include <cmath>
#include <cctype>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace ooidget {
class OcclusionPlan {
    struct Clip {
        bool on = false;
        Rect r;
    };
    struct Bounds {
        bool known = true, external = false, painted = false;
        Rect r;
    };
    std::unordered_map<const DrawNode*, Bounds> bounds_;
    std::vector<Rect> covered_;
    std::unordered_set<const DrawNode*> protected_;
    float guard_ = 2;
    static bool positive(Rect r) { return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.w) && std::isfinite(r.h) && r.w > 0 && r.h > 0; }
    static Rect intersection(Rect a, Rect b)
    {
        const float x = std::max(a.x, b.x), y = std::max(a.y, b.y);
        return { x, y, std::max(0.f, std::min(a.x + a.w, b.x + b.w) - x), std::max(0.f, std::min(a.y + a.h, b.y + b.h) - y) };
    }
    static Rect joined(Rect a, Rect b)
    {
        const float x = std::min(a.x, b.x), y = std::min(a.y, b.y);
        return { x, y, std::max(a.x + a.w, b.x + b.w) - x, std::max(a.y + a.h, b.y + b.h) - y };
    }
    static Clip clipped(Clip c, Rect r) { return { true, c.on ? intersection(c.r, r) : r }; }
    static bool fillsOnly(const ShapeOp& s)
    {
        if (!s.effects.is_array() || s.effects.empty()) return false;
        for (const auto& e : s.effects)
            if (!e.is_object() || e.value("type", std::string()) != "fill" || e.contains("backdrop") || e.contains("field") || (e.contains("blend") && e["blend"] != "normal")) return false;
        return true;
    }
    static bool opaqueColour(const nlohmann::json& c)
    {
        if (!c.is_string()) return false;
        const auto s = c.get<std::string>();
        if (s.empty() || s[0] != '#') return false;
        for (size_t i = 1; i < s.size(); ++i)
            if (!std::isxdigit((unsigned char)s[i])) return false;
        return s.size() == 4 || s.size() == 7 || (s.size() == 5 && (s[4] == 'f' || s[4] == 'F')) || (s.size() == 9 && (s[7] == 'f' || s[7] == 'F') && (s[8] == 'f' || s[8] == 'F'));
    }
    // the outline has four points (closed by repeating its first point or not)
    static bool quadrilateral(const ShapeOp& s)
    {
        size_t n = s.outline.size() / 2;
        if (s.outline.size() % 2) return false;
        if (n == 5 && s.outline[0] == s.outline[8] && s.outline[1] == s.outline[9]) n = 4;
        return n == 4;
    }
    // the rectangle a quadrilateral outline traces, its edges along the axes and every corner one of its own; else none
    static std::optional<Rect> axisRect(const ShapeOp& s)
    {
        constexpr size_t n = 4;
        float x0 = s.outline[0], x1 = x0, y0 = s.outline[1], y1 = y0;
        for (size_t i = 1; i < n; ++i) {
            x0 = std::min(x0, s.outline[2 * i]);
            x1 = std::max(x1, s.outline[2 * i]);
            y0 = std::min(y0, s.outline[2 * i + 1]);
            y1 = std::max(y1, s.outline[2 * i + 1]);
        }
        const Rect r{ x0, y0, x1 - x0, y1 - y0 };
        if (!positive(r)) return {};
        unsigned corners = 0;
        for (size_t i = 0; i < n; ++i) {
            const float x = s.outline[2 * i], y = s.outline[2 * i + 1], nx = s.outline[2 * ((i + 1) % n)], ny = s.outline[2 * ((i + 1) % n) + 1];
            if ((x != x0 && x != x1) || (y != y0 && y != y1) || (x != nx && y != ny)) return {};
            corners |= 1u << ((x == x1 ? 1 : 0) + (y == y1 ? 2 : 0));
        }
        if (corners != 15) return {};
        return r;
    }
    // one of the shape's fills is of one opaque colour, painted normally
    static bool opaquePaint(const ShapeOp& s)
    {
        for (const auto& e : s.effects)
            if (!e.contains("linear") && !e.contains("radial") && !e.contains("conic") && e.value("opacity", 1.f) == 1 && (!e.contains("blend") || e["blend"] == "normal") && e.contains("color") &&
                opaqueColour(e["color"]))
                return true;
        return false;
    }
    // what a shape covers for certain: its outline's rectangle when it is one, filled opaquely; else none
    static std::optional<Rect> opaqueRect(const ShapeOp& s)
    {
        if (s.opacity != 1 || s.turn != 0 || !s.closed || !s.contours.empty() || !fillsOnly(s)) return {};
        if (!quadrilateral(s)) return {};
        const auto r = axisRect(s);
        if (!r || !opaquePaint(s)) return {};
        return r;
    }
    std::optional<Rect> opBounds(const DrawOp& op, Clip clip) const
    {
        std::optional<Rect> r;
        if (const auto* s = std::get_if<ShapeOp>(&op.as)) {
            if (s->clipped) clip = clipped(clip, s->clip);
            if (fillsOnly(*s) && s->turn == 0 && !s->outline.empty() && s->outline.size() % 2 == 0) {
                float x = s->outline[0], y = s->outline[1], xx = x, yy = y;
                for (size_t i = 2; i < s->outline.size(); i += 2) {
                    x = std::min(x, s->outline[i]);
                    y = std::min(y, s->outline[i + 1]);
                    xx = std::max(xx, s->outline[i]);
                    yy = std::max(yy, s->outline[i + 1]);
                }
                r = Rect{ x, y, xx - x, yy - y };
            }
        } else if (const auto* t = std::get_if<TextOp>(&op.as)) {
            if (t->clip) r = t->box;
        } else if (const auto* t = std::get_if<RunsOp>(&op.as)) {
            if (t->clip) r = t->clipBox;
        } else if (std::holds_alternative<ImageOp>(op.as)) r = op.rect;
        if (clip.on) return r ? intersection(*r, clip.r) : clip.r;
        return r;
    }
    void protect(const DrawNode& n)
    {
        if (!protected_.insert(&n).second) return;
        const auto ops = [&](const DrawSegments& list) {
            for (const auto& s : list)
                if (s.ops)
                    for (const auto& op : *s.ops)
                        if (const auto* g = std::get_if<GroupOp>(&op.as); g && g->node) protect(*g->node);
        };
        if (n.body) ops(*n.body);
        ops(n.text);
        for (const auto& k : n.kids) protect(k);
    }
    Bounds measure(const DrawNode& n, Clip clip)
    {
        Bounds b;
        const auto add = [&](std::optional<Rect> r) {
            if (!r) {
                b.known = false;
                return;
            }
            if (!positive(*r)) return;
            b.r = b.painted ? joined(b.r, *r) : *r;
            b.painted = true;
        };
        const auto ops = [&](const DrawSegments& segments) {
            for (const auto& seg : segments)
                if (seg.ops)
                    for (const auto& op : *seg.ops) {
                        b.external |= std::holds_alternative<HostOp>(op.as) || std::holds_alternative<GroupOp>(op.as);
                        if (const auto* g = std::get_if<GroupOp>(&op.as); g && g->node) protect(*g->node);
                        add(opBounds(op, clip));
                    }
        };
        if (n.body) ops(*n.body);
        ops(n.text);
        const Clip kids = n.clip ? clipped(clip, n.rect) : clip;
        for (const auto& child : n.kids) {
            const auto cb = measure(child, kids);
            b.known &= cb.known;
            b.external |= cb.external;
            if (cb.painted) add(cb.r);
        }
        bounds_[&n] = b;
        return b;
    }
    bool covered(Rect r) const
    {
        r = { r.x - guard_, r.y - guard_, r.w + 2 * guard_, r.h + 2 * guard_ };
        std::vector<Rect> left{ r };
        for (const auto c : covered_) {
            std::vector<Rect> next;
            for (const auto a : left) {
                const auto i = intersection(a, c);
                if (!positive(i)) {
                    next.push_back(a);
                    continue;
                }
                for (const Rect q :
                     { Rect{ a.x, a.y, a.w, i.y - a.y }, Rect{ a.x, i.y + i.h, a.w, a.y + a.h - i.y - i.h }, Rect{ a.x, i.y, i.x - a.x, i.h }, Rect{ i.x + i.w, i.y, a.x + a.w - i.x - i.w, i.h } })
                    if (positive(q)) next.push_back(q);
            }
            left = std::move(next);
            if (left.empty()) return true;
            if (left.size() > 128) return false;
        }
        return false;
    }
    // one op, painted after (above) what is still to visit: what it covers opaquely added to covered_, or covered_ cleared
    // when it may let what is under it show (a blend, or paint other than fills, text and images)
    void occlude(const DrawOp& op, Clip clip)
    {
        const auto* shape = std::get_if<ShapeOp>(&op.as);
        if (op.blend || (!shape && !std::holds_alternative<TextOp>(op.as) && !std::holds_alternative<RunsOp>(op.as) && !std::holds_alternative<ImageOp>(op.as)) || (shape && !fillsOnly(*shape))) {
            covered_.clear();
            return;
        }
        if (!shape) return;
        auto r = opaqueRect(*shape);
        if (!r) return;
        Clip limit = shape->clipped ? clipped(clip, shape->clip) : clip;
        if (limit.on) *r = intersection(*r, limit.r);
        *r = r->inset(guard_);
        if (positive(*r) && covered_.size() < 256) covered_.push_back(*r);
    }
    void segments(const DrawSegments& segs, Clip clip)
    {
        for (auto s = segs.rbegin(); s != segs.rend(); ++s)
            if (s->ops)
                for (auto i = s->ops->rbegin(); i != s->ops->rend(); ++i) occlude(*i, clip);
    }
    void visit(const DrawNode& n, Clip clip)
    {
        const auto& b = bounds_.at(&n);
        ++considered;
        if (b.known && !b.external && b.painted && !protected_.count(&n) && covered(b.r)) {
            hidden.insert(&n);
            return;
        }
        const bool boundary = n.opacity != 1 || n.blend || n.isolated || n.kidsGroup;
        if (boundary) {
            covered_.clear();
            return;
        }
        const Clip kids = n.clip ? clipped(clip, n.rect) : clip;
        for (auto i = n.kids.rbegin(); i != n.kids.rend(); ++i) visit(*i, kids);
        segments(n.text, clip);
        if (n.body) segments(*n.body, clip);
    }

public:
    std::unordered_set<const DrawNode*> hidden;
    size_t considered = 0;
    void build(const Frame& frame, float safetyMargin = 2)
    {
        hidden.clear();
        bounds_.clear();
        covered_.clear();
        protected_.clear();
        considered = 0;
        guard_ = std::isfinite(safetyMargin) && safetyMargin > 0 ? safetyMargin : 2;
        for (const auto& n : frame.roots) measure(n, {});
        for (auto i = frame.roots.rbegin(); i != frame.roots.rend(); ++i) visit(*i, {});
    }
};
}
