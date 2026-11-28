# Reusable Ooidget authoring operations

`Authoring.h`, `PathOperations.h` and `ProfileAuthoring.h` provide pure functions in
`ooidget_ui::authoring`. They produce or edit standard Ooidget document data and
have no file, window, renderer, selection or undo dependencies. Hosts can preview
the returned document and commit it as one transaction.

| Function | Operation |
| --- | --- |
| `property(document, pointer, value)` | Changes an existing value while preserving the rest of the document, including references and inheritance. |
| `insertProperty(document, pointer, key, value)` | Adds an object property or appends a list item; refuses overwriting an existing property. |
| `removeProperty(document, pointer)` | Removes a field or list item using a JSON pointer, including escaped property names. |
| `primitive(kind, name, box)` | Creates a rectangle, rounded rectangle, ellipse, triangle, line or pen/path primitive. Triangles use standard filled paths. |
| `layerRotation(layer, angle)` | Writes numeric/expression rotation for a supported shape or static SVG layer, removing a competing `rotateExpr`. |
| `layerOpacity(layer, value)` | Replaces layer alpha atomically: finite 0–1 numbers write `opacity` and remove `opacityExpr`; nonempty expressions write `opacityExpr` and remove `opacity`. Geometry and all other properties are retained. Hosts validate expression syntax and token types. |
| `linearFill(layer, angle, transparency)` | Edits the first fill while preserving unrelated effects. Existing stops are retained; transparency assigns alpha along the stops. Angles follow the spec's CSS convention. |
| `gradientEdit(layer, action, degrees)` | Reverses the first gradient fill or rotates a linear/conic fill. Preserves alpha, color references and unrelated effects; refuses symbolic positions/angles instead of flattening them. |
| `gradientStopEdit(gradient, action, index, value)` | Duplicates, removes, repositions or changes alpha on a stop. Returns the new gradient and selected index; preserves color bindings and rejects edits that would flatten bound positions or opacity. |
| `profile2d(layer, radial)` | Extracts geometry from a supported filled outline, centers it or places it in radial coordinates, and changes design-down Y into model-up Y. Refuses unsupported transforms, bound geometry, open/compound paths and strokes. It does not create or require a solid. |
| `layout(widget, kind, gap, pad)` | Sets row, column, grid or free layout without changing the widget's state or component references. |
| `translate(layer, dx, dy)` | Moves numeric boxes/anchors/positions; rejects expression-controlled positions. |
| `alignBoxes(boxes, mode, bounds)` | Aligns left/right/top/bottom/center or distributes three or more boxes while preserving outer extents. |
| `parsePath`, `writePath` | Reads the editable M/L/H/V/C/Q/Z subset and writes normalized M/L/C/Z path data. |
| `movePathPoint`, `removePathPoint`, `splitPath` | Edits anchors and control points, removes nodes, or splits a cubic with de Casteljau subdivision. |

These are document-authoring APIs, not extra rendering primitives or a required
format extension. Rendering continues to use the existing shape/path, fill/stroke,
gradient stop, opacity and layout semantics in the spec. SVG normalization and its
strict support boundary are documented in [authoring-svg.md](authoring-svg.md).

A host's vector tools are an adapter over these operations. Its paint
gesture captures the previous document on press, updates a preview while moving,
commits one undo step on release, and restores the previous document on cancel.
Selection, layout expressions and unsupported SVG content are validated before
replacing the document, so a failed operation does not silently discard content.

Regression tests are in `tests/Authoring_test.cpp` and
`tests/AuthoringSvg_test.cpp`. The editor additionally tests the full command/undo flow and self-editing.
Its structured inspector uses these same operations, and its tests walk every property group in the editor UI project
and test list editing, undo, direct SVG node drags and self-edit saving.

`profileGeometry2d(body)` reads the supported numeric profile geometry without depth or material. `replaceProfile2d(body, layer, radial)` replaces only that geometry using `profile2d`, retaining all non-profile operation settings. It refuses expression-bound coordinates, sketch/group profiles and modelling-mode changes; hosts validate Solid results before committing. Both functions are pure and do not resolve component references.

`profilePathNodes(body)` exposes the source-coordinate anchor/control cage of one closed absolute M/L/C/Z path extruded along X, Y or Z, including semantic labels and coordinate indices. Path coordinates are absolute within the source plane; operand `x`/`y` do not translate them. `moveProfilePathPoint(body, id, dx, dy)` moves an anchor with attached controls, or one control independently, using `movePathPoint`; other operation settings are retained. Zero movement preserves the original path string. Legacy in-plane rotation, taper, bound coordinates, composed operands and custom commands are refused instead of being reinterpreted. Operand tilt/pivot are retained; `profilePlanePoint3d` places two source coordinates on an extrusion end plane and `profilePoint3d` applies XYZ tilt about its fixed pivot for host projection. The source descriptors themselves stay untransformed.

`linearPaint(layer, angle, transparency, effectIndex)` explicitly targets one fill or stroke; `linearFill` remains the first-fill compatibility operation. `gradientEdit(layer, action, degrees, effectIndex)` optionally targets one effect, retaining its first-gradient-fill default. These operations preserve neighboring effects and stroke width/alignment/opacity. Existing linear repeat/relative metadata is retained. Conic rotation changes `from`. Generated paint functions and bound fields are retained by refusing paint conversions that would flatten them; a generated ramp can still rotate by a numeric angle without changing its function.
