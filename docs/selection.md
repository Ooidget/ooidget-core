# Text selection

Selectable text and runs layers (the spec's Layers, "Text selection") and the context menu over them. What the core does,
and where:

- **The layout** (`Core::evalParagraph`, Core.cpp): a layer with `selectable` and no `input` is a paragraph
  (`paragraphLayer`), laid out by `TextLayout.h` as any paragraph is: at its box's width when it wraps, gives `breaking`
  or is justified (`breaksLines`), else at an unbounded width, so only its line feeds break it. Its `PreparedText`
  (`Core::paragraphs_`, by node path and layer) keeps, besides the prepared text, where it was drawn: its box, its lines'
  top and pitch, each line's x, and its node's corner then (`keepPlacement`). A node moved since (scrolled, kept as
  built) is hit where it moved to: the difference of its corner is added. A node whose evaluation is reused keeps its
  placement, which is still right.
- **A control's text** (`selectableText`): a selectable layer of a node that `ownsInput` (handlers, `focusable`, an
  input) is not selectable at all - not hit, not listed -, and `textUnder` stops at the first such node on the way up
  before it looks at its layers.
- **Alignment** (`paragraphAlign`, `paragraphValign`): a selectable layer that is not broken at its box's width keeps
  Text's defaults - a runs layer centred -; `evalWrappedText` writes a text layer's `left`. Its one line has its baseline
  where a line of runs has it (`paragraphTop` through `baselineIn`: the capitals centred for `valign` middle), so
  selectable moves none of its glyphs, across or down: across, it is placed by `lineOfRunsX` through `alignedShift`,
  the alignment `lineShift` uses for a line of runs - by its first glyph's ink and its last's (measured again there),
  or by advances with `alignBy: "advance"`, which `evalWrappedText` gives a selectable text layer, as a text is placed.
