// The core's perf suite: whole pages driven frame by frame - laid out, evaluated into the draw list and written as the web's
// SVG changes (SvgWrite.h's diff, what the page applies) - with the work each frame does counted: subtrees built and kept,
// bodies planned, nodes evaluated, views, script calls and bytes, draw-list nodes and ops, SVG elements made, removed and
// records sent, allocations and bytes (CountingAlloc.h). Counters are deterministic: tools/perfgate.mjs holds them to
// tests/perf.baseline.json (worse fails, better is to be recorded). Wall times are recorded beside them, judged loosely.
// Stress cases hold long runs flat: no per-frame growth in work, held memory or the page's elements, and nothing held after
// teardown.
//   ooidget_core_perf.exe [tag]            OOIDGET_PERF_OUT=<results.json>  OOIDGET_PROFILE=1 (each phase's time too)
//   node tools/perfgate.mjs run|check|record|diff   (docs/perf.md)
#include "BenchPage.h"
#include "Bundle.h"
#include "CountingAlloc.h"
#include "Core.h"
#include "DecorateFixture.h"
#include "Layout.h"
#include "SvgWrite.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using json = nlohmann::json;
using namespace ooidget;
namespace fs = std::filesystem;

namespace {

const fs::path kData = fs::path(OOIDGET_CORE_SOURCE) / "tests" / "perf";
const bool kProfile = bench::env("OOIDGET_PROFILE") != nullptr;

json readJson(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), {});
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);
    return json::parse(text);
}

// what the run records, by bench: counters (exact, held by the ratchet), timings (ms, judged loosely), each phase's times (profile)
json& results()
{
    static json r = { { "counters", json::object() }, { "timings", json::object() }, { "profile", json::object() } };
    return r;
}
double rounded(double v) { return std::round(v * 1000) / 1000; }
void counter(const std::string& name, double v) { results()["counters"][name] = rounded(v); }
void timing(const std::string& name, double ms) { results()["timings"][name] = rounded(ms); }

struct ResultsWriter : Catch::EventListenerBase {
    using EventListenerBase::EventListenerBase;
    void testRunEnded(const Catch::TestRunStats&) override
    {
        const char* out = bench::env("OOIDGET_PERF_OUT");
        if (!out) return;
        json r = results();
        r["suite"] = "core";
        if (!kProfile) r.erase("profile");
        std::ofstream(out, std::ios::binary) << r.dump(1) << "\n";
    }
};

// the core with its phases' times readable (they are the diagnostics a profile shows)
struct ProbeCore : Core {
    json phases() const { return { { "build", parts_.build }, { "view", parts_.view }, { "shape", parts_.shape }, { "text", parts_.text }, { "svg", parts_.svg }, { "use", parts_.use } }; }
};

// a frame's work: every counter it moved, the draw list's size, what it wrote, what it allocated, how long each part took
struct Sample {
    json work = json::object();
    double drawNodes = 0, drawOps = 0, changeBytes = 0;
    SvgDiff::Work svg;
    counting_alloc::Counts alloc;
    double msFrame = 0, msLayout = 0, msEvaluate = 0, msWrite = 0;
    json phases;
};

void countList(const std::vector<DrawNode>& nodes, double& n, double& ops)
{
    for (const auto& d : nodes) {
        ++n;
        if (d.body)
            for (const auto& s : *d.body)
                if (s.ops) ops += (double)s.ops->size();
        for (const auto& s : d.text)
            if (s.ops) ops += (double)s.ops->size();
        countList(d.kids, n, ops);
    }
}

// A page of a bundle (Bundle.h, as the web's core reads it), drawn as the web draws it
struct Page {
    std::shared_ptr<Bundle> bundle;
    json root;
    std::unique_ptr<ProbeCore> core = std::make_unique<ProbeCore>();
    SvgWriter writer;
    SvgDiff diff{ "perf_" };
    float w = 0, h = 0;
    double now = 0;

