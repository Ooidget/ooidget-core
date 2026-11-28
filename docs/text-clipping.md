# Clipped formatted text and input viewports

Formatted runs now honor the same text-layer `clip` setting as plain text. `RunsOp` carries the clip bounds; SVG emits an overflow-hidden viewport and the native renderer brackets glyphs, caret and selection fills in the corresponding clip. The retained JSON draw list carries the clip indication too.

A clipped single-line input scrolls its glyph viewport to keep the caret visible. Home, End, selection and pointer placement share the shifted glyph coordinates. The text, style data and selection indices remain complete; horizontal scroll is transient edit state. Short values retain their normal alignment. Focus decoration in a separate layer is unaffected.

The editor's shared number and text field value layers opt into clipping. Text properties use left alignment and padding and offer their complete value in the tooltip, preventing long source expressions or captions from drawing over their property labels.

No new rendering extension or document field was needed. The spec clarification is `ooidget-spec/docs/text-clipping.md`; the standalone example uses only existing shapes, formatted text, state and input semantics.

Tests cover retained/native draw data, SVG clipping, caret navigation, full-value/whitespace preservation, keyboard editing and existing text/authoring workflows.
