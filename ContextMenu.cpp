#include "ContextMenu.h"
#include <algorithm>

namespace ooidget::menu {

namespace {
using json = nlohmann::json;

// its measures, in design units, at a label size of 13 (scaled with menu.size): the panel's inset, a row's height and
// its label's inset, the room between a label and its shortcut, a separator's height, the least width, a row's corners
constexpr float kInset = 5, kRow = 26, kLabelInset = 10, kGap = 32, kSeparator = 9, kMinWidth = 180, kRowRadius = 5, kBaseSize = 13;
// (a row of swatches: its height, each one's width, its dot's and the ring's round the active one)
constexpr float kSwatchRow = 30, kSwatch = 28, kDot = 16, kRing = 24;
constexpr float kDisabled = .4f;   // (a disabled item's labels: this faint)

std::string tokenText(const json& tokens, const char* name, const char* fallback)
{
    const auto it = tokens.find(name);
    return it != tokens.end() && it->is_string() && !it->get_ref<const std::string&>().empty() ? it->get<std::string>() : std::string(fallback);
}
float tokenNumber(const json& tokens, const char* name, float fallback)
{
    const auto it = tokens.find(name);
    return it != tokens.end() && it->is_number() && it->get<float>() > 0 ? it->get<float>() : fallback;
}
json rectLayer(float x, float y, float w, float h, float radius, json effects) { return { { "shape", "rect" }, { "box", { x, y, w, h } }, { "radius", radius }, { "effects", std::move(effects) } }; }
json fill(const std::string& colour) { return { { "type", "fill" }, { "color", colour } }; }
json edge(const std::string& colour) { return { { "type", "stroke" }, { "color", colour }, { "width", 1 } }; }
}

std::vector<Item> itemsOf(const json& list, const char* commandKey, bool selected)
{
    std::vector<Item> items;
    if (!list.is_array()) return items;
    for (const json& i : list) {
        if (!i.is_object()) continue;
        if (i.value("separator", false)) {
            items.push_back({ {}, {}, {}, false, true });
            continue;
        }
        const std::string label = i.value("label", std::string()), command = i.value(commandKey, std::string());
        if (label.empty() || command.empty()) continue;
        const auto swatch = i.find("swatch");
        const bool enabled = i.value("enabled", true) && (selected || !i.value("needsSelection", false));
        items.push_back({ label, i.value("shortcut", std::string()), command, enabled, false, swatch != i.end() && swatch->is_string() ? swatch->get<std::string>() : std::string() });
    }
    return items;
}

std::string shortcutLabel(char key, const std::string& platform) { return platform == "macos" || platform == "ios" ? "\xE2\x8C\x98" + std::string(1, key) : "Ctrl+" + std::string(1, key); }

Look lookOf(const json& tokens, bool dark)
{
    Look l;
    l.background = tokenText(tokens, "menu.background", dark ? "#2c2c2e" : "#ffffff");
    l.text = tokenText(tokens, "menu.text", dark ? "#f2f2f7" : "#1d1d1f");
    l.shortcut = tokenText(tokens, "menu.shortcut", dark ? "#98989d" : "#86868b");
    l.highlight = tokenText(tokens, "menu.highlight", dark ? "#3a3f4c" : "#e8f0fe");
    l.highlightBorder = tokenText(tokens, "menu.highlightBorder", dark ? "#5a7ab8" : "#a8c7fa");
    l.separator = tokenText(tokens, "menu.separator", dark ? "#48484a" : "#e3e3e6");
    l.shadow = tokenText(tokens, "menu.shadow", dark ? "#000000" : "#1d1d1f");
    l.radius = tokenNumber(tokens, "menu.radius", 8);
    l.size = tokenNumber(tokens, "menu.size", kBaseSize);
    return l;
}

void Menu::open(std::vector<Item> items, float x, float y, const Rect& area, float z, const Look& look, const Width& width, std::string from)
{
    items_ = std::move(items);
    look_ = look;
    z_ = z;
    from_ = std::move(from);
    active_ = -1;
    open_ = !items_.empty();
    place(look.size / kBaseSize, width);
    const float W = w_ * z, H = h_ * z;
    const float left = x + W > area.x + area.w ? x - W : x, top = y + H > area.y + area.h ? y - H : y;   // (flipped at the window's edges)
    box_ = { std::clamp(left, area.x, std::max(area.x, area.x + area.w - W)), std::clamp(top, area.y, std::max(area.y, area.y + area.h - H)), W, H };
}

void Menu::place(float k, const Width& width)
{
    w_ = kMinWidth * k;
    float h = kInset * k, left = 0;
    tops_.clear();
    lefts_.assign(items_.size(), 0);
    for (size_t i = 0; i < items_.size(); ++i) {
        const Item& it = items_[i];
        if (!it.swatch.empty()) {
            const bool first = !swatchAt((int)i - 1);
            if (first) left = (kInset + kLabelInset) * k;
            tops_.push_back(first ? h : tops_.back());
            if (first) h += kSwatchRow * k;
            lefts_[i] = left;
            left += kSwatch * k;
            w_ = std::max(w_, left + (kInset + kLabelInset) * k);
            continue;
        }
        tops_.push_back(h);
        h += (it.separator ? kSeparator : kRow) * k;
        if (!it.separator) w_ = std::max(w_, width(it.label, look_.size) + (it.shortcut.empty() ? 0 : kGap * k + width(it.shortcut, look_.size)) + 2 * (kInset + kLabelInset) * k);
    }
    h_ = h + kInset * k;
}

Rect Menu::cellOf(int i) const
{
    const float k = look_.size / kBaseSize;
    if (swatchAt(i)) return { lefts_[(size_t)i], tops_[(size_t)i], kSwatch * k, kSwatchRow * k };
    return { 0, tops_[(size_t)i], w_, (items_[(size_t)i].separator ? kSeparator : kRow) * k };
}

int Menu::rowAt(float x, float y) const
{
    if (!open_ || !box_.contains(x, y)) return -1;
    const float atX = (x - box_.x) / z_, atY = (y - box_.y) / z_;
    for (size_t i = 0; i < items_.size(); ++i)
        if (cellOf((int)i).contains(atX, atY)) return chosenAt((int)i) ? (int)i : -1;
    return -1;
}

std::optional<Rect> Menu::activeSwatch() const
{
    if (!open_ || !swatchAt(active_)) return std::nullopt;
    const Rect c = cellOf(active_);
    return Rect{ box_.x + c.x * z_, box_.y + c.y * z_, c.w * z_, c.h * z_ };
}

bool Menu::hover(float x, float y)
{
    const int was = active_;
    active_ = rowAt(x, y);
    return active_ != was;
}

bool Menu::step(int by)
{
    const int n = (int)items_.size();
    const int from = active_ < 0 ? (by > 0 ? -1 : n) : rowStart(active_);
    for (int k = 1; k <= n; ++k) {
        const int i = ((from + by * k) % n + n) % n;
        if (rowStart(i) != i) continue;   // (further along a row of swatches: its first item stood for it)
        if (const int stop = stopAt(i); stop >= 0) {
            active_ = stop;
            return true;
        }
    }
    return false;
}

int Menu::rowStart(int i) const
{
    while (swatchAt(i) && swatchAt(i - 1)) --i;
    return i;
}

int Menu::stopAt(int i) const
{
    if (!swatchAt(i)) return chosenAt(i) ? i : -1;
    while (swatchAt(i) && !chosenAt(i)) ++i;
    return swatchAt(i) ? i : -1;
}

bool Menu::along(int by)
{
    if (!swatchAt(active_)) return false;
    for (int i = active_ + by; swatchAt(i); i += by)
        if (chosenAt(i)) {
            active_ = i;
            break;
        }
    return true;
}

std::vector<Menu::Layer> Menu::layers() const
{
    const float k = look_.size / kBaseSize, h = box_.h / z_;
    std::vector<Layer> out;
    out.push_back({ rectLayer(0, 0, w_, h, look_.radius,
                              json::array({ { { "type", "dropShadow" }, { "x", 0 }, { "y", 6 * k }, { "blur", 24 * k }, { "color", look_.shadow }, { "opacity", .22 } },
                                            fill(look_.background),
                                            edge(look_.separator) })),
                    {} });
    for (size_t i = 0; i < items_.size(); ++i) {
        const Item& it = items_[i];
        const float top = tops_[i], inner = w_ - 2 * kInset * k;
        if (it.separator) {
            out.push_back({ rectLayer((kInset + kLabelInset) * k, top + (kSeparator * k - 1) / 2, inner - 2 * kLabelInset * k, 1, 0, json::array({ fill(look_.separator) })), {} });
            continue;
        }
        if (!it.swatch.empty()) {
            swatchLayers(i, out);
            continue;
        }
        if ((int)i == active_) out.push_back({ rectLayer(kInset * k, top, inner, kRow * k, kRowRadius * k, json::array({ fill(look_.highlight), edge(look_.highlightBorder) })), {} });
        const json text = {
            { "box", { (kInset + kLabelInset) * k, top, inner - 2 * kLabelInset * k, kRow * k } }, { "size", look_.size }, { "valign", "middle" }, { "opacity", it.enabled ? 1 : kDisabled }
        };
        json label = text, shortcut = text;
        label["color"] = look_.text;
        label["align"] = "left";
        out.push_back({ std::move(label), it.label });
        if (it.shortcut.empty()) continue;
        shortcut["color"] = look_.shortcut;
        shortcut["align"] = "right";
        out.push_back({ std::move(shortcut), it.shortcut });
    }
    return out;
}

void Menu::swatchLayers(size_t i, std::vector<Layer>& out) const
{
    const float k = look_.size / kBaseSize;
    const Rect c = cellOf((int)i);
    const auto circle = [&](float size, json effects) {
        const float d = size * k;
        out.push_back(
            { { { "shape", "ellipse" }, { "box", { c.x + (c.w - d) / 2, c.y + (c.h - d) / 2, d, d } }, { "opacity", items_[i].enabled ? 1 : kDisabled }, { "effects", std::move(effects) } }, {} });
    };
    if ((int)i == active_) circle(kRing, json::array({ edge(look_.text) }));
    // (its edge in the labels' faint colour: a pale swatch stands out of its panel)
    circle(kDot, json::array({ fill(items_[i].swatch), edge(look_.shortcut) }));
}

json Menu::toJson() const
{
    if (!open_) return nullptr;
    json items = json::array();
    for (const Item& i : items_) {
        items.push_back(i.separator ? json{ { "separator", true } } : json{ { "label", i.label }, { "shortcut", i.shortcut }, { "command", i.command }, { "enabled", i.enabled } });
        if (!i.swatch.empty()) items.back()["swatch"] = i.swatch;
    }
    return { { "items", std::move(items) }, { "active", active_ }, { "box", { box_.x, box_.y, box_.w, box_.h } } };
}

}