    Page(json doc, const std::string& rootName, const json& patch = json::object(), bool bindAll = false) : bundle(std::make_shared<Bundle>(std::move(doc)))
    {
        json comp = bundle->components.at(rootName);
        if (bindAll) bench::bindThrough(comp["widget"], bundle->components, patch);   // (a whole page driven from its root's state, as an app drives it)
        else
            for (const auto& [k, v] : patch.items()) comp["widget"]["state"][k] = v;
        root = Core::runtimeWidget(comp, rootName, bundle->moduleOf(), bundle->moduleNames());
        const json size = root.value("size", json::array({ 1000, 700 }));
        w = size[0].get<float>();
        h = size[1].get<float>();
        core->tokens = bundle->tokensFor({}, json());
        core->styles = bundle->styles;
        core->behaviourOf = bundle->behaviourOf();
        core->joinContours = true;
        if (kProfile) core->clock = [] { return bench::ms(bench::Clock::time_point(), bench::Clock::now()); };
    }
    Core::Resolve resolver()
    {
        return [b = bundle.get()](const std::string& n) { return b->widget(n); };
    }
    Sample frame()
    {
        Sample s;
        now += 16;
        const json w0 = core->work();
        const SvgDiff::Work d0 = diff.work;
        const auto a0 = counting_alloc::now();
        const auto t0 = bench::Clock::now();
        core->layoutAt(root, { 0, 0, w, h }, resolver(), 1, 1, now);
        const auto t1 = bench::Clock::now();
        const Frame f = core->evaluate();
        const auto t2 = bench::Clock::now();
        const Rect b = core->bounds();
        const std::string changes = diff.update(f, b.x + b.w, b.y + b.h, writer);
        const auto t3 = bench::Clock::now();
        s.alloc = counting_alloc::since(a0);
        const json w1 = core->work();
        for (const auto& [k, v] : w1.items()) s.work[k] = v.get<double>() - w0[k].get<double>();
        countList(f.roots, s.drawNodes, s.drawOps);
        s.svg = { diff.work.made - d0.made, diff.work.removed - d0.removed, diff.work.records - d0.records, diff.work.live };
        s.changeBytes = (double)changes.size();
        s.msLayout = bench::ms(t0, t1);
        s.msEvaluate = bench::ms(t1, t2);
        s.msWrite = bench::ms(t2, t3);
        s.msFrame = bench::ms(t0, t3);
        if (kProfile) s.phases = core->phases();
        return s;
    }
    void warm(int n = 5)
    {
        for (int i = 0; i < n; ++i) frame();
    }
};

// the run's samples summed into its counters (per frame: the total over the frames, divided - deterministic) and its times (medians)
struct Run {
    std::vector<Sample> s;
    double perFrame(const std::function<double(const Sample&)>& f) const
    {
        double t = 0;
        for (const auto& x : s) t += f(x);
        return s.empty() ? 0 : t / (double)s.size();
    }
    double median(const std::function<double(const Sample&)>& f) const
    {
        std::vector<double> v;
        for (const auto& x : s) v.push_back(f(x));
        return bench::median(v);
    }
    void record(const std::string& name) const
    {
        for (const auto& [k, v] : s.front().work.items()) {
            const std::string key = k;
            counter(name + "." + key, perFrame([&](const Sample& x) { return x.work[key].get<double>(); }));
        }
        counter(name + ".drawNodes", perFrame([](const Sample& x) { return x.drawNodes; }));
        counter(name + ".drawOps", perFrame([](const Sample& x) { return x.drawOps; }));
        counter(name + ".svgMade", perFrame([](const Sample& x) { return (double)x.svg.made; }));
        counter(name + ".svgRemoved", perFrame([](const Sample& x) { return (double)x.svg.removed; }));
        counter(name + ".svgRecords", perFrame([](const Sample& x) { return (double)x.svg.records; }));
        counter(name + ".svgLive", (double)s.back().svg.live);
        counter(name + ".changeBytes", perFrame([](const Sample& x) { return x.changeBytes; }));
        counter(name + ".allocations", perFrame([](const Sample& x) { return (double)x.alloc.allocations; }));
        counter(name + ".allocBytes", perFrame([](const Sample& x) { return (double)x.alloc.bytes; }));
        timing(name + ".frame", median([](const Sample& x) { return x.msFrame; }));
        timing(name + ".layout", median([](const Sample& x) { return x.msLayout; }));
        timing(name + ".evaluate", median([](const Sample& x) { return x.msEvaluate; }));
        timing(name + ".svgWrite", median([](const Sample& x) { return x.msWrite; }));
        if (kProfile) {
            json p = json::object();
            for (const auto& [k, v] : s.front().phases.items()) {
                const std::string key = k;
                p[key] = rounded(median([&](const Sample& x) { return x.phases[key].get<double>(); }));
            }
            p["layout"] = rounded(median([](const Sample& x) { return x.msLayout; }));
            p["evaluate"] = rounded(median([](const Sample& x) { return x.msEvaluate; }));
            p["svgWrite"] = rounded(median([](const Sample& x) { return x.msWrite; }));
            results()["profile"][name] = p;
        }
    }
};
template <typename Each> Run drive(Page& p, int frames, Each&& each)
{
    Run r;
    for (int i = 0; i < frames; ++i) {
        each(i);
        r.s.push_back(p.frame());
    }
    return r;
}
Run still(Page& p, int frames = 120)
{
    return drive(p, frames, [](int) {});
}

// the pages: the website's knob and Acid test (tests/perf, tools/perf-fixtures.mjs)
Page knob() { return Page(readJson(kData / "knob.bundle.json"), "temp_control"); }
Page acid() { return Page(readJson(kData / "acid.bundle.json"), "acid"); }

