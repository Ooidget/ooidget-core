#include "WidgetScript.h"
#include "Core.h"
#include <nlohmann/json.hpp>
#include <catch2/catch_test_macros.hpp>
#include <limits>
using nlohmann::json;
TEST_CASE("fresh full JSON transport agrees with text transport", "[marshal]")
{
    const std::string source =
        R"(({inspect(x){return {value:x,keys:Object.keys(x||{}),negativeZero:Object.is(x,-0),type:typeof x}}, fresh(x){const same=this.last===x;this.last=x;const old=x.nested.value;x.nested.value=99;return {same,old}}}))";
    ooidget_ui::Script text, direct;
    REQUIRE(text.load("t", source));
    REQUIRE(direct.load("t", source));
    const std::vector<json> cases = { nullptr,
                                      true,
                                      false,
                                      0,
                                      -0.0,
                                      0.5,
                                      1.2345678901234567,
                                      std::numeric_limits<double>::infinity(),
                                      -std::numeric_limits<double>::infinity(),
                                      std::numeric_limits<double>::quiet_NaN(),
                                      std::numeric_limits<int64_t>::min(),
                                      std::numeric_limits<int64_t>::max(),
                                      std::numeric_limits<uint64_t>::max(),
                                      std::string("embedded\0NUL", 12),
                                      json("é😀"),
                                      json{ { "__proto__", { { "hidden", 9 } } }, { "constructor", 7 }, { "2", 2 }, { "1", 1 }, { "a", 3 }, { std::string("x\0y", 3), 4 } },
                                      json::array({ 1, 2, json{ { "z", 3 } } }),
                                      json::binary({ 0, 1, 255 }) };
    for (const auto& value : cases) {
        INFO(value.dump());
        const auto before = text.call("t", "inspect", json::array({ value }).dump());
        const auto after = direct.callValues("t", "inspect", { &value });
        CHECK(before == after);
        CHECK(text.lastError == direct.lastError);
    }
    json nested = { { "nested", { { "value", 7 } } } };
    for (int i = 0; i < 3; ++i) {
        CHECK(text.call("t", "fresh", json::array({ nested }).dump()) == direct.callValues("t", "fresh", { &nested }));
        CHECK(nested["nested"]["value"] == 7);
    }
    json deep = 0;
    for (int i = 0; i < 150; ++i) deep = json::array({ deep });
    CHECK(text.call("t", "inspect", json::array({ deep }).dump()) == direct.callValues("t", "inspect", { &deep }));
    json invalid = std::string("\xc0\xaf", 2);
    CHECK_THROWS_AS(text.call("t", "inspect", json::array({ invalid }).dump()), json::type_error);
    CHECK_THROWS_AS(direct.callValues("t", "inspect", { &invalid }), json::type_error);
    json discarded(json::value_t::discarded);
    CHECK(text.call("t", "inspect", json::array({ discarded }).dump()) == direct.callValues("t", "inspect", { &discarded }));
    CHECK(text.lastError == direct.lastError);
    size_t bytes = 99;
    json ordinary = { { "v", 7 } };
    direct.callValues("t", "inspect", { &ordinary }, &bytes);
    CHECK(bytes == 0);
    json binary = json::binary({ 1, 2, 3 });
    direct.callValues("t", "inspect", { &binary }, &bytes);
    CHECK(bytes == json::array({ binary }).dump().size());
}

TEST_CASE("Unicode script names and identifiers remain distinct from UTF-8 lookalikes", "[script][unicode-atoms]")
{
    ooidget_ui::Script script;
    const std::string lookalike = "\xc3\x83\xc2\xaa", name = "\xc3\xaa";
    script.setGlobal(lookalike, "7");
    script.setGlobal(name, "9");
    const std::string js =
        "({f(){return [globalThis['\\u00c3\\u00aa'],globalThis['\\u00ea']]},['\\u00c3\\u00aa'](){return 7},['\\u00ea'](){return 9},ids(){let \xc3\x83\xc2\xaa=1;let \xc3\xaa=2;return [\xc3\x83\xc2\xaa,\xc3\xaa]}})";
    REQUIRE(script.load("unicode-api", js));
    CHECK(script.call("unicode-api", "f", "[]") == "[7,9]");
    CHECK(script.has("unicode-api", name.c_str()));
    CHECK(script.hasOwnDataFunction("unicode-api", name.c_str()));
    CHECK(script.call("unicode-api", name.c_str(), "[]") == "9");
    CHECK(script.call("unicode-api", "ids", "[]") == "[1,2]");
}

