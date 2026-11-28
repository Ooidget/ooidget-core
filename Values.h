#pragma once
// Values as every Ooidget runtime reads them (styles-tokens.md, Formulas; the conformance suite's value cases): a value, a
// reference "{color.accent}", or a formula - calc(), min(), max(), clamp(), color-mix(), oklch(), oklab(), rgb() - over values and
// references, evaluated as CSS evaluates it to a number or a colour (#rrggbb, #rrggbbaa when not opaque).
//   valueKind(v)          "formula", "reference" or "value"
//   references(v)         the token names a reference or a formula reads, in order, each once
//   evaluate(v, lookup)   a formula's value; none when it reads a token there is none of, or is not a formula these functions take
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <numbers>

namespace ooidget_ui::values {
using json = nlohmann::json;
using Lookup = std::function<std::optional<json>(const std::string&)>;

namespace detail {
struct Col { double r = 0, g = 0, b = 0, a = 1; };
struct Val {
    bool num = false, col = false;
    double n = 0;
    Col c;
};   // (neither: no value)
struct Tok {
    char t;
    std::string s;
    double n = 0;
};   // t: 'r' reference, 'x' hex, 'n' number, 'w' name, or the punctuation itself
using Bound = std::map<std::string, double>;

constexpr double kPi = std::numbers::pi;
inline const char* const kFuncs[] = { "calc", "min", "max", "clamp", "color-mix", "oklch", "oklab", "rgb", "rgba", "hsl", "hsla" };
// (CSS Color 4's named colours, and transparent)
inline const std::map<std::string, std::string> kNamed = { { "aliceblue", "#f0f8ff" },
                                                           { "antiquewhite", "#faebd7" },
                                                           { "aqua", "#00ffff" },
                                                           { "aquamarine", "#7fffd4" },
                                                           { "azure", "#f0ffff" },
                                                           { "beige", "#f5f5dc" },
                                                           { "bisque", "#ffe4c4" },
                                                           { "black", "#000000" },
                                                           { "blanchedalmond", "#ffebcd" },
                                                           { "blue", "#0000ff" },
                                                           { "blueviolet", "#8a2be2" },
                                                           { "brown", "#a52a2a" },
                                                           { "burlywood", "#deb887" },
                                                           { "cadetblue", "#5f9ea0" },
                                                           { "chartreuse", "#7fff00" },
                                                           { "chocolate", "#d2691e" },
                                                           { "coral", "#ff7f50" },
                                                           { "cornflowerblue", "#6495ed" },
                                                           { "cornsilk", "#fff8dc" },
                                                           { "crimson", "#dc143c" },
                                                           { "cyan", "#00ffff" },
                                                           { "darkblue", "#00008b" },
                                                           { "darkcyan", "#008b8b" },
                                                           { "darkgoldenrod", "#b8860b" },
                                                           { "darkgray", "#a9a9a9" },
                                                           { "darkgreen", "#006400" },
                                                           { "darkgrey", "#a9a9a9" },
                                                           { "darkkhaki", "#bdb76b" },
                                                           { "darkmagenta", "#8b008b" },
                                                           { "darkolivegreen", "#556b2f" },
                                                           { "darkorange", "#ff8c00" },
                                                           { "darkorchid", "#9932cc" },
                                                           { "darkred", "#8b0000" },
                                                           { "darksalmon", "#e9967a" },
                                                           { "darkseagreen", "#8fbc8f" },
                                                           { "darkslateblue", "#483d8b" },
                                                           { "darkslategray", "#2f4f4f" },
                                                           { "darkslategrey", "#2f4f4f" },
                                                           { "darkturquoise", "#00ced1" },
                                                           { "darkviolet", "#9400d3" },
                                                           { "deeppink", "#ff1493" },
                                                           { "deepskyblue", "#00bfff" },
                                                           { "dimgray", "#696969" },
                                                           { "dimgrey", "#696969" },
                                                           { "dodgerblue", "#1e90ff" },
                                                           { "firebrick", "#b22222" },
                                                           { "floralwhite", "#fffaf0" },
                                                           { "forestgreen", "#228b22" },
                                                           { "fuchsia", "#ff00ff" },
                                                           { "gainsboro", "#dcdcdc" },
                                                           { "ghostwhite", "#f8f8ff" },
                                                           { "gold", "#ffd700" },
                                                           { "goldenrod", "#daa520" },
                                                           { "gray", "#808080" },
                                                           { "green", "#008000" },
                                                           { "greenyellow", "#adff2f" },
                                                           { "grey", "#808080" },
                                                           { "honeydew", "#f0fff0" },
                                                           { "hotpink", "#ff69b4" },
                                                           { "indianred", "#cd5c5c" },
                                                           { "indigo", "#4b0082" },
                                                           { "ivory", "#fffff0" },
                                                           { "khaki", "#f0e68c" },
                                                           { "lavender", "#e6e6fa" },
                                                           { "lavenderblush", "#fff0f5" },
                                                           { "lawngreen", "#7cfc00" },
                                                           { "lemonchiffon", "#fffacd" },
                                                           { "lightblue", "#add8e6" },
                                                           { "lightcoral", "#f08080" },
                                                           { "lightcyan", "#e0ffff" },
                                                           { "lightgoldenrodyellow", "#fafad2" },
                                                           { "lightgray", "#d3d3d3" },
                                                           { "lightgreen", "#90ee90" },
                                                           { "lightgrey", "#d3d3d3" },
                                                           { "lightpink", "#ffb6c1" },
                                                           { "lightsalmon", "#ffa07a" },
                                                           { "lightseagreen", "#20b2aa" },
                                                           { "lightskyblue", "#87cefa" },
                                                           { "lightslategray", "#778899" },
                                                           { "lightslategrey", "#778899" },
                                                           { "lightsteelblue", "#b0c4de" },
                                                           { "lightyellow", "#ffffe0" },
                                                           { "lime", "#00ff00" },
                                                           { "limegreen", "#32cd32" },
                                                           { "linen", "#faf0e6" },
                                                           { "magenta", "#ff00ff" },
                                                           { "maroon", "#800000" },
                                                           { "mediumaquamarine", "#66cdaa" },
                                                           { "mediumblue", "#0000cd" },
                                                           { "mediumorchid", "#ba55d3" },
                                                           { "mediumpurple", "#9370db" },
                                                           { "mediumseagreen", "#3cb371" },
                                                           { "mediumslateblue", "#7b68ee" },
                                                           { "mediumspringgreen", "#00fa9a" },
                                                           { "mediumturquoise", "#48d1cc" },
                                                           { "mediumvioletred", "#c71585" },
                                                           { "midnightblue", "#191970" },
                                                           { "mintcream", "#f5fffa" },
                                                           { "mistyrose", "#ffe4e1" },
                                                           { "moccasin", "#ffe4b5" },
                                                           { "navajowhite", "#ffdead" },
                                                           { "navy", "#000080" },
                                                           { "oldlace", "#fdf5e6" },
                                                           { "olive", "#808000" },
                                                           { "olivedrab", "#6b8e23" },
                                                           { "orange", "#ffa500" },
                                                           { "orangered", "#ff4500" },
                                                           { "orchid", "#da70d6" },
                                                           { "palegoldenrod", "#eee8aa" },
                                                           { "palegreen", "#98fb98" },
                                                           { "paleturquoise", "#afeeee" },
                                                           { "palevioletred", "#db7093" },
                                                           { "papayawhip", "#ffefd5" },
                                                           { "peachpuff", "#ffdab9" },
                                                           { "peru", "#cd853f" },
                                                           { "pink", "#ffc0cb" },
                                                           { "plum", "#dda0dd" },
                                                           { "powderblue", "#b0e0e6" },
                                                           { "purple", "#800080" },
                                                           { "rebeccapurple", "#663399" },
                                                           { "red", "#ff0000" },
                                                           { "rosybrown", "#bc8f8f" },
                                                           { "royalblue", "#4169e1" },
                                                           { "saddlebrown", "#8b4513" },
                                                           { "salmon", "#fa8072" },
                                                           { "sandybrown", "#f4a460" },
                                                           { "seagreen", "#2e8b57" },
                                                           { "seashell", "#fff5ee" },
                                                           { "sienna", "#a0522d" },
                                                           { "silver", "#c0c0c0" },
                                                           { "skyblue", "#87ceeb" },
                                                           { "slateblue", "#6a5acd" },
                                                           { "slategray", "#708090" },
                                                           { "slategrey", "#708090" },
                                                           { "snow", "#fffafa" },
                                                           { "springgreen", "#00ff7f" },
                                                           { "steelblue", "#4682b4" },
                                                           { "tan", "#d2b48c" },
                                                           { "teal", "#008080" },
                                                           { "thistle", "#d8bfd8" },
                                                           { "tomato", "#ff6347" },
                                                           { "turquoise", "#40e0d0" },
                                                           { "violet", "#ee82ee" },
                                                           { "wheat", "#f5deb3" },
                                                           { "white", "#ffffff" },
                                                           { "whitesmoke", "#f5f5f5" },
                                                           { "yellow", "#ffff00" },
                                                           { "yellowgreen", "#9acd32" },
                                                           { "transparent", "#00000000" } };

inline std::string trim(const std::string& s)
{
    const auto ws = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    size_t a = 0, b = s.size();
    while (a < b && ws(s[a])) ++a;
    while (b > a && ws(s[b - 1])) --b;
    return s.substr(a, b - a);
}
inline bool word(char c) { return std::isalnum((unsigned char)c) || c == '_'; }
inline bool hexd(char c) { return std::isxdigit((unsigned char)c) != 0; }

// lex's readers, each from s[i] to past its token, false when the token is malformed
// a reference {…}: malformed when unclosed
inline bool lexReference(const std::string& s, size_t& i, std::vector<Tok>& out)
{
    const size_t j = s.find('}', i);
    if (j == std::string::npos) return false;
    out.push_back({ 'r', s.substr(i + 1, j - i - 1) });
    i = j + 1;
    return true;
}
// a hex colour, up to eight digits: malformed with fewer than three
inline bool lexHex(const std::string& s, size_t& i, std::vector<Tok>& out)
{
    size_t j = i + 1;
    while (j < s.size() && j < i + 9 && hexd(s[j])) ++j;
    if (j - i < 4) return false;
    out.push_back({ 'x', s.substr(i, j - i) });
    i = j;
    return true;
}
// whether a number starts at i: a digit, or a dot before one
inline bool numberAt(const std::string& s, size_t i) { return std::isdigit((unsigned char)s[i]) || (s[i] == '.' && i + 1 < s.size() && std::isdigit((unsigned char)s[i + 1])); }
// a number, its unit (% or lower-case letters) dropped
inline void lexNumber(const std::string& s, size_t& i, std::vector<Tok>& out)
{
    size_t j = i;
    while (j < s.size() && std::isdigit((unsigned char)s[j])) ++j;
    if (j < s.size() && s[j] == '.') {
        ++j;
        while (j < s.size() && std::isdigit((unsigned char)s[j])) ++j;
    }
    const double n = std::strtod(s.substr(i, j - i).c_str(), nullptr);
    if (j < s.size() && s[j] == '%') ++j;
    else
        while (j < s.size() && s[j] >= 'a' && s[j] <= 'z') ++j;
    out.push_back({ 'n', "", n });
    i = j;
}
// a name, lower-cased
inline void lexName(const std::string& s, size_t& i, std::vector<Tok>& out)
{
    size_t j = i + 1;
    while (j < s.size() && (word(s[j]) || s[j] == '-')) ++j;
    std::string w = s.substr(i, j - i);
    for (char& ch : w) ch = (char)std::tolower((unsigned char)ch);
    out.push_back({ 'w', w });
    i = j;
}

// reading: the text as tokens - numbers (their unit dropped), hex colours, names, references, ( ) , / + - *; false when it has others
inline bool lex(const std::string& s, std::vector<Tok>& out)
{
    for (size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n') {
            ++i;
            continue;
        }
        if (c == '{') {
            if (!lexReference(s, i, out)) return false;
            continue;
        }
        if (c == '#') {
            if (!lexHex(s, i, out)) return false;
            continue;
        }
        if (numberAt(s, i)) {
            lexNumber(s, i, out);
            continue;
        }
        if (std::isalpha((unsigned char)c)) {
            lexName(s, i, out);
            continue;
        }
        if (std::string("(),/+-*").find(c) == std::string::npos) return false;
        out.push_back({ c });
        ++i;
    }
    return true;
}

// colours: sRGB, 0 to 1, with alpha; mixed and adjusted in OKLab or OKLCH (CSS Color 4)
inline double clamp01(double v) { return std::min(1.0, std::max(0.0, v)); }
inline double lin(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
inline double gam(double c) { return c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - 0.055; }
inline void toOklab(const Col& c, double* o)
{
    const double r = lin(c.r), g = lin(c.g), b = lin(c.b);
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b), m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b),
                 s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    o[0] = 0.2104542553 * l + 0.793617785 * m - 0.0040720468 * s;
    o[1] = 1.9779984951 * l - 2.428592205 * m + 0.4505937099 * s;
    o[2] = 0.0259040371 * l + 0.7827717662 * m - 0.808675766 * s;
}
inline Col fromOklab(double L, double A, double B, double alpha)
{
    const double l = std::pow(L + 0.3963377774 * A + 0.2158037573 * B, 3), m = std::pow(L - 0.1055613458 * A - 0.0638541728 * B, 3), s = std::pow(L - 0.0894841775 * A - 1.291485548 * B, 3);
    return { clamp01(gam(clamp01(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s))), clamp01(gam(clamp01(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s))),
             clamp01(gam(clamp01(-0.0041960863 * l - 0.7034186147 * m + 1.707614701 * s))), alpha };
}
inline void toOklch(const Col& c, double* o)
{
    double k[3];
    toOklab(c, k);
    o[0] = k[0];
    o[1] = std::hypot(k[1], k[2]);
    o[2] = std::fmod(std::atan2(k[2], k[1]) * 180 / kPi + 360, 360);
}
inline Col fromOklch(double L, double C, double H, double alpha) { return fromOklab(L, C * std::cos(H * kPi / 180), C * std::sin(H * kPi / 180), alpha); }
// HSL (CSS Color 4's hsl-to-rgb): its hue in degrees, its saturation and lightness 0 to 1
inline Col fromHsl(double H, double S, double L, double alpha)
{
    const double h = std::fmod(std::fmod(H, 360) + 360, 360), sat = clamp01(S), lit = clamp01(L);
    const auto f = [&](double n) {
        const double k = std::fmod(n + h / 30, 12);
        return lit - sat * std::min(lit, 1 - lit) * std::max(-1.0, std::min({ k - 3, 9 - k, 1.0 }));
    };
    return { f(0), f(8), f(4), alpha };
}
inline void toHsl(const Col& c, double* o)
{
    const double mx = std::max({ c.r, c.g, c.b }), mn = std::min({ c.r, c.g, c.b }), d = mx - mn, L = (mx + mn) / 2;
    double H = 0;
    if (d > 0) H = mx == c.r ? std::fmod((c.g - c.b) / d + 6, 6) : mx == c.g ? (c.b - c.r) / d + 2 : (c.r - c.g) / d + 4;
    o[0] = H * 60;
    o[1] = d > 0 ? d / (1 - std::abs(2 * L - 1)) * 100 : 0;
    o[2] = L * 100;
}