// a knob dragged up and down: one sweep each way a turn of its value, 2 px a frame
void dragTurns(Page& p, int frames, int framesPerTurn)
{
    const float cx = p.w / 2, cy = p.h / 2;
    p.core->pointerMove(cx, cy, p.now);
    p.core->pointerDown(cx, cy, p.now);
    for (int i = 0; i < frames; ++i) {
        const int k = i % framesPerTurn, half = framesPerTurn / 2;
        const float y = cy + (k < half ? -(float)k : (float)(k - framesPerTurn)) * 2;
        p.core->pointerMove(cx, y, p.now);
        p.frame();
    }
    p.core->pointerUp(cx, cy, p.now);
}

}

CATCH_REGISTER_LISTENER(ResultsWriter)

TEST_CASE("perf: the knob still, and its value moving", "[perf]")
{
    Page p = knob();
    p.warm();
    const Run s = still(p);
    s.record("knob.still");
    CHECK(s.perFrame([](const Sample& x) { return x.work["built"].get<double>(); }) == 0);   // (nothing changed: nothing built,
    CHECK(s.perFrame([](const Sample& x) { return (double)x.svg.records; }) == 0);   // nothing written to the page)
    drive(p, 120, [&](int i) { p.core->state["volume"] = (i % 100) / 100.0; }).record("knob.moving");
}

TEST_CASE("perf: the Acid test still", "[perf]")
{
    Page p = acid();
    p.warm();
    const Run s = still(p);
    s.record("acid.still");
    CHECK(s.perFrame([](const Sample& x) { return (double)x.svg.records; }) == 0);
}

// The knob rotated many turns by its drag: the work of a turn the same at the end as at the start, the page's elements and
// the memory held no more. The website's knob grows sluggish after rotating: if anything grows a frame, this finds it
TEST_CASE("stress: the knob rotated 40 turns - its work, its page and its memory stay flat", "[perf][stress]")
{
    Page p = knob();
    p.warm();
    const int turn = 100;
    dragTurns(p, turn * 4, turn);   // (settled: caches filled by the first turns)
    const auto a0 = counting_alloc::now();
    const long long live0 = p.diff.work.live;
    const auto turnWork = [&] {
        const json a = p.core->work();
        dragTurns(p, turn, turn);
        const json b = p.core->work();
        json d;
        for (const auto& [k, v] : b.items()) d[k] = v.get<double>() - a[k].get<double>();
        return d;
    };
    const json first = turnWork();
    dragTurns(p, turn * 9, turn);
    const auto mid = counting_alloc::since(a0);
    dragTurns(p, turn * 29, turn);
    const auto held = counting_alloc::since(a0);   // (before the last turn's counts are made: they are held while compared)
    const json last = turnWork();
    counter("knob.rotate.heldGrowth", (double)(held.liveBytes - mid.liveBytes));
    counter("knob.rotate.heldBlocksGrowth", (double)(held.liveBlocks - mid.liveBlocks));
    counter("knob.rotate.svgLiveGrowth", (double)(p.diff.work.live - live0));
    for (const auto& [k, v] : first.items()) {   // (the script's bytes within 1%: its arguments carry the clock, a digit longer as it runs)
        counter("knob.rotate.turn." + k, v.get<double>());
        if (k == "jsBytes") CHECK(std::abs(last[k].get<double>() - v.get<double>()) <= v.get<double>() * .01);
        else CHECK(last[k] == v);
    }
    CHECK(p.diff.work.live == live0);
    // (nothing kept a frame: 30 turns more hold what 10 did - give or take a container's growth, a block or two once)
    CHECK(held.liveBlocks - mid.liveBlocks <= 4);
    CHECK(held.liveBytes - mid.liveBytes <= 16 * 1024);
}

