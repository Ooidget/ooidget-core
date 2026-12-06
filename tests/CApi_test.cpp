// The C API (include/ooidget.h) as an embedding program uses it: through the shared library only.
#include "ooidget.h"
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <string>
#ifndef _WIN32
#include <pthread.h>
#endif

using json = nlohmann::json;

static const char* kDoc = R"J({ "components": { "toggle": { "widget": {
  "size": [40, 20], "state": { "on": false },
  "layers": [ { "shape": "rect", "box": [0, 0, 40, 20], "effects": [ { "type": "fill", "color": "s.on ? '#33aa55' : '#444444'" } ] } ],
  "behaviour": { "source": "({ click(s) { return { on: !s.on } } })" } } } } })J";

TEST_CASE("C API: a document read, a widget shown, its frame a draw list", "[capi]")
{
    REQUIRE(std::string(oo_version()) == OOIDGET_VERSION);   // (CMakeLists.txt's project version)
    OoDocument* doc = oo_document_new(kDoc);
    REQUIRE(doc);
    OoWidget* w = oo_widget_new(doc, "toggle");
    REQUIRE(w);
    const json f = json::parse(oo_widget_frame(w, 40, 20, 1, 1, 0));
    REQUIRE(f.contains("ops"));
    CHECK(f["ops"].size() >= 1);
    CHECK(json::parse(oo_widget_get(w, OO_GET_STATE))["on"] == false);
    oo_widget_patch(w, R"({ "on": true })");
    CHECK(json::parse(oo_widget_get(w, OO_GET_STATE))["on"] == true);
    CHECK(oo_widget_new(doc, "nothing") == nullptr);
    CHECK(std::string(oo_last_error()).find("nothing") != std::string::npos);
    oo_widget_free(w);
    oo_document_free(doc);
}

TEST_CASE("C API: selected text copied - by a key or the host's Edit menu - is the host's to take for its clipboard", "[capi]")
{
    OoDocument* doc = oo_document_new(R"J({ "components": { "page": { "widget": { "size": [120, 20],
      "layers": [ { "text": "'hello world'", "box": [0, 0, 120, 20], "selectable": true } ] } } } })J");
    REQUIRE(doc);
    OoWidget* w = oo_widget_new(doc, "page");
    REQUIRE(w);
    oo_widget_frame(w, 120, 20, 1, 1, 0);
    CHECK(std::string(oo_widget_get(w, OO_GET_CURSOR)).empty());
    oo_widget_pointer(w, OO_POINTER_MOVE, 4, 8, 1);
    CHECK(std::string(oo_widget_get(w, OO_GET_CURSOR)) == "text");   // (an I-beam over selectable text)
    CHECK(oo_widget_key(w, 'A', "a", "KeyA", 0, 1, 0, 0, 2));
    CHECK(oo_widget_key(w, 'C', "c", "KeyC", 0, 1, 0, 0, 3));
    CHECK(std::string(oo_widget_get(w, OO_GET_COPIED)) == "hello world");
    CHECK(std::string(oo_widget_get(w, OO_GET_COPIED)).empty());   // (taken)
    CHECK(oo_widget_edit(w, "copy", 4));
    CHECK(std::string(oo_widget_get(w, OO_GET_COPIED)) == "hello world");
    oo_widget_free(w);
    oo_document_free(doc);
}

TEST_CASE("C API: a document that can't be read is NULL, its reason said", "[capi]")
{
    CHECK(oo_document_new("{ not json") == nullptr);
    CHECK(!std::string(oo_last_error()).empty());
}

