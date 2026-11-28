// Motion, as every Ooidget runtime moves it: the spec's Motion chapter is normative; the web runtime runs this same code as WebAssembly.
//   easing(text)              a CSS <easing-function> as u (0..1) => progress: linear, ease, ease-in, ease-out, ease-in-out,
//                             cubic-bezier(x1, y1, x2, y2), linear(points); anything else is ease
//   moveTo(m, spec, target, now)   a motion stepped to time now (ms) toward target - eased over its duration, or a spring in
//                             fixed 1 ms steps (the same steps on every runtime, so the same values); a new motion starts at
//                             its target; a new target continues from the current value (and a spring's velocity). Moving?
//                             A motion may say how it goes on (its target rising) and off (falling) apart - its own easing,
//                             duration or spring - or jump: the target at once.
//   specOf(json)              a motion's members (duration, easing, spring, on, off, jump), their token references resolved
//   tokensWithBuiltins(t)     the tokens a runtime provides for motion (motion.duration.fast, .regular, .slow), the document's over them
#pragma once
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

namespace ooidget_ui::motion {
std::function<double(double)> easing(const std::string& text);
struct State {
    double value = 0, velocity = 0, from = 0, to = 0, t0 = 0, at = 0;
    bool started = false, rising = false;
};
// (spec: duration (ms, default 300) and easing (text); or a spring: stiffness (170), damping (26); jump: no motion, the target at once;
// on / off: the same members for the target rising / falling - each already whole, the motion's own members under its)
struct Spec {
    double duration = 300;
    std::string easing = "ease";
    bool spring = false;
    double stiffness = 170, damping = 26;
    bool jump = false;
    std::shared_ptr<const Spec> on, off;
};
bool moveTo(State& m, const Spec& spec, double target, double now);
// the members of a motion (its tokens already applied: a duration is a number of ms; any other is as not given)
Spec specOf(const nlohmann::json& j);
// the tokens a runtime provides for motion, under the document's: "motion.duration.fast" 50, ".regular" 80, ".slow" 240 (ms)
nlohmann::json tokensWithBuiltins(const nlohmann::json& tokens);
// a part shown or hidden by its when, eased in or out over 220 ms (motion.js's presenceStep): its presence, 0..1, ease-in-out; moving? At once the first time.
struct Presence {
    double show = 0, from = 0, t0 = 0;
    bool on = false, started = false;
};
double presenceStep(Presence& p, bool on, double now, bool& moving);
}