// Pages made big on purpose: deep nesting, many parts, a huge token set - each still costs nothing, each frame's cost recorded
TEST_CASE("stress: 64 levels deep, 400 parts, 6000 tokens", "[perf][stress]")
{
    const json fill = json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#2a2e33" } } }) } } });
    {   // deep: each level a component holding the next
        json comps = json::object();
        for (int i = 0; i < 64; ++i) {
            json wdg = { { "size", { 400 - i * 4, 400 - i * 4 } }, { "state", { { "v", 0 } } }, { "layers", fill } };
            if (i < 63) wdg["children"] = json::array({ { { "use", "n" + std::to_string(i + 1) }, { "bind", { { "v", "v" } } } } });
            comps["n" + std::to_string(i)] = { { "widget", wdg } };
        }
        Page p(json{ { "components", comps } }, "n0");
        p.warm();
        still(p).record("deep.still");
        drive(p, 60, [&](int i) { p.core->state["v"] = i; }).record("deep.moving");
    }
    {   // many: one root, 400 parts in a row
        json kids = json::array();
        for (int i = 0; i < 400; ++i) kids.push_back({ { "use", "cell" }, { "flex", 1 } });
        const json comps = { { "page", { { "widget", { { "size", { 1600, 200 } }, { "layout", { { "dir", "row" } } }, { "layers", fill }, { "children", kids } } } } },
                             { "cell", { { "widget", { { "size", { 4, 200 } }, { "layers", fill } } } } } };
        Page p(json{ { "components", comps } }, "page");
        p.warm();
        const Run s = still(p);
        s.record("many.still");
        CHECK(s.perFrame([](const Sample& x) { return (double)x.svg.records; }) == 0);
    }
    {   // tokens: 5000 values, 1000 aliases of them, a component reading a few
        json set = json::object();
        for (int i = 0; i < 5000; ++i) {
            char hex[8];
            std::snprintf(hex, sizeof hex, "#%06x", (i * 2654435761u) & 0xffffff);
            set["c" + std::to_string(i)] = { { "$type", "color" }, { "$value", hex } };
        }
        for (int i = 0; i < 1000; ++i) set["a" + std::to_string(i)] = { { "$type", "color" }, { "$value", "{c" + std::to_string(i * 5) + "}" } };
        const json layers = json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "color", "{a42}" } } }) } } });
        const json comps = { { "swatch", { { "widget", { { "size", { 200, 200 } }, { "layers", layers } } } } } };
        const auto t0 = bench::Clock::now();
        Page p(json{ { "components", comps }, { "tokenFile", { { "big", set } } } }, "swatch");
        timing("tokens.resolve", bench::ms(t0, bench::Clock::now()));
        p.warm();
        still(p).record("tokens.still");
    }
}

// Built and dropped: once to fill what lives for the program (interned names, compiled sources), then again - after which
// nothing of it is held
TEST_CASE("stress: a page built, drawn and dropped holds nothing after", "[perf][stress]")
{
    const auto cycle = [] {
        Page p = knob();
        p.warm(30);
    };
    cycle();
    const auto a0 = counting_alloc::now();
    for (int i = 0; i < 3; ++i) cycle();
    const auto held = counting_alloc::since(a0);
    counter("teardown.heldBytes", (double)held.liveBytes);
    counter("teardown.heldBlocks", (double)held.liveBlocks);
    CHECK(held.liveBlocks <= 0);
}