TEST_CASE("token propagates throwing environment getters", "[token][unicode-token-getters]")
{
    ooidget_ui::Script script;
    script.setGlobal("env", R"({"tokens":{}})");
    REQUIRE(script.load(
        "token-getters",
        R"(({badTokens(){Object.defineProperty(env,'tokens',{configurable:true,get(){throw Error('bad-tokens')}});try{token('x',1)}catch(e){return e.message}},badEnv(){Object.defineProperty(globalThis,'env',{configurable:true,get(){throw Error('bad-env')}});try{token('x',1)}catch(e){return e.message}}}))"));
    CHECK(script.call("token-getters", "badTokens", "[]") == "\"bad-tokens\"");
    CHECK(script.call("token-getters", "badEnv", "[]") == "\"bad-env\"");
}

TEST_CASE("token lookup respects Unicode names despite similar existing atoms", "[token][unicode-token]")
{
    ooidget_ui::Script script;
    script.setGlobal("env", R"({"tokens":{"\u00c3\u00a9":7,"\u00e9":9,"a\u0000b":11,"a":12,"nullable":null}})");
    REQUIRE(script.load(
        "tokens",
        R"(({f(k){return [token(k,-1),env.tokens[k]]},n(k){return token(k,null)},bad(){try{token({toString(){throw Error('bad-key')}},1)}catch(e){return e.message}},init(p){Object.setPrototypeOf(env.tokens,p);return true},badHas(){env.tokens=new Proxy(env.tokens,{has(){throw Error('bad-has')}});try{token('x',1)}catch(e){return e.message}}}))"));
    const json e = "\xc3\xa9", mojibake = "\xc3\x83\xc2\xa9";
    CHECK(script.call("tokens", "f", json::array({ e }).dump()) == "[9,9]");
    CHECK(script.call("tokens", "f", json::array({ mojibake }).dump()) == "[7,7]");
    CHECK(script.call("tokens", "f", json::array({ std::string("a\0b", 3) }).dump()) == "[11,11]");
    CHECK(script.call("tokens", "f", json::array({ "missing" }).dump()) == "[-1,null]");
    CHECK(script.call("tokens", "n", json::array({ "nullable" }).dump()) == "null");
    CHECK(script.call("tokens", "n", json::array({ "missing" }).dump()) == "null");
    CHECK(script.call("tokens", "bad", "[]") == "\"bad-key\"");
    CHECK(script.call("tokens", "init", json::array({ json{ { "inherited", 33 } } }).dump()) == "true");
    CHECK(script.call("tokens", "f", json::array({ "inherited" }).dump()) == "[33,33]");
    CHECK(script.call("tokens", "badHas", "[]") == "\"bad-has\"");
}
TEST_CASE("direct JSON preserves prototype descriptors and script budget", "[marshal]")
{
    ooidget_ui::Script a, b;
    const std::string src =
        R"((()=>{Object.defineProperty(Object.prototype,'trap',{configurable:true,set(v){throw Error('setter must not run')}});return {f(s){return {own:Object.hasOwn(s,'__proto__'),proto:Object.getPrototypeOf(s)===Object.prototype,trap:s.trap,descriptor:Object.getOwnPropertyDescriptor(s,'trap')}},spin(){while(true){}}}})())";
    REQUIRE(a.load("p", src));
    REQUIRE(b.load("p", src));
    json value = { { "__proto__", { { "x", 3 } } }, { "trap", 9 } };
    CHECK(a.call("p", "f", json::array({ value }).dump()) == b.callValues("p", "f", { &value }));
    CHECK(a.lastError == b.lastError);
    CHECK(a.call("p", "spin", "[]") == b.callValues("p", "spin", {}));
    CHECK(a.lastError == b.lastError);
    CHECK(a.overBudget());
    CHECK(b.overBudget());
    const auto error = b.lastError;
    const auto interrupts = b.lastInterrupts();
    json invalid = std::string("\xed\xa0\x80", 3);
    CHECK_THROWS_AS(b.callValues("p", "f", { &invalid }), json::type_error);
    CHECK(b.lastError == error);
    CHECK(b.lastInterrupts() == interrupts);
}
TEST_CASE("direct argument OOM releases values and preserves later calls", "[marshal]")
{
    for (bool key : { false, true }) {
        json large = key ? json{ { std::string(40u << 20, 'x'), 7 } } : json(std::string(40u << 20, 'x'));
        ooidget_ui::Script before, after;
        REQUIRE(before.load("m", "({f(x){return 42}})"));
        REQUIRE(after.load("m", "({f(x){return 42}})"));
        CHECK(before.call("m", "f", json::array({ large }).dump()).empty());
        CHECK(after.callValues("m", "f", { &large }).empty());
        CHECK_FALSE(before.lastError.empty());
        CHECK_FALSE(after.lastError.empty());
        json small = 3;
        CHECK(before.call("m", "f", "[3]") == "42");
        CHECK(after.callValues("m", "f", { &small }) == "42");
        CHECK(before.lastError.empty());
        CHECK(after.lastError.empty());
    }
}
TEST_CASE("accessor and Proxy methods serialize before observable lookup", "[marshal][order]")
{
    ooidget_ui::Script before, after;
    const auto accessor = "({n:0,get f(){++this.n;return x=>({n:this.n,x})},count(){return this.n}})";
    REQUIRE(before.load("a", accessor));
    REQUIRE(after.load("a", accessor));
    CHECK_FALSE(after.hasOwnDataFunction("a", "f"));
    CHECK(after.call("a", "count", "[]") == "0");
    json invalid = std::string("\xc0\xaf", 2);
    CHECK_THROWS_AS(before.call("a", "f", json::array({ invalid }).dump()), json::type_error);
    CHECK_THROWS_AS(after.callValues("a", "f", { &invalid }), json::type_error);
    CHECK(before.call("a", "count", "[]") == after.call("a", "count", "[]"));
    json valid = { { "value", 7 } };
    CHECK(before.call("a", "f", json::array({ valid }).dump()) == after.callValues("a", "f", { &valid }));
    const auto proxy =
        R"((()=>{let n=0;return new Proxy({f(x){return {n,x}}},{getOwnPropertyDescriptor(t,k){n+=100;return Reflect.getOwnPropertyDescriptor(t,k)},get(t,k,r){++n;return Reflect.get(t,k,r)}})})())";
    REQUIRE(before.load("p", proxy));
    REQUIRE(after.load("p", proxy));
    CHECK_FALSE(after.hasOwnDataFunction("p", "f"));
    CHECK(before.call("p", "f", json::array({ valid }).dump()) == after.callValues("p", "f", { &valid }));
}
TEST_CASE("Core validates JSON before touching an interaction-installed view getter", "[core][marshal][order]")
{
    ooidget::Core core;
    core.state = { { "a", 7 } };
    const json doc = { { "size", { 100, 40 } },
                       { "interaction",
                         R"(({press(s){const f=this.__view;globalThis.auditCount=0;Object.defineProperty(this,'__view',{configurable:true,get(){globalThis.auditCount++;return f}});return {}}}))" },
                       { "layers", json::array({ { { "text", "(()=>{Object.keys(s);return String(globalThis.auditCount||0)})()" }, { "box", { 0, 0, 100, 40 } } } }) } };
    const auto frame = [&](int time) {
        core.frame(doc, { 0, 0, 100, 40 }, {}, 1, 1, time);
        return ooidget::toJson(core.evaluate());
    };
    frame(0);
    REQUIRE(core.pointerDown(5, 5, 1));
    REQUIRE(core.pointerUp(5, 5, 2));
    core.state["bad"] = std::string("\xc0\xaf", 2);
    CHECK_THROWS(frame(10));
    core.state.erase("bad");
    core.state["a"] = 8;
    const auto recovered = frame(20);
    REQUIRE(recovered["ops"].size() == 1);
    CHECK(recovered["ops"][0]["text"] == "2");
}