inline std::optional<Col> parseHex(const std::string& h)
{
    std::string x = h.substr(1);
    if (x.size() == 3 || x.size() == 4) {
        std::string d;
        for (char c : x) d += { c, c };
        x = d;
    }
    if (x.size() != 6 && x.size() != 8) return std::nullopt;
    const auto v = [&](size_t i) { return std::strtol(x.substr(i, 2).c_str(), nullptr, 16) / 255.0; };
    return Col{ v(0), v(2), v(4), x.size() == 8 ? v(6) : 1 };
}
inline std::string hexOf(const Col& c)
{
    char b[16];
    const auto by = [](double v) { return (int)std::floor(clamp01(v) * 255 + 0.5); };
    if (c.a < 0.999) std::snprintf(b, sizeof b, "#%02x%02x%02x%02x", by(c.r), by(c.g), by(c.b), by(c.a));
    else std::snprintf(b, sizeof b, "#%02x%02x%02x", by(c.r), by(c.g), by(c.b));
    return b;
}
inline std::optional<Col> colourOf(const Val& v)
{
    if (v.col) return v.c;
    return std::nullopt;
}
inline Val number(double n)
{
    Val v;
    v.num = true;
    v.n = n;
    return v;
}
inline Val colour(const std::optional<Col>& c)
{
    Val v;
    if (c) {
        v.col = true;
        v.c = *c;
    }
    return v;
}