namespace {
// (a chapter of about 50 KB: paragraphs of words, each a few hundred characters - as the app's chapters are)
std::string chapterText()
{
    static const char* words[] = { "the", "light", "came", "slowly", "over", "a", "harbour", "where", "nothing", "moved", "and", "she", "waited", "for", "morning" };
    std::string t;
    for (int p = 0; t.size() < 50000; ++p) {
        if (p) t += "\n";
        for (int w = 0; w < 90; ++w) t += std::string(w ? " " : "") + words[(p * 7 + w * 3) % 15];
    }
    return t;
}

// (a chapter as Markdown: headings, paragraphs with emphasis and code, lists and fenced code, as decorate reads them)
std::string markdownChapterText()
{
    static const char* words[] = { "the", "light", "came", "slowly", "over", "a", "harbour", "where", "nothing", "moved", "and", "she", "waited", "for", "morning" };
    std::string t;
    for (int p = 0; t.size() < 50000; ++p) {
        if (p) t += "\n";
        if (p % 12 == 0) t += "## A harbour at morning\n";
        if (p % 7 == 3) t += "```\nlet light = 1\n\nwait(light)\n```\n";
        if (p % 5 == 2) t += "- a list item with `code`\n- another item\n";
        for (int w = 0; w < 90; ++w) {
            const std::string word = words[(p * 7 + w * 3) % 15];
            t += std::string(w ? " " : "") + (w % 23 == 11 ? "**" + word + "**" : w % 31 == 17 ? "`" + word + "`" : word);
        }
    }
    return t;
}

// A chapter edited as markdown_area edits it: a multi-line input committed as typed, its view scrolled and its
// height written for its scrollbar - decorated by `decorate` when it names one. Each keystroke - the key and the frame
// after it - timed, its allocations counted, and the glyphs measured for it: one paragraph's, not the chapter's
struct Counting final : TextMeasure {
    size_t inks = 0;
    void style(const json*) override {}
    void family(const std::string&) override {}
    Line line(float s, bool) override { return { s * .8f, s * 1.2f, s * .7f, s * .3f }; }
    Ink ink(std::wstring_view, float s, bool) override { return ++inks, Ink{ 0, s * .5f, s * .5f }; }
};

// (the page of a chapter edited: a multi-line input, decorated by `decorate` when it names one)
json chapterPage(const std::string& text, const char* decorate)
{
    json input = { { "text", true }, { "multiline", true }, { "live", true }, { "value", "s.text" }, { "commit", "({ text: v })" }, { "scroll", "top" }, { "contentHeight", "textH" } };
    if (decorate) input["decorate"] = decorate;
    const json layer = { { "runs", json::array({ { { "text", "s.text" } } }) }, { "box", { 20, 0, 720, 600 } }, { "size", 17 }, { "align", "left" }, { "input", input } };
    const json widget = { { "size", { 760, 600 } }, { "focusable", true }, { "state", { { "text", text }, { "top", 0 }, { "textH", 0 } } }, { "layers", json::array({ layer }) } };
    return { { "components", { { "chapter", { { "widget", widget } } } } } };
}

void typeChapter(const std::string& name, const std::string& text, const char* decorate)
{
    Counting m;
    Page p(chapterPage(text, decorate), "chapter");
    p.core->measure = &m;
    const Sample first = p.frame();
    timing(name + ".first.frame", first.msFrame);
    counter(name + ".first.glyphsMeasured", (double)m.inks);
    p.warm();
    p.core->pointerDown(380, 300, p.now);
    p.core->pointerUp(380, 300, p.now);
    p.warm(2);
    REQUIRE(p.core->editing());
    std::vector<double> ms, keyMs, keyAllocations, allocations, bytes, measured, asked;
    Run frames;
    for (int i = 0; i < 120; ++i) {
        const size_t inks = m.inks;
        const int calls = p.core->jsCalls["__inputDecorate"];
        const auto a0 = counting_alloc::now();
        const auto t0 = bench::Clock::now();
        if (i % 40 == 39) p.core->key(0x0D, false, false, false, p.now);   // (now and then a new paragraph)
        else p.core->character((wchar_t)(L'a' + i % 26), p.now);
        keyMs.push_back(bench::ms(t0, bench::Clock::now()));
        keyAllocations.push_back((double)counting_alloc::since(a0).allocations);
        frames.s.push_back(p.frame());
        ms.push_back(bench::ms(t0, bench::Clock::now()));
        const auto a = counting_alloc::since(a0);
        allocations.push_back((double)a.allocations);
        bytes.push_back((double)a.bytes);
        measured.push_back((double)(m.inks - inks));
        asked.push_back((double)(p.core->jsCalls["__inputDecorate"] - calls));
    }
    CHECK(p.core->error == "");
    if (decorate) counter(name + ".keystroke.paragraphsDecorated", bench::median(asked));
    frames.record(name + ".typing");   // (the frames alone: laid out, evaluated, written as the page's SVG)
    timing(name + ".keystroke", bench::median(ms));
    timing(name + ".keystroke.key", bench::median(keyMs));
    counter(name + ".keystroke.key.allocations", bench::median(keyAllocations));
    counter(name + ".keystroke.allocations", bench::median(allocations));
    counter(name + ".keystroke.allocBytes", bench::median(bytes));
    counter(name + ".keystroke.glyphsMeasured", bench::median(measured));
    CHECK(p.core->state["text"].get<std::string>().size() > 50000);
    CHECK(bench::median(measured) < 1000);   // (the paragraph typed into, some 600 glyphs - not the chapter's 50000)
}
}

namespace {
// (the Markdown chapter after an empty line, each line its own - numbered - so that no two share a decoration)
std::string numberedChapterText()
{
    std::string t, chapter = markdownChapterText();
    int line = 0;
    for (size_t from = 0; from < chapter.size(); ++line) {
        const size_t end = std::min(chapter.find('\n', from), chapter.size());
        t += "\n" + chapter.substr(from, end - from) + " " + std::to_string(line);
        from = end + 1;
    }
    return t;
}

// (a key, and the frames until no paragraph is asked for any more: the key's own frame, the slowest after it, how many
// frames carried the change on and how many paragraphs they all asked for)
void fenceKey(const std::string& name, Page& p, const std::function<void()>& key)
{
    const auto asked = [&] { return p.core->jsCalls["__inputDecorate"]; };
    const int before = asked();
    const auto t0 = bench::Clock::now();
    key();
    p.frame();
    timing(name + ".keystroke", bench::ms(t0, bench::Clock::now()));
    double slowest = 0;
    int frames = 0;
    for (int last = before; asked() != last && frames < 100; ++frames) {
        last = asked();
        const auto t = bench::Clock::now();
        p.frame();
        slowest = std::max(slowest, bench::ms(t, bench::Clock::now()));
    }
    timing(name + ".slowestFrameAfter", slowest);
    counter(name + ".frames", (double)frames);
    counter(name + ".paragraphsDecorated", (double)(asked() - before));
}
}

