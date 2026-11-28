#pragma once
// A painter's source wrapped for ooidget_ui::Script: an object whose paint(box, s, layer) returns the calls it made (none
// when it throws). No Canvas: what a renderer replays them on is its own (Paint.h natively, SVG on the web).
#include <string>

namespace ooidget_ui {

inline std::string paintScript(const std::string& source)
{
    return "({ paint(box, s, layer) { const calls = []; const g = {};\n"
           " for (const n of ['fill', 'outline', 'line', 'polyline', 'polygon', 'circle', 'ellipse', 'ellipseOutline', 'arc', 'linearFill', 'radial', 'text', 'image',\n"
           "   'pushView', 'pushAffine', 'popTransform', 'pushOpacity', 'popOpacity', 'clip', 'clipRounded', 'unclip']) g[n] = (...a) => { calls.push([n, ...a]) };\n"
           " try { (" +
           source + "\n)(g, box, s, layer) } catch (e) { return [] }\n return calls } })";
}

}
