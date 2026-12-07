#pragma once
// The context menu the core draws itself over selected text (layers.md's "Text selection"; docs/selection.md): its items -
// the runtime's and a component's `contextItems` -, where it opens in the window, the row the pointer or the keyboard has
// highlighted, and its drawing as the format's own layers (shapes and texts, in its box's design units) in the look its
// theme's tokens give. A model only: the core opens it, routes the pointer and the keys to it, does what a chosen item
// says and turns its layers into ops (Core.cpp)
#include "Rect.h"
#include <nlohmann/json.hpp>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ooidget::menu {

// An item: its label, its shortcut's label, the command choosing it gives, whether it can be chosen; or a separator.
// With a swatch - a colour - it is a dot in a row it shares with the swatch items next to it, its label the dot's name
struct Item {
    std::string label, shortcut, command;
    bool enabled = true, separator = false;
    std::string swatch;
};
// (a component's contextItems: each { label, shortcut?, command, enabled?, separator?, swatch? } - a separator needs
// nothing else, an item a label and a command; anything else is left out. A part's $menu names its command "id":
// commandKey)
std::vector<Item> itemsOf(const nlohmann::json& list, const char* commandKey = "command", bool selected = true);
// (a shortcut's label for a key with Ctrl or Command, on env.platform's system: "⌘C" on macOS and iOS, "Ctrl+C" elsewhere)
std::string shortcutLabel(char key, const std::string& platform);

// Its look: the tokens menu.background, .text, .shortcut (a shortcut's label and a disabled item's), .highlight and
// .highlightBorder (the active row's fill and outline), .separator (and the panel's edge), .shadow, .radius and .size
// (its labels' size), each over the default for a light or a dark scheme
struct Look {
    std::string background, text, shortcut, highlight, highlightBorder, separator, shadow;
    float radius = 8, size = 13;
};
Look lookOf(const nlohmann::json& tokens, bool dark);

// (a label's advance at a size, in design units: the core's measure)
using Width = std::function<float(const std::string& text, float size)>;

class Menu {
public:
    // its items opened at the pointer (x, y) in the window `area` - z device units to a design unit, its rows sized for
    // their labels' widths -, flipped to the pointer's left or above it at the window's right or bottom edge, and kept in it
    void open(std::vector<Item> items, float x, float y, const Rect& area, float z, const Look& look, const Width& width, std::string from);
    void close() { open_ = false; }
    bool isOpen() const { return open_; }
    const Rect& box() const { return box_; }
    float zoom() const { return z_; }
    const std::string& from() const { return from_; }   // (the instance whose text it was opened on)
    int rowAt(float x, float y) const;   // (the item that can be chosen under a point; -1: none)
    bool hover(float x, float y);   // (the pointer's item highlighted - none off it, or on a separator or a disabled one: whether that changed)
    bool step(int by);   // (the keyboard's: the next item that can be chosen down - or up -, round, a row of swatches one stop; whether there is one)
    bool along(int by);   // (the keyboard's Left and Right along the active item's row of swatches, stopping at its ends; false: it is in none)
    const Item* active() const { return active_ < 0 ? nullptr : &items_[(size_t)active_]; }
    std::optional<Rect> activeSwatch() const;   // (the active item's cell in the window, when it is a swatch)
    // its drawing: each layer in its box's design units, a text layer's text beside it
    struct Layer {
        nlohmann::json layer;
        std::string text;
    };
    std::vector<Layer> layers() const;
    nlohmann::json toJson() const;   // (as shown: its items, the active one's index, its box)

private:
    bool chosenAt(int i) const { return i >= 0 && i < (int)items_.size() && items_[(size_t)i].enabled && !items_[(size_t)i].separator; }
    bool swatchAt(int i) const { return i >= 0 && i < (int)items_.size() && !items_[(size_t)i].swatch.empty(); }
    int rowStart(int i) const;   // (the first item of the row i is in: itself, but in a row of swatches)
    int stopAt(int i) const;   // (where a step down or up lands on the row beginning at i: its first item that can be chosen; -1: none)
    Rect cellOf(int i) const;   // (an item's room from the box's corner, in design units)
    void place(float k, const Width& width);   // (each item's room, and the panel's size)
    void swatchLayers(size_t i, std::vector<Layer>& out) const;
    std::vector<Item> items_;
    std::vector<float> tops_;   // (each item's top, from the box's, in design units)
    std::vector<float> lefts_;   // (each swatch's, from the box's)
    float h_ = 0;
    Look look_;
    Rect box_;
    float z_ = 1, w_ = 0;
    int active_ = -1;
    bool open_ = false;
    std::string from_;
};

}
