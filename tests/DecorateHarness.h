#pragma once
// The decorated multi-line input's tests' harness (Decorate_test.cpp, DecorateBoxes_test.cpp): a text area decorated and
// driven as a host drives it, every glyph 10 across.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "ConformanceCases.h"
#include "DecorateFixture.h"
#include <string>
#include <vector>

namespace ooidget_test::decorate {

using json = nlohmann::json;
using ooidget::Core;
inline const Core::Resolve none = [](const std::string&) -> const json* { return nullptr; };

// every glyph 10 across (its ink 1 to 9), a line's ascent and height its size: at the default 12, a line pitch of 16.2
struct Fixed final : ooidget::TextMeasure {
    void style(const json*) override {}
    void family(const std::string&) override {}
    Line line(float s, bool) override { return { s, s, s * .7f, 0 }; }
    Ink ink(std::wstring_view, float, bool) override { return { 1, 9, 10 }; }
};
constexpr float kPitch = 12 * 1.35f, kHeading = 24 * 1.35f;
constexpr int kReturn = 0x0D, kLeft = 0x25, kUp = 0x26, kRight = 0x27, kDown = 0x28, kEnd = 0x23, kHome = 0x24, kBackspace = 0x08;

// a text area w wide and h tall, its text "t" committed as typed, decorated by `decorate`
inline json area(const std::string& text, const std::string& decorate = ooidget_test::kDecorate, float w = 400, float h = 300)
{
    const json input = { { "text", true }, { "multiline", true }, { "live", true }, { "value", "s.t" }, { "commit", "({ t: v })" }, { "decorate", decorate }, { "contentHeight", "high" } };
    return { { "size", { w, h } },
             { "focusable", true },
             { "state", { { "t", text }, { "high", 0 }, { "ink", "#102030" } } },
             { "layers", json::array({ { { "runs", json::array({ { { "text", "s.t" } } }) }, { "box", { 0, 0, w, h } }, { "align", "left" }, { "input", input } } }) } };
}

struct Area {
    Fixed m;
    Core c;
    json def;
    ooidget::Rect box;
    double now = 0;
    std::string clip;
    explicit Area(json d) : def(std::move(d)), box{ 0, 0, def["size"][0].get<float>(), def["size"][1].get<float>() }
    {
        c.measure = &m;
        c.fillArea = true;
        c.retain = false;
        c.clipboardGet = [this] { return clip; };
        c.clipboardSet = [this](const std::string& s) { clip = s; };
        frame();
    }
    ooidget::Frame frame() { return c.frame(def, box, none, 1, 1, now += 16); }
    ooidget::RunsOp runs()
    {
        ooidget::RunsOp result;
        const ooidget::Frame f = frame();
        const auto scan = [&](const ooidget::DrawSegments& ss) {
            for (const auto& segment : ss)
                if (segment.ops)
                    for (const auto& op : *segment.ops)
                        if (const auto* r = std::get_if<ooidget::RunsOp>(&op.as)) result = *r;
        };
        for (const auto& node : f.roots) {
            if (node.body) scan(*node.body);
            scan(node.text);
        }
        return result;
    }
    // the runs op of the node's n-th runs layer
    ooidget::RunsOp runsAt(size_t n)
    {
        std::vector<ooidget::RunsOp> all;
        const ooidget::Frame f = frame();
        const auto scan = [&](const ooidget::DrawSegments& ss) {
            for (const auto& segment : ss)
                if (segment.ops)
                    for (const auto& op : *segment.ops)
                        if (const auto* r = std::get_if<ooidget::RunsOp>(&op.as)) all.push_back(*r);
        };
        for (const auto& node : f.roots) {
            if (node.body) scan(*node.body);
            scan(node.text);
        }
        return n < all.size() ? all[n] : ooidget::RunsOp{};
    }
    // the SVG drawings drawn (a decorated input's boxes), as their documents
    std::vector<std::string> drawings()
    {
        std::vector<std::string> out;
        const ooidget::Frame f = frame();
        const auto scan = [&](const ooidget::DrawSegments& ss) {
            for (const auto& segment : ss)
                if (segment.ops)
                    for (const auto& op : *segment.ops)
                        if (const auto* s = std::get_if<ooidget::SvgOp>(&op.as)) out.push_back(s->doc);
        };
        for (const auto& node : f.roots) {
            if (node.body) scan(*node.body);
            scan(node.text);
        }
        return out;
    }
    // the lines drawn, as their text, top to bottom
    std::vector<std::string> lines()
    {
        std::vector<std::string> out;
        float baseline = -1e9f;
        for (const auto& g : runs().glyphs) {
            if (g.baseline != baseline) out.emplace_back();
            baseline = g.baseline;
            out.back() += (char)g.ch;
        }
        return out;
    }
    void click(float x, float y)
    {
        now += 500;   // (a click of its own, not a double click)
        c.pointerDown(x, y, now);
        c.pointerUp(x, y, now += 1);
        frame();
    }
    void key(int vk, bool shift = false, bool ctrl = false)
    {
        c.key(vk, shift, ctrl, false, now += 1);
        frame();
    }
    void type(const std::string& t)
    {
        for (char ch : t) c.character((wchar_t)ch, now += 1);
        frame();
    }
    void command(const char* what)
    {
        c.editCommand(what, now += 1);
        frame();
    }
    std::string text() const { return c.state.value("t", std::string()); }
    // where the next character typed lands: typed, seen, undone
    std::string typedAt()
    {
        type("^");
        const std::string t = text();
        command("undo");
        return t;
    }
    int asked() const
    {
        const auto it = c.jsCalls.find("__inputDecorate");
        return it == c.jsCalls.end() ? 0 : it->second;
    }
};
// (a fill of this colour, in the order drawn)
inline std::vector<ooidget::Rect> fillsOf(const ooidget::RunsOp& r, uint32_t rgb)
{
    std::vector<ooidget::Rect> out;
    for (const auto& f : r.fills)
        if (f.rgb == rgb) out.push_back(f.r);
    return out;
}
}
