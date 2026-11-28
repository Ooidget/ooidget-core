// SvgSubset.h: a component's markup held to the spec's SVG subset, on its own and through a widget's draw list.
#include "Core.h"
#include "Embed.h"
#include "SvgWrite.h"
#include "SvgSubset.h"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <string>

using ooidget::svgSubset;

namespace {
bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }
}

TEST_CASE("SVG subset: what the subset allows is written as it was", "[svg]")
{
    for (const char* ok :
         { R"x(<g transform="translate(1 2)"><path d="M0 0L1 1" fill="url(#a)"/></g>)x", R"x(<defs><linearGradient id="a"><stop offset="0" stop-color="#fff"/></linearGradient></defs>)x",
           R"x(<text x="1" style="font-optical-sizing:none">a &lt; b &amp; c &#10;<tspan dx="2">d</tspan></text>)x", R"x(<use href="#a" xlink:href="#a" x="1"/>)x",
           R"x(<filter id="f"><feDropShadow dx="1"/><feMerge><feMergeNode in="SourceGraphic"/></feMerge></filter>)x", R"x(<image href="data:image/png;base64,AA=="/>)x" })
        CHECK(svgSubset(ok) == ok);
}

TEST_CASE("SVG subset: other elements go with all they hold", "[svg]")
{
    CHECK(svgSubset("<script>alert(1)</script><rect/>") == "<rect/>");
    CHECK(svgSubset("<script><rect/>x</script><circle/>") == "<circle/>");
    CHECK(svgSubset("<foreignObject><div><g><img src=x onerror=a()></g></div></foreignObject><rect/>") == "<rect/>");
    CHECK(svgSubset("<g><style>*{}</style><a href=\"#x\"><rect/></a></g>") == "<g></g>");
    CHECK(svgSubset("<SCRIPT>alert(1)</SCRIPT><rect/>") == "<rect/>");
    CHECK(svgSubset("<animate attributeName=\"href\" values=\"javascript:a()\"/>") == "");
    CHECK(svgSubset("<!-- <img src=x onerror=a()> --><![CDATA[<script>]]><?x ?><!DOCTYPE y><rect/>") == "<rect/>");
    CHECK(svgSubset("<!--><img src=x onerror=a()>--><rect/>") == "");   // (a comment to an HTML parser ends at once: what follows is read, and goes)
}

TEST_CASE("SVG subset: event handlers and references outside the document go", "[svg]")
{
    CHECK(svgSubset(R"x(<rect onclick="a()" ONLOAD='b()' onerror=c() width="1"/>)x") == R"x(<rect width="1"/>)x");
    CHECK(svgSubset(R"x(<rect/onload=a() />)x") == R"x(<rect/>)x");
    CHECK(svgSubset(R"x(<use href="https://e.test/a.svg#x"/>)x") == "<use/>");
    CHECK(svgSubset(R"x(<use xlink:href="&#106;avascript:a()"/>)x") == "<use/>");
    CHECK(svgSubset(R"x(<image href="x" onerror="a()"/><rect/>)x") == "<rect/>");
    CHECK(svgSubset(R"x(<image href="data:image/svg+xml,&lt;svg/&gt;"/>)x") == "");
    for (const char* bad : { R"v(<rect fill="url(https://e.test/x)"/>)v", R"v(<rect fill="URL( 'https://e.test/x' )"/>)v", R"v(<rect fill="url&#40;//e.test/x)"/>)v",
                             R"v(<rect style="fill:u\72l(//e.test/x)"/>)v", R"v(<rect style="background-image:image-set('//e.test/x' 1x)"/>)v", R"v(<rect xml:base="//e.test/"/>)v" })
        CHECK(svgSubset(bad) == "<rect/>");
}

TEST_CASE("SVG subset: nothing breaks out of a value or a text, every element closed", "[svg]")
{
    CHECK(svgSubset(R"x(<rect id='a"><script>'/>)x") == R"x(<rect id="a&quot;&gt;&lt;script&gt;"/>)x");
    CHECK(svgSubset("<text>1 < 2 > 0 &nbsp; &#x41</text>") == "<text>1 &lt; 2 &gt; 0 &amp;nbsp; &amp;#x41</text>");
    CHECK(svgSubset("<g><g><rect>") == "<g><g><rect></rect></g></g>");
    CHECK(svgSubset("</g></svg><rect/>") == "<rect/>");
    CHECK(svgSubset("<rect/><img src=x onerror=a()") == "<rect/>");
    std::string deep;
    for (int i = 0; i < 100000; ++i) deep += "<g>";
    CHECK(svgSubset(deep).size() == 128 * std::string("<g></g>").size());
}

TEST_CASE("SVG subset: filtering twice changes nothing more", "[svg]")
{
    const std::string once = svgSubset(R"x(<g a='"' b="&bad;"><script/><text>x<y</text>)x");
    CHECK(svgSubset(once) == once);
}

TEST_CASE("SVG subset: a widget's draw list holds no script, from svg, svgExpr, defs, a token or its ink", "[svg]")
{
    const auto doc = nlohmann::json::parse(R"J({"tokens":{"x.y":"<script>token()</script>"},"components":{"a":{"widget":{"size":[10,10],
        "state":{"bad":"<image href='x' onerror='expr()'/><rect width='1' height='1'/>"},"defs":"<script>defs()</script>",
        "layers":[{"svg":"<script>plain()</script>{x.y}<path d='M0 0' fill='currentColor'/>","ink":"'\"/><script>ink()</script>'"},{"svgExpr":"s.bad"}]}}}})J");
    ooidget::Embed w;
    w.adopt(std::make_shared<ooidget::Bundle>(doc, doc.dump()), "a");
    const std::string drawn = w.list(10, 10, 1, 1, 0).dump();
    CHECK(has(drawn, "<path"));
    CHECK(has(drawn, "<rect"));
    CHECK_FALSE(has(drawn, "<script"));
    CHECK_FALSE(has(drawn, "onerror"));
}

TEST_CASE("SVG subset: what is checked is what is written", "[svg]")
{
    for (const char control : { '\x01', '\x02', '\x1f' }) {
        const std::string bad = std::string("<rect fill=\"u") + control + "rl(https://e.test/x)\"/>";
        CHECK(svgSubset(bad) == "<rect/>");
    }
    CHECK(svgSubset(std::string("<rect fill=\"u\0rl(//e.test/x)\"/>", 33)).find("url(") == std::string::npos);
    CHECK(svgSubset(R"x(<image href="data:image/png,a" data-src="https://e.test/t.png" data-frames="2"/>)x") == R"x(<image href="data:image/png,a"/>)x");
    CHECK(svgSubset("<text>&#1;&#xD800;&#9;</text>") == "<text>&amp;#1;&amp;#xD800;&#9;</text>");
}

TEST_CASE("SVG subset: a hostile fragment costs no more than its length", "[svg]")
{
    std::string unmatched, attributes = "<rect";
    for (int i = 0; i < 50000; ++i) unmatched += "<x>";
    for (int i = 0; i < 50000; ++i) unmatched += "</y>";
    for (int i = 0; i < 50000; ++i) attributes += " a" + std::to_string(i) + "=\"1\"";
    CHECK(svgSubset(unmatched).empty());
    const std::string kept = svgSubset(attributes + "/>");
    CHECK(std::count(kept.begin(), kept.end(), '=') == 128);
}

TEST_CASE("SVG subset: a wrapped text's own colour and alignment stay in their attribute", "[svg]")
{
    const auto doc = nlohmann::json::parse(R"J({"components":{"a":{"widget":{"size":[80,40],"layers":[
        {"text":"hi","wrap":true,"box":[0,0,80,40],"align":"left\"></div><image href=\"https://e.test/t.png\"/><div x=\"","color":"red\"><script>x()</script>"}]}}}})J");
    ooidget::Embed w;
    w.adopt(std::make_shared<ooidget::Bundle>(doc, doc.dump()), "a");
    ooidget::SvgWriter writer;
    ooidget::SvgDiff diff("p");
    const std::string page = diff.update(w.frame(*w.widget("a"), { 0, 0, 80, 40 }, w.resolver(), 1, 1, 0), 80, 40, writer);
    CHECK(has(page, "hi"));
    CHECK_FALSE(has(page, "<image"));
    CHECK_FALSE(has(page, "<script"));
}