- **Soft hyphens** (`typeset::unbrokenHidden`, the one rule): a line draws U+00AD only where it breaks there. A line of
  runs breaks nowhere: `measureRuns` keeps the soft hyphen among its glyphs (an edit's places count it) with no ink or
  advance, each glyph after it placed from the last drawn one, and `glyphOps` gives it no op - so a single-line runs
  layer draws the same glyphs at the same places with `selectable` or without. (Before 29 Nov 2026 it was drawn as the
  face draws U+00AD, with its advance.)
- **Places** (`offsetAt`): the line under the point, then `typeset::LineStops::nearest` - the same caret stops the
  multi-line editor uses (`wrap::Layout::nearest` and `xOf` are built on `LineStops` too), with a justified or shrunk
  line's delta added for each space before a stop. The word of a double click is `typeset::wordAround`, which the
  editor's `selectWord` uses as well; `Prepared::wordAt` applies it to a paragraph's UTF-16 units.
- **The order** (`listSelectables`): the root's selectable layers in drawing order - a node's layers, then its children
  as stacked -; a layer whose `when` is false is left out. `orderOf_` maps a layer to its place. Each frame lists them
  before it draws while something is selected (`settleSelection`: a selection whose end is no longer listed dropped, its
  menu closed; a menu whose node left the tree or is hidden closed), and after it prunes the paragraphs (`unlistSelectables`,
  then listed again while something is selected), so no listing points at a pruned `PreparedText`; otherwise they are
  listed when next asked.
- **The selection** (`Core::select_`): anchor and focus as `TextPoint` (path, layer, UTF-16 offset); `on` while they
  differ. `selectedPaths_` lists the nodes it covers. A node in it, or one that drew part of the selection the frame
  before (`highlightedBefore_`), is evaluated again and not kept as a picture (`drawnLive`), as an edited node is, so
  its highlight follows the selection.
- **The pointer**: `pointerDown` asks `selectionPress` first (after a modal overlay, an edit and overlays to dismiss);
  `textUnder` walks from the node under the point up to the first that owns input (`ownsInput`). The press is held back
  (`select_.held`); `selectionRelease` of a plain click drops the selection and gives the press to the parts
  (`pressAt`, pointerDown's own stage), and `pointerUp` goes on to release and click them. `selectionDrag` moves the
  focus by `textNear` and scrolls the nearest scroller past whose edge the pointer is (`autoScroll`, through
  `scrollOn`, which the wheel uses too).
- **The keys** (`selectionKey`): after `keyToParts`, only while nothing is edited. `editCommand("copy")` and
  `("selectAll")` reach the selection when nothing is edited.
- **The highlight** (`selectionFills`): a `RunsOp::Fill` per covered line, under the glyphs, in the `selection` token's
  colour. The JSON draw list writes a runs op's fills (`fills`): the editor's selection and caret too, which it left out
  before. No renderer in these trees draws runs from the JSON: native draws the `RunsOp` and the web the page's SVG that
  `SvgWrite`'s `runFills` writes from it (`wasm/Wasm.cpp`, `wasm/render-svg.mjs` applies its markup), so nothing draws a
  fill twice.
- **The copy** (`selectionText`, `Prepared::text`): each layer's part, two line feeds between layers - between two cells
  of one table (`cell`, kept on the layer's `PreparedText`), a tab in a row, a line feed between rows, an empty cell
  within the selection giving its column -, soft hyphens left out. A selectable layer with no runs is still a text (an
  empty cell). To `Core::clipboardSet`. The C API keeps it in `Embed::copied` for `OO_GET_COPIED`; the web calls its
  `clipboardSet` port.
- **A right-click** (`textMenuAt`): on selectable text the menu opens - Copy enabled on the selection; elsewhere on
  text the selection dropped first, Copy disabled.
- **The menu** (`ContextMenu.h`, `menu::Menu`): a model - its items, its box placed at the pointer and flipped at the
  window's edges (`Core::area_`, the frame's area), the highlighted row, and its drawing as layer JSON (shapes with
  `dropShadow`, `fill` and `stroke` effects; texts). `Core::menuNode` turns the shapes into ops with `evalShape`, as any
  shape layer, and the texts into text ops, appended to the frame's roots as `#menu`. While it is open the pointer and
  the keys are its (`menuPointerDown`, `menuPointerUp`, `menuKey`); a chosen item copies, selects all, or emits its
  command with the selected text. Its look: `menu.*` tokens over light or dark defaults (`env.dark`), shortcut labels by
  `env.platform`. No region is under any point meanwhile (`regionAt`): a press a host would otherwise give the window -
  on a title bar, an edge - is the menu's, and only closes it. Items with a `swatch` (a colour, or `"{a.b}"` read from
  the tokens as the menu opens) next to each other are one row of dots (`Menu::place`; `step` takes the row as one
  stop, `along` is Left and Right); `Core::tooltip` gives the highlighted dot's label.
- **A part's menu** (`openPartMenu`): with `drawsMenus` (native's host), a part's `$menu` - `[{ id, label, … }]`, a
  secondary click's `context` result - opens this same menu (`openMenu`, which the text menu uses too) at the pointer, or
  at the part's centre when the pointer is outside the window (a key's); a pick is the part's `menu(s, id)`
  (`menuAnswers_`), not a command. Without it, `$menu` is a command for the host (the web's). A host of the C API or the
  web turns it on by `oo_widget_draws_menus` or `drawsMenus(on)`.
- **The selected option's keys** (`selectedOptionKey`): after the parts and the selection, the menu key (Shift+F10) on a
  focused part opens the context of its first shown descendant whose `aria.selected` holds and that has a `context`, at
  its centre; F2 begins the input of the first such one with an input (`editableInputOf`: `"activate": "key"` inputs
  too, which `inputOf` - presses, Tab, Enter - leaves out).
- **Set by the host** (`Core::select`, 29 Nov 2026): the selection as `selection()` gives it, or null - nothing selected,
  its menu closed. The next frame checks it as any (`settleSelection`): an end no selectable layer has drops it. A
  host clears it when what it shows is replaced under the same instances - the app's reader turning a page, whose blocks
  keep their paths (`1.<block>`) -, and sets one for a snapshot (ooidget_app's `oo_snapshot_png_input`, a
  `{ "select": … }` step). The C API sets it by `oo_widget_select` and reads it by `oo_widget_get`
  (`OO_GET_SELECTION`, `OO_GET_SELECTION_TEXT`); the web by a widget's `select`, `selection` and `selectionText`. With no
  tree yet (before the first frame, after `forget`) no layer is selectable, so a selection set then is dropped.
- **A page's own lines** (29 Nov 2026): a paginator that breaks a block's lines by its own measure gives them as the
  layer's `breaks` (paragraph-layout.md's Given) - soft breaks, so a copy across them keeps the text's spaces -, and its
  runs, as many as the block has, as `runsExpr` (computed runs carry their own `text`). The app's `page_text` is
  built so. Its script measures a word as the layer draws it: `measure(text, size, family, weight)` - the weight styled
  as a run's `weight` is, through the same `OutlineMeasure` (29 Nov 2026; a measure without a weight is the regular,
  as before) -, so a line with bold in it ends where the paginator put it. A runs layer's `boxExpr` places it, as a text layer's does (before that, a runs layer was drawn in its
  static box or the node's).

## Cost

`ooidget_core_perf "[selection]"` (`perf: a 50 KB chapter page, a selection dragged across it`): the chapter of the
multi-line perf case as 100 selectable wrapped paragraphs, each a block 720 x 200, on one page 20 000 tall; a press in
the first and 200 moves down to the last. Linux Release, 29 Nov 2026, the core's fallback measure, three runs (after the review's fixes - a press no longer copies a node's layers to find an input, `inputOf`):

| | |
|---|---|
| first frame | 3.5 - 4.2 ms |
| a move (hit-testing, the selection set): median | 0.007 ms |
| a move: the slowest of 200 | 0.05 ms |
| a move and the frame after it (the blocks whose highlight changed drawn again, the selectable layers listed before and after it): median | 0.76 ms |
