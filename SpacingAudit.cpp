#include "SpacingAudit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>

namespace ooidget {

namespace {

struct Box {
    std::string path, use;
    double x = 0, y = 0, w = 0, h = 0;
    double r() const { return x + w; }
    double b() const { return y + h; }
    double cy() const { return y + h / 2; }
};

std::string parentOf(const std::string& path)
{
    const size_t at = path.rfind('/');
    return at == std::string::npos ? std::string() : path.substr(0, at);
}

std::string number(double v)
{
    char s[32];
    std::snprintf(s, sizeof s, "%g", std::round(v * 10) / 10);
    return s;
}

// the boxes to measure, by path: those larger than half a unit either way
std::map<std::string, Box> boxesOf(const nlohmann::json& nodes)
{
    std::map<std::string, Box> boxes;
    for (const auto& [path, n] : nodes.items()) {
        const auto& r = n.at("r");
        Box b{ path, n.value("use", std::string()), r[0].get<double>(), r[1].get<double>(), r[2].get<double>(), r[3].get<double>() };
        if (b.w > .5 && b.h > .5) boxes[path] = b;
    }
    return boxes;
}

// each box's children among the boxes, by its path
std::map<std::string, std::vector<const Box*>> childrenOf(const std::map<std::string, Box>& boxes)
{
    std::map<std::string, std::vector<const Box*>> kids;
    for (const auto& [path, b] : boxes)
        if (const std::string p = parentOf(path); boxes.count(p)) kids[p].push_back(&b);
    return kids;
}

// (what fills its parent is its background or its one content: not a neighbour, no padding of its own)
std::vector<const Box*> contentOf(const Box& parent, const std::vector<const Box*>& list)
{
    std::vector<const Box*> items;
    for (const Box* k : list)
        if (!(std::abs(k->x - parent.x) < 1 && std::abs(k->y - parent.y) < 1 && std::abs(k->w - parent.w) < 1 && std::abs(k->h - parent.h) < 1)) items.push_back(k);
    return items;
}

// Rows: neighbours that share most of their height, in order across
std::vector<std::vector<const Box*>> rowsOf(const std::vector<const Box*>& items)
{
    std::vector<std::vector<const Box*>> rows;
    std::vector<const Box*> byX = items;
    std::sort(byX.begin(), byX.end(), [](const Box* a, const Box* b) { return a->x < b->x; });
    for (const Box* k : byX) {
        bool placed = false;
        for (auto& row : rows) {
            const Box* last = row.back();
            const double shared = std::min(last->b(), k->b()) - std::max(last->y, k->y);
            if (shared > .5 * std::min(last->h, k->h) && k->x >= last->r() - 1) {
                row.push_back(k);
                placed = true;
                break;
            }
        }
        if (!placed) rows.push_back({ k });
    }
    return rows;
}

// the checks, and what they found
struct Audit {
    const SpacingRules& rules;
    std::map<std::string, SpacingFinding> found;   // (findings keyed by what they say, one per component: its instances counted)

    bool onScale(double v) const
    {
        const double k = v / rules.step;
        return std::abs(k - std::round(k)) * rules.step <= rules.tolerance;
    }
    void note(std::string kind, std::string where, std::string detail, const std::string& example)
    {
        const std::string key = kind + "|" + where + "|" + detail;
        auto [it, fresh] = found.try_emplace(key, SpacingFinding{ std::move(kind), std::move(where), std::move(detail), 0, example });
        ++it->second.count;
    }

