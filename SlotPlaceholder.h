// The placeholder a slot shows where no host draws it (an authoring tool, a preview, a snapshot): white diagonal hatching on its
// box - its corners the slot layer's own radius, as a shape's - and "slot: name" centred in grey. One look for the
// window (OoidgetHost) and the page (SvgWrite): both read these numbers and this outline.
#pragma once
#include "Outline.h"
#include <cmath>
#include <string>

namespace ooidget::slotPlaceholder {
using render::Pts;
inline constexpr float pitch = 8;   // (the hatching's spacing, design units: its lines x + y = k * pitch on the screen)
inline constexpr uint32_t hatch = 0xffffff;   // (white,
inline constexpr const char* hatchCss = "#ffffff";
inline constexpr float hatchOpacity = 0.14f;   //  faint)
inline constexpr uint32_t label = 0x9a9da3;   // (the name's grey)
inline constexpr const char* labelCss = "#9a9da3";
inline constexpr float labelSize = 11;

// its outline on the screen: the slot's box at, its corners the layer's radius (a number or each corner's, its corner kind)
// at zoom design units to a screen unit
inline Pts outline(const nlohmann::json& layer, Rect at, float zoom)
{
    nlohmann::json shape = { { "shape", "rect" }, { "radius", layer.value("radius", nlohmann::json(0)) } };
    for (const char* k : { "corner", "smoothing" })
        if (layer.contains(k)) shape[k] = layer[k];
    Pts p = render::primitive(shape, at.w / zoom, at.h / zoom);
    for (size_t i = 0; i < p.size(); i += 2) {
        p[i] = at.x + p[i] * zoom;
        p[i + 1] = at.y + p[i + 1] * zoom;
    }
    return p;
}
// the hatching's first line past the box's top left corner: x + y = (a multiple of the pitch) - the page's pattern, tiled from 0
inline float firstLine(Rect at, float step)
{
    const float m = std::fmod(at.x + at.y, step);
    return m <= 0 ? -m : step - m;
}
}
