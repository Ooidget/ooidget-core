# Multi-line input

An `input` with `text` and `multiline` (the spec's Layers, "Multi-line input") is laid out and edited in lines. What the
core does, and where:

- **The lines** (`EditWrap.h`, `wrap::Layout`, over `TextLayout.h`: docs/paragraph-layout.md): the text, one run in its
  style, prepared - split at its newlines into paragraphs, each measured once: its glyphs (UTF-16 units, as the core draws
  text) and their places, as `measureRuns` places a line's - and broken greedily after spaces and at soft hyphens, a word
  wider than the line inside it. An update keeps the paragraphs whose text is unchanged, matched from both ends and then
  among the changed middle: typing re-measures the one paragraph typed into. Another width only breaks the paragraphs
  again; another style measures them again. A line broken at a soft hyphen is, for the caret, a line broken inside a
  word, and its `wrap::Line::hyphen` the advance of the hyphen-minus `wrappedGlyphs` draws there - its last caret stop
  after that hyphen (`Layout::stopX`); a soft hyphen it does not break at is not drawn.
- **Two changes with the paragraph layout** (28-29 Nov 2026): the lines are the layer's `lineHeight` apart, where they
  were always 1.35 x size; and a soft hyphen (U+00AD) has no advance, is a break opportunity and is drawn as a
  hyphen-minus only where its line breaks, where it was measured and drawn as the face draws U+00AD. Everything else
  breaks as before: for text with no soft hyphen, the lines and their widths are the earlier breaker's (a scratch
  comparison with a84c25c's `EditWrap`, 200 000 random texts of letters, spaces, tabs, line feeds, a two-byte character
  and a surrogate pair, at random widths, with advances and letter-spacing or optical kerning with random inks: each
  line's glyphs, its first byte, its end, and its extent and end widths the same).
- **The layer** (`Core::evalWrapped`, Core.cpp): a runs layer with such an input, or a text layer (`evalWrappedText`, as
  a text area's input with no text of its own is), whether edited or not. Its first run's style; lines `lineHeight` (1.35
  by default) x size apart from the box's top (a decorated input's each its own height), aligned by `align` (left by default), clipped to the box. Only the lines in the box become glyphs
  in its `RunsOp`; the selection is a fill per line, the caret a fill on its line. `Core::wrapped_` keeps each layer's
  lines by node path and layer, so a click places the caret at once, from the lines drawn the frame before; an entry
  goes at the end of the frame its node leaves the tree, or its layer stops being a multi-line input (`pruneWrapped`).
  A press before the lines exist (a layer shown only while edited) is kept in `placeX`/`placeY` and placed by the frame
  that lays them out; keys before then act at the caret as it is, the text's end.
- **The edit** (`Core::Edit`): `multiline`, `goalX` (Up and Down's), `upstream` (a caret at a word-broken line's end),
  `reveal` (the caret moved: the next layout scrolls to it). `editWrap()` lays the lines out again for keys typed
  since the frame. Return inserts a newline, Ctrl+Return commits; Home and End act on the line, Ctrl on the text; Up,
  Down, Page Up and Page Down by `verticalTarget`; a double click selects a word.
- **The scroll** (`wrapScroll`): the state member `input.scroll` names, or the layer's own (a wheel over the edit
  scrolls it, `wheelEdit`). Scroll and content height are written to `input.scroll` and `input.contentHeight` after the
  frame (`viewWrites_`, applied at the end of `evaluate`), and the frame asks for another.
- **Places** (`wrapPlace`, `Core::goTo`): `input.goTo` names a member through which the host gives a place, a UTF-16
  offset; it is taken after the frame (the edit begun there, the caret's line put at the top
  once, `Edit::atTop`) and set to -1. `input.place` names a member the core writes the view's place to:
  the caret's while edited and in sight, else the first line's in sight, rewritten only when the view moved or the
  member holds -1.
- **Writers**: native (`OoidgetHost::paintRunsOp`) and the page's SVG (`SvgWrite.cpp`'s `runGlyphs`) draw each glyph at
  its own place and baseline and each fill as a rectangle, so they draw the lines, the caret and the selection with no
  change of their own. The JSON draw list gives the lines drawn as the span's text, a newline between them.

## Decorated input

A multi-line input with `decorate` draws its text styled - headings, emphasis, code, lists, marks that show only near the
caret - while its value stays the plain source: the caret, the selection, the clipboard, undo and what is committed are
places in that text. Nothing of any markup language is in the core.

```json
"input": { "text": true, "multiline": true, "value": "s.body", "commit": "({ body: v })",
           "decorate": { "fn": "markdown#decorate" } }
```

`decorate` is an expression with `text`, `caret`, `state`, `within` and `data`, or `{ "fn": ... }`, a module's
function called `f(text, caret, state, within, data)`. It is asked for **one paragraph at a time** (the text between
two line feeds):

| argument | |
|---|---|
| `text` | the paragraph, without its line feed |
| `caret` | the caret's offset in it, in UTF-16 units (0 to `text.length`, a JavaScript index); `null` when the caret is in another paragraph, or the input is not edited |
| `state` | what the paragraph before returned as its `state`; `null` for the first |
| `within` | `true` when a paragraph that watches the caret's block is asked as within it (below) |
| `data` | the view member `input.decorateData` names; another asks every paragraph again |

