# Paragraph layout

The spec's Layers, "Paragraph layout": a text or runs layer that gives `breaking` or `align: "justify"` is broken into
lines by the core, once, for every runtime. What the core does, and where:

- **Prepare** (`TextLayout.h`, `typeset::Prepared::prepare`): the runs (each its text and `typeset::Style`: a key for
  its face, size, weight and italic, its letter-spacing or optical kern) are split into paragraphs at their line feeds.
  Each paragraph's UTF-16 units are measured once, each in its own run's style, through the caller's `typeset::Measure`
  (the core's: `OutlineMeasure`, the face's outlines or the port's measure, styled per run), and placed as `measureRuns`
  places a line's. Its break opportunities are found: after each run of spaces and tabs but a trailing one, at each soft
  hyphen (U+00AD: no advance; the hyphen-minus's advance kept for a break there), and its end. A prepare keeps the
  paragraphs the last one had - the same text in the same runs and styles -, matched from both ends and then among the
  others by a content key (built once a prepare), so an edit measures only the paragraphs it changed.
- **Layout** (`Prepared::layout`, `typeset::breakParagraph`): arithmetic over the prepared widths; nothing is measured.
  A paragraph is laid out again only when it was prepared anew, or at another width or options: a resize lays every
  paragraph out again and measures nothing.
  - *Greedy* (first fit): over the break opportunities, each line taking the last one before its first unit that does
    not fit (0.01 of slack), else breaking inside the word, a surrogate pair kept whole. Multi-line editing uses it
    (`EditWrap.h`), so lines do not move while typing; for text with no soft hyphen it gives the lines the earlier
    `EditWrap` breaker gave (the scope of that comparison: docs/multiline-input.md).
  - *Optimal* (Knuth and Plass): `TotalFit`, the active-node search. Each node is the best way found to break at an
    opportunity in one fitness class; a node is dropped once a line from it is too wide (`r < -1`); a class's node is
    made only within `fitnessDemerits` of the best at that break (it could never win otherwise). Ties keep the earlier
    start, then the tighter class. At most 1024 nodes stay active (`kMostActive`, layers.md's bound): past it, the one
    of the highest total demerits goes, the later on a tie (`dropCostliest`). A book's prose 2400 wide keeps at most 85
    in either pass, and a scratch comparison with the bound lifted gave the same lines for that prose and the perf
    chapter at 240, 320, 480, 720, 2400 and 20000 (and for 9 000 words of 1 to 9 letters at 20000, and 10 000 one-letter
    words at 100 000, the latter of which the earlier rule - the earliest dropped - broke otherwise); a box thousands of
    words wide costs at most 1024 lines a break. A paragraph with no feasible breaking at `tolerance` is searched again
    at `finalTolerance` (TeX's final pass, `TotalFit`'s `final`): there, a break no line reaches - every node dropped at
    it, a word wider than the line - is reached by an overfull line from the latest start dropped there, with an
    infinitely bad line's demerits (`TotalFit::overfull`), so the lines around it stay total fit. Greedy only when that
    pass too finds nothing (a `finalTolerance` below 10000).
  - *Justify*: each line's `delta`, the advance each of its spaces gains (or, shrunk, loses - never more than `shrink`
    of their advances: an overfull line overflows).
- **The layer** (`Core::evalParagraph`, Core.cpp): a text layer is drawn as one run in its style, as a text area is
  (`evalWrappedText`); a runs layer's spans are its runs. `Core::paragraphs_` keeps each layer's `Prepared` by node path
  and layer, as `wrapped_` keeps a multi-line input's lines (`pruneWrapped` drops both). The lines are `lineHeight`
  (1.35 by default) times the first run's size apart, placed as one block by `valign` (the top by default), each across
  the box by `align`. Each line's glyphs go in the layer's `RunsOp` at their own x - each space before them adding the
  line's delta, unbroken soft hyphens and hanging spaces left out, a hyphen-minus drawn at a soft hyphen it breaks at -
  and its `RunsOp::Line` (units, x, baseline, delta, hyphen) for the JSON draw list's `lines`.
- **Writers**: native (`OoidgetHost::paintRunsOp`) and the page's SVG (`SvgWrite.cpp`'s `runGlyphs`) draw each glyph at
  its own place, so they draw justified lines with no change of their own.
- **Inline boxes** (a run's `inlineBox`; 30 Nov 2026). In `TextLayout.h` a boxed `Style` makes its run's units one: the
  first as wide as the box and unmeasured, the others `inner` (no advance, no caret stop), none a break opportunity or
  a justified space, and `split` cuts no paragraph at a line feed among them. `Core::lineTops` gives each line what its
  boxes add (they stand 0.3 size below the pitch's middle, so no face's metrics enter); the lines' tops, kept in
  `PreparedText`, serve the highlight, the pointer and the menu. `Core::drawBox` places each box's fragment - held to
  the SVG subset, its `currentColor` the run's ink - and `Core::pushDrawing` gives a layer's boxes as one `SvgOp` of
  the node's size after its runs op, so every renderer of SVG ops draws them with no change of its own. Not yet: boxes in
  a multi-line input.
- **Given breaks** (`Breaking::Given`, `typeset::given`; 29 Nov 2026): a layer's `breaks` - the UTF-16 units of its text
  its lines start at, ascending - are its lines, whatever the width: an author that paginates by its own measure (a
  book reader) keeps its lines exactly, while the core draws, hits and copies them. A start after spaces makes them
  hang past the line before (not drawn, kept in the text); one inside a word breaks it there; one past a paragraph's
  end, or not after the last, is passed over. Line feeds still end paragraphs. `Prepared::layout` gives each paragraph
  its own starts (`givenIn`).
- **Hang** (`Core::paragraphLines`): a layer's `hang` sets every line that continues a paragraph - broken, not begun by
  a line feed - that far past the paragraph's own indentation (the advance of the spaces and tabs it begins with,
  `leadingSpace`): a wrapped listing line stays under its own code. Its place is the line's x for the pointer and the
  highlight too.
- **Indent** (`Core::paragraphLines`): a layer's `indent` sets each paragraph's first line that far in (CSS's
  text-indent) - a book's paragraph after a paragraph.
- **Tab stops** (`Style::tab`, `Placer`'s `tabAdvance`): a layer's `tabSize` puts its tabs' stops that many of a run's
  spaces apart from the paragraph's start; a tab advances to the next (one a hair past a stop to the one after), draws
  nothing, and stays a tab in the text - a copy is exact. Without it a tab is its glyph's own advance, as before.

## The breaking's parameters

`typeset::Options`, layers.md's table, TeX's plain defaults: `stretch` 1/2 and `shrink` 1/3 of a space's advance,
`tolerance` 200, `linePenalty` 10, `hyphenPenalty` 50, `doubleHyphenDemerits` 10000, `fitnessDemerits` 10000
(`\adjdemerits`), and `finalTolerance` 10000 for the final pass. Badness is capped at TeX's 10000. A layer uses the
defaults; the suite's `paragraph` cases and, later, the script and host interfaces give others.

Which pass breaks each paragraph, with no hyphenation yet, letters 6 to 11 and spaces 4.5 wide (a scratch probe over
`TotalFit`, 29 Nov 2026): first pass / final pass (its overfull lines, wider than the width with their spaces shrunk all
they may) / greedy.

| text | 240 | 320 | 480 | 720 |
|---|---|---|---|---|
| the perf chapter, 100 paragraphs | 0 / 100 (0) / 0 | 0 / 100 (0) / 0 | 33 / 67 (0) / 0 | 100 / 0 / 0 |
| 161 prose paragraphs of a technical book (inline code) | 1 / 160 (12) / 0 | 2 / 159 (2) / 0 | 25 / 136 (0) / 0 | 101 / 60 (0) / 0 |

Before the final pass, every paragraph not broken by the first was broken greedily.

## Tests

`tests/TextLayout_test.cpp` (`[text]`): a Knuth-Plass paragraph whose breaks differ from greedy's, a shrunk line, an
overfull word (greedy breaks it, the final pass sets it whole), an overfull line's shrink limit, a single word,
surrogate pairs, soft hyphens taken and not, justification, forced breaks, the final pass and greedy after it, runs in
their own styles, tabs and trailing spaces, and the paragraphs a prepare keeps. `tests/Multiline_test.cpp`: a multi-line input's
soft hyphen. The suite's `tests/paragraph.json` (`runParagraph` in `ConformanceCases.h`), written by the spec
repository's `conformance/tools/plref.py`, and its draw-list cases "a paragraph: ...".

## Known issues

- `moveOp` (Core.cpp) moves a runs op's glyph boxes but not their `baseline`, which `SvgWrite`'s `runGlyphs` draws by.
- A wrapped `text` op has no `lineHeight`: a renderer that wraps it (the native canvas, the page's 1.35) ignores the
  layer's.

## Cost

`ooidget_core_perf "[paragraph]"`, the Linux Release build of 29 Nov 2026: the 50 KB chapter (50 372 units, 100
paragraphs), letters 6 to 11 and spaces 4.5 wide.

| | |
|---|---|
| prepare: every unit measured once | 0.35-0.6 ms |
| layout, greedy, justified, at 320 / 480 / 720 | 0.032 / 0.027 / 0.024 ms |
| layout, optimal, justified, at 320 / 480 / 720 | 0.57 / 0.57 / 0.14 ms |
| one paragraph of 10 000 words, optimal at 480 (1 042 lines) | 0.13 ms |
| 10 / 20 / 40 thousand one-letter words in a box 100 000 wide, optimal (`[paragraph]`'s wide box) | 10.5 / 53 / 134 ms (14 / 219 / 1766 ms with no bound); 9 000 words of 1 to 9 letters at 20 000: 20 ms |
| 10 000 one-line paragraphs prepared again in another style (every one measured again) | 5.8 ms (257 ms when each new paragraph searched the whole kept middle) |
| units measured by a resize, or a prepare of the same text | 0 |
| the chapter as a justified optimal text layer: first frame / a frame after (the page's SVG included) | 10.5 / 5.7 ms |

Optimal at 320 and 480 is slower than at 720 because its paragraphs there need the final pass (the table above): a first
pass that finds nothing, then a search at 10000, where every line short of too wide is feasible and more nodes stay
active. Of a frame of the layer, the layout is the share above; the rest - its 50 000 glyph ops and the page's SVG - is
not broken down further here.