TEST_CASE("bulk dense arrays preserve boundary descriptors prototype isolation and fresh values", "[marshal][bulk-array]")
{
    const std::string src =
        R"((()=>{Object.defineProperty(Array.prototype,'0',{configurable:true,set(){throw Error('inherited index setter')}});return {f(a){let d=Object.getOwnPropertyDescriptor(a,'0');let l=Object.getOwnPropertyDescriptor(a,'length');return {a,keys:Object.keys(a),d,l,proto:Object.getPrototypeOf(a)===Array.prototype}},fresh(a){let prior=a[0];a[0]=999;return prior}}})())";
    ooidget_ui::Script text, direct;
    REQUIRE(text.load("a", src));
    REQUIRE(direct.load("a", src));
    for (int n : { 0, 1, 31, 32, 33, 255, 1024 }) {
        json a = json::array();
        for (int i = 0; i < n; ++i) a.push_back(i % 3 == 0 ? json(nullptr) : json(i * .25));
        CHECK(text.call("a", "f", json::array({ a }).dump()) == direct.callValues("a", "f", { &a }));
        CHECK(text.lastError == direct.lastError);
    }
    json nested = json::array({ json::array({ 1, 2 }), json::array({ 3, 4 }) });
    for (int i = 0; i < 3; ++i) CHECK(text.call("a", "fresh", json::array({ nested }).dump()) == direct.callValues("a", "fresh", { &nested }));
    CHECK(nested[0][0] == 1);
    json deep = 1;
    for (int i = 0; i < 128; ++i) deep = json::array({ deep });
    CHECK(text.call("a", "f", json::array({ deep }).dump()) == direct.callValues("a", "f", { &deep }));
}