TEST_CASE("C API: the text selection read, set and cleared as the host asks", "[capi]")
{
    OoDocument* doc = oo_document_new(R"J({ "components": { "page": { "widget": { "size": [120, 20],
      "layers": [ { "text": "'hello world'", "box": [0, 0, 120, 20], "selectable": true } ] } } } })J");
    REQUIRE(doc);
    OoWidget* w = oo_widget_new(doc, "page");
    REQUIRE(w);
    // (nothing drawn yet: no text to select, and asking is safe)
    CHECK(std::string(oo_widget_get(w, OO_GET_SELECTION)) == "null");
    CHECK(std::string(oo_widget_get(w, OO_GET_SELECTION_TEXT)).empty());
    CHECK(oo_widget_edit(w, "selectAll", 0) == 0);
    const char* ello = R"J({ "anchor": { "path": "", "layer": 0, "offset": 1 }, "focus": { "path": "", "layer": 0, "offset": 5 } })J";
    CHECK(oo_widget_select(w, ello) == 1);

    oo_widget_frame(w, 120, 20, 1, 1, 0);
    CHECK(std::string(oo_widget_get(w, OO_GET_SELECTION)) == "null");   // (set before its text was drawn: dropped)
    REQUIRE(oo_widget_select(w, ello) == 1);
    CHECK(json::parse(oo_widget_get(w, OO_GET_SELECTION)) == json::parse(ello));
    CHECK(std::string(oo_widget_get(w, OO_GET_SELECTION_TEXT)) == "ello");
    for (const char* bad : { "{ not json", "{}", "5", R"J({ "anchor": { "path": "" } })J" }) {
        CHECK(oo_widget_select(w, bad) == 0);
        CHECK(!std::string(oo_last_error()).empty());
    }
    // (a layer or an offset that is no whole number from 0, or too large to hold: refused, never wrapped or truncated)
    for (const char* key : { "layer", "offset" })
        for (const char* number : { "-1", "1.7", "1.0", "true", "\"1\"", "null", "18446744073709551616" }) {
            json bad = json::parse(ello);
            bad["focus"][key] = "?";
            std::string text = bad.dump();
            text.replace(text.find("\"?\""), 3, number);
            INFO(text);
            CHECK(oo_widget_select(w, text.c_str()) == 0);
            CHECK(std::string(oo_last_error()).find(key) != std::string::npos);
        }
    json past = json::parse(ello);
    past["focus"]["offset"] = 4294967296ULL;   // (one past an offset's 32 bits; 99999999999 would wrap too)
    CHECK(oo_widget_select(w, past.dump().c_str()) == 0);
    past["focus"]["offset"] = 99999999999ULL;
    CHECK(oo_widget_select(w, past.dump().c_str()) == 0);
    CHECK(json::parse(oo_widget_get(w, OO_GET_SELECTION)) == json::parse(ello));
    CHECK(std::string(oo_widget_get(w, OO_GET_SELECTION_TEXT)) == "ello");
    CHECK(oo_widget_select(w, "null") == 1);
    CHECK(std::string(oo_widget_get(w, OO_GET_SELECTION)) == "null");
    REQUIRE(oo_widget_select(w, ello) == 1);
    CHECK(oo_widget_select(w, nullptr) == 1);
    CHECK(std::string(oo_widget_get(w, OO_GET_SELECTION)) == "null");

    // (a layer that is not there: dropped by the next frame)
    REQUIRE(oo_widget_select(w, R"J({ "anchor": { "path": "9", "layer": 0, "offset": 0 }, "focus": { "path": "9", "layer": 0, "offset": 1 } })J") == 1);
    oo_widget_frame(w, 120, 20, 1, 1, 16);
    CHECK(std::string(oo_widget_get(w, OO_GET_SELECTION)) == "null");

    // (new tokens keep it: asked before the frame in them, and after)
    REQUIRE(oo_widget_select(w, ello) == 1);
    oo_widget_frame(w, 120, 20, 1, 1, 32);
    oo_widget_tokens(w, R"({ "tokens": { "selection": "#ff0000" } })");
    CHECK(std::string(oo_widget_get(w, OO_GET_SELECTION_TEXT)) == "ello");
    oo_widget_frame(w, 120, 20, 1, 1, 48);
    CHECK(std::string(oo_widget_get(w, OO_GET_SELECTION_TEXT)) == "ello");

    CHECK(oo_widget_select(nullptr, ello) == 0);
    CHECK(std::string(oo_widget_get(nullptr, OO_GET_SELECTION)).empty());
    oo_widget_free(w);
    oo_document_free(doc);
}

