#include <cstdio>
#include <cstdlib>
#include "OoidgetExpr.h"
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <numbers>

namespace ooidget_ui::wexpr {
namespace {
const double NaN = std::numeric_limits<double>::quiet_NaN();

// a state value as a Val: numbers, strings, booleans and null as themselves; objects and arrays by reference
Val fromJson(const json* j)
{
    if (!j) return {};
    switch (j->type()) {
    case json::value_t::number_integer:
    case json::value_t::number_unsigned:
    case json::value_t::number_float: return Val::num(j->get<double>());
    case json::value_t::string: return Val::str(j->get<std::string>());
    case json::value_t::boolean: return Val::boolean(j->get<bool>());
    case json::value_t::null: return Val::null();
    case json::value_t::object:
    case json::value_t::array: {
        Val r;
        r.k = Val::Ref;
        r.j = j;
        return r;
    }
    default: return {};
    }
}

// Number text both ways without std::to_chars / from_chars for doubles (macOS has them only from 13.3 / 26):
// the shortest %g that reads back the same, and strtod over the whole span.
// Its digits laid out as JavaScript lays them out (Number::toString): plain from 1e-7 up to 1e21 - 10, not %g's 1e+01 -
// and beyond, d.ddde+n / d.ddde-n.
// (a number's %e text taken apart: its sign, its digits without trailing zeros, and its exponent)
struct Decimal {
    std::string digits;
    int exp = 0;
    bool neg = false;
};
// v as %e with the fewest digits that read back the same, into b: [-]d.ddde[+-]xx
static void shortestE(double v, char* b, size_t size)
{
    for (int p = 1; p <= 17; ++p) {
        std::snprintf(b, size, "%.*e", p - 1, v);
        if (std::strtod(b, nullptr) == v) return;
    }
}
// b: [-]d.ddde[+-]xx - its digits and its exponent
static Decimal decimalOf(const char* b)
{
    Decimal d;
    for (const char* c = b; *c; ++c) {
        if (*c == '-' && d.digits.empty()) d.neg = true;
        else if (*c >= '0' && *c <= '9') d.digits += *c;
        else if (*c == 'e') {
            d.exp = std::atoi(c + 1);
            break;
        }
    }
    while (d.digits.size() > 1 && d.digits.back() == '0') d.digits.pop_back();
    return d;
}
// the digits laid out as JavaScript lays them out
static std::string jsLayout(const Decimal& d)
{
    const std::string& digits = d.digits;
    const int k = (int)digits.size(), n = d.exp + 1;   // (the value: 0.digits x 10^n)
    std::string out = d.neg ? "-" : "";
    if (k <= n && n <= 21) out += digits + std::string(n - k, '0');
    else if (0 < n && n <= 21) out += digits.substr(0, n) + "." + digits.substr(n);
    else if (-6 < n && n <= 0) out += "0." + std::string(-n, '0') + digits;
    else out += digits.substr(0, 1) + (k > 1 ? "." + digits.substr(1) : "") + "e" + (n - 1 >= 0 ? "+" : "-") + std::to_string(std::abs(n - 1));
    return out;
}
static std::string shortestText(double v)
{
    char b[40];
    shortestE(v, b, sizeof b);
    return jsLayout(decimalOf(b));
}
static bool readNumber(const char* a, const char* e, double& v)
{
    const std::string t(a, e);
    char* end = nullptr;
    v = std::strtod(t.c_str(), &end);
    return !t.empty() && end == t.c_str() + t.size() && !std::isspace((unsigned char)t[0]);
}

std::string numText(double v)   // (as JS writes a number: integers bare, the shortest that reads back the same)
{
    if (std::isnan(v)) return "NaN";
    if (std::isinf(v)) return v > 0 ? "Infinity" : "-Infinity";
    if (v == 0) return "0";
    return shortestText(v);
}

// member's cases, k the key as text: a string's length or character, an array's length or item, a state value's
Val stringMember(const std::string& s, const Val& key, const std::string& k)
{
    if (k == "length") return Val::num((double)s.size());
    if (key.k == Val::Num && key.n >= 0 && key.n < s.size()) return Val::str(std::string(1, s[(size_t)key.n]));
    return {};
}
Val arrayMember(const std::vector<Val>& a, const Val& key, const std::string& k)
{
    if (k == "length") return Val::num((double)a.size());
    if (key.k == Val::Num && key.n >= 0 && key.n < a.size()) return a[(size_t)key.n];
    return {};
}
Val jsonMember(const json& j, const Val& key, const std::string& k)
{
    if (j.is_array()) {
        if (k == "length") return Val::num((double)j.size());
        const double i = key.toNumber();
        if (i >= 0 && i < j.size() && i == std::floor(i)) return fromJson(&j[(size_t)i]);
        return {};
    }
    if (const auto it = j.find(k); it != j.end()) return fromJson(&*it);
    return {};
}
Val member(const Val& o, const Val& key)
{
    const std::string k = key.k == Val::Num ? numText(key.n) : key.toString();
    if (o.k == Val::Str) return stringMember(o.s, key, k);
    if (o.k == Val::Arr) return arrayMember(o.a, key, k);
    if (o.k != Val::Ref) return {};
    return jsonMember(*o.j, key, k);
}

// an array's length (an array or a state array; anything else none)
size_t arrayLength(const Val& a) { return a.k == Val::Arr ? a.a.size() : a.k == Val::Ref && a.j->is_array() ? a.j->size() : 0; }
// an array's items written, between them sep (undefined and null as nothing; anything but an array: "")
std::string joinText(const Val& a, const std::string& sep)
{
    const size_t n = arrayLength(a);
    std::string o;
    const auto write = [&o](const Val& v) {
        if (v.k != Val::Undef && v.k != Val::Null) o += v.toString();
    };
    for (size_t q = 0; q < n; ++q) {
        if (q) o += sep;
        if (a.k == Val::Arr) write(a.a[q]);
        else write(fromJson(&(*a.j)[q]));
    }
    return o;
}

bool strictEq(const Val& a, const Val& b)
{
    if (a.k != b.k) return false;
    switch (a.k) {
    case Val::Undef:
    case Val::Null: return true;
    case Val::Bool: return a.b == b.b;
    case Val::Num: return a.n == b.n;
    case Val::Str: return a.s == b.s;
    case Val::Ref: return a.j == b.j;
    default: return false;
    }
}
bool looseEq(const Val& a, const Val& b)
{
    const bool an = a.k == Val::Null || a.k == Val::Undef, bn = b.k == Val::Null || b.k == Val::Undef;
    if (an || bn) return an && bn;
    if (a.k == b.k) return strictEq(a, b);
    if (a.k == Val::Ref || b.k == Val::Ref) return false;
    return a.toNumber() == b.toNumber();
}

// --- the methods' and Math's work, on values already evaluated -------------------------------------------------------
// toFixed: v with d0 decimals (0 to 20)
Val fixedText(double v, double d0)
{
    const int d = std::isnan(d0) ? 0 : (int)std::clamp(d0, 0.0, 20.0);
    if (std::isnan(v)) return Val::str("NaN");
    if (v == 0) v = 0;   // (-0 writes as 0; a small negative keeps its sign, as JS: (-0.01).toFixed(1) is "-0.0")
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", d, v);
    return Val::str(b);
}
// padStart / padEnd: s filled to width with f (undefined: a space) before it or after it
Val padded(const std::string& s, double width, const Val& f, bool start)
{
    const size_t n = (size_t)std::max(0.0, width);
    const std::string fill = f.k == Val::Undef ? " " : f.toString();
    if (fill.empty()) return Val::str(s);
    std::string pad;
    while (s.size() + pad.size() < n) pad += fill;
    pad.resize(n > s.size() ? n - s.size() : 0);
    return Val::str(start ? pad + s : s + pad);
}
Val cased(std::string s, bool up)
{
    for (char& c : s) c = (char)(up ? std::toupper((unsigned char)c) : std::tolower((unsigned char)c));
    return Val::str(s);
}
Val trimmed(const std::string& s)
{
    const size_t a = s.find_first_not_of(" \t\n\r"), b = s.find_last_not_of(" \t\n\r");
    return Val::str(a == std::string::npos ? std::string() : s.substr(a, b - a + 1));
}
// includes / indexOf: x's index in a string, a state array or an array (strictly equal), or -1
double indexIn(const Val& o, const Val& x)
{
    if (o.k == Val::Str) {
        const size_t p = o.s.find(x.toString());
        return p == std::string::npos ? -1 : (double)p;
    }
    if (o.k == Val::Ref && o.j->is_array()) {
        for (size_t k = 0; k < o.j->size(); ++k)
            if (strictEq(fromJson(&(*o.j)[k]), x)) return (double)k;
    } else if (o.k == Val::Arr) {
        for (size_t k = 0; k < o.a.size(); ++k)
            if (strictEq(o.a[k], x)) return (double)k;
    }
    return -1;
}
// slice / substring: s from b0 to e0 (undefined: its start, its end; negative: from the end)
Val sliced(const std::string& s, const Val& b0, const Val& e0)
{
    const double n = (double)s.size();
    auto norm = [n](double v) { return v < 0 ? std::max(0.0, n + v) : std::min(n, v); };
    const double b = b0.k == Val::Undef ? 0 : norm(std::trunc(b0.toNumber())), e = e0.k == Val::Undef ? n : norm(std::trunc(e0.toNumber()));
    return Val::str(e > b ? s.substr((size_t)b, (size_t)(e - b)) : std::string());
}
// startsWith / endsWith
Val affixed(const std::string& s, const std::string& x, bool start)
{ return Val::boolean(x.size() <= s.size() && (start ? s.compare(0, x.size(), x) == 0 : s.compare(s.size() - x.size(), x.size(), x) == 0)); }

// an array's callback methods by kind: map, filter, forEach, some, every, find, findIndex
int arrayKind(const std::string& name) { return name == "map" ? 0 : name == "filter" ? 1 : name == "forEach" ? 2 : name == "some" ? 3 : name == "every" ? 4 : name == "find" ? 5 : 6; }
// the callback's result r for item q, folded into out (map's, filter's array); true when it decides the call's value, then out
bool arrayStep(int kind, const Val& r, const Val& item, size_t q, Val& out)
{
    const auto decide = [&out](Val v) {
        out = std::move(v);
        return true;
    };
    switch (kind) {
    case 0: out.a.push_back(r); break;
    case 1:
        if (r.truthy()) out.a.push_back(item);
        break;
    case 3:
        if (r.truthy()) return decide(Val::boolean(true));
        break;
    case 4:
        if (!r.truthy()) return decide(Val::boolean(false));
        break;
    case 5:
        if (r.truthy()) return decide(item);
        break;
    case 6:
        if (r.truthy()) return decide(Val::num((double)q));
        break;
    default: break;
    }
    return false;
}
// the call's value when no item decided it
Val arrayEnd(int kind, const Val& out) { return kind == 3 ? Val::boolean(false) : kind == 4 ? Val::boolean(true) : kind == 5 ? Val{} : kind == 6 ? Val::num(-1) : kind == 2 ? Val{} : out; }

// Math's functions of one number, by name
const std::pair<const char*, double (*)(double)> kMathOne[] = {
    { "floor", [](double v) { return std::floor(v); } }, { "ceil", [](double v) { return std::ceil(v); } },   { "round", [](double v) { return std::floor(v + 0.5); } },   // (JS: halves up)
    { "abs", [](double v) { return std::fabs(v); } },    { "sqrt", [](double v) { return std::sqrt(v); } },   { "log10", [](double v) { return std::log10(v); } },
    { "log", [](double v) { return std::log(v); } },     { "log2", [](double v) { return std::log2(v); } },   { "exp", [](double v) { return std::exp(v); } },
    { "sin", [](double v) { return std::sin(v); } },     { "cos", [](double v) { return std::cos(v); } },     { "tan", [](double v) { return std::tan(v); } },
    { "atan", [](double v) { return std::atan(v); } },   { "trunc", [](double v) { return std::trunc(v); } }, { "sign", [](double v) { return std::isnan(v) ? v : v > 0 ? 1.0 : v < 0 ? -1.0 : v; } },
};

// --- lexing and parsing: recursive descent over the source, building closures ---------------------------------------
struct Fail : std::runtime_error {
    Fail() : std::runtime_error("not compiled") {}
};

// what the compiler takes: its parsing and the functions it makes recurse as deep as the source nests or chains, so a
// longer or deeper one is the script engine's, which guards its own stack
constexpr size_t kSourceLimit = 8 * 1024;
constexpr int kNestingLimit = 256;
constexpr int kTermLimit = 1000;   // (operands and member steps in all: a chain, "a+b+c" or "a.b.c", is as deep as it is long)
struct Parser {
    const std::string& src;
    size_t i = 0;
    int depth = 0, terms = 0;
    void term()
    {
        if (++terms > kTermLimit) throw Fail();
    }
    // one level of nesting, for as long as it lives
    struct Level {
        int& depth;
        explicit Level(int& d) : depth(d)
        {
            if (depth >= kNestingLimit) throw Fail();
            ++depth;
        }
        ~Level() { --depth; }
        Level(const Level&) = delete;
        Level& operator=(const Level&) = delete;
    };
    Reads reads;
    bool lastS = false;   // (the state keys it reads; lastS: the primary just parsed is s itself)
    // locals: names to slots, innermost scope last; slots in one frame an evaluation (made as big as the most it used)
    std::vector<std::unordered_map<std::string, int>> scopes;
    int slots = 0;
    int local(const std::string& name) const
    {
        for (auto it = scopes.rbegin(); it != scopes.rend(); ++it)
            if (const auto f = it->find(name); f != it->end()) return f->second;
        return -1;
    }
    int declare(const std::string& name)
    {
        if (scopes.empty()) scopes.emplace_back();
        const int k = slots++;
        scopes.back()[name] = k;
        return k;
    }
    bool keyword(const char* k)
    {   // (a word, not the start of a longer name)
        ws();
        const size_t n = std::strlen(k);
        if (src.compare(i, n, k) != 0) return false;
        if (i + n < src.size() && (std::isalnum((unsigned char)src[i + n]) || src[i + n] == '_' || src[i + n] == '$')) return false;
        i += n;
        return true;
    }
    using St = std::function<int(const Scope&, Val&)>;   // (a statement: 0 on, 1 returned, 2 break, 3 continue)
    // a binding: a name, or [a, b] - each a slot; set from a value (a pattern: by index)
    std::function<void(const Scope&, const Val&)> binding()
    {
        if (eat("[")) {
            std::vector<int> ks;
            if (!eat("]")) {
                do {
                    const std::string n = ident();
                    if (n.empty()) throw Fail();
                    ks.push_back(declare(n));
                } while (eat(","));
                need("]");
            }
            return [ks](const Scope& sc, const Val& v) {
                for (size_t q = 0; q < ks.size(); ++q) (*sc.f)[(size_t)ks[q]] = member(v, Val::num((double)q));
            };
        }
        const std::string n = ident();
        if (n.empty()) throw Fail();
        functionsHidden(n);
        const int k = declare(n);
        return [k](const Scope& sc, const Val& v) { (*sc.f)[(size_t)k] = v; };
    }
    St declaration()
    {   // (const / let / var: name = value, ...)
        std::vector<std::pair<Fn, std::function<void(const Scope&, const Val&)>>> ds;
        do {
            const size_t at = i;
            ws();
            const bool pattern = peek("[");
            if (!pattern)
                if (const std::string name = ident(); !name.empty() && eat("=")) {   // (const f = (a, b) => …, in parentheses or not: called where it is named, its parameters slots)
                    ws();
                    const size_t value = i;
                    const bool plain = arrowAhead(), wrapped = !plain && eat("(") && arrowAhead();
                    if (plain || wrapped) {
                        if (scopes.empty()) scopes.emplace_back();
                        functions[name] = callback();
                        if (wrapped) need(")");
                        continue;
                    }
                    i = value;
                }
            i = at;
            ws();
            // (its value first - a later declarator may read an earlier one; the names declared after their value)
            std::function<void(const Scope&, const Val&)> bind;
            if (pattern) {
                bind = binding();
            } else {
                const std::string n = ident();
                if (n.empty()) throw Fail();
                i = at;
                bind = binding();
            }
            Fn init = eat("=") ? expr() : Fn([](const Scope&) { return Val{}; });
            ds.push_back({ init, bind });
        } while (eat(","));
        return [ds](const Scope& sc, Val&) {
            for (const auto& [f, b] : ds) b(sc, f(sc));
            return 0;
        };
    }
    // an assignment to a local, as a statement: x = e, x += e, x -= e, x *= e, x /= e, x++, ++x, x--, --x
    St assignment()
    {
        const size_t at = i;
        ws();
        int pre = eat("++") ? 1 : eat("--") ? -1 : 0;
        const std::string n = ident();
        const int k = n.empty() ? -1 : local(n);
        if (k < 0) {
            i = at;
            return nullptr;
        }
        if (pre) return stepped(k, pre);
        if (eat("++")) return stepped(k, 1);
        if (eat("--")) return stepped(k, -1);
        int op = assignOp();
        if (!op) {
            i = at;
            return nullptr;
        }
        Fn e = expr();
        return assigned(k, op, e);
    }
    // local k moved by one, up or down (by)
    static St stepped(int k, int by)
    {
        return [k, by](const Scope& sc, Val&) {
            Val& v = (*sc.f)[(size_t)k];
            v = Val::num(v.toNumber() + by);
            return 0;
        };
    }
    // an assignment's operator: 1 +=, 2 -=, 3 *=, 4 /=, 5 = (not == or =>); 0 none
    int assignOp() { return eat("+=") ? 1 : eat("-=") ? 2 : eat("*=") ? 3 : eat("/=") ? 4 : (peek("=") && !peek("==") && !peek("=>")) ? (eat("="), 5) : 0; }
    // +=: a string grown where it is (a loop's markup), text joined, or numbers added
    static void addTo(Val& v, const Val& r)
    {
        if (v.k == Val::Str) v.s += r.toString();
        else if (r.k == Val::Str || r.k == Val::Ref || r.k == Val::Arr || v.k == Val::Ref || v.k == Val::Arr) v = Val::str(v.toString() + r.toString());
        else v = Val::num(v.toNumber() + r.toNumber());
    }
    // local k assigned e's value by assignOp's op
    static St assigned(int k, int op, const Fn& e)
    {
        return [k, op, e](const Scope& sc, Val&) {
            Val r = e(sc);
            Val& v = (*sc.f)[(size_t)k];
            if (op == 5) v = std::move(r);
            else if (op == 1) addTo(v, r);
            else {
                const double a = v.toNumber(), b = r.toNumber();
                v = Val::num(op == 2 ? a - b : op == 3 ? a * b : a / b);
            }
            return 0;
        };
    }
    // an expression as a statement, for its effect (a call: computed, dropped)
    static St effect(const Fn& e)
    {
        return [e](const Scope& sc, Val&) {
            e(sc);
            return 0;
        };
    }
    bool declarationKeyword() { return keyword("const") || keyword("let") || keyword("var"); }
    St statement()
    {
        const Level level(depth);
        ws();
        if (eat(";")) return [](const Scope&, Val&) { return 0; };
        if (peek("{")) return block();
        if (declarationKeyword()) {
            St d = declaration();
            eat(";");
            return d;
        }
        if (keyword("return")) return returnStatement();
        if (keyword("break")) {
            eat(";");
            return [](const Scope&, Val&) { return 2; };
        }
        if (keyword("continue")) {
            eat(";");
            return [](const Scope&, Val&) { return 3; };
        }
        if (keyword("if")) return ifStatement();
        if (keyword("for")) return forLoop();
        if (St as = assignment()) {
            eat(";");
            return as;
        }
        Fn e = expr();
        eat(";");
        return effect(e);
    }
    // return [e] (the keyword passed)
    St returnStatement()
    {
        ws();
        if (eat(";") || peek("}"))
            return [](const Scope&, Val& r) {
                r = Val{};
                return 1;
            };
        Fn e = expr();
        eat(";");
        return [e](const Scope& sc, Val& r) {
            r = e(sc);
            return 1;
        };
    }
    // if (c) a [else b] (the keyword passed)
    St ifStatement()
    {
        need("(");
        Fn c = expr();
        need(")");
        St a = statement();
        St b;
        if (keyword("else")) b = statement();
        return [c, a, b](const Scope& sc, Val& r) { return c(sc).truthy() ? a(sc, r) : b ? b(sc, r) : 0; };
    }
    St block()
    {
        need("{");
        scopes.emplace_back();
        std::vector<St> ss;
        while (!peek("}")) {
            if (i >= src.size()) throw Fail();
            ss.push_back(statement());
        }
        need("}");
        scopes.pop_back();
        return [ss](const Scope& sc, Val& r) {
            for (const auto& s : ss)
                if (const int c = s(sc, r)) return c;
            return 0;
        };
    }
    St forLoop()
    {
        need("(");
        scopes.emplace_back();
        const size_t at = i;
        if (declarationKeyword()) {   // (for (const x of xs): each of an array, a string's characters)
            auto bind = binding();
            if (keyword("of")) return forOf(bind);
            i = at;
            scopes.back().clear();   // (an ordinary for: its declaration parsed again as one)
        }
        St init = forInit();
        Fn cond;
        ws();
        if (!peek(";")) cond = expr();
        need(";");
        St step = forStep();
        need(")");
        St body = statement();
        scopes.pop_back();
        return counted(init, cond, step, body);
    }
    // for (const x of xs) body, from xs (bind: x's binding; the loop's scope open)
    St forOf(const std::function<void(const Scope&, const Val&)>& bind)
    {
        Fn xs = expr();
        need(")");
        St body = statement();
        scopes.pop_back();
        return [xs, bind, body](const Scope& sc, Val& r) {
            const Val a = xs(sc);
            const size_t n = a.k == Val::Str ? a.s.size() : arrayLength(a);
            for (size_t q = 0; q < n; ++q) {
                bind(sc, member(a, Val::num((double)q)));
                const int c = body(sc, r);
                if (c == 1) return 1;
                if (c == 2) break;
            }
            return 0;
        };
    }
    // an ordinary for's initialiser and its ";" (none: just the ";"): a declaration, an assignment or an expression
    St forInit()
    {
        St init;
        ws();
        if (!eat(";")) {
            if (declarationKeyword()) init = declaration();
            else if (!(init = assignment())) init = effect(expr());
            need(";");
        }
        return init;
    }
    // an ordinary for's step, before its ")" (none there: none): an assignment or an expression
    St forStep()
    {
        St step;
        ws();
        if (!peek(")"))
            if (!(step = assignment())) step = effect(expr());
        return step;
    }
    // an ordinary for's loop: init, then the body and the step while cond holds (each part optional but the body)
    static St counted(const St& init, const Fn& cond, const St& step, const St& body)
    {
        return [init, cond, step, body](const Scope& sc, Val& r) {
            Val dummy;
            if (init) init(sc, dummy);
            for (int guard = 0; guard < 1000000; ++guard) {   // (a bound: a loop that never ends is a widget's bug, not a hang)
                if (cond && !cond(sc).truthy()) break;
                const int c = body(sc, r);
                if (c == 1) return 1;
                if (c == 2) break;
                if (step) step(sc, dummy);
            }
            return 0;
        };
    }
    // an arrow function's body: a block (its return's value) or an expression
    Fn arrowBody()
    {
        if (peek("{")) {
            St b = block();
            return [b](const Scope& sc) {
                Val r;
                b(sc, r);
                return r;
            };
        }
        return expr();
    }
    // a callback - p => …, (p, i) => …, ([a, b]) => … - its parameters slots in the frame
    struct Callback {
        std::vector<std::function<void(const Scope&, const Val&)>> params;
        Fn body;
    };
    std::unordered_map<std::string, std::shared_ptr<Callback>> functions;   // (local functions by name)
    void functionsHidden(const std::string& n)
    {
        if (functions.contains(n)) throw Fail();
    }
    bool arrowAhead()
    {   // (x => or (a, b) =>)
        const size_t at = i;
        ws();
        bool yes = false;
        if (eat("(")) {
            if (eat(")")) yes = peek("=>");
            else {
                for (;;) {
                    if (ident().empty()) break;
                    if (eat(",")) continue;
                    yes = eat(")") && peek("=>");
                    break;
                }
            }
        } else yes = !ident().empty() && peek("=>");
        i = at;
        return yes;
    }
    Fn called(const std::shared_ptr<Callback>& cb)
    {   // (its arguments, the "(" just passed)
        std::vector<Fn> args = exprList(")");
        return [cb, args](const Scope& sc) {
            std::vector<Val> vs;
            vs.reserve(args.size());
            for (const auto& f : args) vs.push_back(f(sc));
            for (size_t k = 0; k < cb->params.size(); ++k) cb->params[k](sc, k < vs.size() ? vs[k] : Val{});
            return cb->body(sc);
        };
    }
    std::shared_ptr<Callback> callback()
    {
        auto cb = std::make_shared<Callback>();
        scopes.emplace_back();
        ws();
        if (eat("(")) {
            if (!eat(")")) {
                do cb->params.push_back(binding());
                while (eat(","));
                need(")");
            }
        } else cb->params.push_back(binding());
        need("=>");
        cb->body = arrowBody();
        scopes.pop_back();
        return cb;
    }
    explicit Parser(const std::string& s) : src(s) {}
    void ws()
    {
        while (i < src.size() && std::isspace((unsigned char)src[i])) ++i;
    }
    bool peek(const char* t)
    {
        ws();
        return src.compare(i, std::strlen(t), t) == 0;
    }
    bool eat(const char* t)
    {
        if (!peek(t)) return false;
        i += std::strlen(t);
        return true;
    }
    void need(const char* t)
    {
        if (!eat(t)) throw Fail();
    }
    bool identStart(char c) { return std::isalpha((unsigned char)c) || c == '_' || c == '$'; }
    std::string ident()
    {
        ws();
        const size_t a = i;
        if (i < src.size() && identStart(src[i])) {
            ++i;
            while (i < src.size() && (std::isalnum((unsigned char)src[i]) || src[i] == '_' || src[i] == '$')) ++i;
        }
        return src.substr(a, i - a);
    }

