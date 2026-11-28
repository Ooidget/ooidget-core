# Multi-line input

An `input` with `text` and `multiline` (the spec's Layers, "Multi-line input") is laid out and edited in lines. What the
core does, and where:

- **The lines** (`EditWrap.h`, `wrap::Layout`): the text split at its newlines into paragraphs, each measured once - its
  glyphs (UTF-16 units, as the core draws text) and their places, as `measureRuns` places a line's - and broken greedily
  after spaces, a word wider than the line inside it. An update keeps the paragraphs whose text is unchanged, matched
  from both ends and then among the changed middle: typing re-measures the one paragraph typed into. Another width only
  breaks the paragraphs again; another style measures them again.
- **The layer** (`Core::evalWrapped`, Core.cpp): a runs layer with such an input, or a text layer (`evalWrappedText`, as
  a text area's input with no text of its own is), whether edited or not. Its first run's style; lines 1.35 x size apart
  from the box's top, aligned by `align` (left by default), clipped to the box. Only the lines in the box become glyphs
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
- **Writers**: native (`OoidgetHost::paintRunsOp`) and the page's SVG (`SvgWrite.cpp`'s `runGlyphs`) draw each glyph at
  its own place and baseline and each fill as a rectangle, so they draw the lines, the caret and the selection with no
  change of their own. The JSON draw list gives the lines drawn as the span's text, a newline between them.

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
