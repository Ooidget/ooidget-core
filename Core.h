#pragma once
// The headless reference core: documents, state patches and events, with time as an argument, go in; hit-tests, regions,
// the accessibility tree, animating, commands and focus requests come out. No Canvas and no operating system: what it
// needs from outside comes through the named ports below. OoidgetHost.h is this core with a Canvas renderer on top, and
// describes the format.
#include "ContextMenu.h"
#include "DrawList.h"
#include "Decorate.h"
#include "EditWrap.h"
#include "GlyphInk.h"
#include "Layout.h"
#include "Motion.h"
#include "Rect.h"
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ooidget_ui { class Script; }
namespace ooidget::detail {
struct DefExprs;
struct DefExprsHolder;
}
namespace ooidget_ui::wexpr { struct Program; }

namespace ooidget {

// --- Ports ---------------------------------------------------------------------------------------------------------
// Text as the renderer will lay it out. Without one the core estimates, as it does for a script's measure when headless.
struct TextMeasure {
    struct Line { float baseline = 0, height = 0, cap = 0, central = 0; };
    struct Ink { float left = 0, right = 0, advance = 0; };
    virtual ~TextMeasure() = default;
    // the layer's or run's font, weight, stretch and axes for the calls that follow; null puts the default back
    virtual void style(const nlohmann::json* layer) = 0;
    virtual void family(const std::string& name) = 0;   // (a script's measure: "" the default)
    virtual Line line(float size, bool bold) = 0;
    virtual Ink ink(std::wstring_view glyph, float size, bool bold) = 0;
    // the caret stops of a text on one line, in the style set: for each UTF-16 offset 0..n, its x from the line's start -
    // the last one the line's width - as the renderer lays out the text op that draws it (DrawList.h's TextOp). From ONE
    // layout of the whole line, the one that draws the text, so shaping, kerning and ligatures are its own; called once a
    // frame for an edited text layer (Core::textEditMarks). Default: each character's advance summed (ink), O(n) - no
    // kerning, no ligatures, left to right only: bidirectional text is not supported by it. A surrogate pair is measured
    // as its one character (ink given both units); the offset between its halves is no caret place and has the x where
    // the pair starts. A port that lays out text itself overrides it (native: Canvas::caretStops)
    virtual std::vector<float> stops(std::wstring_view text, float size, bool bold);
};
using Assets = std::function<const std::vector<unsigned char>*(const std::string& name)>;   // an asset's bytes; null: none
using ResolveFile = std::function<std::wstring(const std::string& file)>;   // a "fontFile" to a path
using ClipboardGet = std::function<std::string()>;

// A multi-line input's key, offered to the host before the edit takes it: the edited node's path, the key (DOM names: "Tab",
// "Enter", "a"), the modifiers held, and the edit as it stands - its text, caret and anchor (UTF-8 byte offsets)
struct EditKeyOffer {
    std::string path, key;
    bool shift = false, ctrl = false, alt = false;
    const std::string& text;
    int caret = 0, anchor = 0;
};
// What the host did with it: the edit's text, caret and anchor after it (an absent text: kept; an absent caret: kept as it
// was, or at the end of a new text; an absent anchor: the caret - nothing selected). One change, one undo step.
struct EditKeyReply {
    std::optional<std::string> text;
    std::optional<int> caret, anchor;
};
// the reply, none: the key is the edit's own (default)
using EditKeyHook = std::function<std::optional<EditKeyReply>(const EditKeyOffer&)>;
// a free-text edit as it stands: the node's path, its text, caret and anchor (UTF-8 byte offsets)
struct EditState {
    std::string path, text;
    int caret = 0, anchor = 0;
};
using ClipboardSet = std::function<void(const std::string&)>;
// What a layer kind the format lacks contributes: ops, or nothing (false), and then a Host op stands for it. No registry
// yet; it never sees a Canvas.
struct Extension {
    virtual ~Extension() = default;
    virtual bool emit(const std::string& kind, const nlohmann::json& layer, Rect box, const nlohmann::json& view, DrawOps& out) = 0;
};
// What a runtime's extensions add (the spec's Extensions page), as its plugins provide them (plugin/Plugins.h, or any):
// layer kinds, each drawn as the spec's own layers; expression functions; the extensions expressions may call into. The core
// knows none: without a host, a layer of an extension's kind draws its fallback, and an extension's function is null.
struct ExtensionHost {
    virtual ~ExtensionHost() = default;
    // a layer whose `kind` is an extension's: its drawing as the spec's layers (a JSON array, in a box w x h design units)
    virtual std::optional<nlohmann::json> layer(const std::string& kind, const nlohmann::json& layer, float w, float h, const nlohmann::json& state) = 0;
    virtual std::optional<nlohmann::json> function(const std::string& name, const nlohmann::json& args) = 0;
    virtual std::vector<std::string> names() const = 0;
};
using Clock = std::function<double()>;   // ms, only to time the core's own diagnostics: logic takes time as an argument

// a key pressed (interaction.md's k): key and code as a KeyboardEvent has them; left empty, what vk means. vk 0: a key no virtual key names
struct KeyEvent {
    int vk = 0;
    std::string key, code;
    bool shift = false, ctrl = false, alt = false, meta = false;
};

// Threads. A Core is not synchronised: calls on one Core must not overlap (one thread at a time, or the caller's own lock), and
// what findViews returns by reference is valid only until the tree is next built. Cores on different threads at
// once are the intended use: what they share across the process locks inside (FontOutlines, the compiled-expression and
// gradient caches), the layout-reads cache is per thread, and the host's ports (`measure`, `outlines`, the clipboard
// callbacks) are called on the calling thread. Core::uncompiled()'s process-wide diagnostic set is locked too (tests/Threads_test.cpp).
// SpscLatestValue.h is the one hand-off built for two threads.
class Core {
public:
    using json = nlohmann::json;
    using Resolve = std::function<const json*(const std::string&)>;   // a child's "use": that component's "widget"
    using ModuleOf = std::function<std::string(const std::string& name)>;

    Core();
    virtual ~Core();

    // --- Ports -----------------------------------------------------------------------------------------------------
    TextMeasure* measure = nullptr;
    // (faces whose outlines are here: a glyph's ink and advance read from them - the same numbers on every platform - the port
    // asked for the rest; unset, the port for all)
    std::shared_ptr<const FontOutlines> outlines;
    // (a path layer's several contours one ShapeOp - its `contours` - where it is drawn flat: a renderer that draws them as one
    // path, as the web's does; native's draws each)
    bool joinContours = false;
    Assets asset;
    ResolveFile resolveFile;
    ClipboardGet clipboardGet;
    ClipboardSet clipboardSet;
    EditKeyHook editKeyHook;   // (asked of every key a multi-line free-text edit is about to take; unset: none)
    Clock clock;
    Extension* extension = nullptr;
    ExtensionHost* extensions = nullptr;   // (what the runtime's plugins add: set before the first frame)
    // A behaviour's command, { method, params, from }. Unset: kept for takeCommands.
    std::function<void(const json& cmd)> onCommand;
    // A shared behaviour's source by its name.
    std::function<std::string(const std::string& name)> behaviourOf;

