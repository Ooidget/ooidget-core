#pragma once
// Tokens and colours in expressions (expressions.md, Globals): "{group.token}" in an expression's source as token("group.token"),
// and the colour functions mix, alpha, lighten, darken and luminance by CSS Color 4 / WCAG 2's formulas - the native
// script's globals and the web's (the same code through wasm).
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ooidget_ui::exprtokens {

// the source with each token reference outside string literals, template text and comments replaced by token("…"):
// "{" not after "$", a letter, then letters, digits, _ - and single dots (at least one, none last), then "}".
// literal: a token's value as JavaScript source, when the caller has it (a subtree whose tokens differ from the environment's:
// styles-tokens.md, Overriding tokens for a subtree) - that replaces the reference; without it, or for a token it has none for, token("…")
using TokenLiteral = std::function<std::optional<std::string>(const std::string&)>;

namespace detail {
// expand's scan: the source copied into out character by character, one step per lexical state
struct Expansion {
    const std::string& src;
    const TokenLiteral* literal;
    std::string out;
    std::vector<int> braces;   // (inside a template's ${…}: the braces open in it, so its closing } returns to the template's text)
    enum { Code, Single, Double, Template, Line, Block } at = Code;
    size_t i = 0;   // (the next character of src)

    Expansion(const std::string& s, const TokenLiteral* l) : src(s), literal(l) { out.reserve(s.size() + 16); }
    static bool wordy(char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '-'; }
    // copies src[i] and moves past it
    char take()
    {
        const char c = src[i++];
        out += c;
        return c;
    }
    // inside a '…' or "…" string: an escape copied whole, the closing quote back to code
    void quoted()
    {
        const char c = take();
        if (c == '\\' && i < src.size()) out += src[i++];
        else if (c == (at == Single ? '\'' : '"')) at = Code;
    }
    // template text: an escape copied whole, ` back to code, ${ into an interpolation (code until its closing })
    void templateText()
    {
        const char c = take();
        if (c == '\\' && i < src.size()) out += src[i++];
        else if (c == '`') at = Code;
        else if (c == '$' && i < src.size() && src[i] == '{') {
            out += src[i++];
            braces.push_back(0);
            at = Code;
        }
    }
    void lineComment()
    {
        if (take() == '\n') at = Code;
    }
    void blockComment()
    {
        if (take() == '*' && i < src.size() && src[i] == '/') {
            out += src[i++];
            at = Code;
        }
    }
    // a quote, backtick or comment opener at c: switched into its state and copied
    bool opensLiteral(char c)
    {
        if (c == '\'') at = Single;
        else if (c == '"') at = Double;
        else if (c == '`') at = Template;
        else if (c == '/' && i + 1 < src.size() && (src[i + 1] == '/' || src[i + 1] == '*')) {
            at = src[i + 1] == '/' ? Line : Block;
            out += c;
            out += src[i + 1];
            i += 2;
            return true;
        } else return false;
        out += c;
        ++i;
        return true;
    }
    // a } in an interpolation: its closing one returns to the template's text (copied); an inner one is counted off
    bool closesInterpolation(char c)
    {
        if (braces.back() == 0) {
            braces.pop_back();
            at = Template;
            out += c;
            ++i;
            return true;
        }
        --braces.back();
        return false;
    }
    // the end of a token name opening at the { at i (letters, digits, _ - and single dots), and whether it has a dot
    size_t nameEnd(bool& dot) const
    {
        size_t e = i + 1;
        if ((i == 0 || src[i - 1] != '$') && e < src.size() && std::isalpha((unsigned char)src[e]))
            while (e < src.size() && (wordy(src[e]) || (src[e] == '.' && e + 1 < src.size() && wordy(src[e + 1])))) dot |= src[e++] == '.';
        return e;
    }
    // a token reference at the { at i, replaced; otherwise an open brace counted in the interpolation
    bool reference()
    {
        bool dot = false;
        const size_t e = nameEnd(dot);
        if (dot && e < src.size() && src[e] == '}') {
            const std::string name = src.substr(i + 1, e - i - 1);
            const auto value = literal ? (*literal)(name) : std::nullopt;
            out += value ? "(" + *value + ")" : "token(\"" + name + "\")";
            i = e + 1;
            return true;
        }
        if (!braces.empty()) ++braces.back();
        return false;
    }
    void code()
    {
        const char c = src[i];
        if (opensLiteral(c)) return;
        if (c == '}' && !braces.empty() && closesInterpolation(c)) return;
        if (c == '{' && reference()) return;
        out += c;
        ++i;
    }
    void step()
    {
        switch (at) {
        case Single:
        case Double: quoted(); break;
        case Template: templateText(); break;
        case Line: lineComment(); break;
        case Block: blockComment(); break;
        case Code: code(); break;
        }
    }
};
}

inline std::string expand(const std::string& src, const TokenLiteral* literal = nullptr)
{
    if (src.find('{') == std::string::npos) return src;
    detail::Expansion x(src, literal);
    while (x.i < src.size()) x.step();
    return x.out;
}

// whether the source reads tokens (after expand): token( as a word
inline bool readsTokens(const std::string& src)
{
    const auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '$'; };
    for (size_t k = src.find("token"); k != std::string::npos; k = src.find("token", k + 5))
        if ((k == 0 || (!word(src[k - 1]) && src[k - 1] != '.')) && k + 5 < src.size() && src[k + 5] == '(') return true;
    return false;
}

