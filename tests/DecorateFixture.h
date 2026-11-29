#pragma once
// A small decorate function for the core's tests and its perf suite, Markdown-like: "# " headings (larger, bold), "**"
// emphasis and "`" code spans (a background), "- " lists (indented), "```" fences (a panel, their state carried down the
// lines) - each construct's marks hidden while the caret is neither inside nor next to it - and "<<...>>", hidden always
// (for caret stops alone).
namespace ooidget_test {

inline constexpr const char* kDecorate = R"JS(((text, caret, state) => {
  const spans = [];
  const add = (from, to, style) => spans.push({ from, to, style });
  const near = (from, to) => caret !== null && caret >= from && caret <= to;
  const mark = (from, to, shown) => add(from, to, shown ? { color: "#888888" } : { hidden: true });
  const fence = text.startsWith("```");
  if (fence || state) {
    add(0, text.length, { font: "Mono", size: 10, block: { indent: 4, panel: { color: "#eeeeee", radius: 3, pad: 6 } } });
    if (fence && caret === null) mark(0, 3, false);
    return { spans, state: fence ? !state : state };
  }
  const heading = /^(#+) /.exec(text);
  if (heading) {
    add(0, text.length, { size: 24, weight: 700, block: { before: 5, after: 3 } });
    mark(0, heading[0].length, caret !== null);
  }
  if (text.startsWith("- ")) add(0, text.length, { block: { indent: 20 } });
  for (const m of text.matchAll(/\*\*([^*]+)\*\*|`([^`]+)`|<<([^>]*)>>/g)) {
    const from = m.index, to = from + m[0].length;
    if (m[3] !== undefined) { add(from, to, { hidden: true }); continue; }
    const width = m[1] !== undefined ? 2 : 1, shown = near(from, to);
    add(from, to, m[1] !== undefined ? { weight: 700 } : { font: "Mono", background: "#dddddd", radius: 2 });
    mark(from, from + width, shown);
    mark(to - width, to, shown);
  }
  return { spans, state: false };
})(text, caret, state))JS";

}