    // --- Documents and state in ------------------------------------------------------------------------------------
    static json runtimeWidget(const json& component, const std::string& name, const ModuleOf& moduleOf, const std::vector<std::string>& moduleNames = {});
    static std::string behaviourSource(const json& def, const std::function<std::string(const std::string&)>& of);
    // a component's shared interaction, as behaviourOf answers: its own "interaction" (or "behaviour") source - a bundle's
    // interaction with no imports (interaction.md) - else its widget's; "" when it has none
    static std::string sharedInteraction(const json& component);
    // literal: the tokens are a subtree's own (overrides over the environment's): a reference in an expression is its value there, not a read of env.tokens
    static json applyTokens(const json& v, const json& tokens, bool literal = false);
    static json slotsToFallbacks(const json& widget);   // (each slot layer with a fallback - and each of a kind unknown here: the fallback, in its box)
    static std::string tokenMarkup(const std::string& text, const json& tokens);   // (references inside markup: each that resolves its value, any other as written)
    static std::vector<std::string> uncompiled();   // (the layer expressions the compiler left to the script)
    bool slotFallbacks = false;   // a host that draws no slots (an authoring tool, a preview): each slot's fallback layer drawn in its place
    json tokens = json::object();   // design tokens, resolved: "{color.accent}" in a definition drawn as its value
    // A host that numbers its definitions: non-zero, it is believed - the definition at the same address under the same
    // number is the same, and is not hashed again each frame (a page's definition is hundreds of KB). 0: hashed each frame.
    uint64_t definitionVersion = 0;
    json styles = json::object();   // shared looks a layer names ("style": "flat")
    json force = json::object();   // states forced, as a browser's dev tools do: { "*" or a node's path: { hover, down, focus } }
    json state;   // the root's state (and, under "#children", each unbound child's own, by its identity: Core.cpp's ownKey)
    // A host that reports its writes (reportsChanges on): each key it sets, erases or changes in place in `state` is named
    // here, so a frame fingerprints only those keys instead of walking the whole state (a page's thousands). Off, or after
    // stateReplaced: the whole state is walked, as for a host that does not say. The core reports its own writes itself.
    bool reportsChanges = false;
    bool setState(const std::string& key, json value);   // written where it differs in type or value, and reported: whether it was
    bool eraseState(const std::string& key);   // erased where it was there, and reported: whether it was
    void stateChanged(const std::string& key);   // (a key the host changed in place)
    void stateReplaced();   // (the state put anew as a whole: walked whole at the next frame)
    // The state's version, for a host that skips work while what it reads is unchanged: raised by each write reported (the
    // host's and the core's own) and by each change a frame's walk finds unreported (verify mode, a host that does not
    // report). Numbered across every core in the process, so one core's version is never another's.
    // stateVersion(prefix): the latest of the keys that start with prefix (a whole key: its own and its longer namesakes'),
    // never older than the state's last replacement
    uint64_t stateVersion() const { return stateVersion_; }
    uint64_t stateVersion(std::string_view prefix) const;
    // A reporting host's check: each frame the whole state is walked as well, and each key whose fingerprint changed
    // unreported is named in missedChanges (and taken as changed). On with OOIDGET_VERIFY_CHANGES set, or by a test.
    bool verifyChanges = std::getenv("OOIDGET_VERIFY_CHANGES") != nullptr;
    std::vector<std::string> missedChanges;
    void applyPatch(const json& patch);   // a state patch from the host, into the root's state - its "#boxes" to setBoxes
    // the host's drawings, which decorated inputs draw by name (layers.md's "Boxes"): each member given under its name,
    // null removing it. Kept apart from the state - across roots too - until the host removes them
    void setBoxes(const json& patch);
    void reset();   // its state as the definition starts it
    void forget();   // (the definitions replaced: its tree dropped - nothing picked or hit until laid out again)
    // (what was laid out and kept of its drawing, all to be made again by the next frame - a face arrived, a picture was
    // made -, the definitions and the state the same: what is pressed, focused, edited and selected goes on. Until that
    // frame there is no tree: a host draws it before it gives input or asks what is where)
    void relayout();
    // (the tokens - the themes among them - about to change, the definitions the same: a press or key held is released
    // now, on the tree as it is; the next frame builds it in the new ones. An edit under way, the focus and the
    // selection go on)
    void tokensChanging() { releaseInputs(); }
    // one core shown to several people in turn, each with a state of their own (a host's sessions): the tree and what is kept
    // of its drawing are each one's, so a frame of one keeps what that one's last frame built, whoever's came between.
    // treeFor: the one the next frames are made for ("" the host's own, as at first); treeDrop: one gone, theirs forgotten
    void treeFor(const std::string& who);
    void treeDrop(const std::string& who);
    bool fillArea = false;   // (an app, "layout" or "fit" at its root, fitted to the area by layout::fitOf; off: its design size, fitted)
    bool fitArea = false;   // (any root fitted to the area by layout::fitOf, with no margin: a page's element it fills - @ooidget/web's fit)
    // (a part's "$menu" drawn by the core as the text menu is - at the pointer, its pick the part's menu(s, id) - for a host
    // with no menu of its own, native's; off: a "$menu" command, the host's to show and answer by menuChosen - the web's)
    bool drawsMenus = false;
    unsigned caretBlinkMs = 0;   // (the caret's blink, on and off; 0: blinkDefaultMs, the platform's, which the host sets)
    unsigned blinkDefaultMs = 530;
    bool ctrlHeld = false, altHeld = false;
    int pressButton = 0;   // (a behaviour's ui.ctrl, ui.alt, ui.button)
    bool shiftHeld = false;   // (Shift held: a behaviour's ui.shift)
    void setModifiers(bool shift, bool ctrl, bool alt = false)
    {
        shiftHeld = shift;
        ctrlHeld = ctrl;
        altHeld = alt;
    }
    void setButton(int button) { pressButton = button; }   // (the button of the press that comes next: ui.button, 0 left, 1 middle)

    // The state the widget starts with in place before any frame, the members the host gave kept: what a host reads
    // as its state from the first, none of it a change the interface made.
    void startState(const json& widget, const Resolve& resolve);

    // The tree built and laid out for this frame, nothing evaluated for drawing. pixelScale: device pixels per unit; a set
    // zoom puts the origin on a whole one.
    void layoutAt(const json& widget, Rect area, const Resolve& resolve, float zoom, float pixelScale, double nowMs);
    // layoutAt, and its motions stepped: a headless app's frame
    void stepHeadless(const json& widget, Rect area, const Resolve& resolve, float zoom, float pixelScale, double nowMs);

    // A frame: laid out, its motions stepped to nowMs, the draw list out
    Frame frame(const json& widget, Rect area, const Resolve& resolve, float zoom, float pixelScale, double nowMs);
    Frame evaluate();   // (the list of what layoutAt laid out)
    // What a renderer may keep: the plan's pictures follow these. Off, everything is planned anew each frame; the ops are the same.
    bool retain = true;   // (nodes' unchanged drawings reused as pictures)
    bool retainLayers = true;   // (a changing node's unchanged layers kept by runs)
    // text layers live, in ClearType, as Chrome draws text on Windows - never into a kept (transparent) picture; false: grey, in the pictures with the rest
    bool clearText = true;
    int onlyLayer = -1;   // (an authoring tool's layer view: the root's layer k alone - its children not drawn; -1 all)
    bool reducedMotion = false;   // (motion.md: the user prefers it, so each motion is at its target at once)
    bool resizing = false;   // (env.resizing: the host is resizing the area - orientation and arrangements hold their choice for a margin)
    json hostEnv = json::object();   // (expressions.md's env, what only the host knows: shape, hover, rotary, dark, themes; the rest is the core's)
    bool resizeGlide = false;   // (the web's: a fitted root resized, each part eased from where it was over 220 ms)
    void startGlide();   // (each part eased from where it is now to wherever the next frames put it)

    // --- Events in: each returns true when something it shows changed -----------------------------------------------
    bool pointerMove(float x, float y, double nowMs);
    bool pointerDown(float x, float y, double nowMs);
    bool pointerUp(float x, float y, double nowMs);
    bool pointerCancel(double nowMs);
    bool modalOpen() const;
    bool contextMenu(float x, float y, double nowMs);
    bool auxClick(float x, float y, double nowMs);   // (a middle button's click: the "auxclick" of the part under it, or of the first above it that has one)
    // (+ away from the user. With Shift alone held, over a part that takes the wheel across before it takes it up and
    // down, it goes there instead, turned down as to the right: a mouse with no horizontal wheel)
    bool wheel(float x, float y, float notches, double nowMs);
    bool wheelAcross(float x, float y, float notches, double nowMs);   // (a horizontal wheel or swipe, + to the right: to the nearest part's `wheelAcross` handler; none: nothing)
    bool key(const KeyEvent& e, double nowMs);
    bool hasShortcut(const KeyEvent& e) const;   // Hosts may offer declared shortcuts before their own accelerators.
    bool keyUp(const KeyEvent& e, double nowMs);
    bool key(int vk, bool shift, bool ctrl, bool alt, double nowMs) { return key(KeyEvent{ vk, {}, {}, shift, ctrl, alt, false }, nowMs); }
    bool character(wchar_t ch, double nowMs);
    bool editCommand(const std::string& what, double nowMs);
    bool menuChosen(const std::string& path, const json& id, double nowMs);   // ($menu's answer: menu(s, id, ui) of the part that opened it)
    // interface.md's method: source, an ECMAScript function (modules: what it needs first); empty, the root interaction's handler. Called with the root's view and args
    bool callMethod(const std::string& modules, const std::string& source, const std::string& handler, const json& args, double nowMs);