TEST_CASE("C API: a part's $menu is the host's command, or drawn and answered by the core when asked", "[capi]")
{
    OoDocument* doc = oo_document_new(R"J({ "components": { "row": { "widget": { "size": [200, 100], "state": { "picked": "" },
      "layers": [ { "shape": "rect", "box": [0, 0, 200, 100] } ],
      "interaction": "({ context() { return { $menu: [{ id: 'drop', label: 'Drop' }] } }, menu(s, id) { return { picked: id } } })" } } } })J");
    REQUIRE(doc);
    OoWidget* w = oo_widget_new(doc, "row");
    REQUIRE(w);
    oo_widget_frame(w, 200, 100, 1, 1, 0);
    REQUIRE(oo_widget_pointer(w, OO_POINTER_MENU, 20, 10, 1));
    const json commands = json::parse(oo_widget_get(w, OO_GET_COMMANDS));
    REQUIRE(commands.size() == 1);
    CHECK(commands[0]["method"] == "$menu");

    oo_widget_draws_menus(w, 1);
    REQUIRE(oo_widget_pointer(w, OO_POINTER_MENU, 20, 10, 2));
    oo_widget_frame(w, 200, 100, 1, 1, 16);
    CHECK(json::parse(oo_widget_get(w, OO_GET_COMMANDS)).empty());
    CHECK(oo_widget_key(w, 0x28, "ArrowDown", "ArrowDown", 0, 0, 0, 0, 17));
    CHECK(oo_widget_key(w, 0x0D, "Enter", "Enter", 0, 0, 0, 0, 18));
    CHECK(json::parse(oo_widget_get(w, OO_GET_STATE))["picked"] == "drop");
    oo_widget_draws_menus(nullptr, 1);
    CHECK(std::string(oo_last_error()) == "no widget");
    oo_widget_free(w);
    oo_document_free(doc);
}

TEST_CASE("C API: a change of themes keeps the edit under way", "[capi]")
{
    OoDocument* doc = oo_document_new(R"J({ "tokens": {
        "light": { "ink": { "$type": "color", "$value": "#111111" } }, "night": { "ink": { "$type": "color", "$value": "#eeeeee" } },
        "$themes": [{ "name": "light", "selectedTokenSets": { "light": "enabled" } }, { "name": "dark", "selectedTokenSets": { "night": "enabled" } }],
        "$metadata": { "activeThemes": ["light"] } },
      "components": { "field": { "widget": { "size": [200, 20], "state": { "name": "" },
        "layers": [ { "text": "s.name", "box": [0, 0, 200, 20], "color": "{ink}",
          "input": { "text": true, "value": "s.name", "commit": "({ name: v })" } } ] } } } })J");
    REQUIRE(doc);
    OoWidget* w = oo_widget_new(doc, "field");
    REQUIRE(w);
    const auto frame = [&](double now) { return std::string(oo_widget_frame(w, 200, 20, 1, 1, now)); };
    const auto typed = [&](char c, double now) { return oo_widget_char(w, (unsigned)c, now); };
    CHECK(frame(0).find("#111111") != std::string::npos);
    oo_widget_pointer(w, OO_POINTER_DOWN, 100, 10, 1);
    oo_widget_pointer(w, OO_POINTER_UP, 100, 10, 2);
    frame(3);
    REQUIRE(typed('a', 4));
    oo_widget_tokens(w, R"({ "themes": ["dark"] })");
    CHECK(typed('b', 5));   // (before the frame in the new tokens)
    CHECK(frame(6).find("#eeeeee") != std::string::npos);
    CHECK(typed('c', 7));
    // (left with no frame since the themes: the commit still lands)
    oo_widget_tokens(w, R"({ "themes": ["light"] })");
    oo_widget_focus_out(w);
    CHECK(json::parse(oo_widget_get(w, OO_GET_STATE))["name"] == "abc");
    oo_widget_free(w);
    oo_document_free(doc);
}