// a colour: sRGB channels 0..1 and alpha, not premultiplied
struct Rgba { double r = 0, g = 0, b = 0, a = 0; };

namespace detail {
// a hexadecimal digit's value, or -1
inline int hexDigit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
}

inline bool parse(const std::string& s, Rgba& out)
{
    if (s.size() < 4 || s[0] != '#') return false;
    using detail::hexDigit;
    const size_t n = s.size() - 1;
    std::array<int, 4> v{ 0, 0, 0, 255 };
    if (n == 3 || n == 4)
        for (size_t k = 0; k < n; ++k) {
            const int h = hexDigit(s[1 + k]);
            if (h < 0) return false;
            v[k] = h * 17;
        }
    else if (n == 6 || n == 8)
        for (size_t k = 0; k < n / 2; ++k) {
            const int h = hexDigit(s[1 + 2 * k]), l = hexDigit(s[2 + 2 * k]);
            if (h < 0 || l < 0) return false;
            v[k] = h * 16 + l;
        }
    else return false;
    out = { v[0] / 255.0, v[1] / 255.0, v[2] / 255.0, v[3] / 255.0 };
    return true;
}
inline Rgba colour(const std::string& s)
{
    Rgba c;
    return parse(s, c) ? c : Rgba{};
}   // (no colour: transparent black)

// #rrggbb, or #rrggbbaa when not opaque; each channel clipped to 0..1, then rounded half up
inline std::string hex(const Rgba& c)
{
    const auto q = [](double v) { return (int)std::floor(std::clamp(v, 0.0, 1.0) * 255 + 0.5); };
    char b[10];
    const int a = q(c.a);
    if (a == 255) std::snprintf(b, sizeof b, "#%02x%02x%02x", q(c.r), q(c.g), q(c.b));
    else std::snprintf(b, sizeof b, "#%02x%02x%02x%02x", q(c.r), q(c.g), q(c.b), a);
    return b;
}

inline double toLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
inline double toGamma(double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055; }

// OKLab (CSS Color 4's matrices) from and to linear sRGB
inline std::array<double, 3> oklab(const Rgba& c)
{
    const double r = toLinear(c.r), g = toLinear(c.g), b = toLinear(c.b);
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    return { 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s, 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s, 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s };
}
inline Rgba fromOklab(const std::array<double, 3>& o, double a)
{
    const double l = std::pow(o[0] + 0.3963377774 * o[1] + 0.2158037573 * o[2], 3);
    const double m = std::pow(o[0] - 0.1055613458 * o[1] - 0.0638541728 * o[2], 3);
    const double s = std::pow(o[0] - 0.0894841775 * o[1] - 1.2914855480 * o[2], 3);
    return { toGamma(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s), toGamma(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s),
             toGamma(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s), a };
}

// color-mix(in space, a, b t): premultiplied by alpha, then divided by the mixed alpha
inline std::string mix(const std::string& as, const std::string& bs, double t, const std::string& space = "oklab")
{
    const Rgba a = colour(as), b = colour(bs);
    t = std::clamp(t, 0.0, 1.0);
    const double al = a.a + (b.a - a.a) * t;
    if (al <= 0) return hex({});
    const auto lerp = [&](const std::array<double, 3>& x, const std::array<double, 3>& y) {
        std::array<double, 3> o{};
        for (int k = 0; k < 3; ++k) o[k] = (x[k] * a.a + (y[k] * b.a - x[k] * a.a) * t) / al;
        return o;
    };
    if (space == "srgb") {
        const auto o = lerp({ a.r, a.g, a.b }, { b.r, b.g, b.b });
        return hex({ o[0], o[1], o[2], al });
    }
    if (space == "srgb-linear") {
        const auto o = lerp({ toLinear(a.r), toLinear(a.g), toLinear(a.b) }, { toLinear(b.r), toLinear(b.g), toLinear(b.b) });
        return hex({ toGamma(o[0]), toGamma(o[1]), toGamma(o[2]), al });
    }
    return hex(fromOklab(lerp(oklab(a), oklab(b)), al));
}
inline std::string alpha(const std::string& c, double a)
{
    Rgba x = colour(c);
    x.a = std::clamp(a, 0.0, 1.0);
    return hex(x);
}
// OKLCH lightness moved by d: chroma and hue kept (a and b as they are), each channel clipped
inline std::string lighten(const std::string& c, double d)
{
    const Rgba x = colour(c);
    auto o = oklab(x);
    o[0] = std::clamp(o[0] + d, 0.0, 1.0);
    if (o[0] <= 0 || o[0] >= 1) o[1] = o[2] = 0;   // (black and white have no chroma)
    return hex(fromOklab(o, x.a));
}
inline std::string darken(const std::string& c, double d) { return lighten(c, -d); }
inline double luminance(const std::string& c)
{
    const Rgba x = colour(c);
    return 0.2126 * toLinear(x.r) + 0.7152 * toLinear(x.g) + 0.0722 * toLinear(x.b);
}

}