    // --- What comes out --------------------------------------------------------------------------------------------
    bool animating() const { return animating_; }
    std::vector<json> takeCommands() { return std::exchange(commands_, {}); }   // (those no onCommand took)
    // the focus a behaviour asked for since last asked ("$focus"): the path now focused; false when none asked
    // focus and the host's own order (input.md): Tab past the last focusable, or Shift+Tab before the first, clears the focus and
    // says so here, once: 1 forwards, -1 backwards, 0 not. The host focuses its next control; focus coming back lands by focusIn.
    int takeFocusLeft() { return std::exchange(focusLeft_, 0); }
    bool focusIn(bool back);   // (from the host: on the first focusable, or the last coming back; false when nothing to focus, or focused already)
    void focusOut();   // (the host took it away: an edit committed, nothing focused, nothing reported)
    // the host's own move of the focus: the shown node at `path` (an edit under way elsewhere committed first), kept in view;
    // `visible`: its focus ring shown, as after a key. false: none there, or hidden - the focus as it was
    bool focusPath(const std::string& path, bool visible = false);
    // the focused node as { path, use?, id? } ("" the root; use: its component; id: its entry's key, else id); null: none
    json focusedNode() const;
    std::string identityAt(const std::string& path) const;   // (the node's entry's key, else id; empty: none, or no such node)
    std::optional<EditState> editState() const;   // (the free-text edit under way: its text and where its caret and selection stand; none: not editing one)
    // the path of the first shown node whose entry's "key", else "id", is `identity`; none: there is none
    std::optional<std::string> pathOfIdentity(const std::string& identity) const;
    std::string focusedComponent() const;   // focused instance's component name; empty for no focus or the root
    bool takeFocusRequest(std::string& path)
    {
        if (!focusAsked_) return false;
        focusAsked_ = false;
        path = focusSet_ ? focus_ : std::string();
        return true;
    }
    json boxes() const;   // the last frame's boxes, every node drawn: { path: [x, y, w, h] as drawn, in the root's design units }
    json nodes() const;   // the same, each with its component: { path: { "r": [x, y, w, h], "use": name } } (SpacingAudit's input)
    json slots() const;   // the last frame's slots, each drawn: { name: [x, y, w, h], in the root's design units }
    json accessibility() const;   // the last frame's tree: { path, role, name, rect, focusable, focused, checked?, value?, children }
    json inputTargets() const;   // visible instances with pointer handlers, text inputs or focus; rectangles in design units
    bool inputTargetAt(float x, float y, std::string& path) const;   // explicit input owner at a device point, including bubbling
    bool hit(float x, float y, std::string& path) const;   // the instance under a point, in device units
    std::string regionAt(float x, float y) const;
    Rect findWhere(const std::string& key, const json& value) const;
    // every node shown whose state holds key: its state and its box, in drawing order (a host's map of what is where -
    // its knobs by the parameter each names)
    std::vector<std::pair<json, Rect>> findAll(const std::string& key) const;
    // findAll without a copy of each view: each one where the tree keeps it, valid until the tree is next built or laid
    // out (a host reading what is where once a frame, its views hundreds)
    struct FoundView {
        const json& view;
        Rect box;
    };
    std::vector<FoundView> findViews(const std::string& key) const;
    std::vector<Rect> kidBoxes(size_t child) const;   // (the root's child entry: each of its items, as laid out; none when hidden)
    // the root's grid as last laid out, on the canvas: its inner box and each column's and row's start and size (none: not a grid)
    struct Grid {
        bool on = false;
        Rect inner;
        std::vector<std::pair<float, float>> columns, rows;
    };
    const Grid& rootGrid() const { return rootGrid_; }
    std::string slotAt(float x, float y, Rect* r = nullptr) const;
    struct Pick {
        bool hit = false;
        std::string use, path;
        Rect r;
        int layer = -1;
        Rect layerR;
        std::string layerKind;
    };
    Pick pick(float x, float y) const;
    bool editing() const { return edit_.active; }
    // where the edit's caret stands, as the last frame laid it out - shown or in its blink's off half, at a selection's
    // moving end -, in the frame's units: where a host puts an input method's composition; none while nothing is edited
    std::optional<Rect> caretRect() const { return edit_.caretBox; }
    bool contains(float x, float y) const { return root_.r.contains(x, y); }
    bool pressed() const { return downSet_; }
    Rect bounds() const { return root_.r; }
    float zoom() const { return root_.z; }
    std::string error;   // the last script or expression error ("" none)
    struct FocusReturn {
        std::string owner, back;
        bool backSet = false;
    };
    struct ShownOverlay {   // (an overlay shown when last settled, and its box then, in design units)
        std::string path;
        float w = 0, h = 0;
    };
    struct FocusState {
        std::string focus;
        bool set = false, visible = false;
        std::vector<FocusReturn> returns;
        std::vector<ShownOverlay> shown;
    };
    FocusState focusState() const { return { focus_, focusSet_, focusVisible_, focusReturns_, overlaysShown_ }; }
    void setFocusState(FocusState f)
    {
        focus_ = std::move(f.focus);
        focusSet_ = f.set;
        focusVisible_ = f.visible;
        focusReturns_ = std::move(f.returns);
        overlaysShown_ = std::move(f.shown);
    }
    // the hovered widget's "tooltip" expression: its text and box; false when none shows
    bool takesInput(float x, float y) const;   // (something other than the root would take a press here)
    bool tooltip(std::string& text, Rect& under, float* beside = nullptr) const;   // (beside: its "tooltipBeside", how far past the widget's right edge it sits; negative: under it)
    bool tooltipLive(std::string& text, Rect& under) const;   // (a value's tip, "tooltipLive": shown at once, kept while its part is pressed)
    float pointerX() const { return pointerX_; }
    float pointerY() const { return pointerY_; }
    std::string cursor() const;   // the "cursor" of the part pressed, else under the pointer, or of the nearest above it with one; empty: the host's own
    bool editingFree() const { return edit_.active && edit_.free; }   // (free text, as against a mask's digits)

    // --- Text selection (layers.md's "Text selection"): the root's one selection over its selectable layers ---------
    // A place in a selectable layer's text: its instance's path, the layer's index, and UTF-16 units into its text
    struct TextPoint {
        std::string path;
        size_t layer = 0;
        uint32_t offset = 0;
        bool operator==(const TextPoint&) const = default;
    };
    json selection() const;   // { anchor, focus }, each { path, layer, offset }; null while nothing is selected
    // the selection set as selection() gives it - checked against the tree by the next frame, as a drag's is -, or null:
    // nothing selected, its menu closed (a host's page replaced under it). Throws on a malformed one
    void select(const json& range);
    // what a copy gives: each layer's selected text, two line feeds between layers - between two cells of one table
    // (a layer's "cell"), a tab in a row and a line feed between rows
    std::string selectionText();
    json contextMenuShown() const { return menu_.toJson(); }   // (the context menu open over the text: its items, active row, box; null)