**Blocks that watch** (the spec's). A result's `joins` puts its paragraph in one block with the one before, `watches`
asks for it again, `within` true, while the caret is in that block (`Decorations::watched`): the app's fences, shown
while the caret is anywhere inside theirs. The state handed on stays the first answer's, so nothing after changes.

It returns an array of spans, or `{ "spans": [...], "state": any JSON, "fold": ... }` - `state` is handed to the next
paragraph (a fence open, a list's depth); left out, `null`; `fold`: below, "Boxes and folds".

A span is `{ "from": n, "to": n, "style": {...} }`, `from` and `to` UTF-16 offsets in the paragraph (clamped to it).
Spans may overlap: each stretch's style is the styles of the spans over it laid one on the other, in the array's order,
member by member. Every member is optional:

| `style` member | |
|---|---|
| `font` | a font family, as a layer's `font` |
| `size` | in design units (above 0) |
| `weight` | 100 to 900 |
| `italic` | `true`: the family's italic face, where it has one (a font file added under the family's name, or an installed face; macOS: an added file only) |
| `color` | a colour, or `"$key"`, the view's member `key` |
| `background` | a colour or `"$key"`, filled behind the stretch, line by line, as high as its face's line box |
| `radius` | the background's corner radius, design units |
| `hidden` | `true`: no room, not drawn, not a break opportunity, and no caret stop between two hidden units - the stretch's two edges are stops |
| `block` | the paragraph's block (below): of any span in it, whatever its stretch; later spans over earlier, member by member |
| `box` | the name of one of the host's drawings, drawn in the stretch's place (below) |
| `boxError` | a colour or `"$key"`: the stretch's text while that drawing says it failed |

| `block` member | |
|---|---|
| `indent` | the lines' inset from the left, design units: every line, wrapped ones too |
| `before`, `after` | space above and below the paragraph |
| `panel` | `{ "color": c, "radius": r, "pad": p }`: a fill across the padded box behind the paragraph; paragraphs one after another with an equal panel share one. `pad` is the room above the first line, below the last, and left and right of the text (added to `indent`) |

An empty paragraph's line takes the style of all its spans (`{ "from": 0, "to": 0, "style": ... }`).

**Boxes and folds** (the spec's "Boxes" and "Folds"). The function reads no state, so it names a drawing and the host
gives them: a state patch's `#boxes` (`Core::setBoxes`; `HostBoxes` in Decorate.h), merged by name, `null` removing one,
held apart from the state - no view is copied or converted for them - and across roots (`forget`). A box is
`{ width, ascent, descent` (ems of the stretch's size) `, svg, viewBox, center, error, minScale }`. The stretch is one boxed run
(TextLayout.h) while the box has a size and neither the caret nor the anchor is strictly inside it - held, like the rest
of the decorations, while the button is -, scaled down when wider than its line (below its `minScale`: its text); its
line as high as it needs. A result's `fold: { lines, box, from, error }` makes that paragraph - from the first one's
unit `from` on, what is before it text on the box's line - and the `lines` before it one boxed run (its line feeds
inside it, so one paragraph of the layout) while the box has a size, the caret is in none of them and the anchor not
strictly inside; Up and Down enter it at the end they come from (`wrap::Line::whole`). The boxes in sight are one SVG op
after the runs op, in a viewport clipped to the input's box; a drawing's `<text>`, which the renderers draw themselves,
past that clip, is kept only where its place is in the box. A box span cut by other spans is one stretch while it is
drawn, its cuts' own looks while it is text (`Decorations::stretches`); a decoration kept from another incoming state,
while a change is carried, loses its boxes and fold. A change of `#boxes` draws the decorated inputs' parts
live at the next frame and lays their lines out again - nothing is asked of the function.

Box runs are numbered from `Core::kBoxRun`, past the looks' faces, by a slot each name in a face keeps while the slots
are few, so that a paragraph measured with a box is kept while another comes into the text or leaves it.

**Limits.** A paragraph takes 2000 spans (more are passed over), and of those over one place the last 32 apply. At most
1024 looks and 256 panels are kept (past them, plain); those no paragraph uses any more are dropped. Sizes and a block's
room are at most 100 000, a weight 1 to 1000. Each of these sets the core's `error` when it cuts something off.

**What it may read.** The three arguments, its module's constants, `token()` and the extensions every expression has -
not the component's state (`s`): a colour that follows the state is written `"$key"`. It must be pure: a paragraph is
asked for again only when its text, the caret in it or the incoming state changed (a state that changes asks for the
paragraphs after it, until one hands on the same state as before). All are asked again when the definition, the tokens or
the host's `env` change - and the frame's `env`, only for a function whose source (or whose component's modules) names
`env`. Each call has a script call's budget. A call that fails, or returns something else, leaves its paragraph plain
and sets the core's `error`.

**A change carried down.** A paragraph's decoration under the state it had before its present one is kept, so a fence
closed and opened again asks only for the paragraph typed into. Where a new state reaches far, one update asks at most
64 paragraphs only because their state changed; the others keep their decoration, and each frame after carries the change
on (frames are asked for until it reaches the end, or a paragraph hands on the state it did). Paragraphs go from the top,
so those after the change - what is in sight, while typing - come first; until it ends, the content height is partly the
old one. So an update's worst case is: every new text asked (a first frame, a paste: all of it), 64 more, and one call
out of its budget. A state change over n paragraphs is done in n / 64 frames; its toggle back is drawn whole in one
frame, which measures again every paragraph that changed.

**A call out of its budget** (some 50 ms) ends the asking for that update: its paragraph is kept plain until its text,
caret or state changes, the others keep what they had, a new one is plain for now. While any is left to ask, frames are
asked for, and each goes on - up to the next call out of its budget, kept in its turn. So a function that never returns
costs one budget a frame until every paragraph has had its call, edited or not, then nothing.

**While the button is held** on the input, a change being carried waits - what is pointed at does not move - and goes on
once it is let go. Edited, with the caret's line in sight, the view follows the caret through the frames that carry a
change, as lines above it change height.

**Lines.** A line is as tall as the tallest visible run on it: its size times the layer's `lineHeight`; runs share one
baseline, their tallest ascent and descent centred in the line. A line with nothing visible is as tall as its hidden
runs.

**Caret and pointer.** Left and Right (and with Ctrl, a word) step over a hidden stretch to its edge. Up, Down, Page Up
and Page Down keep the goal x across lines of any height, choosing among the stops of the target line as it is drawn
before the caret gets there. A click takes the nearest stop - in the space above a block or in its panel's pad, a stop of
that block -; where a hidden stretch ends a line, the stop after it. Once the button is let go, the view shows the caret's
line wherever the new decorations moved it.
Backspace and Delete take the source's characters. While the pointer is held down - a click, a drag - the decorations
stay as they were drawn at the press, so what is pointed at does not move; they follow the caret once it is let go. A
click that begins the edit is placed on the text as it was shown.

**Core:** `Decorate.h` (`decor::Decorations`: the calls, cached per paragraph; the spans as looks and blocks),
`EditWrap.h` (`wrap::Source`: runs, line boxes, blocks), `TextLayout.h` (a hidden run's units; a paragraph's own
width), `Core.cpp` (`wrappedSource`, `wrappedPanels`, `wrappedBackgrounds`). The draw list is a runs op as any
multi-line input's: panels and backgrounds are its `fills` (panels, then backgrounds, then the selection and the caret),
each look one of its `runs`. Conformance cases: `tests/conformance/decorate.json`.

Not in this version: a hanging indent, tables, a panel inset with its block's indent, and the
state the function reads.

## Cost

`ooidget_core_perf "[multiline]"` (`perf: a 50 KB chapter typed into`): a 50 KB chapter, 17-unit text in a 720-wide box,
committed as typed, its scroll and height written; 120 keystrokes, each the key and the frame after it. On the Linux
Release build of 28 Nov 2026 (the core's fallback measure, counted):

| | |
|---|---|
| first frame (the whole chapter measured: 50 372 glyphs) | 1.9 ms |
| a keystroke, key and frame (median) | 2.1 ms |
| of which the key (insert, undo snapshot, live commit) | 0.5 ms |
| of which layout and evaluation | 0.13 ms |
| of which the page's SVG written (about 2 200 glyphs in sight) | 1.4 ms |
| glyphs measured for a keystroke | 474 (its paragraph) |
| allocations for a keystroke | 17 456 (85 277 before `runGlyphs` built a run's attributes once) |

The SVG of an edited layer is written whole at each change (311 KB a keystroke here): the page's cost now, not the core's.

Decorated (`perf: a decorated 50 KB Markdown chapter typed into`, the tests' decorate function), 29 Nov 2026, Linux
Release, medians of 15 runs: first frame 2.8 ms (every paragraph asked for), a keystroke 1.8 ms (the key
0.57 ms, evaluation 0.17 ms, the rest the SVG), one paragraph asked for and its 103 glyphs measured. The same machine
typed the undecorated chapter in 2.1 ms, as before the change.

A fence at the top of that chapter, each line numbered so that none shares a decoration (`perf: a fence opened and
closed at the top of a decorated 50 KB chapter`, medians of 9 runs, the key and its frame): a key that changes no state
1.9 ms; opening it 4.0 ms, the change carried to the end in 4 more frames of at most 1.6 ms (205 paragraphs asked);
closing it 3.3 ms and opening it again 3.6 ms, one paragraph asked, every changed paragraph measured again in that
frame (a key typed with the fence open, most of the chapter then small code, 3.4 ms).

Boxes (1 Dec 2026, Linux Release, an application's editor area typed into, a 50 KB chapter with 66 formulas): a keystroke 1.82 ms
without formulas, 1.88 with their source, 1.94 with them drawn. Their 380 KB of drawings kept in a state member bound
down to the input cost 2.9 ms a keystroke more - copied, hashed and converted for every script call -, which is why
they are no state.