    Fn expr() { return ternary(); }
    Fn ternary()
    {
        const Level level(depth);
        Fn c = nullish();
        if (eat("?")) {
            if (peek(".") && !(i + 1 < src.size() && src[i + 1] >= '0' && src[i + 1] <= '9')) throw Fail();   // (a leading decimal is a conditional branch; optional chaining is not ours)
            Fn a = ternary();
            need(":");
            Fn b = ternary();
            return [c, a, b](const Scope& sc) { return c(sc).truthy() ? a(sc) : b(sc); };
        }
        return c;
    }
    Fn nullish()
    {
        Fn a = orOp();
        while (eat("??")) {
            Fn b = orOp();
            a = [a, b](const Scope& sc) {
                Val v = a(sc);
                return v.k == Val::Null || v.k == Val::Undef ? b(sc) : v;
            };
        }
        return a;
    }
    Fn orOp()
    {
        Fn a = andOp();
        while (eat("||")) {
            Fn b = andOp();
            a = [a, b](const Scope& sc) {
                Val v = a(sc);
                return v.truthy() ? v : b(sc);
            };
        }
        return a;
    }
    Fn andOp()
    {
        Fn a = equality();
        while (eat("&&")) {
            Fn b = equality();
            a = [a, b](const Scope& sc) {
                Val v = a(sc);
                return v.truthy() ? b(sc) : v;
            };
        }
        return a;
    }
    Fn equality()
    {
        Fn a = relational();
        for (;;) {
            if (eat("===")) {
                Fn b = relational();
                a = [a, b](const Scope& sc) { return Val::boolean(strictEq(a(sc), b(sc))); };
            } else if (eat("!==")) {
                Fn b = relational();
                a = [a, b](const Scope& sc) { return Val::boolean(!strictEq(a(sc), b(sc))); };
            } else if (eat("==")) {
                Fn b = relational();
                a = [a, b](const Scope& sc) { return Val::boolean(looseEq(a(sc), b(sc))); };
            } else if (eat("!=")) {
                Fn b = relational();
                a = [a, b](const Scope& sc) { return Val::boolean(!looseEq(a(sc), b(sc))); };
            } else return a;
        }
    }
    Fn relational()
    {
        Fn a = additive();
        for (;;) {
            int op = relationalOp();
            if (!op) return a;
            Fn b = additive();
            a = compared(a, b, op);
        }
    }
    // a comparison's operator: 1 <=, 2 >=, 3 < (not <<), 4 > (not >>); 0 none
    int relationalOp() { return eat("<=") ? 1 : eat(">=") ? 2 : (peek("<") && !peek("<<")) ? (eat("<"), 3) : (peek(">") && !peek(">>")) ? (eat(">"), 4) : 0; }
    // a and b compared by relationalOp's op: two strings by their text, anything else as numbers
    static Fn compared(const Fn& a, const Fn& b, int op)
    {
        return [a, b, op](const Scope& sc) {
            const Val x = a(sc), y = b(sc);
            if (x.k == Val::Str && y.k == Val::Str) {
                const int c = x.s.compare(y.s);
                return Val::boolean(op == 1 ? c <= 0 : op == 2 ? c >= 0 : op == 3 ? c < 0 : c > 0);
            }
            const double p = x.toNumber(), q = y.toNumber();
            return Val::boolean(op == 1 ? p <= q : op == 2 ? p >= q : op == 3 ? p < q : p > q);
        };
    }
    Fn additive()
    {
        Fn a = multiplicative();
        for (;;) {
            if (peek("++") || peek("--") || peek("+=") || peek("-=")) throw Fail();
            if (eat("+")) {
                Fn b = multiplicative();
                a = [a, b](const Scope& sc) {
                    const Val x = a(sc), y = b(sc);
                    if (x.k == Val::Str || y.k == Val::Str || x.k == Val::Ref || y.k == Val::Ref || x.k == Val::Arr || y.k == Val::Arr) return Val::str(x.toString() + y.toString());
                    return Val::num(x.toNumber() + y.toNumber());
                };
            } else if (eat("-")) {
                Fn b = multiplicative();
                a = [a, b](const Scope& sc) { return Val::num(a(sc).toNumber() - b(sc).toNumber()); };
            } else return a;
        }
    }
    Fn multiplicative()
    {
        Fn a = unary();
        for (;;) {
            if (peek("**") || peek("*=") || peek("/=")) throw Fail();
            if (eat("*")) {
                Fn b = unary();
                a = [a, b](const Scope& sc) { return Val::num(a(sc).toNumber() * b(sc).toNumber()); };
            } else if (eat("/")) {
                Fn b = unary();
                a = [a, b](const Scope& sc) { return Val::num(a(sc).toNumber() / b(sc).toNumber()); };
            } else if (eat("%")) {
                Fn b = unary();
                a = [a, b](const Scope& sc) { return Val::num(std::fmod(a(sc).toNumber(), b(sc).toNumber())); };
            } else return a;
        }
    }
    Fn unary()
    {
        const Level level(depth);
        term();
        if (eat("!")) {
            Fn a = unary();
            return [a](const Scope& sc) { return Val::boolean(!a(sc).truthy()); };
        }
        if (peek("-") && !peek("--")) {
            eat("-");
            Fn a = unary();
            return [a](const Scope& sc) { return Val::num(-a(sc).toNumber()); };
        }
        if (peek("+") && !peek("++")) {
            eat("+");
            Fn a = unary();
            return [a](const Scope& sc) { return Val::num(a(sc).toNumber()); };
        }
        return postfix();
    }
    // an array's callback method: its items through the callback, each with its index
    Fn arrayCall(const Fn& obj, const std::string& name, const std::shared_ptr<Callback>& cb)
    {
        const int kind = arrayKind(name);
        return [obj, cb, kind](const Scope& sc) {
            const Val a = obj(sc);
            const size_t n = arrayLength(a);
            Val out;
            out.k = Val::Arr;
            for (size_t q = 0; q < n; ++q) {
                const Val item = member(a, Val::num((double)q));
                if (cb->params.size() > 0) cb->params[0](sc, item);
                if (cb->params.size() > 1) cb->params[1](sc, Val::num((double)q));
                const Val r = cb->body(sc);
                if (arrayStep(kind, r, item, q, out)) return out;
            }
            return arrayEnd(kind, out);
        };
    }
    // a method's arguments, each evaluated when asked: undefined past the last
    struct MethodArgs {
        std::vector<Fn> fns;
        Val operator()(size_t k, const Scope& sc) const { return k < fns.size() ? fns[k](sc) : Val{}; }
    };
    // a method on a value: the ones widgets use
    Fn method(const Fn& obj, const std::string& name, const std::vector<Fn>& args)
    {
        const MethodArgs arg{ args };
        if (Fn f = textMethod(obj, name, arg)) return f;
        if (Fn f = searchMethod(obj, name, arg)) return f;
        throw Fail();
    }
    // the methods that write a value's text: toFixed, padStart, padEnd, toUpperCase, toLowerCase, trim, toString; none for others
    static Fn textMethod(const Fn& obj, const std::string& name, const MethodArgs& arg)
    {
        if (name == "toFixed")
            return [obj, arg](const Scope& sc) {
                const double v = obj(sc).toNumber();
                return fixedText(v, arg(0, sc).toNumber());
            };
        if (name == "padStart" || name == "padEnd") {
            const bool start = name == "padStart";
            return [obj, arg, start](const Scope& sc) {
                const std::string s = obj(sc).toString();
                const double width = arg(0, sc).toNumber();
                return padded(s, width, arg(1, sc), start);
            };
        }
        if (name == "toUpperCase" || name == "toLowerCase") {
            const bool up = name == "toUpperCase";
            return [obj, up](const Scope& sc) { return cased(obj(sc).toString(), up); };
        }
        if (name == "trim") return [obj](const Scope& sc) { return trimmed(obj(sc).toString()); };
        if (name == "toString") return [obj](const Scope& sc) { return Val::str(obj(sc).toString()); };
        return nullptr;
    }
    // the methods that look into a value: join, includes, indexOf, slice, substring, startsWith, endsWith; none for others
    static Fn searchMethod(const Fn& obj, const std::string& name, const MethodArgs& arg)
    {
        if (name == "join")
            return [obj, arg](const Scope& sc) {   // (an array's items written, between them the separator - "," by default)
                const Val a = obj(sc);
                const Val sp = arg(0, sc);
                return Val::str(joinText(a, sp.k == Val::Undef ? "," : sp.toString()));
            };
        if (name == "includes" || name == "indexOf") {
            const bool inc = name == "includes";
            return [obj, arg, inc](const Scope& sc) {
                const Val o = obj(sc), x = arg(0, sc);
                const double at = indexIn(o, x);
                return inc ? Val::boolean(at >= 0) : Val::num(at);
            };
        }
        if (name == "slice" || name == "substring")
            return [obj, arg](const Scope& sc) {
                const std::string s = obj(sc).toString();
                const Val b0 = arg(0, sc), e0 = arg(1, sc);
                return sliced(s, b0, e0);
            };
        if (name == "startsWith" || name == "endsWith") {
            const bool st = name == "startsWith";
            return [obj, arg, st](const Scope& sc) {
                const std::string s = obj(sc).toString(), x = arg(0, sc).toString();
                return affixed(s, x, st);
            };
        }
        return nullptr;
    }
    Fn postfix()
    {
        Fn a = primary();
        bool isS = lastS;
        lastS = false;
        for (;;) {
            // JavaScript's optional-chain punctuator excludes a following digit:
            // condition?.35:1 is a conditional with the numeric literal .35.
            if (peek("?.") && !(i + 2 < src.size() && src[i + 2] >= '0' && src[i + 2] <= '9')) throw Fail();
            if (peek(".") || peek("[") || peek("?.") || peek("(")) term();
            if (eat(".")) a = dotted(a, isS);
            else if (peek("[")) {
                if (isS) {
                    reads.all = true;
                    isS = false;
                }   // (s[k]: any key)
                eat("[");
                Fn k = expr();
                need("]");
                a = [a, k](const Scope& sc) { return member(a(sc), k(sc)); };
            } else if (peek("(")) throw Fail();   // (calling a value: not ours)
            else {
                if (isS) reads.all = true;
                return a;
            }   // (s whole: every key)
        }
    }
    static bool callbackMethod(const std::string& name) { return name == "map" || name == "filter" || name == "forEach" || name == "some" || name == "every" || name == "find" || name == "findIndex"; }
    // a.name (the "." passed): an array's callback method, a method called, or a member (isS: a is s itself, so a key it reads)
    Fn dotted(const Fn& a, bool& isS)
    {
        const std::string name = ident();
        if (name.empty()) throw Fail();
        if (peek("(") && callbackMethod(name)) {
            eat("(");
            auto cb = callback();
            need(")");
            Fn r = arrayCall(a, name, cb);
            isS = false;
            return r;
        }
        if (peek("(") && !peek("()=>")) {
            eat("(");
            return method(a, name, exprList(")"));
        }
        if (isS) {
            reads.keys.push_back(name);
            isS = false;
        }   // (s.name: a key it reads)
        const Val key = Val::str(name);
        return [a, key](const Scope& sc) { return member(a(sc), key); };
    }
    static Fn mathFn(const std::string& f, std::vector<Fn> args)
    {
        for (const auto& [name, g] : kMathOne)
            if (f == name) return mathOne(args, g);
        if (f == "pow" || f == "atan2" || f == "hypot") return mathTwo(f, args);
        if (f == "min" || f == "max") return mathExtreme(f == "min", args);
        throw Fail();
    }
    // Math's function g of its one argument
    static Fn mathOne(const std::vector<Fn>& args, double (*g)(double))
    {
        if (args.size() != 1) throw Fail();
        Fn x = args[0];
        return [x, g](const Scope& sc) { return Val::num(g(x(sc).toNumber())); };
    }
    // Math.pow, Math.atan2 or Math.hypot of its two arguments
    static Fn mathTwo(const std::string& f, const std::vector<Fn>& args)
    {
        if (args.size() != 2) throw Fail();
        Fn x = args[0], y = args[1];
        const int k = f == "pow" ? 0 : f == "atan2" ? 1 : 2;
        return [x, y, k](const Scope& sc) {
            const double p = x(sc).toNumber(), q = y(sc).toNumber();
            return Val::num(k == 0 ? std::pow(p, q) : k == 1 ? std::atan2(p, q) : std::hypot(p, q));
        };
    }
    // Math.min (mn) or Math.max of its arguments: NaN when one is
    static Fn mathExtreme(bool mn, const std::vector<Fn>& args)
    {
        return [args, mn](const Scope& sc) {
            double r = mn ? INFINITY : -INFINITY;
            for (const auto& g : args) {
                const double v = g(sc).toNumber();
                if (std::isnan(v)) return Val::num(NaN);
                r = mn ? std::min(r, v) : std::max(r, v);
            }
            return Val::num(r);
        };
    }
    // comma-separated expressions up to close (the opener just passed)
    std::vector<Fn> exprList(const char* close)
    {
        std::vector<Fn> out;
        if (!eat(close)) {
            do out.push_back(expr());
            while (eat(","));
            need(close);
        }
        return out;
    }
    std::vector<Fn> callArgs()
    {
        need("(");
        return exprList(")");
    }
    // a call's one argument
    Fn oneArg()
    {
        auto a = callArgs();
        if (a.size() != 1) throw Fail();
        return a[0];
    }
    Fn primary()
    {
        ws();
        if (i >= src.size()) throw Fail();
        const char c = src[i];
        if (std::isdigit((unsigned char)c) || (c == '.' && i + 1 < src.size() && std::isdigit((unsigned char)src[i + 1]))) return numberLiteral();
        if (c == '\'' || c == '"') {
            std::string s = quoted(c);
            return [s](const Scope&) { return Val::str(s); };
        }
        if (c == '`') return templ();
        if (c == '(') return parenthesised();
        if (c == '[') return arrayLiteral();
        return named();
    }
    // whether src[k] continues a number: a letter or digit (hex, a unit the reader refuses), a dot, an exponent's sign
    bool numberChar(size_t k) const { return std::isalnum((unsigned char)src[k]) || src[k] == '.' || ((src[k] == '+' || src[k] == '-') && (src[k - 1] == 'e' || src[k - 1] == 'E')); }
    // a number: decimal, with an exponent, or 0x hex (no _ separators)
    Fn numberLiteral()
    {
        const size_t a = i;
        while (i < src.size() && numberChar(i)) ++i;
        std::string t = src.substr(a, i - a);
        for (char& ch : t)
            if (ch == '_') throw Fail();
        double v = 0;
        if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) v = (double)std::stoll(t.substr(2), nullptr, 16);
        else {
            if (!readNumber(t.data(), t.data() + t.size(), v)) throw Fail();
        }
        return [v](const Scope&) { return Val::num(v); };
    }
    // ( … ): an arrow called at once, or an expression in parentheses
    Fn parenthesised()
    {
        ++i;
        const size_t at = i;
        if (eat("(") && eat(")") && eat("=>")) {   // ((() => { ... })(): an arrow called at once - its body run where it is
            scopes.emplace_back();
            Fn body = arrowBody();
            scopes.pop_back();
            need(")");
            need("(");
            need(")");
            return body;
        }
        i = at;
        if (arrowAhead()) {
            const auto cb = callback();
            need(")");
            need("(");
            return called(cb);
        }   // ((x => …)(v): the same, its parameter a local
        if (peek(")")) throw Fail();   // (an arrow's () => … as a value: not ours)
        Fn a = expr();
        need(")");
        if (peek("=>")) throw Fail();
        return a;
    }
    // [a, b, …]: an array of the values
    Fn arrayLiteral()
    {
        ++i;
        std::vector<Fn> items = exprList("]");
        return [items](const Scope& sc) {
            Val r;
            r.k = Val::Arr;
            r.a.reserve(items.size());
            for (const auto& f : items) r.a.push_back(f(sc));
            return r;
        };
    }
    // a name: a local function called, a local, the state, a constant or a global function
    Fn named()
    {
        const std::string id = ident();
        if (id.empty()) throw Fail();
        if (peek("=>")) throw Fail();
        if (const auto fn = functions.find(id); fn != functions.end()) {
            need("(");
            return called(fn->second);
        }   // (a local function: only called)
        if (const int k = local(id); k >= 0) return [k](const Scope& sc) { return sc.f ? (*sc.f)[(size_t)k] : Val{}; };   // (a local)
        if (Fn f = stateRead(id)) return f;
        if (Fn f = constant(id)) return f;
        return global(id);
    }
    // s, ui or m - what the expression reads (s's keys found by postfix, through lastS); none for other names
    Fn stateRead(const std::string& id)
    {
        if (id == "s") {
            lastS = true;
            return [](const Scope& sc) { return sc.s ? fromJson(sc.s) : Val{}; };
        }
        if (id == "ui" || id == "m") reads.others = true;
        if (id == "ui") return [](const Scope& sc) { return sc.ui ? fromJson(sc.ui) : Val{}; };
        if (id == "m") return [](const Scope& sc) { return sc.m ? fromJson(sc.m) : Val{}; };
        return nullptr;
    }
    // true, false, null, undefined, NaN, Infinity; none for other names
    static Fn constant(const std::string& id)
    {
        if (id == "true" || id == "false") {
            const bool b = id == "true";
            return [b](const Scope&) { return Val::boolean(b); };
        }
        if (id == "null") return [](const Scope&) { return Val::null(); };
        if (id == "undefined") return [](const Scope&) { return Val{}; };
        if (id == "NaN") return [](const Scope&) { return Val::num(NaN); };
        if (id == "Infinity") return [](const Scope&) { return Val::num(INFINITY); };
        return nullptr;
    }
    // Math's constants and functions, String, Number, Boolean, isFinite
    Fn global(const std::string& id)
    {
        if (id == "Math") {
            need(".");
            const std::string f = ident();
            if (f == "PI") return [](const Scope&) { return Val::num(std::numbers::pi); };
            if (f == "E") return [](const Scope&) { return Val::num(2.71828182845904523536); };
            return mathFn(f, callArgs());
        }
        if (id == "String") {
            Fn x = oneArg();
            return [x](const Scope& sc) { return Val::str(x(sc).toString()); };
        }
        if (id == "Number") {
            Fn x = oneArg();
            return [x](const Scope& sc) { return Val::num(x(sc).toNumber()); };
        }
        if (id == "Boolean") {
            Fn x = oneArg();
            return [x](const Scope& sc) { return Val::boolean(x(sc).truthy()); };
        }
        if (id == "isFinite") {
            Fn x = oneArg();
            return [x](const Scope& sc) { return Val::boolean(std::isfinite(x(sc).toNumber())); };
        }
        throw Fail();   // (anything else - a function, a global, a keyword: the script's)
    }
    std::string quoted(char q)
    {
        ++i;
        std::string s;
        while (i < src.size() && src[i] != q) {
            char ch = src[i++];
            if (ch == '\\' && i < src.size()) {
                const char e = src[i++];
                ch = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == '0' ? '\0' : e;
                if (e == 'u' || e == 'x') throw Fail();
            }
            s += ch;
        }
        if (i >= src.size()) throw Fail();
        ++i;
        return s;
    }
    Fn templ()
    {   // (`text ${expr} text`: its parts joined)
        ++i;
        std::vector<Fn> parts;
        std::string lit;
        auto flush = [&] {
            if (!lit.empty()) {
                const std::string t = lit;
                parts.push_back([t](const Scope&) { return Val::str(t); });
                lit.clear();
            }
        };
        while (i < src.size() && src[i] != '`') {
            if (src[i] == '\\' && i + 1 < src.size()) {
                const char e = src[i + 1];
                lit += e == 'n' ? '\n' : e == 't' ? '\t' : e;
                i += 2;
                continue;
            }
            if (src[i] == '$' && i + 1 < src.size() && src[i + 1] == '{') {
                flush();
                i += 2;
                parts.push_back(expr());
                need("}");
                continue;
            }
            lit += src[i++];
        }
        if (i >= src.size()) throw Fail();
        ++i;
        flush();
        return [parts](const Scope& sc) {
            std::string s;
            for (const auto& p : parts) s += p(sc).toString();
            return Val::str(s);
        };
    }
};
}

