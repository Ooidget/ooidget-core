#pragma once
// Widget expressions compiled to native code: "s.selTrack === s.index", "(s.vol <= 0 ? '-inf' : (20 * Math.log10(s.vol /
// .7)).toFixed(1))", "[ui.w - 146, 19, Math.max(0, 96 * s.level), 2]" - each parsed once into a tree of closures that reads
// the state where it is (no copy, no JSON text, no script call), with JS's values and rules: numbers, strings, booleans,
// null and undefined; + joining strings; ===, ==, truthiness, && || ?? returning their operand; ?:; members and indexes;
// template strings; array literals; Math, String, Number, and the methods widgets use (toFixed, padStart, includes, ...).
// And the small programs widgets write - (() => { const …; let o = ''; for (…) { … o += `…` } return o })(): const / let
// (with [a, b] patterns), if / else, for (;;), for … of, return, break, continue, = += -= ++ --, arrow callbacks to map,
// filter, forEach, some, every, find, findIndex, and join. What it does not know - a regex, a class, an object literal -
// does not compile: the caller runs it in the script.
#include <nlohmann/json.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ooidget_ui::wexpr {
using json = nlohmann::json;

struct Val {
    enum Kind { Undef, Null, Bool, Num, Str, Ref, Arr } k = Undef;
    double n = 0;
    bool b = false;
    std::string s;
    const json* j = nullptr;   // (Ref: an object or array in the state - read where it is)
    std::vector<Val> a;   // (Arr: an array literal's values)
    static Val num(double v)
    {
        Val r;
        r.k = Num;
        r.n = v;
        return r;
    }
    static Val str(std::string v)
    {
        Val r;
        r.k = Str;
        r.s = std::move(v);
        return r;
    }
    static Val boolean(bool v)
    {
        Val r;
        r.k = Bool;
        r.b = v;
        return r;
    }
    static Val null()
    {
        Val r;
        r.k = Null;
        return r;
    }
    bool truthy() const;
    double toNumber() const;
    std::string toString() const;
    json toJson() const;
};

// what an expression sees: s the state (as its node sees it), ui the pointer and size, m the motion values; f its
// locals (an arrow function's const / let and parameters: slots, resolved when compiled)
struct Scope {
    const json* s = nullptr;
    const json* ui = nullptr;
    const json* m = nullptr;
    std::vector<Val>* f = nullptr;
};

using Fn = std::function<Val(const Scope&)>;
std::shared_ptr<const Fn> compile(const std::string& src);   // (nullptr: not ours - the script's)
std::shared_ptr<const Fn> cached(const std::string& src);   // (compiled once per source, kept)
// an expression called many times with named numbers: its frame the caller's (size slots, params its first, in order), kept between calls
struct Program {
    Fn fn;
    int slots = 0;
};
std::shared_ptr<const Program> compileProgram(const std::string& src, const std::vector<std::string>& params);
// the state keys a compiled expression reads (s.name; all = it reads s some other way - s[k], s whole): what a
// layer depends on, so a node is drawn again only when one of them changed
struct Reads {
    std::vector<std::string> keys;
    bool all = false, others = false;
};   // (others: it reads ui or m too)
const Reads* readsOf(const std::string& src);   // (nullptr: not compiled)
std::string diagnose(const std::string& src);   // ("ok", or where it stopped compiling and what is there)
}
