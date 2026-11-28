#pragma once
// Spacing audit: a laid-out interface's boxes measured for what a designer checks by eye - gaps between neighbours on the
// spacing scale and alike, neighbours in a row on one centre line, a container's padding on the scale and the same on its
// sides. Its input is Core::nodes(): { path: { "r": [x, y, w, h], "use": component } }, paths "0/3/2" (child indices from
// the root). What it finds is grouped by component (one finding for every instance of a panel), largest first.

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace ooidget {

struct SpacingRules {
    double step = 4;   // the spacing scale's step: a gap or a padding a multiple of it
    double tolerance = .51;   // (half a unit either way: rounding)
    double near = 32;   // gaps and paddings past this are layout, not spacing: not checked
    double centreSlack = 1;   // neighbours' centres within this are aligned
    double panel = 120;   // a container this large either way has padding to check (a smaller one is a control)
};

struct SpacingFinding {
    std::string kind;   // "off-scale gap", "uneven gaps", "off centre", "off-scale padding", "uneven padding"
    std::string where;   // the container's component, and those concerned in it
    std::string detail;   // the numbers
    int count = 1;   // how many instances show it
    std::string example;   // one instance's path
};

std::vector<SpacingFinding> auditSpacing(const nlohmann::json& nodes, const SpacingRules& rules = {});
nlohmann::json toJson(const std::vector<SpacingFinding>& findings);

}   // namespace ooidget
