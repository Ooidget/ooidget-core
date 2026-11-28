// resolveComponents, on its own.
#include "ComponentResolve.h"
#include <catch2/catch_test_macros.hpp>

using nlohmann::json;
using ooidget_ui::resolveComponents;

static void check(const char* what, const json& got, const json& want)
{
    INFO(what);
    CHECK(got == want);
}
static json comp(const json& widget) { return { { "about", "a" }, { "widget", widget } }; }
static json unit(const char* source) { return { { "about", "u" }, { "interaction", source } }; }
static json L(const char* name, const char* text) { return { { "name", name }, { "text", text } }; }

TEST_CASE("components: extends and behaviours resolved ahead of running", "[resolve]")
{
    {   // files with none of the keys: as they are, nameless layers, a non-widget, "behaviour" included
        const json all = { { "plain", comp({ { "size", { 1, 2 } }, { "state", { { "a", 1 } } }, { "behaviour", "({})" }, { "layers", { { { "text", "x" } } } } }) },
                           { "flat", { { "flat", { { "svg", "" } } } } },
                           { "odd", 3 } };
        const auto r = resolveComponents(all);
        check("pass through", r.components, all);
        check("pass through: no errors", r.errors, json::array());
    }
    {   // state and settings key by key, the child winning; anything else the child's or the parent's
        const json all = { { "base", comp({ { "size", { 10, 10 } }, { "tooltip", "s.tip" }, { "state", { { "a", 1 }, { "b", 1 } } }, { "settings", { { "x", 1 }, { "y", 1 } } } }) },
                           { "kid", comp({ { "extends", "base" }, { "size", { 20, 20 } }, { "state", { { "b", 2 }, { "c", 2 } } }, { "settings", { { "y", 2 } } } }) } };
        const auto w = resolveComponents(all).components["kid"]["widget"];
        check("merge: state", w["state"], { { "a", 1 }, { "b", 2 }, { "c", 2 } });
        check("merge: settings", w["settings"], { { "x", 1 }, { "y", 2 } });
        check("merge: child's size", w["size"], { 20, 20 });
        check("merge: parent's tooltip", w["tooltip"], "s.tip");
        check("merge: no extends left", w.contains("extends"), false);
        check("merge: about kept", resolveComponents(all).components["kid"]["about"], "a");
    }
    {   // a name replaces in its place, the rest on top
        const json all = { { "base", comp({ { "layers", { L("face", "p"), L("icon", "p"), L("edge", "p") } } }) },
                           { "kid", comp({ { "extends", "base" }, { "layers", { L("label", "k"), L("icon", "k"), { { "text", "nameless" } } } } }) } };
        check("layers", resolveComponents(all).components["kid"]["widget"]["layers"], { L("face", "p"), L("icon", "k"), L("edge", "p"), L("label", "k"), { { "text", "nameless" } } });
    }
    {   // three levels, the parents' order of merging; the parent itself unchanged
        const json all = { { "a", comp({ { "state", { { "v", "a" }, { "w", "a" } } }, { "layers", { L("one", "a") } } }) },
                           { "b", comp({ { "extends", "a" }, { "state", { { "v", "b" } } }, { "layers", { L("two", "b") } } }) },
                           { "c", comp({ { "extends", "b" }, { "layers", { L("one", "c") } } }) } };
        const auto r = resolveComponents(all).components;
        check("levels: state", r["c"]["widget"]["state"], { { "v", "b" }, { "w", "a" } });
        check("levels: layers", r["c"]["widget"]["layers"], { L("one", "c"), L("two", "b") });
        check("levels: parent", r["a"], all["a"]);
    }
    {   // behaviours: the parent's first; the same "use" replaced in its place; then the component's own; one source, the list gone
        const json all = { { "focusable", unit("(o) => ({ F: 1 })") },
                           { "pressable", unit("(o) => ({ P: 1 })") },
                           { "draggable", unit("(o) => ({ D: 1 })") },
                           { "base", comp({ { "behaviours", { { { "use", "focusable" } }, { { "use", "pressable" }, { "repeat", false } } } }, { "behaviour", "({ OWNBASE: 1 })" } }) },
                           { "kid",
                             comp({ { "extends", "base" }, { "behaviours", { { { "use", "pressable" }, { "repeat", true } }, { { "use", "draggable" } } } }, { "behaviour", "({ OWN: 1 })" } }) } };
        const auto r = resolveComponents(all);
        check("behaviours: no errors", r.errors, json::array());
        const auto kid = r.components["kid"]["widget"];
        check("behaviours: no list left", kid.contains("behaviours"), false);
        check("behaviours: one key", kid.contains("behaviour"), false);
        const std::string src = kid.value("interaction", std::string());
        const auto F = src.find("F: 1"), P = src.find("P: 1"), D = src.find("D: 1"), O = src.find("OWN: 1");
        check("behaviours: all there", F != std::string::npos && P != std::string::npos && D != std::string::npos && O != std::string::npos, true);
        check("behaviours: in order, its own last", F < P && P < D && D < O, true);
        check("behaviours: the child's settings", src.find("\"repeat\":true") != std::string::npos && src.find("\"repeat\":false") == std::string::npos, true);
        check("behaviours: the parent's own replaced", src.find("OWNBASE") == std::string::npos, true);
        check("behaviours: no extends needed", r.components["base"]["widget"].contains("behaviours"), false);
        check("behaviours: a unit left as written", r.components["pressable"], all["pressable"]);
    }
    {   // what a unit provides: under the widget, which wins, key by key
        json flag = unit("(o) => ({})");
        flag["provides"] = { { "focusable", true }, { "tabs", 1 }, { "state", { { "a", 1 }, { "b", 1 } } } };
        const json all = { { "flag", flag }, { "kid", comp({ { "behaviours", { { { "use", "flag" } } } }, { "tabs", 2 }, { "state", { { "b", 2 } } } }) } };
        const auto w = resolveComponents(all).components["kid"]["widget"];
        check("provides: added", w["focusable"], true);
        check("provides: the widget wins", w["tabs"], 2);
        check("provides: state", w["state"], { { "a", 1 }, { "b", 2 } });
    }
    {   // a unit missing, or no unit (a widget of that name): named, the component left as written
        const json all = { { "lost", comp({ { "behaviours", { { { "use", "nobody" } } } } }) },
                           { "w", comp({ { "state", json::object() } }) },
                           { "drawn", comp({ { "behaviours", { { { "use", "w" } } } } }) } };
        const auto r = resolveComponents(all);
        check("units: errors", r.errors.size(), 2);
        check("units: left as written", r.components["lost"], all["lost"]);
    }
    {   // cycles, a missing parent: each named, the component left as written, the others resolved
        const json all = { { "x", comp({ { "extends", "y" } }) },
                           { "y", comp({ { "extends", "x" } }) },
                           { "self", comp({ { "extends", "self" } }) },
                           { "lost", comp({ { "extends", "nobody" } }) },
                           { "base", comp({ { "state", { { "a", 1 } } } }) },
                           { "fine", comp({ { "extends", "base" } }) } };
        const auto r = resolveComponents(all);
        check("errors: count", r.errors.size(), 4);
        const auto said = [&](const char* start, const char* part) {
            for (const auto& e : r.errors)
                if (e.rfind(start, 0) == 0 && e.find(part) != std::string::npos) return true;
            return false;
        };
        check("errors: cycle x", said("x:", "cycle"), true);
        check("errors: cycle y", said("y:", "cycle"), true);
        check("errors: cycle self", said("self:", "cycle"), true);
        check("errors: missing", said("lost:", "nobody"), true);
        check("errors: left as written", r.components["lost"], all["lost"]);
        check("errors: the others resolved", r.components["fine"]["widget"]["state"]["a"], 1);
    }
}