    // a row's gaps: each near one on the scale, and all of them alike
    void gaps(const std::string& container, const std::vector<const Box*>& row)
    {
        std::vector<double> measured;
        for (size_t i = 0; i + 1 < row.size(); ++i) {
            const double gap = row[i + 1]->x - row[i]->r();
            if (gap < -.5 || gap > rules.near) continue;
            measured.push_back(gap);
            if (gap > rules.tolerance && !onScale(gap))
                note("off-scale gap", container + ": " + row[i]->use + " | " + row[i + 1]->use, number(gap) + " (scale " + number(rules.step) + ")", row[i]->path);
        }
        if (measured.size() >= 2) {
            const auto [lo, hi] = std::minmax_element(measured.begin(), measured.end());
            if (*hi - *lo > rules.tolerance * 2) {
                std::ostringstream all;
                for (size_t i = 0; i < measured.size(); ++i) all << (i ? ", " : "") << number(measured[i]);
                note("uneven gaps", container + ": " + row.front()->use + " .. " + row.back()->use, all.str(), row.front()->path);
            }
        }
    }
    // (one centre line: unless they share their top or their foot, which is aligned too)
    void centres(const std::string& container, const std::vector<const Box*>& row)
    {
        for (size_t i = 0; i + 1 < row.size(); ++i) {
            const Box *a = row[i], *b = row[i + 1];
            const double dc = b->cy() - a->cy();
            if (std::abs(dc) > rules.centreSlack && std::abs(a->y - b->y) > rules.centreSlack && std::abs(a->b() - b->b()) > rules.centreSlack)
                note("off centre", container + ": " + a->use + " | " + b->use, number(dc) + " between their centres", a->path);
        }
    }
    // Padding: the nearest content to each side of the container - a panel's (a control's insides are its drawing);
    // content centred one way (as far from either side) is centred, whatever the distance
    void padding(const Box& parent, const std::string& path, const std::string& container, const std::vector<const Box*>& items)
    {
        if (parent.w < rules.panel || parent.h < rules.panel) return;
        double side[4] = { 1e9, 1e9, 1e9, 1e9 };   // (left, top, right, bottom)
        for (const Box* k : items) {
            side[0] = std::min(side[0], k->x - parent.x);
            side[1] = std::min(side[1], k->y - parent.y);
            side[2] = std::min(side[2], parent.r() - k->r());
            side[3] = std::min(side[3], parent.b() - k->b());
        }
        static const char* names[4] = { "left", "top", "right", "bottom" };
        const bool centred[4] = { std::abs(side[0] - side[2]) <= rules.tolerance * 2, std::abs(side[1] - side[3]) <= rules.tolerance * 2 };
        for (int s = 0; s < 4; ++s)
            if (!centred[s % 2] && side[s] > rules.tolerance && side[s] <= rules.near && !onScale(side[s])) note("off-scale padding", container, std::string(names[s]) + " " + number(side[s]), path);
        if (side[0] <= rules.near && side[2] <= rules.near && std::abs(side[0] - side[2]) > rules.tolerance * 2 && side[0] > rules.tolerance && side[2] > rules.tolerance)
            note("uneven padding", container, "left " + number(side[0]) + ", right " + number(side[2]), path);
    }
};

}   // namespace

std::vector<SpacingFinding> auditSpacing(const nlohmann::json& nodes, const SpacingRules& rules)
{
    const std::map<std::string, Box> boxes = boxesOf(nodes);
    Audit audit{ rules, {} };
    for (const auto& [path, list] : childrenOf(boxes)) {
        const Box& parent = boxes.at(path);
        const std::string container = parent.use.empty() ? std::string("(root)") : parent.use;
        const std::vector<const Box*> items = contentOf(parent, list);
        if (items.empty()) continue;
        for (const auto& row : rowsOf(items)) {
            if (row.size() < 2) continue;
            audit.gaps(container, row);
            audit.centres(container, row);
        }
        audit.padding(parent, path, container, items);
    }

    std::vector<SpacingFinding> out;
    for (auto& [key, f] : audit.found) out.push_back(std::move(f));
    std::stable_sort(out.begin(), out.end(), [](const SpacingFinding& a, const SpacingFinding& b) { return a.count > b.count; });
    return out;
}

nlohmann::json toJson(const std::vector<SpacingFinding>& findings)
{
    auto out = nlohmann::json::array();
    for (const auto& f : findings) out.push_back({ { "kind", f.kind }, { "where", f.where }, { "detail", f.detail }, { "count", f.count }, { "example", f.example } });
    return out;
}

}   // namespace ooidget
