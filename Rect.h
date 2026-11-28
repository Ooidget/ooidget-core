#pragma once
// A box: the one geometry type the headless core and the Canvas share.
namespace ooidget {
struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    Rect inset(float n) const { return { x + n, y + n, w - 2 * n, h - 2 * n }; }
};
}
