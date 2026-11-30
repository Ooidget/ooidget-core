// Nothing the page is given can run script. A component is data from anywhere and its words reach the markup the core
// writes (its SVG, its colours, its fonts), so the page checks what it inserts, whichever way it came: only elements that
// draw, no event handlers, no address that runs. An element that may not be there becomes an empty-handed <g> with the
// same children, so the core's changes still find its elements by their number.
const SVG = 'http://www.w3.org/2000/svg'
const ELEMENTS = new Set(['svg', 'g', 'path', 'rect', 'circle', 'ellipse', 'line', 'polyline', 'polygon', 'text', 'tspan', 'defs', 'linearGradient', 'radialGradient',
  'stop', 'clipPath', 'mask', 'pattern', 'use', 'image', 'title', 'desc', 'symbol', 'marker', 'filter', 'foreignObject', 'div', 'span', 'br',
  'feBlend', 'feColorMatrix', 'feComponentTransfer', 'feComposite', 'feConvolveMatrix', 'feDiffuseLighting', 'feDisplacementMap', 'feDistantLight', 'feDropShadow',
  'feFlood', 'feFuncA', 'feFuncB', 'feFuncG', 'feFuncR', 'feGaussianBlur', 'feImage', 'feMerge', 'feMergeNode', 'feMorphology', 'feOffset', 'fePointLight',
  'feSpecularLighting', 'feSpotLight', 'feTile', 'feTurbulence'])

export function safeAttribute (name, value, element = '') {
  const n = name.toLowerCase(), on = element.toLowerCase()
  if (n.startsWith('on') || n === 'src' || n === 'srcdoc' || n === 'action' || n === 'formaction') return false
  if (n !== 'href' && n !== 'xlink:href' && n !== 'data-src') return true
  // (as the browser reads an address: spaces and controls within its scheme are nothing)
  const address = String(value).replace(/[\u0000- ]/g, '').toLowerCase()
  const scheme = /^[a-z][a-z0-9+.-]*:/.exec(address)?.[0]
  if (on === 'use' || on === 'feimage') return address.startsWith('#')
  // (an SVG as a picture alone - an image's, a bundle's asset among them: there the browser runs and loads nothing of it)
  return !scheme || scheme === 'http:' || scheme === 'https:' || scheme === 'blob:' || /^data:image\/(png|jpeg|webp|gif)[;,]/.test(address) ||
    (on === 'image' && address.startsWith('data:image/svg+xml'))
}

// A style is set through the element's style object: a page whose policy refuses inline styles refuses the attribute,
// not that.
export function setAttribute (element, name, value) {
  if (name === 'style') element.style.cssText = value
  else if (safeAttribute(name, value, element.localName)) element.setAttribute(name, value)
}

// (markup's style attributes named apart, so the policy sees none as it is read, then set as setAttribute sets one. Their
// names alone, within tags: the words between tags and every value are as they are)
const STYLE_APART = 'data-oo-style'
const TAG = /<[a-zA-Z](?:"[^"]*"|'[^']*'|[^'"<>])*>/g
const VALUE_OR_STYLE = /(=\s*(?:"[^"]*"|'[^']*'|[^\s"'>]+))|(?<![^\s/"'])style(?![^\s/=>])/gi
const stylesApart = markup => markup.replace(TAG, tag => tag.replace(VALUE_OR_STYLE, (found, value) => value ?? STYLE_APART))

// every element under holder checked, the deepest first. Read through the DOM's own accessors: a <form>'s controls can
// be named "children", "attributes" or "replaceWith" and stand in front of them
function scrub (holder) {
  const styled = []
  const own = (proto, name) => Object.getOwnPropertyDescriptor(proto, name).get
  const view = holder.ownerDocument.defaultView || globalThis, E = view.Element.prototype
  const nameOf = own(E, 'localName'), childrenOf = own(E, 'children'), attributesOf = own(E, 'attributes')
  for (const element of [...E.querySelectorAll.call(holder, '*')].reverse()) {
    const name = nameOf.call(element)
    if (!ELEMENTS.has(name)) {
      const stand = holder.ownerDocument.createElementNS(SVG, 'g')
      stand.append(...childrenOf.call(element))
      E.replaceWith.call(element, stand)
    } else {
      for (const a of [...attributesOf.call(element)]) {
        if (a.name !== STYLE_APART && safeAttribute(a.name, a.value, name)) continue
        E.removeAttributeNode.call(element, a)
        if (a.name === STYLE_APART) styled.push([element, a.value])
      }
    }
  }
  return styled
}

// (a document of its own, with no window: what is read there loads and runs nothing)
let inert = null

// element's children replaced by the markup's, read apart from the page and checked first
export function setMarkup (element, markup) {
  inert ||= element.ownerDocument.implementation.createHTMLDocument('')
  const holder = inert.createElementNS(SVG, 'svg')
  holder.innerHTML = stylesApart(markup)
  const styled = scrub(holder)
  element.replaceChildren(...holder.childNodes)
  // (once the page's: a style object of the reading document's is not the page's to set)
  for (const [made, style] of styled) setAttribute(made, 'style', style)
}
