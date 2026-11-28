#pragma once
#include <cmath>
#include <string>
#include <string_view>
#include "DrawList.h"
#include "Blend.h"
namespace ooidget_ui {
// For Cs=black, multiply's premultiplied result equals source-over for every
// backdrop alpha, including transparent. Do not extend this to gray/colored
// paint without proving backdrop opacity. Recognize only a single black effect;
// SVG, gradients, unknown fields and all other operations retain normal blending.
namespace black_multiply {
// a geometry member of an effect of this type: a stroke's width and inset, a drop shadow's offset, blur and spread
inline bool geometryMember(const std::string& type, const std::string& k)
{ return (type == "stroke" && (k == "width" || k == "inset")) || (type == "dropShadow" && (k == "x" || k == "y" || k == "blur" || k == "spread")); }
// an opacity member's value: a finite number in 0..1
inline bool unitNumber(const nlohmann::json& v) { return v.is_number() && std::isfinite(v.get<double>()) && v.get<double>() >= 0 && v.get<double>() <= 1; }
// an expression member (base + "Expr"): the source of a numeric member, beside its finite value (required once evaluated)
inline bool exprMember(const nlohmann::json& e, const std::string& type, const std::string& base, const nlohmann::json& v, bool evaluated)
{
    const bool numeric = base == "opacity" || geometryMember(type, base);
    return !(!numeric || !v.is_string() || (evaluated && !e.contains(base)) || (e.contains(base) && (!e[base].is_number() || !std::isfinite(e[base].get<double>()))));
}
// one member k (value v) of the effect e of this type: one blackMultiplyEffects accepts
inline bool member(const nlohmann::json& e, const std::string& type, const std::string& k, const nlohmann::json& v, bool evaluated)
{
    // Core retains expression metadata alongside its evaluated numeric value.
    if (k.size() > 4 && k.ends_with("Expr")) return exprMember(e, type, k.substr(0, k.size() - 4), v, evaluated);
    if (k == "type" || k == "color") return true;
    if (k == "opacity") return unitNumber(v);
    if (type == "stroke" && k == "position") return v.is_string();
    if (type == "dropShadow" && k == "knockout") return v.is_boolean();
    return geometryMember(type, k) && v.is_number() && std::isfinite(v.get<double>());
}
// a member blackMultiplyLayer allows on a layer
inline bool layerMember(const std::string& k)
{
    static constexpr std::string_view allowed[] = { "name", "shape", "blend", "when", "opacity", "opacityExpr", "box", "boxExpr", "frame", "pathExpr", "d", "effects", "snap" };
    for (const auto a : allowed)
        if (k == a) return true;
    return false;
}
}
inline bool blackMultiplyEffects(const nlohmann::json& effects, bool evaluated = true)
{
    if (!effects.is_array() || effects.size() != 1) return false;
    const auto& e = effects[0];
    if (!e.is_object() || !e.contains("type") || !e["type"].is_string() || !e.contains("color") || e["color"] != "#000000") return false;
    const auto& type = e["type"].get_ref<const std::string&>();
    if (type != "fill" && type != "stroke" && type != "dropShadow") return false;
    for (auto it = e.begin(); it != e.end(); ++it)
        if (!black_multiply::member(e, type, it.key(), *it, evaluated)) return false;
    return true;
}
inline bool blackMultiplySourceOver(const ooidget::DrawOp& op)
{
    if (op.blend != static_cast<unsigned char>(blend::Mode::Multiply)) return false;
    const auto* shape = std::get_if<ooidget::ShapeOp>(&op.as);
    return shape && blackMultiplyEffects(shape->effects) && std::isfinite(shape->opacity) && shape->opacity >= 0 && shape->opacity <= 1;
}
// Authored literal black shape: numeric expressions change geometry/alpha, not RGB.
// Keep computed blend/type/color, styles, SVG and unknown paint conservative.
inline bool blackMultiplyLayer(const nlohmann::json& layer)
{
    if (!layer.is_object()) return false;
    for (auto it = layer.begin(); it != layer.end(); ++it)
        if (!black_multiply::layerMember(it.key())) return false;
    return layer.value("blend", nlohmann::json()) == "multiply" && !layer.contains("blendExpr") && !layer.contains("style") && layer.contains("shape") && layer["shape"].is_string() &&
           layer.contains("effects") && blackMultiplyEffects(layer["effects"], false);
}
}