inline bool isFormula(const json& j)
{
    if (!j.is_string()) return false;
    const std::string v = trim(j.get<std::string>());
    size_t k = 0;
    while (k < v.size() && ((v[k] >= 'a' && v[k] <= 'z') || v[k] == '-')) ++k;
    if (k == 0 || k >= v.size() || v[k] != '(' || v.back() != ')') return false;
    for (const char* f : kFuncs)
        if (v.compare(0, k, f) == 0 && std::string(f).size() == k) return true;
    return false;
}

// evaluating: a small reader over the tokens, CSS's grammar for these functions
struct Reader {
    const std::vector<Tok>& toks;
    const Lookup& lookup;
    size_t at = 0;
    bool failed = false;
    const Tok* peek() const { return at < toks.size() ? &toks[at] : nullptr; }
    bool peeks(char t) const
    {
        const Tok* k = peek();
        return k && k->t == t;
    }
    bool take(char t)
    {
        if (peeks(t)) {
            ++at;
            return true;
        }
        failed = true;
        return false;
    }
    Val fail()
    {
        failed = true;
        return {};
    }
    static Val ofToken(const json& r, const Lookup& lookup, Val (*again)(const std::string&, const Lookup&))
    {
        if (r.is_number()) return number(r.get<double>());
        if (!r.is_string()) return {};
        const std::string s = r.get<std::string>();
        if (isFormula(r)) {
            const Val v = again(s, lookup);
            return v.col ? colour(parseHex(hexOf(v.c))) : v;
        }   // (a token's own value is its text: its colour to bytes)
        const std::string t = trim(s);
        std::string low = t;
        for (char& c : low) c = (char)std::tolower((unsigned char)c);
        if (!t.empty() && t[0] == '#') return colour(parseHex(t));
        if (const auto it = kNamed.find(low); it != kNamed.end()) return colour(parseHex(it->second));
        char* end = nullptr;
        const double n = t.empty() ? 0 : std::strtod(t.c_str(), &end);
        return t.empty() || (end && *end == 0) ? number(n) : Val{};
    }

