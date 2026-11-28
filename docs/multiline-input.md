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
  by default) x size apart from the box's top, aligned by `align` (left by default), clipped to the box. Only the lines in the box become glyphs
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
