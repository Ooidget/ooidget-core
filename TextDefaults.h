#pragma once
// What a text is drawn with when it gives none of its own (layers.md's Text): black, and the weight of a normal one or of a
// bold one (the format's earlier "bold": true). Shared by the core, its renderers and the native canvas - no JSON in it, so
// a draw list's or a canvas's includer reads nothing more.
#include <cstdint>

namespace ooidget::render {
inline constexpr uint32_t defaultTextInk = 0x000000;
inline constexpr const char* defaultTextColour = "#000000";
inline constexpr int normalWeight = 400, boldWeight = 600;
}