    // --- Diagnostics ------------------------------------------------------------------------------------------------
    bool compiled = true;   // (layer views from the compiled expressions; off: every one from the script)
    size_t nativeViews = 0, scriptViews = 0, subtreesKept = 0, subtreesBuilt = 0, nodesPlanned = 0, nodesEvaluated = 0,
           nodesReused = 0,   // (nodesPlanned: bodies planned, not reused; nodesReused: of those evaluated, each whole as last evaluated - Node::evaluated)
        layoutsHeld = 0;   // (of those built, laid out as before: Node::layoutKey)
    float jsMs = 0;
    size_t jsBytes = 0;
    std::map<std::string, int> jsCalls;
    // the work done so far, counted (never timed): what the perf benches hold to their baselines, a frame's as the difference
    // of two. Every key a whole number that grows; the web's oo_get(6) and a host's profile give the same object
    json work() const;

protected:
    struct Edit {
        bool active = false;
        std::string path;
        size_t layer = 0;
        std::string mask, text;
        int caret = 0, anchor = 0;
        std::vector<std::pair<float, float>> glyphs;
        Rect line;
        std::optional<Rect> caretBox;   // (caretRect's)
        bool selecting = false;
        bool fresh = false;   // (just begun: the first digit typed starts a new number)
        bool free = false;   // (free text - "input": { "text": true }: any characters, no mask)
        double since = 0;   // (the caret's blink restarted: as editing begins, at each key, click, change)
        float placeX = -1, placeY = -1;   // (a click's place: the caret put there once its glyphs are laid out - an empty field's too)
        float scrollX = 0;   // horizontal viewport of a clipped input, never document state
        float emptyX = 0;   // (an empty field: where its caret stands)
        // a multi-line input's (layers.md: "multiline"): Up and Down's goal x, as the caret's x from the box's left - none
        // until one is pressed -, the caret at a word-broken line's end rather than the next one's start, the caret moved
        // since its view last scrolled to it
        bool multiline = false;
        float goalX = -1;
        bool upstream = false, reveal = false;
        bool atTop = false;   // (a "goTo": the caret's line to the top of the view at the next layout)
        struct Snap {
            std::string text;
            int caret = 0, anchor = 0;
        };
        std::vector<Snap> undo, redo;
    } edit_;
    void snapshot();
    bool offerEditKey(const KeyEvent& e, bool ctrl);   // (editKeyHook's: whether the host took the key)
    void applyEditReply(const EditKeyReply& r);
    int wordStep(int from, bool forward) const;
    struct Node;
    struct InputHit {
        const Node* n = nullptr;
        size_t layer = 0;
    };
    InputHit inputAt(float x, float y) const;
    InputHit inputOf(const Node& n) const;   // (its input a press or a key on it begins - not one with "activate": "key")
    InputHit editableInputOf(const Node& n) const;   // (any input of it: what "$edit" and F2 on the selected option begin)
    InputHit inputWhere(const Node& n, bool (*takes)(const json& layer)) const;
    Rect inputRect(const Node& n, size_t layer) const;   // (an input layer's box in its part's own units)
    // (asked outside a frame, as the part is now, by the functions a frame draws it by: a layer's { show, box (its boxExpr's,
    // else null) }; whether its "when" hides it)
    json layerNow(const Node& n, size_t layer) const;
    bool layerHidden(const Node& n, size_t layer) const;
    json motionsOf(const Node& n) const;
    void editRequested(const Node& n, const json& target);   // (a result's "$edit": true - its input's edit begun)
    const Node* pressTarget(const Node* n) const;   // (what takes a press on n: the first up from it that has a use for one)
    bool ownsInput(const Node& n) const;   // diagnostic distinction: pressTarget's decorative fallback is not a control
    void beginEdit(const Node& n, size_t layer);
    void endEdit(bool commit);
    int placeAt(float x) const;
    void placeCaret(float x, float y);   // (the caret where the pointer is: along the line, a multi-line input's by its line too)
    void placeClick(float x, float y);   // (an edit begun by a click: the caret there - at once where the text is laid out)
    void selectWord();
    void typeDigit(char d);
    void erase(bool forward);
    void clearSelection();
    void liveCommit();
    struct Drawn {
        std::string path;
        int layer;
        Rect r;
        std::string kind;
    };
    struct Node {
        const json* def = nullptr;
        std::string path, scriptKey;
        Rect r;
        float z = 1;
        std::vector<Node> kids;
        const json* entry = &noEntry;   // (its parent's child entry - in its parent's definition, as def is: bind, each / bindItem, frame, basis, flex, when)
        static const json noEntry;   // (the root's: none)
        int item = -1;   // (a repeated child: its item's index in the parent's array)
        bool hidden = false;   // (its entry's "when" false, or collapsed past its minScale: no box, not drawn, not hit)
        float fade = 1, opacity = 1;   // (collapsing: its share of its room - below half, no input - and how faint it is drawn)
        std::shared_ptr<const json> viewP;   // (its state as it sees it - this frame's; shared, reused while unchanged)
        uint64_t viewHash = 0;   // (its fingerprint: from its keys' - unchanged while nothing it reads changed)
        std::shared_ptr<const std::map<std::string, uint64_t>> keyHash;
        std::shared_ptr<const std::map<std::string, uint64_t>> rootRefs;
        // (every root key it and its shown descendants read, made when first asked and dropped when it is built again: a
        // kept subtree checked against the keys that changed, not by walking it)
        std::shared_ptr<const std::unordered_set<std::string>> subtreeRefs;
        // (what its children's places were worked out from - its definition, box, zoom and the frame's settings - and the
        // root frame they were last current at: the same, and none of the keys its layout reads changed, they hold)
        uint64_t layoutKey = 0, laidOut = 0;
        const json& view() const;
        float contentW = 0, contentH = 0;   // (its children's extent, its own units, unscrolled)
        bool overlay = false;   // (its entry's "overlay": drawn over everything, hit first)
        // (its children's indexes as last drawn - by zIndex, the order listed among equals - for the pointer to take them in
        // the same order; empty while none of them has a zIndex, and once it is built again, until it is drawn: made anew)
        std::vector<uint32_t> stack;
        uint64_t buildKey = 0;   // (what its subtree was built from: the same, the subtree kept)
        bool movingLayout = false;   // (it or a part of it placed by motions: built again each time, never kept)
        uint64_t referencesFrame = 0;   // (last successful retained-subtree validation)
        uint64_t defKey = 0;   // (its definition and its script: what is compiled of it and known of its layers, by this -
        //  never by its script alone, which two definitions with nothing computed share)
        uint64_t built = 0;   // (a number new each time build changes it - built again, or its parent built again, which sets its
        //  entry, its fade; the same: nothing of it changed since. 0: never built - a use layer's inner node)
        // (its own evaluation - its children's aside - as last made, when nothing in it was on its way: no plan made, no motion
        // moving. Reused whole while what it read is the same: its build, the frame's settings, the ui it reads, the light)
        struct Evaluated {
            uint64_t built = 0, frame = 0, ui = 0;
            uint32_t uiReads = 0;
            float lightIn = 0, lightOut = 0;
            bool passThrough = false;
            DrawNode d;
            std::vector<Drawn> drawn;
        } evaluated;
    };
    std::vector<const Node*> overlays_;
    std::vector<const Node*> indexedOverlays_;   // (the overlays shown, as reindex last listed them: until the tree is built again)
    bool applyResult(const Node& n, json j);
    void dismiss(const Node& n);
    std::vector<const Node*> focusables() const;
    void moveFocus(bool back);
    void revealFocus();
    void requestFocus(const Node& n, const json& target);
    bool offerKey(const Node& n, const nlohmann::json& event, bool ctrl, bool alt);
    bool releaseKey(const std::string& code, const nlohmann::json& event);
    void releaseKeys();
    void releaseInputs();
    std::map<std::string, std::pair<std::string, nlohmann::json>> heldKeys_;
    std::string textOf(const Node& n, const nlohmann::json& source) const;   // (an expression's value as text, of this node)
    bool settleFocus();
    bool focusVisible_ = false, focusAsked_ = false;
    int focusLeft_ = 0;
    std::vector<FocusReturn> focusReturns_;
    std::vector<ShownOverlay> overlaysShown_;
    std::vector<json> commands_;
    void emitCommand(json cmd);
    std::unique_ptr<ooidget_ui::Script> script_;
    ExtensionHost* declared_ = nullptr;   // (the host whose extensions the script knows)
    std::map<std::string, std::shared_ptr<const json>> kindDefs_;   // (a layer of an extension's kind: the widget its drawing makes, by path and layer)
    std::map<std::string, size_t> loaded_;
    Node root_;
    uint64_t defHash_ = 0;
    json def_;
    const json* versionedAt_ = nullptr;
    uint64_t versionedIs_ = 0, versionedHash_ = 0;   // (the numbered definition last hashed)
    uint64_t definedWidgetHash_ = 0;   // (the widget the state's definition was last made of, its tokens apart)
    std::unordered_map<std::string, std::pair<const json*, json>> tokenUses_;
    uint64_t tokensHash_ = 0;
    // (the tokens in scope below a component or an entry that overrides some - "tokenOverrides" - each a scope of its own, numbered from 1,
    // 0 being the tokens themselves, motion's built-ins under them: the scopes made from the tokens as they are, gone with them)
    json tokensEff_ = json::object();
    std::deque<json> tokenScopes_;
    std::unordered_map<uint64_t, uint32_t> tokenScopeIds_;
    const json& tokensIn(uint32_t scope) const { return scope ? tokenScopes_[scope - 1] : tokensEff_; }
    const json& tokensFor(const Node& n) const
    {
        const uint32_t scope = n.def ? scopeOf(*n.def) : 0;
        return scope ? tokensIn(scope) : tokens;
    }   // (what a node's markup reads)
    uint32_t scopeWith(uint32_t parent, const json* own, const json* entry);   // (the scope below parent with own's overrides and then entry's; parent itself if there are none)
    static uint32_t scopeOf(const json& def)
    {
        const auto it = def.find("__tokenScope");
        return it != def.end() && it->is_number_unsigned() ? it->get<uint32_t>() : 0;
    }
    // (a component named, as the scope it is used in has it: its tokens applied, its descendants' scope set in it)
    std::function<const json*(const std::string&, uint32_t, const json*)> resolveIn_;
    Resolve resolve_;
    std::string hover_, down_;
    std::string hoverRegion_, downRegion_;
    bool hoverSet_ = false, downSet_ = false;
    float pressX_ = 0, pressY_ = 0;
    json pressState_;
    bool dragged_ = false;
    double now_ = 0;   // (the time of the frame or event being handled, ms on the host's clock)
    double lastClick_ = -1e18;
    float lastClickX_ = -1e9f, lastClickY_ = -1e9f;
    struct ClickAt {
        std::string path;
        double at = -1e18;
        float x = -1e9f, y = -1e9f;
    } clicked_;   // (the last click a part took: a second soon after, near it, is a double click)
    struct Tween {
        float from = 0, to = 0, value = 0;
        double t0 = 0;
        ooidget_ui::motion::State st;
        float shown = 0;   // (the value last stepped to)
    };
    std::map<std::string, std::map<std::string, Tween>> tweens_;
    json motion_ = json::object();
    bool animating_ = false;
    struct ViewOut {
        std::shared_ptr<const json> view;
        uint64_t hash = 0;
        std::shared_ptr<const std::map<std::string, uint64_t>> keys;
        std::shared_ptr<const std::map<std::string, uint64_t>> rootRefs;
        uint64_t definitionHash = 0;
    };
    ViewOut makeView(const json& def, const std::string& path, const json& entry, int item, const ViewOut* parent);
    struct ViewCache {
        uint64_t hash = 0;
        std::shared_ptr<const json> view;
        std::shared_ptr<const std::map<std::string, uint64_t>> keys;
        size_t sources = 0;
        bool staticRootValid = false;
        uint64_t staticRootInputs = 0, staticRootLocalInputs = 0, staticRootFrame = 0;
        std::shared_ptr<const std::map<std::string, uint64_t>> staticRootRefs;
        const json* entry = nullptr;
        uint64_t entryOwnerHash = 0, entryHash = 0, defHash = 0;
    };   // (sources: its keys' sources counted, a key twice twice)
    std::shared_ptr<std::map<std::string, uint64_t>> rootKeys_ = std::make_shared<std::map<std::string, uint64_t>>();   // (the root's, kept and updated in place)
    uint64_t rootFrame_ = 0;
    std::vector<std::string> changedRootKeys_;
    uint64_t childStateHash_ = 0;
    bool childStateChanged_ = true;   // (the root's "#children", hashed once a frame: did any child's own state change)
    uint64_t rootHashSum_ = 0;   // (the root's keys' shares summed, kept as they change: the root view's hash)
    std::vector<std::string> reported_;   // (the keys written since the last frame, as reported - a key twice: twice)
    bool walkWhole_ = true;   // (the next frame walks the whole state: the first, a host that does not report, a state put anew)
    // (every default of the definition's state in the state since a frame last merged them, and no key erased since - by
    // eraseState, taken out in place, put anew or missed: a reporting host's frame skips the merge, a walk of thousands of keys)
    bool defaultsHeld_ = false;
    void noteChange(const std::string& key);   // (a key written: its version, and in the next frame's list for a reporting host)
    static uint64_t nextStateVersion();
    uint64_t stateVersion_ = nextStateVersion();
    uint64_t replacedVersion_ = stateVersion_;   // (the state's last replacement's: every key's at least)
    std::map<std::string, uint64_t, std::less<>> keyVersions_;   // (each key written since: its last write's version)
    void stampKey(const std::string& key);   // (a key written: a new version, its own)
    std::unordered_map<std::string, ViewCache> viewCache_;
    void build(Node& n, const json& def, const std::string& path, const json& entry, int item, const ViewOut& view, Rect r, float z);
    static const std::unordered_set<std::string>& subtreeRefsOf(Node& n);   // (Node::subtreeRefs, made if it is not)
    // (the state keys a definition's own layout reads - its children's when, basis, x, y and frame, its scroll - made once a
    // definition; null when it cannot be known: an expression the script evaluates, or a layout that keeps state of its own)
    const std::unordered_set<std::string>* layoutReadsOf(const json& def);
    std::unordered_map<const json*, std::pair<uint64_t, std::shared_ptr<const std::unordered_set<std::string>>>> layoutReads_;
    // (a child of a held layout as last frame left it: kept with nothing made or hashed - true - when none of the keys that
    // changed is one its view binds or its subtree reads)
    bool untouched(Node& k, const json& def, const json& entry, uint64_t ownerHash);
    ViewCache* heldView(const Node& k, const json& def, const json& entry, uint64_t ownerHash);   // (its cached view, still current: or null)
    bool readsChanged(const std::unordered_set<std::string>* subtree, const std::map<std::string, uint64_t>& bound, const json& entry) const;
    uint64_t heldDefHash_ = 0;   // (the definitions and tokens defHashes_ and scriptKeys_ were made under)
    json viewFrom(const Node& n, const json& parentView) const;
    json viewKey(const Node& n, const json& parentView, const std::string& key) const;   // (one key of it)
    double num(const json& v, const json& s, const json& u, double fallback, const json* m = nullptr);   // (m: its motions, as a layer's frame reads them)
    bool condition(const json& v, const json& s, const json& u, const json* m = nullptr);
    std::string scriptExpression(const char* fn, const std::string& src, const json& s, const json& u, const json* m);   // (the root's script's fn of src compiled)
    json arrangeEvaluated(const json& L, const json& s, const json& u);   // (layout.arrange's expressions as numbers; L itself when it has none)
    std::vector<Drawn> drawn_;
    std::unordered_map<std::string, const Node*> index_;
    float pointerX_ = -1e9f, pointerY_ = -1e9f;
    std::string focus_;
    bool focusSet_ = false;
    std::string ensureScript(const json& def);
    std::string makeScript(const json& def);
    std::unordered_map<const json*, std::string> scriptKeys_;
    std::unordered_map<const json*, std::pair<size_t, std::string>> scriptMemo_;
    std::unordered_map<const json*, uint64_t> defHashes_;
    uint64_t defHashOf(const json& def);   // (this frame's hash of a definition: made once, by its address - kept no longer than the frame)
    uint64_t defKeyOf(const json& def, const std::string& scriptKey);   // (Node::defKey: this frame's hash of the definition, with its script)
    uint64_t ownHash_ = 0;
    json viewOf(const Node& n) const;
    void write(const Node& n, const json& partial);
    const Node* find(const std::string& path) const;
    const Node* at(float x, float y, bool pointer = true) const;
    bool pointerExcluded(const Node& n) const;
    std::string regionOf(const Node& n, float x, float y) const;
    Rect tipBox(const Node& n) const;   // (what its tooltip is about: the region under the pointer, else the part)
    json valueOf(const Node& n, const std::string& source) const;   // (an expression's value, by the script when not compiled)
    json ui(const Node& n) const;
    struct UiOf {
        bool hover, down, focus, focused, pointer;
        const std::string* region;
        float w, h, contentW, contentH, px, py;
    };
    UiOf uiOf(const Node& n) const;
    uint64_t uiHash(const Node& n, uint32_t reads) const;   // (the parts of ui(n) named by reads (CoreDetail's UiReads), hashed with no JSON made: each part, each frame)
    const detail::DefExprs& exprsOf(const Node& n);   // (its definition's expressions, compiled once)
    struct AskedOf {
        uint64_t key = 0;
        json value;
    };   // (what the script said of a node, reused while the view and the ui it reads are the same)
    std::unordered_map<std::string, AskedOf> motionTargets_, lights_;
    uint64_t askedKey(const Node& n, uint32_t reads) const;
    bool call(const Node& n, const char* fn, const json& args);
    std::string inputCommit(const Node& n, int layer, const json& value);
    // (compiled: { params, source } - a function the core compiles for the script, its first argument; the sandbox has no Function)
    std::string js(const std::string& key, const char* fn, const std::string& args, const std::pair<const char*, std::string>& compiled = { nullptr, {} });
    json stepMotions(const Node& n, const json& nv);
    // evaluation: each node's layers to ops, its plan of what keeps
    void evalNode(const Node& n, std::vector<DrawNode>& out);   // (an error thrown inside names the component it came from)
    void evalNodeBody(const Node& n, std::vector<DrawNode>& out);
    // (Node::evaluated's keys: the frame's - every setting evaluation reads, the same for every node; 0 none reused this frame -
    // and the ui a node reads, as uiOf has it with nothing forced; 0 for none)
    uint64_t evalFrame_ = 0, evalEpoch_ = 0, buildSerial_ = 0;
    uint64_t uiStamp(const Node& n, uint32_t reads) const;
    void evalShape(const std::string& scriptKey, const std::string& path, float z, size_t index, const json& layer, Rect box, const json& s, const ShapeOp& shell, DrawOp head, DrawOps& out);
    RunsOp evalRuns(const Node& n, size_t i, const json& layer, Rect box, json texts, std::string& drawing);
    std::string runPainterScript(const std::string& key, const std::string& source, const std::string& args, const std::string& slot);   // (slot: whose - failing, its last good calls)
    std::unordered_map<std::string, std::string> goodPaints_;
    std::unordered_map<std::string, json> goodViews_;   // (what a script last made, kept for when one fails)
    std::unordered_map<uint64_t, std::shared_ptr<detail::DefExprsHolder>> compiled_;   // (by Node::defKey)
    std::unordered_map<std::string, bool> svgHasText_;   // (a computed fragment that has written text: its text live)
    std::unordered_map<size_t, json> sampleMemo_;   // (a gradient function's samples)
    struct EdgeMemo {
        uint64_t inHash = 0;
        json deps;
        std::vector<float> out;
    };
    struct EdgeCode {
        std::shared_ptr<const ooidget_ui::wexpr::Program> program;
        std::vector<std::string> reads;
    };   // (no program: the script's; compiled, what it reads known from its source)
    std::unordered_map<std::string, EdgeCode> edgeCode_;
    const EdgeCode& edgeCodeOf(const json& edge);
    std::map<std::string, EdgeMemo> edgeMemo_;
    struct Retained {
        // (where something kept was planned: moved - its key holds whole pixels away, a scroll - moved there with it)
        struct At {
            float x = 0, y = 0;
            void move(const Rect& drawn, std::shared_ptr<const DrawSegments>* body, DrawSegments* text, std::vector<Drawn>* parts);
        } bodyAt, drawnAt, textAt;   // (body's; drawn's; text's and textDrawn's)
        uint64_t hash = 0, pictureHash = 0, textHash = 0;
        int stable = 0;
        bool readsPlace = true;   // (its view read where it is in the root - ui.rootBox, ui.rootSize -, or may have)
        std::vector<Drawn> drawn, textDrawn;
        json view;
        std::shared_ptr<const DrawSegments> body;
        DrawSegments text;   // (its body, and a kept node's live text, as last planned)
    };
    uint64_t frameHash_ = 0;   // (this frame's: how the host has the core draw - styles, clearText, joinContours, retainLayers)
    std::unordered_map<std::string, Retained> retained_;
    struct KeptRun {
        uint64_t hash = 0;
        std::shared_ptr<const DrawOps> ops;
        std::vector<Drawn> drawn;
    };
    struct LayerRuns {
        std::vector<uint64_t> hash;
        std::vector<int> same;
        std::unordered_map<uint64_t, KeptRun> runs;
    };
    std::unordered_map<std::string, LayerRuns> layerRuns_;
    uint64_t liveTick_ = 0;
    struct LayerReads {
        char kind = 1;
        bool light = false, slot = false, text = false, svgExpr = false, textColourRef = false;
        std::vector<std::string> keys;
    };   // (slot: the host's, drawn live every frame)
    std::unordered_map<uint64_t, std::vector<LayerReads>> layerKinds_;   // (by Node::defKey)
    double clockMs() const { return clock ? clock() : 0; }
    bool usesEnv_ = false;
    uint64_t envHash_ = 0;
    float envW_ = 0, envH_ = 0, envDensity_ = 1;   // (env: told to the scripts once one reads it, and when it changes)
    float pixelScale_ = 1;   // (this frame's device pixels per canvas unit: children's boxes snapped to them)
    unsigned char orientation_ = 0;
    float frameAspect_ = 0;   // (env.orientation and env.frameAspect, of the area before scaling)
    std::map<std::pair<const json*, int>, std::pair<uint64_t, json>> presented_;   // (a component as one of its presentations shows it, its overrides merged; by address, checked by hash)
    struct ArrangedAt {
        std::vector<size_t> kids;
        layout::Arranged a;
    };   // (an arranged container's last choice, and the children it was made of)
    std::unordered_map<std::string, ArrangedAt> arranged_;
    Grid rootGrid_;
    const json& presentedDef(const json& def, int k);
    std::map<std::pair<const json*, std::string>, std::pair<uint64_t, json>> profiled_;
    const json& profiledDef(const json& def, const json& view, Rect box, float zoom);
    void pushEnv();
    std::unordered_map<std::string, Rect> glideFrom_;
    double glideT0_ = 0;
    float glideE_ = 1, glideW_ = 0, glideH_ = 0;   // (each part's box as the glide began, from the root's corner in its units)
    struct FrameParts { double hash = 0, build = 0, view = 0, shape = 0, text = 0, svg = 0, use = 0; } parts_;   // (hash: the widget's, each frame)
    // (another person's tree and what is kept of it, while the frames are someone else's: swapped in and out by treeFor)
    struct Tree {
        Node root;
        std::vector<Drawn> drawn;
        std::unordered_map<std::string, ViewCache> viewCache;
        std::unordered_map<std::string, Retained> retained;
        std::unordered_map<std::string, LayerRuns> layerRuns;
        std::unordered_map<std::string, ArrangedAt> arranged;
        std::unordered_map<std::string, AskedOf> motionTargets, lights;
        std::map<std::string, EdgeMemo> edgeMemo;
    };
    std::map<std::string, Tree> trees_;
    std::string treeOf_;
    void swapTree(Tree& t);
    void reindex();   // (index_ and overlays_ of the tree as it is: after a frame's build, or another's tree swapped in)
    float light_ = 270;

