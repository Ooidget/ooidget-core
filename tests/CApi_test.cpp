// The C API (include/ooidget.h) as an embedding program uses it: through the shared library only.
#include "ooidget.h"
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <string>

using json = nlohmann::json;

static const char* kDoc = R"J({ "components": { "toggle": { "widget": {
  "size": [40, 20], "state": { "on": false },
  "layers": [ { "shape": "rect", "box": [0, 0, 40, 20], "effects": [ { "type": "fill", "color": "s.on ? '#33aa55' : '#444444'" } ] } ],
  "behaviour": { "source": "({ click(s) { return { on: !s.on } } })" } } } } })J";

TEST_CASE("C API: a document read, a widget shown, its frame a draw list", "[capi]")
{
    REQUIRE(std::string(oo_version()) == "0.1");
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

TEST_CASE("C API: a document that can't be read is NULL, its reason said", "[capi]")
{
    CHECK(oo_document_new("{ not json") == nullptr);
    CHECK(!std::string(oo_last_error()).empty());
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