TEST_CASE("bulk array larger than scratch capacity recovers from provider memory cap", "[marshal][bulk-array-oom]")
{
    ooidget_ui::Script script;
    REQUIRE(script.load("array-oom", "({f(a){return a.length}})"));
    json large = json::array();
    for (int i = 0; i < 64; ++i) large.push_back(std::string(1u << 20, 'x'));
    CHECK(script.callValues("array-oom", "f", { &large }).empty());
    CHECK_FALSE(script.lastError.empty());
    json small = json::array({ 1, 2, 3 });
    CHECK(script.callValues("array-oom", "f", { &small }) == "3");
    CHECK(script.lastError.empty());
}

TEST_CASE("direct JSON conversion preserves Unicode property names across atom history", "[marshal][unicode-atoms]")
{
    const std::string e = "\xc3\xa9", mojibake = "\xc3\x83\xc2\xa9", emoji = "\xf0\x9f\x98\x80", embedded = std::string("a\0b", 3);
    const std::string js = R"(({f(x){return x.map(o=>({entries:Object.entries(o),keys:Object.keys(o),desc:Object.keys(o).map(k=>Object.getOwnPropertyDescriptor(o,k))}))}}))";
    ooidget_ui::Script direct, parsed;
    REQUIRE(direct.load("keys", js));
    REQUIRE(parsed.load("keys", js));
    for (const auto& sequence :
         { json::array({ json{ { mojibake, 1 } }, json{ { e, 2 } }, json{ { mojibake, 3 } }, json{ { e, 4 } } }), json::array({ json{ { e, 1 } }, json{ { mojibake, 2 } }, json{ { e, 3 } } }),
           json::array({ json{ { "0", 1 }, { "01", 2 }, { "4294967295", 3 }, { "__proto__", 4 }, { embedded, 5 }, { emoji, 6 }, { e, 7 } } }) }) {
        CHECK(direct.callValues("keys", "f", { &sequence }) == parsed.call("keys", "f", json::array({ sequence }).dump()));
        CHECK(direct.lastError == parsed.lastError);
    }
}

TEST_CASE("Unicode object keys ignore inherited setters and recover after memory exhaustion", "[marshal][unicode-atoms]")
{
    ooidget_ui::Script script;
    REQUIRE(script.load("key-oom", R"((()=>{Object.defineProperty(Object.prototype,'\u00e9',{configurable:true,set(){throw Error('setter')}});return {f(o){return Object.keys(o).length}}})())"));
    const json input = { { "\xc3\xa9", 1 } };
    CHECK(script.callValues("key-oom", "f", { &input }) == "1");
    CHECK(script.lastError.empty());
    std::string key;
    key.reserve(80u << 20);
    for (size_t i = 0; i < (40u << 20); ++i) key += "\xc3\xa9";
    json huge = json::object();
    huge[std::move(key)] = 1;
    CHECK(script.callValues("key-oom", "f", { &huge }).empty());
    CHECK_FALSE(script.lastError.empty());
    CHECK(script.callValues("key-oom", "f", { &input }) == "1");
    CHECK(script.lastError.empty());
}

// A long string is converted once and handed to each call that is given it: the same text, another one after it, more of
// them than are held, one too long to hold - each call as the text transport has it.
TEST_CASE("long strings handed to calls again agree with text transport", "[marshal][long-strings]")
{
    const std::string source = R"(({inspect(x){return {length:x.t.length,head:x.t.slice(0,8),tail:x.t.slice(-8),same:x.t===x.again}}}))";
    ooidget_ui::Script text, direct;
    REQUIRE(text.load("t", source));
    REQUIRE(direct.load("t", source));
    const auto agree = [&](const std::string& s) {
        const json value = { { "t", s }, { "again", s } };
        for (int call = 0; call < 2; ++call) CHECK(text.call("t", "inspect", json::array({ value }).dump()) == direct.callValues("t", "inspect", { &value }));
    };
    std::string typed = "é😀" + std::string(6000, 'a');
    for (int key = 0; key < 12; ++key) {   // (a text typed into: each key another, the held ones dropped in turn)
        typed.insert(3000, 1, static_cast<char>('b' + key));
        agree(typed);
    }
    for (int other = 0; other < 8; ++other) agree(std::string(4096 + (size_t)other, 'c'));
    agree(std::string(600u << 10, 'd'));
    json invalid = std::string(5000, 'a') + "\xc0\xaf";
    CHECK_THROWS_AS(direct.callValues("t", "inspect", { &invalid }), json::type_error);
}