    // makeView's stages (Core.cpp): the root's view; a child's with root references - a static one kept while its inputs
    // are the same -; any other child's, from its sources, patched in place where it can be
    struct ViewSources;
    uint64_t rootKeyShare(const std::string& key) const;   // (a root key's fingerprint as a root reference records it; 0: none)
    template <class F> void eachViewKey(const ViewSources& v, const F& f) const;
    template <class F> static void eachBoundKey(const ViewSources& v, const F& f);
    template <class F> static void eachItemKey(const ViewSources& v, const F& f);
    template <class F> void eachViewWith(const std::string& key, const F& f) const;   // (findAll's and findViews' walk: each shown node whose view holds key, in drawing order)
    ViewOut rootView();
    void walkRootKeys(bool verifying);   // (every root key's fingerprint brought up to date, side by side with the state)
    void refreshRootKey(const std::string& key);   // (one reported key's)
    void rootKeyChanged(const std::string& key, bool missed);
    ViewOut rootBoundView(const json& def, const std::string& path, const json& entry, int item, const ViewOut& parent);
    std::shared_ptr<const std::map<std::string, uint64_t>> rootRefsOf(const json& bindings, const json& ordinaryView) const;
    bool staticRootCurrent(const ViewCache& cached, const json& entry, const ViewOut& parent, uint64_t defHash) const;
    bool staticRootUntouched(const ViewCache& cached, uint64_t localInputs) const;
    bool staticRootKept(ViewCache& cached, const json& def, const std::string& path, const json& entry, const ViewOut& parent, uint64_t& inputs, uint64_t& localInputs);
    uint64_t staticRootLocalInputs(ViewCache& cached, const std::string& path, const json& entry, const ViewOut& parent, uint64_t defHash);
    ViewOut childView(const ViewSources& v);
    bool patchView(ViewCache& c, const ViewSources& v, const Node& probe, uint64_t hash);