// A code fence opened and closed at the top of a decorated chapter: every paragraph below gets another state. The first
// opening is carried down over frames, a bounded number of paragraphs asked at each; closing it, and opening it again,
// find the decorations of the state before
TEST_CASE("perf: a fence opened and closed at the top of a decorated 50 KB chapter", "[perf][multiline][decorate]")
{
    Counting m;
    Page p(chapterPage(numberedChapterText(), ooidget_test::kDecorate), "chapter");
    p.core->measure = &m;
    p.frame();
    p.warm();
    p.core->pointerDown(700, 8, p.now);   // (the empty first line)
    p.core->pointerUp(700, 8, p.now);
    p.warm(2);
    REQUIRE(p.core->editing());
    p.core->character(L'`', p.now);
    p.warm(2);
    fenceKey("chapter.fence.before", p, [&] { p.core->character(L'`', p.now); });   // (a key that changes no state: the control)
    p.warm(2);
    fenceKey("chapter.fence.open", p, [&] { p.core->character(L'`', p.now); });
    fenceKey("chapter.fence.close", p, [&] { p.core->key(0x08, false, false, false, p.now); });
    fenceKey("chapter.fence.reopen", p, [&] { p.core->character(L'`', p.now); });
    fenceKey("chapter.fence.letter", p, [&] { p.core->character(L'x', p.now); });
    CHECK(p.core->error == "");
}

TEST_CASE("perf: a 50 KB chapter typed into", "[perf][multiline]") { typeChapter("chapter", chapterText(), nullptr); }

TEST_CASE("perf: a decorated 50 KB Markdown chapter typed into", "[perf][multiline][decorate]") { typeChapter("chapter.decorated", markdownChapterText(), ooidget_test::kDecorate); }

namespace {
// (a proportional face's advances, roughly, at 17 units: letters 6 to 11, a space 4.5 - every unit counted)
struct Proportional {
    size_t measured = 0;
    typeset::Measure measure()
    {
        return [this](uint32_t, wchar_t ch) {
            ++measured;
            const float a = ch == L' ' ? 4.5f : 6 + (float)((unsigned)ch * 7 % 6);
            return typeset::Ink{ 0, a, a };
        };
    }
};
// (the median time of n calls of f, ms)
template <class F> double medianMs(int n, F&& f)
{
    std::vector<double> ms;
    for (int i = 0; i < n; ++i) {
        const auto t0 = bench::Clock::now();
        f();
        ms.push_back(bench::ms(t0, bench::Clock::now()));
    }
    return bench::median(ms);
}
}

// The chapter as a reader lays it out (TextLayout.h): prepared once - every unit measured once -, then laid out at three
// widths, greedily and optimally (Knuth-Plass), justified; a resize only lays out, measuring nothing. And one paragraph
// of 10 000 words, optimal: the active-node search stays near linear
TEST_CASE("perf: a 50 KB chapter prepared, and laid out as paragraphs at several widths", "[perf][paragraph]")
{
    const std::string chapter = chapterText();
    Proportional m;
    typeset::Prepared p;
    timing("paragraph.prepare", medianMs(1, [&] { p.prepare({ { chapter, { 1 } } }, m.measure()); }));
    counter("paragraph.prepare.unitsMeasured", (double)m.measured);
    typeset::Options greedy, optimal;
    greedy.justify = optimal.justify = true;
    optimal.breaking = typeset::Breaking::Optimal;
    const size_t measured = m.measured;
    for (const float width : { 320.f, 480.f, 720.f }) {
        const std::string at = std::to_string((int)width);
        timing("paragraph.layout.greedy." + at, medianMs(9, [&] { p.layout(width + .25f, greedy), p.layout(width, greedy); }) / 2);   // (another width each time: laid out anew)
        timing("paragraph.layout.optimal." + at, medianMs(9, [&] { p.layout(width + .25f, optimal), p.layout(width, optimal); }) / 2);
        counter("paragraph.lines.optimal." + at, (double)p.lines().size());
    }
    CHECK(m.measured == measured);   // (a resize: arithmetic over the cached widths)
    p.prepare({ { chapter, { 1 } } }, m.measure());
    CHECK(m.measured == measured);   // (prepared again, unchanged: nothing measured)
    std::string words;
    for (int w = 0; w < 10000; ++w) words += std::string(w ? " " : "") + (w % 3 ? "harbour" : w % 2 ? "a" : "morning");
    typeset::Prepared one;
    one.prepare({ { words, { 2 } } }, m.measure());
    timing("paragraph.tenThousandWords.optimal", medianMs(5, [&] { one.layout(480.25f, optimal), one.layout(480, optimal); }) / 2);
    counter("paragraph.tenThousandWords.lines", (double)one.lines().size());
    std::string many;   // (10 000 short paragraphs restyled: every one measured again, each found - or not - at once)
    for (int k = 0; k < 10000; ++k) many += (k ? "\n" : "") + std::string("paragraph ") + std::to_string(k);
    typeset::Prepared restyled;
    restyled.prepare({ { many, { 3 } } }, m.measure());
    timing("paragraph.restyle.tenThousandParagraphs", medianMs(1, [&] { restyled.prepare({ { many, { 4 } } }, m.measure()); }));
}