TEST_CASE("C API: a change of themes keeps all the root's state, members its definition does not start with too", "[capi]")
{
    OoDocument* doc = oo_document_new(R"J({ "tokens": {
        "light": { "ink": { "$type": "color", "$value": "#111111" } }, "night": { "ink": { "$type": "color", "$value": "#eeeeee" } },
        "$themes": [{ "name": "light", "selectedTokenSets": { "light": "enabled" } }, { "name": "dark", "selectedTokenSets": { "night": "enabled" } }],
        "$metadata": { "activeThemes": ["light"] } },
      "components": { "page": { "widget": { "size": [20, 20], "state": { "n": 1 },
        "layers": [ { "shape": "rect", "effects": [ { "type": "fill", "color": "{ink}" } ] } ] } } } })J");
    REQUIRE(doc);
    OoWidget* w = oo_widget_new(doc, "page");
    REQUIRE(w);
    oo_widget_frame(w, 20, 20, 1, 1, 0);
    oo_widget_patch(w, R"({ "n": 2, "key": "k" })");
    oo_widget_frame(w, 20, 20, 1, 1, 16);
    oo_widget_tokens(w, R"({ "themes": ["dark"] })");
    CHECK(std::string(oo_widget_frame(w, 20, 20, 1, 1, 32)).find("#eeeeee") != std::string::npos);
    CHECK(json::parse(oo_widget_get(w, OO_GET_STATE)) == json{ { "n", 2 }, { "key", "k" } });
    oo_widget_free(w);
    oo_document_free(doc);
}

TEST_CASE("C API: every shown instance holding a state key, with its view and box", "[capi]")
{
    OoDocument* doc = oo_document_new(R"J({ "components": {
      "knob": { "widget": { "size": [10, 10], "state": { "parameter": "" }, "layers": [] } },
      "panel": { "widget": { "size": [40, 20], "children": [
        { "use": "knob", "x": 0, "y": 0, "props": { "parameter": "gain" } },
        { "use": "knob", "x": 20, "y": 5, "props": { "parameter": "tone" } } ] } } } })J");
    REQUIRE(doc);
    OoWidget* w = oo_widget_new(doc, "panel");
    REQUIRE(w);
    CHECK(std::string(oo_widget_find_all(w, "parameter")) == "[]");
    oo_widget_frame(w, 40, 20, 1, 1, 0);
    const json found = json::parse(oo_widget_find_all(w, "parameter"));
    REQUIRE(found.size() == 2);
    CHECK(found[1]["view"]["parameter"] == "tone");
    CHECK(found[1]["box"] == json::array({ 20, 5, 10, 10 }));
    CHECK(std::string(oo_widget_find_all(w, "nothing")) == "[]");
    CHECK(std::string(oo_widget_find_all(w, nullptr)) == "[]");
    CHECK(std::string(oo_widget_find_all(nullptr, "parameter")) == "[]");
    oo_widget_free(w);
    oo_document_free(doc);
}

TEST_CASE("C API: key-up and focus loss release held keyboard input", "[capi]")
{
    const char* doc = R"J({"components":{"key":{"widget":{"size":[40,40],"focusable":true,"state":{"held":false},"interaction":"({key(){return {held:true}},keyUp(){return {held:false}}})"}}}})J";
    OoDocument* d = oo_document_new(doc);
    REQUIRE(d);
    OoWidget* w = oo_widget_new(d, "key");
    REQUIRE(w);
    oo_widget_frame(w, 40, 40, 1, 1, 0);
    REQUIRE(oo_widget_focus_in(w, 0));
    REQUIRE(oo_widget_key(w, 65, "a", "KeyA", 0, 0, 0, 0, 1));
    CHECK(json::parse(oo_widget_get(w, OO_GET_STATE))["held"] == true);
    REQUIRE(oo_widget_key_up(w, 65, "a", "KeyA", 0, 0, 0, 0, 2));
    CHECK(json::parse(oo_widget_get(w, OO_GET_STATE))["held"] == false);
    CHECK_FALSE(oo_widget_key_up(w, 65, "a", "KeyA", 0, 0, 0, 0, 3));
    REQUIRE(oo_widget_key(w, 65, "a", "KeyA", 0, 0, 0, 0, 4));
    oo_widget_focus_out(w);
    CHECK(json::parse(oo_widget_get(w, OO_GET_STATE))["held"] == false);
    oo_widget_free(w);
    oo_document_free(d);
}