    // build's stages (Core.cpp): its keys, its subtree kept; else its children listed, and its layout held or worked out - in
    // regions, at frames, or in a row, column, grid or arrangement - each child placed and built there
    struct BuildPass;
    struct RegionLayout;
    // (a node's children as listed: each entry once, or once an item of its array, its component resolved. Kept by the node's
    // path while the definitions are held - definitionVersion the same, the tokens too - and reused while its definition and
    // its repeated entries' counts are the same, so a node built again resolves none of its children again)
    struct ListedKid {
        const json* def;
        const json* entry;
        std::string path;
        int item;
    };
    struct ListedKids {
        const json* def = nullptr;
        std::vector<std::pair<const json*, size_t>> each;   // (each repeated entry, and its array's count as listed)
        std::vector<ListedKid> kids;
    };
    std::unordered_map<std::string, ListedKids> listed_;
    bool listsHeld_ = false;   // (this frame's definitions are those listed_ was made under)
    bool listedStill(const BuildPass& b, const ListedKids& l) const;
    uint64_t layoutKeyOf(const json& def, const std::string& path, Rect r, float z);
    bool laidOutLastFrame(const Node& n, const json& def, uint64_t lk, Rect r) const;
    static void moveBuilt(Node& n, float dx, float dy);
    bool referencesCurrent(const Node& node) const;
    bool referencesUnchanged(Node& n);
    void keepBuilt(Node& n, const json& entry, int item, const ViewOut& vo);
    void listChildren(BuildPass& b);
    bool layoutHolds(BuildPass& b);
    void holdLayout(BuildPass& b, float heldW, float heldH, const Grid& heldGrid);
    void layOut(BuildPass& b);
    static bool movesChildren(const json& def);
    const ViewOut& childViewOf(BuildPass& b, size_t i);
    const json& basisView(BuildPass& b, size_t i);
    void placeChild(BuildPass& b, size_t i, double x, double y, double w, double h, double scale = 1);
    Node& hideChild(BuildPass& b, size_t i, bool inLayout = false);
    std::array<double, 4> childFrame(BuildPass& b, size_t i, const json& u, double w, double h);
    json trackLayout(json layout, const json& from);
    void layoutFrames(BuildPass& b);
    layout::Arranged arrangeChildren(BuildPass& b, const std::string& key, const layout::Container& c, double w, double h, const std::vector<size_t>& shown, const std::vector<layout::Item>& items);
    void layoutFlow(BuildPass& b, const json& L);
    void flowItems(BuildPass& b, const layout::Container& C, std::vector<size_t>& shown, std::vector<layout::Item>& items);
    void keepRootGrid(BuildPass& b, const layout::Container& C, double w, double h, const std::vector<layout::Item>& items);
    void placeFlowed(BuildPass& b, const std::vector<size_t>& shown, const std::vector<layout::Item>& items, const std::vector<layout::Placed>& boxes, double scale);
    bool layoutRegions(BuildPass& b, const json& L);
    bool listRegions(BuildPass& b, RegionLayout& R);
    void planRegion(BuildPass& b, RegionLayout& R, size_t index, const std::array<double, 4>& box, const json& L);
    void shareTrackWidths(RegionLayout& R);
    void placeRegion(BuildPass& b, RegionLayout& R, size_t p);
    void placeInRegion(BuildPass& b, RegionLayout& R, size_t p, const std::vector<layout::Placed>& placed, double regionalScale);
    void placeOutsideRegions(BuildPass& b, RegionLayout& R);

    // evalShape's stages (Core.cpp): a path's contours, its edge formula, its effects resolved
    bool evalContours(const std::string& scriptKey, const std::string& path, float z, size_t index, const json& l, Rect box, const json& s, const ShapeOp& shell, const DrawOp& head, DrawOps& out);
    bool contoursJoin(const json& l) const;
    static void mergeContours(DrawOps& out, size_t first);
    void applyEdge(std::vector<float>& P, const std::string& scriptKey, const std::string& path, size_t index, const json& l, const json& s);
    bool edgeReadsSame(const json& deps, const json& s) const;
    bool runEdge(const std::string& scriptKey, size_t index, const json& edge, const std::vector<double>& rows, const json& s, std::vector<double>& d, json& deps);
    void resolveEffects(ShapeOp& op, const json& l, const std::string& scriptKey, const json& s);
    void litByLight(json& e) const;
    void sampleGradient(json& g, const char* kind, const std::string& scriptKey, const json& s);