// A box far wider than any page, one-letter words: thousands of words a line, so thousands of starts would be active at
// once - TotalFit keeps at most 1024 (layers.md), so the cost stays linear in the words
TEST_CASE("perf: one-letter words in a box 100 000 wide, optimal", "[perf][paragraph]")
{
    Proportional m;
    typeset::Options optimal;
    optimal.breaking = typeset::Breaking::Optimal;
    for (const int words : { 10000, 20000, 40000 }) {
        std::string t;
        for (int w = 0; w < words; ++w) t += w ? " a" : "a";
        typeset::Prepared p;
        p.prepare({ { t, { 5 } } }, m.measure());
        const double ms = medianMs(1, [&] { p.layout(1e5f, optimal); });
        timing("paragraph.wideBox." + std::to_string(words / 1000) + "kWords", ms);
        counter("paragraph.wideBox." + std::to_string(words / 1000) + "kWords.lines", (double)p.lines().size());
    }
}

// The chapter on one page, a selectable paragraph a block as a reader shows it, and a selection dragged across the whole of
// it: each move - hit-testing through the laid-out lines, the selection set - timed on its own (layers.md's Text
// selection: under a millisecond), and with the frame after it, which draws again the blocks whose highlight changed
TEST_CASE("perf: a 50 KB chapter page, a selection dragged across it", "[perf][selection]")
{
    json paras = json::array();
    const std::string chapter = chapterText();
    for (size_t at = 0; at < chapter.size();) {
        const size_t nl = std::min(chapter.find('\n', at), chapter.size());
        paras.push_back({ { "text", chapter.substr(at, nl - at) } });
        at = nl + 1;
    }
    const float blockH = 200, pageH = blockH * (float)paras.size();
    const json block = { { "size", { 720, blockH } },
                         { "layers", json::array({ { { "text", "s.text" }, { "box", { 0, 0, 720, blockH } }, { "size", 17 }, { "wrap", true }, { "selectable", true } } }) } };
    const json root = { { "size", { 720, pageH } },
                        { "state", { { "paras", paras } } },
                        { "layout", { { "dir", "column" } } },
                        { "children", json::array({ { { "use", "block" }, { "each", "paras" }, { "bindItem", { { "text", "text" } } }, { "basis", blockH } } }) },
                        { "layers", json::array() } };
    Core core;
    core.fillArea = true;
    const Core::Resolve resolve = [&](const std::string& n) -> const json* { return n == "block" ? &block : nullptr; };
    double now = 0;
    const auto frame = [&] { return core.frame(root, { 0, 0, 720, pageH }, resolve, 1, 1, now += 16); };
    const auto t0 = bench::Clock::now();
    frame();
    timing("selection.page.first.frame", bench::ms(t0, bench::Clock::now()));
    frame();
    core.pointerDown(30, 10, now += 1);
    std::vector<double> moveMs, withFrameMs;
    constexpr int kMoves = 200;
    for (int i = 1; i <= kMoves; ++i) {
        const float x = 40 + (float)(i * 37 % 640), y = 10 + (pageH - 20) * (float)i / kMoves;
        const auto m0 = bench::Clock::now();
        core.pointerMove(x, y, now += 1);
        const auto m1 = bench::Clock::now();
        frame();
        moveMs.push_back(bench::ms(m0, m1));
        withFrameMs.push_back(bench::ms(m0, bench::Clock::now()));
    }
    core.pointerUp(700, pageH - 10, now += 1);
    timing("selection.drag.move", bench::median(moveMs));
    timing("selection.drag.move.max", *std::max_element(moveMs.begin(), moveMs.end()));
    timing("selection.drag.moveAndFrame", bench::median(withFrameMs));
    const std::string copied = core.selectionText();
    CHECK(copied.size() > 45000);   // (nearly the whole chapter, from the first line to the last)
    CHECK(bench::median(moveMs) < 1);
}