TEST_CASE("components: a template's placeholders filled from \"with\"", "[resolve]")
{
    const json slot = comp({ { "state", { { "c_${slot}_level", 0.5 }, { "label", "OSC ${SLOT}" }, { "shown", "${index}" } } },
                             { "when", "s.ui_unison_${slot}>.5 && `${x}`" },
                             { "children", { { { "use", "dial" }, { "bindRoot", { { "value", "c_${slot}_level" } } }, { "props", { { "index", "${index}" }, { "unknown", "${nobody}" } } } } } } });
    const json all = { { "osc", slot },
                       { "osc_b", comp({ { "extends", "osc" }, { "with", { { "slot", "b" }, { "SLOT", "B" }, { "index", 1 } } }, { "state", { { "label", "Osc B" } } } }) },
                       { "nested", comp({ { "extends", "osc_b" }, { "size", { 1, 1 } } }) },
                       { "bad", comp({ { "extends", "osc" }, { "with", "b" } }) } };
    const auto r = resolveComponents(all);
    const auto w = r.components["osc_b"]["widget"];
    check("with: keys filled", w["state"].contains("c_b_level"), true);
    check("with: no placeholder key left", w["state"].contains("c_${slot}_level"), false);
    check("with: the child's state wins after filling", w["state"]["label"], "Osc B");
    check("with: a whole placeholder takes the value's type", w["state"]["shown"], 1);
    check("with: inside text, spelled out", w["when"], "s.ui_unison_b>.5 && `${x}`");
    check("with: nested values filled", w["children"][0]["bindRoot"]["value"], "c_b_level");
    check("with: a number in a prop", w["children"][0]["props"]["index"], 1);
    check("with: an unknown name stays", w["children"][0]["props"]["unknown"], "${nobody}");
    check("with: no with left", w.contains("with"), false);
    check("with: the template unchanged", r.components["osc"], slot);
    check("with: inherited by a grandchild", r.components["nested"]["widget"]["state"].contains("c_b_level"), true);
    check("with: not an object, an error", r.errors.size(), 1);
    check("with: the error named", r.errors.size() == 1 && r.errors[0].rfind("bad:", 0) == 0, true);
}