TEST_CASE("C API: pointer cancel never activates a click", "[capi]")
{
    OoDocument* d = oo_document_new(
        R"J({"components":{"key":{"widget":{"size":[40,40],"state":{"held":false,"clicked":false},"interaction":"({press(){return {held:true}},cancel(){return {held:false}},click(){return {clicked:true}}})"}}}})J");
    REQUIRE(d);
    OoWidget* w = oo_widget_new(d, "key");
    REQUIRE(w);
    oo_widget_frame(w, 40, 40, 1, 1, 0);
    REQUIRE(oo_widget_pointer(w, OO_POINTER_DOWN, 20, 20, 1));
    REQUIRE(oo_widget_pointer(w, OO_POINTER_CANCEL, 20, 20, 2));
    const json state = json::parse(oo_widget_get(w, OO_GET_STATE));
    CHECK(state["held"] == false);
    CHECK(state["clicked"] == false);
    CHECK_FALSE(oo_widget_pointer(w, OO_POINTER_UP, 20, 20, 3));
    oo_widget_free(w);
    oo_document_free(d);
}

static const char* kPlain = R"J({"components":{"a":{"widget":{"size":[10,10],"layers":[]}}}})J";

static std::string nested(int depth) { return std::string((size_t)depth, '[') + std::string((size_t)depth, ']'); }

TEST_CASE("C API: a value of the wrong type fails the call, never the program", "[capi]")
{
    OoDocument* d = oo_document_new(kPlain);
    REQUIRE(d);
    OoWidget* w = oo_widget_new(d, "a");
    REQUIRE(w);
    oo_widget_tokens(w, R"({"themes":1})");
    CHECK(std::string(oo_last_error()).find("type") != std::string::npos);
    CHECK(json::parse(oo_widget_frame(w, 10, 10, 1, 1, 0)).contains("ops"));
    oo_widget_free(w);
    oo_document_free(d);
    OoDocument* wrong = oo_document_new(R"J({"components":{"a":{"widget":{"size":[10,10],"input":{"activate":5},"layers":[{"shape":"rect"}]}}}})J");
    if (wrong) {
        if (OoWidget* bad = oo_widget_new(wrong, "a")) {
            oo_widget_frame(bad, 10, 10, 1, 1, 0);
            oo_widget_pointer(bad, OO_POINTER_MENU, 5, 5, 1);
            oo_widget_free(bad);
        }
        oo_document_free(wrong);
    }
}

TEST_CASE("C API: JSON nested too deeply is refused", "[capi]")
{
    const std::string deep = R"({"components":{"a":{"widget":{"size":[10,10],"state":{"x":)" + nested(200000) + "}}}}}";
    CHECK(oo_document_new(deep.c_str()) == nullptr);
    CHECK(std::string(oo_last_error()).find("deeper") != std::string::npos);
    OoDocument* d = oo_document_new(kPlain);
    OoWidget* w = oo_widget_new(d, "a");
    REQUIRE(w);
    oo_widget_patch(w, (R"({"x":)" + nested(200000) + "}").c_str());
    CHECK_FALSE(json::parse(oo_widget_get(w, OO_GET_STATE)).contains("x"));
    const std::string brackets = R"({"x":")" + std::string(1000, '[') + R"("})";
    oo_widget_patch(w, brackets.c_str());
    CHECK(json::parse(oo_widget_get(w, OO_GET_STATE))["x"] == std::string(1000, '['));
    oo_widget_free(w);
    oo_document_free(d);
}