// The chapter as a text layer the core breaks optimally and justifies: its first frame measures every unit once, a frame
// after it none
TEST_CASE("perf: a 50 KB chapter drawn as a justified paragraph", "[perf][paragraph]")
{
    struct Counting final : TextMeasure {
        size_t inks = 0;
        void style(const json*) override {}
        void family(const std::string&) override {}
        Line line(float s, bool) override { return { s * .8f, s * 1.2f, s * .7f, s * .3f }; }
        Ink ink(std::wstring_view g, float s, bool) override { return ++inks, Ink{ 0, s * (g[0] == L' ' ? .25f : .5f), s * (g[0] == L' ' ? .25f : .5f) }; }
    } m;
    const json layer = { { "text", "s.text" }, { "box", { 20, 0, 720, 30000 } }, { "size", 17 }, { "align", "justify" }, { "breaking", "optimal" } };
    const json widget = { { "size", { 760, 30000 } }, { "state", { { "text", chapterText() } } }, { "layers", json::array({ layer }) } };
    Page p(json{ { "components", { { "chapter", { { "widget", widget } } } } } }, "chapter");
    p.core->measure = &m;
    timing("paragraph.frame.first", p.frame().msFrame);
    counter("paragraph.frame.first.unitsMeasured", (double)m.inks);
    const size_t inks = m.inks;
    p.warm(3);
    std::vector<double> ms;
    for (int i = 0; i < 9; ++i) ms.push_back(p.frame().msFrame);
    timing("paragraph.frame.again", bench::median(ms));
    CHECK(m.inks == inks);   // (its text unchanged: nothing measured again)
}

TEST_CASE("static root views do not recopy large defaults when unrelated state moves", "[perf][root-bindings]")
{
    const auto measure = [](size_t size, bool mixed = false) {
        json control = { { "size", { 20, 20 } }, { "state", { { "value", 0 }, { "metadata", std::vector<double>(size, .25) } } } };
        json root = { { "size", { 800, 40 } }, { "state", { { "gain", .5 }, { "unrelated", 0 } } }, { "children", json::array() } };
        for (int i = 0; i < 32; ++i) {
            json entry = { { "use", "control" }, { "frame", { { "l", i * 24 }, { "t", 0 }, { "w", 20 }, { "h", 20 } } }, { "bindRoot", { { "value", "gain" } } } };
            if (mixed) entry["bind"] = { { "phase", "gain" } };
            root["children"].push_back(entry);
        }
        Core core;
        core.fillArea = true;
        const auto resolve = [&](const std::string&) -> const json* { return &control; };
        for (int i = 0; i < 5; ++i) core.frame(root, { 0, 0, 800, 40 }, resolve, 1, 1, i);
        const auto start = counting_alloc::now();
        const auto began = bench::Clock::now();
        for (int i = 0; i < 20; ++i) {
            core.state["unrelated"] = i;
            core.frame(root, { 0, 0, 800, 40 }, resolve, 1, 1, i + 5);
        }
        return std::pair{ counting_alloc::since(start), bench::ms(began, bench::Clock::now()) / 20 };
    };
    const auto small = measure(0), large = measure(1024);
    counter("root-bindings.small.bytes", small.first.bytes);
    counter("root-bindings.large.bytes", large.first.bytes);
    timing("root-bindings.small", small.second);
    timing("root-bindings.large", large.second);
    CHECK(large.first.bytes <= small.first.bytes + 65536);
    const auto mixedSmall = measure(0, true), mixedLarge = measure(1024, true);
    counter("root-bindings.mixed.small.bytes", mixedSmall.first.bytes);
    counter("root-bindings.mixed.large.bytes", mixedLarge.first.bytes);
    CHECK(mixedLarge.first.bytes <= mixedSmall.first.bytes + 65536);
}

TEST_CASE("empty root binding maps retain the inherited view without copying", "[perf][root-bindings]")
{
    const auto measure = [](int mode) {
        json child = { { "size", { 20, 20 } } },
             root = { { "size", { 800, 40 } }, { "state", { { "value", .5 }, { "unrelated", 0 }, { "metadata", std::vector<double>(1024, .25) } } }, { "children", json::array() } };
        for (int i = 0; i < 32; ++i) {
            json entry = { { "use", "control" }, { "bind", "*" }, { "frame", { { "l", i * 24 }, { "t", 0 }, { "w", 20 }, { "h", 20 } } } };
            if (mode) entry["bindRoot"] = mode == 1 ? json::object() : json{ { "value", "value" } };
            root["children"].push_back(entry);
        }
        Core core;
        core.fillArea = true;
        const auto resolve = [&](const std::string&) -> const json* { return &child; };
        for (int i = 0; i < 5; ++i) core.frame(root, { 0, 0, 800, 40 }, resolve, 1, 1, i);
        const auto start = counting_alloc::now();
        for (int i = 0; i < 20; ++i) {
            core.state["unrelated"] = i;
            core.frame(root, { 0, 0, 800, 40 }, resolve, 1, 1, i + 5);
        }
        return counting_alloc::since(start);
    };
    const auto absent = measure(0), empty = measure(1), redundant = measure(2);
    counter("root-bindings.inherited.absent.bytes", absent.bytes);
    counter("root-bindings.inherited.empty.bytes", empty.bytes);
    counter("root-bindings.inherited.redundant.bytes", redundant.bytes);
    CHECK(empty.bytes <= absent.bytes + 65536);
    CHECK(redundant.bytes <= absent.bytes + 65536);
}