    Val primary(const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        const Tok* k = peek();
        if (!k) return fail();
        if (k->t == 'n') {
            ++at;
            return number(k->n);
        }
        if (k->t == 'x') {
            ++at;
            return colour(parseHex(k->s));
        }
        if (k->t == 'r') {
            ++at;
            const auto r = lookup(k->s);
            if (!r) return fail();
            const Val v = ofToken(*r, lookup, again);
            return v.num || v.col ? v : fail();
        }
        if (k->t == '(') {
            ++at;
            const Val x = sum(bound, again);
            take(')');
            return x;
        }
        if (k->t == '-') {
            ++at;
            const Val x = primary(bound, again);
            return x.num ? number(-x.n) : fail();
        }
        if (k->t == 'w') {
            ++at;
            return named(k->s, bound, again);
        }
        return fail();
    }
    // a name (already taken): a call, a bound channel, or a named colour
    Val named(const std::string& name, const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        if (peeks('(')) return call(name, bound, again);
        if (bound)
            if (const auto it = bound->find(name); it != bound->end()) return number(it->second);
        if (const auto it = kNamed.find(name); it != kNamed.end()) return colour(parseHex(it->second));
        return fail();
    }
    template <class Next, class A, class B> Val chain(Next next, char op1, char op2, const A& f1, const B& f2, const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        Val x = next(bound, again);
        while (!failed && (peeks(op1) || peeks(op2))) {
            const char op = toks[at++].t;
            const Val y = next(bound, again);
            if (!x.num || !y.num) return fail();
            x = number(op == op1 ? f1(x.n, y.n) : f2(x.n, y.n));
        }
        return x;
    }
    Val product(const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        return chain([&](const Bound* b, auto a) { return primary(b, a); }, '*', '/', [](double a, double b) { return a * b; }, [](double a, double b) { return a / b; }, bound, again);
    }
    Val sum(const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        return chain([&](const Bound* b, auto a) { return product(b, a); }, '+', '-', [](double a, double b) { return a + b; }, [](double a, double b) { return a - b; }, bound, again);
    }
    std::vector<Val> commaArgs(const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        std::vector<Val> out{ sum(bound, again) };
        while (!failed && peeks(',')) {
            ++at;
            out.push_back(sum(bound, again));
        }
        take(')');
        return out;
    }
    // a colour's channels, by spaces, an alpha after a slash: each a single value, as CSS has it, so the slash is the alpha's, not a division
    std::vector<Val> channels(const Bound* bound, Val (*again)(const std::string&, const Lookup&), Val* alpha)
    {
        std::vector<Val> out;
        for (int i = 0; i < 3; ++i) out.push_back(primary(bound, again));
        if (peeks('/')) {
            ++at;
            *alpha = primary(bound, again);
        }
        take(')');
        return out;
    }
    Val call(const std::string& name, const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        take('(');
        if (name == "calc") {
            const Val x = sum(bound, again);
            take(')');
            return x;
        }
        if (name == "min" || name == "max" || name == "clamp") return extremum(name, bound, again);
        if (name == "color-mix") return mix(bound, again);
        if (name == "oklch" || name == "oklab" || name == "rgb" || name == "rgba" || name == "hsl" || name == "hsla") return colourFn(name, bound, again);
        return fail();
    }
    // min(), max() or clamp() over its comma-separated numbers
    Val extremum(const std::string& name, const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        const auto a = commaArgs(bound, again);
        for (const Val& v : a)
            if (!v.num) return fail();
        if (name == "clamp") return a.size() != 3 ? fail() : number(std::max(a[0].n, std::min(a[1].n, a[2].n)));
        double r = a[0].n;
        for (const Val& v : a) r = name == "min" ? std::min(r, v.n) : std::max(r, v.n);
        return number(r);
    }
    // color-mix(in <space>, <colour> [<p>%], <colour> [<p>%]), as CSS Color 5 mixes: shares normalised (each 0 to 100; summing to
    // nothing, no value), premultiplied by alpha (a hue is not), and the alpha lowered by shares that sum to less than 100
    Val mix(const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        const Tok* kin = peeks('w') ? &toks[at++] : (failed = true, nullptr);
        const Tok* sp = peeks('w') ? &toks[at++] : (failed = true, nullptr);
        take(',');
        if (!kin || kin->s != "in" || !sp) return fail();
        const MixPart a = mixPart(bound, again);
        take(',');
        const MixPart b = mixPart(bound, again);
        take(')');
        if (!a.c || !b.c || a.p > 100 || b.p > 100) return fail();
        double pa = a.p, pb = b.p;
        normaliseShares(pa, pb);
        const double sum = pa + pb;
        if (sum <= 0) return fail();
        const double t = pb / sum, alpha = a.c->a + (b.c->a - a.c->a) * t, lowered = alpha * std::min(1.0, sum / 100);
        if (alpha <= 0) return colour(Col{ 0, 0, 0, 0 });
        return mixIn(sp->s, *a.c, *b.c, t, alpha, lowered);
    }
    // one colour of a color-mix() and its share (-1: none given)
    struct MixPart {
        std::optional<Col> c;
        double p = -1;
    };
    MixPart mixPart(const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        MixPart r;
        r.c = colourOf(primary(bound, again));
        if (peeks('n')) r.p = toks[at++].n;
        return r;
    }
    // a missing share is the rest of 100 (both missing: half each)
    static void normaliseShares(double& pa, double& pb)
    {
        if (pa < 0 && pb < 0) pa = pb = 50;
        else if (pa < 0) pa = 100 - pb;
        else if (pb < 0) pb = 100 - pa;
    }
    // a and b mixed in the space at t, of the mixed alpha; lowered: the result's alpha
    Val mixIn(const std::string& space, const Col& a, const Col& b, double t, double alpha, double lowered)
    {
        // (each channel premultiplied, mixed, then divided by the mixed alpha)
        const auto lerp = [&](double x, double y) { return (x * a.a + (y * b.a - x * a.a) * t) / alpha; };
        if (space == "srgb") return colour(Col{ lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b), lowered });
        double x[3], y[3];
        if (space == "oklab") {
            toOklab(a, x);
            toOklab(b, y);
            return colour(fromOklab(lerp(x[0], y[0]), lerp(x[1], y[1]), lerp(x[2], y[2]), lowered));
        }
        if (space == "oklch") {
            toOklch(a, x);
            toOklch(b, y);
            double dh = y[2] - x[2];
            if (dh > 180) dh -= 360;
            if (dh < -180) dh += 360;   // (the shorter way round the hue)
            return colour(fromOklch(lerp(x[0], y[0]), lerp(x[1], y[1]), std::fmod(x[2] + dh * t + 360, 360), lowered));
        }
        return fail();
    }
    // whether a comma separates this call's own arguments: one before its closing parenthesis, outside any call within it
    bool commaArguments() const
    {
        int depth = 0;
        for (size_t i = at; i < toks.size(); ++i) {
            if (toks[i].t == '(') ++depth;
            else if (toks[i].t == ')') {
                if (depth == 0) return false;
                --depth;
            } else if (toks[i].t == ',' && depth == 0) return true;
        }
        return false;
    }
    // the colour as channels, or relative to another: "from <colour>", its channels then bound by their names
    Val colourFn(const std::string& name, const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        const bool lch = name == "oklch", lab = name == "oklab", hsl = name == "hsl" || name == "hsla";
        ColourCall f{ lch, lab, hsl, !lch && !lab, bound ? *bound : Bound{}, std::nullopt };
        if (!relativeBase(f, bound, again)) return fail();
        std::vector<Val> out;
        Val alpha;
        colourArgs(f, again, out, alpha);
        for (const Val& v : out)
            if (failed || !v.num) return fail();
        if (out.size() < 3) return fail();
        return colourOfChannels(f, out, alpha);
    }
    // a colour function's call: which function, and what its channels may read
    struct ColourCall {
        bool lch, lab, hsl, commas;   // (commas: rgb(), rgba(), hsl() or hsla(), which may separate their channels by commas)
        Bound bound;   // (the caller's names, and a relative colour's channels by theirs)
        std::optional<Col> base;   // (a relative colour's base)
    };
    // "from <colour>": the base read and its channels bound by name (l c h, l a b or r g b, and alpha); false when it is no colour
    bool relativeBase(ColourCall& f, const Bound* bound, Val (*again)(const std::string&, const Lookup&))
    {
        if (!peeks('w') || peek()->s != "from") return true;
        ++at;
        f.base = colourOf(primary(bound, again));
        if (!f.base) return false;
        double ch[3];
        baseChannels(f, *f.base, ch);
        const auto names = channelNames(f);
        for (int i = 0; i < 3; ++i) f.bound[names[i]] = ch[i];
        f.bound["alpha"] = f.base->a;
        return true;
    }
    // (the names a relative colour binds its base's channels to, by its function)
    static std::array<const char*, 3> channelNames(const ColourCall& f)
    {
        if (f.hsl) return { "h", "s", "l" };
        if (f.lch) return { "l", "c", "h" };
        if (f.lab) return { "l", "a", "b" };
        return { "r", "g", "b" };
    }
    // (a relative colour's base, as its function's channels: rgb()'s 0 to 255)
    static void baseChannels(const ColourCall& f, const Col& base, double* ch)
    {
        if (f.lch) toOklch(base, ch);
        else if (f.lab) toOklab(base, ch);
        else if (f.hsl) toHsl(base, ch);
        else {
            ch[0] = base.r * 255;
            ch[1] = base.g * 255;
            ch[2] = base.b * 255;
        }
    }
    // the channels, comma-separated (rgb() and rgba() alone, alpha the fourth) or by spaces, and the alpha
    void colourArgs(ColourCall& f, Val (*again)(const std::string&, const Lookup&), std::vector<Val>& out, Val& alpha)
    {
        if (f.commas && !f.base && commaArguments()) {
            out = commaArgs(&f.bound, again);
            if (out.size() > 3) {
                alpha = out[3];
                out.resize(3);
            }
        } else out = channels(&f.bound, again, &alpha);
    }
    // the colour of three numeric channels: a lightness or alpha over 1 a percentage; no alpha, the base's or opaque
    static Val colourOfChannels(const ColourCall& f, const std::vector<Val>& out, const Val& alpha)
    {
        const double a = !alpha.num ? (f.base ? f.base->a : 1) : alpha.n > 1 ? alpha.n / 100 : alpha.n;
        if (f.lch) return colour(fromOklch(out[0].n > 1 ? out[0].n / 100 : out[0].n, out[1].n, out[2].n, a));
        if (f.lab) return colour(fromOklab(out[0].n > 1 ? out[0].n / 100 : out[0].n, out[1].n, out[2].n, a));
        if (f.hsl) return colour(fromHsl(out[0].n, out[1].n / 100, out[2].n / 100, a));   // (its saturation and lightness percentages)
        return colour(Col{ out[0].n / 255, out[1].n / 255, out[2].n / 255, a });
    }
};