bool Val::truthy() const
{
    switch (k) {
    case Undef:
    case Null: return false;
    case Bool: return b;
    case Num: return n != 0 && !std::isnan(n);
    case Str: return !s.empty();
    default: return true;
    }
}
double Val::toNumber() const
{
    switch (k) {
    case Num: return n;
    case Bool: return b ? 1 : 0;
    case Null: return 0;
    case Str: {
        const size_t a = s.find_first_not_of(" \t\n\r");
        if (a == std::string::npos) return 0;
        const size_t e = s.find_last_not_of(" \t\n\r");
        double v = 0;
        return readNumber(s.data() + a, s.data() + e + 1, v) ? v : NaN;
    }
    case Arr: return a.empty() ? 0 : a.size() == 1 ? a[0].toNumber() : NaN;
    default: return NaN;
    }
}
std::string Val::toString() const
{
    switch (k) {
    case Undef: return "undefined";
    case Null: return "null";
    case Bool: return b ? "true" : "false";
    case Num: return numText(n);
    case Str: return s;
    case Arr: return joinText(*this, ",");
    case Ref: return j->is_array() ? joinText(*this, ",") : "[object Object]";
    }
    return {};
}
json Val::toJson() const
{
    switch (k) {
    case Null:
    case Undef: return nullptr;
    case Bool: return b;
    case Num: return std::isfinite(n) ? json(n) : json(nullptr);
    case Str: return s;
    case Ref: return *j;
    case Arr: {
        json r = json::array();
        for (const auto& v : a) r.push_back(v.toJson());
        return r;
    }
    }
    return nullptr;
}

