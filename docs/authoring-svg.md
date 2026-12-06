# Editable SVG authoring operations

`AuthoringSvg.h` provides pure JSON authoring operations in
`ooidget_ui::authoring`. They do not load an application, draw with a separate
renderer or add a new document layer kind.

```cpp
auto imported = ooidget_ui::authoring::importSvg(svgText);
if (imported.contains("widget")) {
    auto exported = ooidget_ui::authoring::exportSvg(imported["widget"]);
}
```

`importSvg` returns `{widget, issues, source}` on success and
`{error, issues, source}` on failure. The original source is always returned;
failure never returns a partial widget. The caller must keep the original asset
when conversion fails. `exportSvg` returns `{svg, issues}` or `{error, issues}`.
Both functions return diagnostics instead of throwing a conversion exception.

The supported subset is icon-sized SVG with numeric unitless dimensions or a
viewBox, nested groups, inherited solid fill/stroke styling, rectangles, circles,
ellipses, paths, polygons, polylines and lines. Groups may translate and apply a
positive uniform scale. Root viewBox mapping uses SVG's default `xMidYMid meet`.
Path relative commands are made absolute; smooth curves are expanded and arcs
converted to cubic curves. Every output layer is an editable standard Ooidget
rect, ellipse or path with effects. Path boxes are localized to their geometry
so that selection and translation act on the shape rather than the full canvas.

The core's shape strokes are closed outlines. An open SVG stroke with round
joins and butt, round or square caps is therefore converted to an editable filled
outline. Curves are sampled at 32 intervals per segment and round joins/caps are
sampled, so this conversion is geometric approximation rather than preservation
of an editable stroke centerline. Separate open subpaths become separate layers;
translucent compound strokes are rejected because splitting their compositing
would change overlap behavior. `currentColor` becomes widget state `ink` and
standard effect `colorExpr: "s.ink"`, preserving the editable tint contract.

Static linear fill/stroke gradients can be exported, including stop alpha.
The corresponding exported `userSpaceOnUse` linear gradient definitions can be
imported when their endpoints match the box-projected angle of an Ooidget linear
gradient. Arbitrary off-center/shortened SVG gradient endpoints, radial gradients,
gradient transforms, dynamic gradient parameters and repeat modes are rejected.

Other unsupported cases include text, images, referenced uses, masks, filters,
clip paths, external styles, arbitrary attributes, nonuniform scales, rotations,
non-default preserveAspectRatio, group opacity, dashed strokes, compound filled
paths requiring winding-aware contour handling, and open paths with both fill
and stroke. Export refuses expressions it cannot evaluate and effects it cannot
represent. These are explicit conversion boundaries rather than silent losses.

Tests: `ooidget_core_tests "[authoring-svg]"`. Set `OOIDGET_SVG_CORPUS` to a local
SVG directory to test a caller-selected corpus. Set `OOIDGET_SVG_FIXTURES` to an
output directory to write source/converted/exported JSON fixtures for isolated
screenshots through ooidget-core. The checked icon corpus currently
converts and roundtrips 78 assets; four unsupported assets are reported intact.

## Editing an existing SVG asset

`svgPaths(source)` enumerates path geometry in viewport coordinates, applying
nested translation and positive uniform scale. `svgPath(source, index, data)`
replaces only that path's `d` attribute, applying the inverse transform. Surrounding
attributes and definitions remain byte-for-byte intact: winding rules, compound
contours, gradients and dashed strokes do not need conversion to editable fills.
A host's node-editing tool can use these functions on embedded SVG layers. Other SVG shapes
can use the shape converter; unsupported transforms report an error.