inline Val evalVal(const std::string& text, const Lookup& lookup)
{
    std::vector<Tok> toks;
    if (!lex(text, toks)) return {};
    Reader r{ toks, lookup };
    if (!r.peeks('w')) return {};
    const std::string name = toks[r.at++].s;
    const Val x = r.call(name, nullptr, evalVal);
    return r.failed || r.at != toks.size() ? Val{} : x;
}

// whether the text is a token name: ([A-Za-z][\w-]*(\.[\w-]+)+)
inline bool tokenName(const std::string& n)
{
    if (n.empty() || !std::isalpha((unsigned char)n[0])) return false;
    size_t dots = 0;
    for (size_t i = 1; i < n.size(); ++i) {
        if (n[i] == '.') {
            if (i + 1 >= n.size() || n[i + 1] == '.' || n[i - 1] == '.') return false;
            ++dots;
        } else if (!word(n[i]) && n[i] != '-') return false;
    }
    return dots > 0;
}
}

inline bool isFormula(const json& v) { return detail::isFormula(v); }

inline std::string valueKind(const json& v)
{
    if (v.is_string()) {
        const std::string s = v.get<std::string>();
        if (s.size() > 2 && s.front() == '{' && s.back() == '}' && s.find_first_of("{} \t\n\r", 1) == s.size() - 1) return "reference";
    }
    return isFormula(v) ? "formula" : "value";
}