namespace {
struct Compiled {
    std::shared_ptr<const Fn> fn;
    Reads reads;
};
Compiled compileFull(const std::string& src)
{
    if (src.size() > kSourceLimit) return {};
    try {
        Parser p(src);
        Fn f = p.expr();
        p.ws();
        if (p.i != src.size()) return {};   // (more after it - a statement, a comma: the script's)
        if (p.slots > 0) {   // (locals: a frame of them, made for each evaluation)
            const int n = p.slots;
            f = [f, n](const Scope& sc) {
                std::vector<Val> fr((size_t)n);
                Scope s2 = sc;
                s2.f = &fr;
                return f(s2);
            };
        }
        return { std::make_shared<const Fn>(std::move(f)), std::move(p.reads) };
    } catch (...) {
        return {};
    }
}
std::mutex mu;
std::unordered_map<std::string, Compiled> cache;
const Compiled& entry(const std::string& src)
{
    std::lock_guard l(mu);
    if (const auto it = cache.find(src); it != cache.end()) return it->second;
    return cache.emplace(src, compileFull(src)).first->second;   // (unordered_map: references stay put as it grows)
}
}

std::shared_ptr<const Program> compileProgram(const std::string& src, const std::vector<std::string>& params)
{
    if (src.size() > kSourceLimit) return nullptr;
    try {
        Parser p(src);
        for (const auto& name : params) p.declare(name);
        Fn f = p.expr();
        p.ws();
        if (p.i != src.size()) return nullptr;
        return std::make_shared<const Program>(Program{ std::move(f), p.slots });
    } catch (...) {
        return nullptr;
    }
}
std::shared_ptr<const Fn> compile(const std::string& src) { return compileFull(src).fn; }
std::string diagnose(const std::string& src)
{
    Parser p(src);
    try {
        p.expr();
        p.ws();
        if (p.i != src.size()) return "stops at " + std::to_string(p.i) + ": " + src.substr(p.i, 40);
        return "ok";
    } catch (...) {
        return "fails at " + std::to_string(p.i) + ": " + src.substr(p.i > 20 ? p.i - 20 : 0, 60);
    }
}
std::shared_ptr<const Fn> cached(const std::string& src) { return entry(src).fn; }
const Reads* readsOf(const std::string& src)
{
    const Compiled& c = entry(src);
    return c.fn ? &c.reads : nullptr;
}
}