    // evalNodeBody's stages (Core.cpp): its last evaluation reused; else its light and motions, then a group's children, or a
    // node's layers - what each reads, its retention key, its body and live text planned or kept - and its children
    struct NodeEval;
    struct LayerPlan;
    bool editing(const Node& n) const { return edit_.active && edit_.path == n.path; }
    bool reuseEvaluated(const Node& n, std::vector<DrawNode>& out);
    void keepEvaluated(const NodeEval& e, const DrawNode& d, bool passThrough, uint32_t uiReads);
    void evalKids(const Node& n, DrawNode& d, bool passThrough, bool withKids);
    std::vector<uint32_t> stackOf(const Node& n) const;
    static const Node& stackedKid(const Node& n, const std::vector<uint32_t>& stack, size_t j);
    double numberOf(const Node& n, const json& source) const;
    void evalLight(NodeEval& e);
    void evalMotions(NodeEval& e);
    void evalGroup(NodeEval& e, std::vector<DrawNode>& out);
    void evalLayered(NodeEval& e, std::vector<DrawNode>& out);
    bool keepableNode(const NodeEval& e, bool passThrough) const;
    uint64_t retentionKey(const NodeEval& e, bool keepable);
    void holdRetained(NodeEval& e, Retained& R, uint64_t hk);
    void planBody(NodeEval& e, DrawNode& d, Retained* R, uint64_t hk, bool keepable);
    uint32_t layerUiReads(const NodeEval& e) const;
    void keepBody(NodeEval& e, DrawNode& d, Retained* R, uint64_t hk, bool reuse);
    void planLiveText(NodeEval& e, DrawNode& d, Retained& R, uint64_t hk);
    static void widenEffectReach(const NodeEval& e, DrawNode& d);
    static LayerReads layerReadsOf(const json& layer);
    const std::vector<LayerReads>& layerKindsOf(const Node& n, const json& layers);
    // (its layers planned into segments: each directly, or by runs of unchanged layers kept as one picture)
    void planLayers(NodeEval& e, DrawSegments& segs);
    void ensureView(NodeEval& e);
    void scriptView(NodeEval& e);
    void directSegment(LayerPlan& p, size_t i, bool countLive);
    void planRuns(LayerPlan& p);
    void layerKeys(const NodeEval& e, LayerRuns& LS);
    size_t keptRun(LayerPlan& p, LayerRuns& LS, size_t i);
    // (a layer's ops, by its kind)
    void evalLayer(LayerPlan& p, size_t i, DrawOps& ops);
    bool layerShown(const LayerPlan& p, size_t i) const;
    void evalLayerOps(LayerPlan& p, size_t i, const json& l, DrawOps& ops);
    bool placedLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops);
    json resolvedLayer(const LayerPlan& p, size_t i);
    static void hostOp(const NodeEval& e, size_t i, const json& l, DrawOps& ops, const char* kind, std::string name, const Rect& at, std::string source = {});
    void evalInner(const json& def, std::string path, Rect r, float z, uint64_t viewHash, std::shared_ptr<const json> view, size_t i, const std::string& name, DrawOps& ops);
    std::optional<json> kindDrawing(const json& l, float bw, float bh, const json& nv);
    void evalKindLayer(LayerPlan& p, size_t i, const json& l, DrawOps& ops);
    void evalSvgExprLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops);
    void evalPaintLayer(LayerPlan& p, size_t i, const json& l, DrawOps& ops);
    void evalPrimitiveLayer(LayerPlan& p, size_t i, const json& l, DrawOps& ops);
    void evalImageLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops);
    void evalSlotLayer(LayerPlan& p, size_t i, const json& l, DrawOps& ops);
    void evalUseLayer(LayerPlan& p, size_t i, const json& l, DrawOps& ops);
    void evalShapeLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops);
    void evalSvgLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops);
    void evalRunsLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops);
    void pushDrawing(const NodeEval& e, size_t i, const json& l, std::string drawing, DrawOps& ops);
    void evalTextLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops);
    std::optional<RunsOp> textEditMarks(const NodeEval& e, const json& l, const TextOp& t);
    void evalWrappedText(LayerPlan& p, size_t i, const json& l, Rect box, DrawOp& head, DrawOps& ops);

    // accessibility's stages (Core.cpp): a node's entry - its name, its aria states, a text field's text, its parts
    json accessibleOf(const Node& n) const;
    json accessibleName(const Node& n, const json* label, const json& view) const;
    void accessibleAria(const Node& n, const std::string& r, json& o) const;
    void accessibleText(const Node& n, const json& view, json& o) const;
    void accessibleItems(const Node& n, json& o) const;
    std::string profileName(const json& def, const json& profiles, const json& view, const std::string& source, Rect box, float zoom);   // (profiledDef's)

    // write's stages (Core.cpp): each key routed - to a root key, the parent's view, its item, its own state -, its item's array
    struct WriteRoutes;
    json rootAddressView(const Node& n) const;
    void writeKey(const Node& n, WriteRoutes& w, const std::string& k, const json& v);
    void writeItem(const Node& n, const Node& p, WriteRoutes& w);
    void forcedUi(const Node& n, bool& h, bool& d, bool& f) const;   // (uiOf's: its states as force has them)
    uint64_t uiHashGeometry(const Node& n, const UiOf& u, uint32_t reads, uint64_t k) const;   // (uiHash's sizes, pointer, root box, item)

    // settleFocus's stages (Core.cpp): overlays shown or resized, focus given back, a focus gone dropped
    bool focusThere(const std::string& path) const;
    bool callShown();
    void returnFocus();

    // layoutAt's stages (Core.cpp): the tokens, the resolver, the definition and its state, the root's size, glide and env,
    // what is kept by definition, the tree built
    struct RootFit {
        float w = 0, h = 0, z = 1;   // (the root's design size, and its zoom)
    };
    uint64_t refreshTokens();
    bool plainDef(const json& d, uint32_t scope) const;
    json preparedDef(const json& d, uint32_t scope) const;
    void setResolver(const Resolve& resolve);
    bool holdWidget(const json& widget, const Resolve& resolve, double& hashMs);
    bool definitionsHeld(const json& widget);
    void newDefinition(const json& widget, uint64_t h);
    void mergeDefaults();
    RootFit rootFit(Rect area, float zoom) const;
    void stepGlide(const RootFit& f, double nowMs);
    void frameEnv(Rect area, float z, float pixelScale);
    void holdDefinitions(bool held, uint64_t h);
    void buildTree(Rect box, float z);

    // stepMotions' stages (Core.cpp): the targets its script says, each motion by its spec or an old "ease"
    const json& motionTargetsOf(const Node& n, const json& nv);
    float specMotion(Tween& t, const json& spec, float to, double nowMs);
    float easedMotion(Tween& t, const json& spec, float to, bool fresh, double now);

    // the pointer's stages (Core.cpp): a press outside a modal, or while editing; a release's edit begun, or its click
    bool pressOutsideModal(float x, float y);
    bool pressWhileEditing(float x, float y);
    void noteClick(float x, float y);
    void releaseOn(const Node& n, float x, float y);
    void clickPart(const Node& n, const InputHit& hit, bool doubleInput, float x, float y);

    // editing's stages (Core.cpp): erasing free text or a mask's digit; the focus revealed, a scroller's axis at a time
    void eraseFree(bool forward);
    void eraseMasked(bool forward);
    void revealOnAxis(const Node& p, const json& ws, const json& view, bool vertical, Rect& visible, json& patch) const;

    // key's stages (Core.cpp): with nothing edited, a held key's, a shortcut, Tab, the focused part's and up; editing, the
    // caret, erasing, done or given up, a shortcut
    struct KeyOffer;
    KeyOffer keyOffer(const KeyEvent& e, bool ctrl) const;   // (its name empty: a key no DOM name names)
    bool keyToParts(const KeyEvent& e, bool ctrl);
    bool heldKeyTaken(const KeyOffer& k);
    std::optional<bool> shortcutKey(const KeyOffer& k);
    bool offerUp(const Node* p, const KeyOffer& k);
    bool tabKey(const KeyOffer& k);
    bool keyEditsInput(const Node& n, const KeyOffer& k);
    bool keyToFocused(const KeyOffer& k);
    bool editKey(const KeyEvent& e, bool ctrl, double nowMs);
    bool keyPastEdit(const KeyEvent& e, bool ctrl);
    bool keyPassed(const KeyEvent& e, bool ctrl) const;
    void insertFree(const std::string& s);
    int caretStep(bool forward, bool ctrl);
    bool caretKey(int vk, bool shift, bool ctrl);
    struct Wrapped;
    std::optional<int> wrappedCaretKey(int vk, bool ctrl);
    int verticalTarget(Wrapped& w, int lines);
    void eraseKey(bool forward, bool ctrl);
    bool editShortcut(int vk, bool shift, double nowMs);

    // editCommand's stages (Core.cpp): the selection copied, cut or deleted, the clipboard pasted, a change undone or redone
    std::string selectedText() const;
    bool copySelection(bool cut);
    bool deleteSelection();
    bool pasteClipboard(double nowMs);
    bool undoRedo(bool undo);

    // evalRuns' stages (Core.cpp): an edit's texts, the runs measured and placed, an empty field's caret; else the line's
    // shift, an edit's glyphs, scroll, selection and caret, and each glyph's op
    struct RunsPass;
    json editRunTexts(size_t nr) const;
    void runStyles(RunsPass& p);
    void measureRuns(RunsPass& p, const json& texts);
    bool caretShown();
    Rect caretBoxAt(const RunsPass& p, float x, float top, float height) const;
    void drawCaret(RunsPass& p, float x, float top, float height);
    void emptyFieldCaret(RunsPass& p);
    float lineShift(const RunsPass& p);
    void scrollToCaret(RunsPass& p);
    float caretXAt(const RunsPass& p, int k, bool line) const;
    int activePlace() const;
    void editFills(RunsPass& p);
    void editGlyphs(RunsPass& p);
    void glyphOps(RunsPass& p);

    // (a look of a multi-line input's text, as measured: its text style - the first, the input's own, left empty -,
    // its size and face)
    struct Face {
        json style;
        float size = 12;
        bool bold = false;
        TextMeasure::Line metrics;
        uint32_t look = 0;   // (the decoration's look it is)
    };
    // (a stretch drawn as one of the host's drawings: the face it is in, the drawing, and its size here - scaled to the
    // room of the line it is on)
    struct BoxFace {
        uint32_t face = 0;
        std::shared_ptr<const decor::HostBox> box;
        float width = 0, ascent = 0, descent = 0;
    };
    // (a run's number from here on is a box's, by its slot: its face's below)
    static constexpr uint32_t kBoxRun = 4096;
    // (the places a decorated input's boxes and folds are decided by: the caret and the anchor it is decorated with)
    struct Ends { std::optional<size_t> caret, anchor; };
    // A multi-line input's text in lines (EditWrap.h) as last laid out, in the style it is measured in - its first run's:
    // the layer's, the run's own over it -, its box, line pitch and scroll, and the state keys its scroll and content height
    // are written to. Kept by its node's path and layer: a click places the caret by it, keys move the caret along it
    struct Wrapped {
        wrap::Layout layout;
        json style;
        uint64_t styleKey = 0;   // (its style and size, hashed: another measures every paragraph again)
        float size = 12, spacing = 0, gap = 0;
        bool bold = false, optical = false;
        TextMeasure::Line metrics;
        Rect box, in;
        float pitch = 0, scroll = 0, lineHeight = 0, zoom = 1;   // (pitch: a line's in the input's own style)
        std::string align, scrollKey, heightKey, goToKey, placeKey;
        float placedScroll = 0;   // (the scroll when its place was last looked at)
        std::string path;   // (its node's, and its layer's index: kept while that is a multi-line input in the tree)
        size_t layer = 0;
        std::vector<Face> faces;   // (by look number: the first the input's own, the only one of an undecorated input's;
        // after the looks', those in a failed box's colour)
        // (the boxes by their slots, each name's in a face - and room, scaled - kept its slot while the slots are few,
        // so that a paragraph measured with it stays as it was)
        std::vector<BoxFace> boxes;
        std::unordered_map<std::string, uint32_t> boxSlots;
        // (a run number's face; its box, null: text)
        const Face& faceOf(uint32_t run) const { return faces[run < kBoxRun ? run : boxes[run - kBoxRun].face]; }
        // a decorated input's ("decorate"): its decorations, kept while what its function reads is the same - its
        // definition, the tokens, the env: decorKey -, the script it is in, the caret they were last asked with, and
        // whether the lines must be laid out again though text, width and style are the same
        std::unique_ptr<decor::Decorations> decorations;
        std::string script;
        nlohmann::json data;   // (what "decorateData" names: the function's last argument)
        uint64_t decorKey = 0, envDef = 0;   // (envDef: the definition namesEnv - whether its function may read env - is of)
        bool namesEnv = false;
        std::optional<size_t> caret, anchor;
        uint64_t boxesSeen = 0;   // (the host's drawings' version its lines were laid out with)
        bool stale = true;
        float lineLeft(const wrap::Line& l) const;   // (where a line starts across the box, as inset and aligned)
        bool centredBox(const wrap::Line& l) const;   // (whether a line holds only a box that asks to be centred)
        float lineTop(size_t i) const { return in.y + layout.lines()[i].top - scroll; }
        float baseline(size_t i) const;   // (a line's: its ascent and descent centred in its height)
        size_t pageLines(size_t from, bool down) const;   // (the lines a page up or down from a line goes: the box's height)
    };
    std::unordered_map<std::string, Wrapped> wrapped_;
    decor::HostBoxes boxes_;   // (the host's drawings, for every decorated input)
    std::vector<std::pair<std::string, json>> viewWrites_;   // (what the frame's multi-line inputs write to their state after it)
    // (a "goTo" a frame's multi-line input was given: taken after the frame, as its edit begins)
    struct GoTo {
        std::string path;
        size_t layer = 0;
        double units = 0;
    };
    std::vector<GoTo> goTos_;
    void goTo(const GoTo& g);
    void takeViewWrites();
    void dropGoneEdit();
    Wrapped* editWrap();   // (the edit's, laid out for its text as it is now; null: not laid out yet)
    void pruneWrapped();
    bool wheelEdit(float x, float y, float notches);
    std::optional<bool> wheelToHandler(const Node* n, float x, float y, float notches, const char* handler = "wheel");
    bool shiftTurnsWheelAcross(const Node* n) const;
    const Node* enclosing(const Node& n) const;   // (the part it is in, the root at the top; null: it is the root)
    bool wheelToScroll(const Node* n, float notches);
    void layOutWrapped(Wrapped& w, std::string_view text, Ends ends);
    wrap::Source wrappedSource(Wrapped& w, std::string_view text, TextMeasure& measure);
    wrap::Source decoratedSource(Wrapped& w, std::string_view text, TextMeasure& M);
    struct Decorating;
    void measureFaces(Wrapped& w, TextMeasure& measure) const;
    // (the caret a decorated input is decorated with while edited: its own; during a drag the one it was last decorated
    // with, so that what is pointed at stays where it is seen; none while a click's place is still to be found - the input
    // as the click saw it)
    Ends decorEnds(const Wrapped& w) const;
    // evalRuns' multi-line stages (Core.cpp): the style, the text in lines, the view scrolled, each line's glyphs in sight,
    // an edit's selection and caret
    RunsOp evalWrapped(RunsPass& p, const json& texts);
    void wrapStyle(Wrapped& w, const RunsPass& p);
    void wrapDecorations(Wrapped& w, const RunsPass& p);
    void carryDecorations(Wrapped& w, const RunsPass& p);
    void keepDecorating(const Wrapped& w);
    void placePendingClick(Wrapped& w);
    void decoratedStyles(RunsPass& p, const Wrapped& w);
    void wrappedPanels(RunsPass& p, const Wrapped& w);
    void wrappedBackgrounds(RunsPass& p, const Wrapped& w);
    void wrapScroll(Wrapped& w, const RunsPass& p);
    void wrapPlace(Wrapped& w, const RunsPass& p, const std::string& text);
    static float scrollOf(const Wrapped& w, const json& view);   // (its scroll as the view has it now, else its own)
    struct GlyphInks;
    void wrappedGlyphs(RunsPass& p, const Wrapped& w);
    void wrappedLine(RunsPass& p, const Wrapped& w, size_t line, const GlyphInks& inks);
    void clipDrawing(RunsPass& p);
    static void dropTextsOutside(SvgOp& op, const Node& n, const Rect& box);
    static std::vector<uint32_t> lookInks(const RunsPass& p, const Wrapped& w);
    void wrappedFills(RunsPass& p, const Wrapped& w);
    void wrappedCaret(RunsPass& p, const Wrapped& w);
    wrap::Caret caretOf() const { return { (uint32_t)edit_.caret, edit_.upstream }; }

    // A paragraph's runs (layers.md's "Paragraph layout") as last prepared, kept by its node's path and layer as a
    // multi-line input's lines are: a text unchanged is not measured again, another width only laid out again
    // A selectable one's lines as last drawn, for the pointer: its box, its lines' top, each line's top from there (and
    // their end) and x, and where its node was then - its node moved since (scrolled), each where it moved to
    struct PreparedText {
        typeset::Prepared prepared;
        std::string path;
        size_t layer = 0;
        bool selectable = false;
        json cell;   // (a selectable one's "cell": the table and row its text is a cell of; null when none)
        Rect box;
        float nodeX = 0, nodeY = 0, top = 0;
        std::vector<float> lineTops, lineX;
        // (its lines placed in the box: a text of no runs has none)
        bool placed() const { return !prepared.lines().empty() && lineTops.size() == prepared.lines().size() + 1 && lineX.size() == prepared.lines().size(); }
    };
    std::unordered_map<std::string, PreparedText> paragraphs_;
    // evalRuns' paragraph stages (Core.cpp): its runs prepared and laid out in lines, each line placed in the box; a
    // selectable one's placement kept, and the part of the selection it has drawn under its glyphs
    RunsOp evalParagraph(RunsPass& p, const json& texts);
    void prepareParagraph(RunsPass& p, const json& texts, typeset::Prepared& prepared);
    void paragraphLines(RunsPass& p, const typeset::Prepared& prepared);
    void paragraphGlyphs(RunsPass& p, const typeset::Paragraph& para, const typeset::Line& l, float x, float base, uint32_t unit);
    static float paragraphTop(const RunsPass& p, size_t lines, float pitch, float height, float over);
    static std::vector<float> lineTops(const RunsPass& p, const typeset::Prepared& prepared, float pitch, std::vector<float>& over);
    struct InlineBox;
    struct BoxPlace { float x = 0, baseline = 0; };
    void drawBox(RunsPass& p, const InlineBox& box, const json& style, BoxPlace at);
    float lineOfRunsX(const RunsPass& p, const typeset::Prepared& prepared, const typeset::Line& l);
    void keepPlacement(RunsPass& p, PreparedText& t);
    void selectionFills(RunsPass& p, const PreparedText& t);

    // Text selection's state (Core.cpp's "text selection"): the anchor and the focus - nothing selected while they meet -,
    // a press on text held back from the parts until it is known not to be a plain click, the clicks counted (a word, a
    // layer); the selectable layers in drawing order, made again after each frame; the instances the selection covers
    // and those drawn with part of it, so they are drawn again as it changes; the context menu over it
    struct Selection {
        bool on = false;
        TextPoint anchor, focus;
        bool dragging = false, moved = false, held = false;
        float pressX = 0, pressY = 0;
        int clicks = 0;
        double clickAt = -1e18;
        float clickX = -1e9f, clickY = -1e9f;
    } select_;
    struct Selectable {
        std::string path;
        size_t layer = 0;
        const PreparedText* text = nullptr;
    };
    std::vector<Selectable> order_;
    std::unordered_map<std::string, size_t> orderOf_;   // (by wrapKey)
    bool ordered_ = false;   // (order_ is the tree's as it is: made again by each frame, before and after it draws)
    std::unordered_set<std::string> selectedPaths_, highlighted_, highlightedBefore_;
    menu::Menu menu_;
    bool menuPressed_ = false;
    bool menuAnswers_ = false;   // (the open menu is a part's $menu: a pick is its menu(s, id), not a command)
    Rect area_;   // (the window the last frame was laid out in: the menu kept inside it)
    std::set<std::pair<std::string, size_t>> decorating_;   // (the decorated inputs - node's path, layer - to draw live: a state change still to carry, or the host's drawings changed)
    bool decorating(const std::string& path) const
    {
        const auto it = decorating_.lower_bound({ path, 0 });
        return it != decorating_.end() && it->first == path;
    }
    bool drawnLive(const Node& n) const { return editing(n) || selectedPaths_.count(n.path) || highlightedBefore_.count(n.path) || decorating(n.path); }
    const Node* above(const Node& n) const;   // (its parent; the root's: none)
    const Node* nodeAt(const std::string& path) const { return path.empty() ? &root_ : find(path); }
    const std::vector<Selectable>& selectables();
    void listSelectables();
    void unlistSelectables();
    void relistSelectables();
    void settleSelection();   // (a frame's, before it draws: the selection and its menu as the tree is now)
    size_t orderOf(const TextPoint& t) const;   // (its layer's place in drawing order; npos: not selectable now)
    bool before(const TextPoint& a, const TextPoint& b) const;
    const PreparedText* selectableText(const Node& n, size_t layer) const;
    std::optional<TextPoint> textUnder(float x, float y) const;   // (the selectable text a press there starts a selection in)
    std::optional<TextPoint> textIn(const Node& n, float x, float y) const;
    uint32_t offsetAt(const PreparedText& t, const Node& n, float x, float y) const;
    bool overText(const PreparedText& t, const Node& n, uint32_t a, uint32_t b, float x, float y) const;   // (the units [a, b) drawn at a point)
    TextPoint textNear(float x, float y);   // (a drag's: the text under the pointer, else the nearest before it in drawing order)
    std::optional<std::pair<float, float>> placeOf(const TextPoint& t) const;   // (a place's x, and its line's bottom)
    std::pair<TextPoint, TextPoint> selectionSpan() const;   // (its start and its end, in drawing order)
    std::optional<std::pair<uint32_t, uint32_t>> selectedIn(const std::string& path, size_t layer, uint32_t units) const;
    uint64_t selectionKey(const std::string& path, size_t layer) const;   // (a layer's part of it, hashed: 0 none)
    void setSelection(TextPoint anchor, TextPoint focus);
    void dropSelection();
    bool selectionPress(float x, float y);
    void selectionClicks(float x, float y, const TextPoint& at);
    bool selectionDrag(float x, float y);
    std::optional<bool> selectionRelease();   // (nullopt: a plain click, the press it held back to be delivered now)
    bool selectionKey(const KeyEvent& e, bool ctrl);
    bool selectAllText();
    bool copySelectionText();
    void autoScroll(float x, float y);
    bool scrollOn(const Node& p, const json& ws, bool vertical, double by);   // (a scroller moved on an axis, within its content)
    bool pressAt(float x, float y);   // (a press given to the part under it: pointerDown's, and a plain click's held back)
    // the context menu: opened over the text, the pointer and keys routed to it, an item chosen, drawn over everything
    bool textMenuAt(float x, float y);
    void tellPointer(const std::string& path, const char* handler);   // (a part told the pointer came onto it or left it)
    bool hoverTo(const Node* n, float x, float y);
    std::optional<TextPoint> wordTextUnder(float x, float y) const;   // (the selectable text under a secondary press that selects its word)
    void selectWordUnder(const TextPoint& t, float x, float y);
    bool openTextMenu(float x, float y, const std::string& path);
    void openPartMenu(const json& items, const Node& n);   // (a part's $menu, drawn: drawsMenus)
    void openMenu(std::vector<menu::Item> items, float x, float y, const std::string& path, bool answers);
    // a listbox's keys for its selected option (ARIA's active descendant): the menu key and F2
    bool selectedOptionKey(const KeyEvent& e, bool ctrl);
    const Node* selectedOption(const Node& n, const std::function<bool(const Node&)>& takes) const;
    bool menuPointerDown(float x, float y);
    bool menuPointerUp(float x, float y);
    bool menuKey(const KeyEvent& e);
    void chooseMenuItem();
    DrawNode menuNode();
};

}