// each {a.b} a formula or text holds - a token name has a dot - in order, once; and a whole reference's name
inline std::vector<std::string> references(const json& v)
{
    std::vector<std::string> out;
    if (!v.is_string()) return out;
    const std::string s = v.get<std::string>();
    const auto add = [&](const std::string& n) {
        for (const auto& o : out)
            if (o == n) return;
        out.push_back(n);
    };
    for (size_t i = 0; (i = s.find('{', i)) != std::string::npos;) {
        const size_t j = s.find('}', i);
        if (j == std::string::npos) break;
        const std::string n = s.substr(i + 1, j - i - 1);
        if (detail::tokenName(n)) add(n);
        ++i;
    }
    if (valueKind(v) == "reference") add(s.substr(1, s.size() - 2));
    return out;
}

// a colour as whoever draws it reads it (effects.md's Colour): a hex colour, a named one, or a colour function - rgb(), hsl(),
// oklch(), oklab(), color-mix() - over no token; as "#rrggbb", or "#rrggbbaa" when not opaque. None when it is no colour
inline std::optional<std::string> colourHex(const std::string& css)
{
    std::string low = detail::trim(css);
    for (char& ch : low) ch = (char)std::tolower((unsigned char)ch);
    if (low.size() > 1 && low[0] == '#') {
        const auto c = low.find_first_not_of("0123456789abcdef", 1) == std::string::npos ? detail::parseHex(low) : std::nullopt;
        return c ? std::optional<std::string>(detail::hexOf(*c)) : std::nullopt;
    }
    if (const auto it = detail::kNamed.find(low); it != detail::kNamed.end()) return detail::hexOf(*detail::parseHex(it->second));
    if (!detail::isFormula(json(low))) return std::nullopt;
    const detail::Val x = detail::evalVal(low, [](const std::string&) { return std::optional<json>(); });
    return x.col ? std::optional<std::string>(detail::hexOf(x.c)) : std::nullopt;
}

// a formula's value, a number or a colour as text; none when there is none
inline std::optional<json> evaluate(const json& v, const Lookup& lookup)
{
    if (!isFormula(v)) return std::nullopt;
    const detail::Val x = detail::evalVal(v.get<std::string>(), lookup);
    if (x.num) return json(x.n);
    if (x.col) return json(detail::hexOf(x.c));
    return std::nullopt;
}
}