TEST_CASE("C API: JSON that can't be read changes nothing and says why", "[capi]")
{
    OoDocument* d = oo_document_new(kPlain);
    OoWidget* w = oo_widget_new(d, "a");
    REQUIRE(w);
    const std::string before = oo_widget_get(w, OO_GET_STATE);
    oo_widget_env(w, "{ not json");
    CHECK(std::string(oo_last_error()).find("parse") != std::string::npos);
    oo_widget_force(w, "{ not json");
    oo_widget_patch(w, "{ not json");
    CHECK(std::string(oo_widget_get(w, OO_GET_STATE)) == before);
    CHECK(json::parse(oo_widget_frame(w, 10, 10, 1, 1, 0)).contains("ops"));
    oo_widget_free(w);
    oo_document_free(d);
}

TEST_CASE("C API: an expression nested or chained without end is not the end of the program", "[capi]")
{
    std::string chain = "1";
    for (int i = 0; i < 100000; ++i) chain += "+1";
    for (const std::string& expression : { std::string(10000, '(') + "1" + std::string(10000, ')'), std::string(100000, '!') + "1", chain }) {
        const std::string doc = R"({"components":{"a":{"widget":{"size":[10,10],"layers":[{"shape":"rect","opacityExpr":")" + expression + R"("}]}}}})";
        OoDocument* d = oo_document_new(doc.c_str());
        REQUIRE(d);
        if (OoWidget* w = oo_widget_new(d, "a")) {
            CHECK(json::parse(oo_widget_frame(w, 10, 10, 1, 1, 0)).is_object());
            oo_widget_free(w);
        }
        oo_document_free(d);
    }
}

// work run with a Windows thread's 1 MB of stack (there, the test's own thread has no more)
static void onSmallStack(void (*work)())
{
#ifdef _WIN32
    work();
#else
    pthread_attr_t attributes;
    REQUIRE(pthread_attr_init(&attributes) == 0);
    REQUIRE(pthread_attr_setstacksize(&attributes, 1024 * 1024) == 0);
    pthread_t thread;
    const auto run = [](void* f) -> void* {
        reinterpret_cast<void (*)()>(f)();
        return nullptr;
    };
    REQUIRE(pthread_create(&thread, &attributes, run, reinterpret_cast<void*>(work)) == 0);
    pthread_join(thread, nullptr);
    pthread_attr_destroy(&attributes);
#endif
}

// chains of every kind, from within the compiler's limits to just under its source limit, each framed once
static void frameLongChains()
{
    for (const char* link : { "+1", "*1", "&&1", "||0", "??1", "==1", "<1", ".a", "[0]" })
        for (const int links : { 300, 990, 1500, 2600 }) {
            std::string expression = "1";
            for (int i = 0; i < links; ++i) expression += link;
            const std::string doc = R"({"components":{"a":{"widget":{"size":[10,10],"layers":[{"shape":"rect","opacityExpr":")" + expression + R"("}]}}}})";
            OoDocument* d = oo_document_new(doc.c_str());
            if (!d) continue;
            if (OoWidget* w = oo_widget_new(d, "a")) {
                oo_widget_frame(w, 10, 10, 1, 1, 0);
                oo_widget_free(w);
            }
            oo_document_free(d);
        }
}

TEST_CASE("C API: a long chain frames on a small stack", "[capi]")
{
    onSmallStack(frameLongChains);
    SUCCEED();
}

TEST_CASE("C API: no widget is an answer, not a crash", "[capi]")
{
    CHECK(std::string(oo_widget_frame(nullptr, 10, 10, 1, 1, 0)) == "{}");
    CHECK(oo_widget_pointer(nullptr, OO_POINTER_DOWN, 0, 0, 0) == 0);
    CHECK(oo_widget_animating(nullptr) == 0);
    CHECK(std::string(oo_widget_get(nullptr, OO_GET_STATE)).empty());
    oo_widget_patch(nullptr, "{}");
    CHECK(std::string(oo_last_error()) == "no widget");
}
