#pragma once
// A host's patch checked against a component's props (interface.md, Props): the JSON Schema 2020-12 keywords the section
// names - type, enum, const, the numbers' and lengths' bounds, items, properties, required, additionalProperties -, any
// other taken as documentation. The web host's is wasm/interface.mjs.
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace ooidget::schema {
using json = nlohmann::json;
using Errors = std::vector<std::string>;

inline void check(const json& schema, const json& value, const std::string& at, Errors& errors);

namespace detail {
inline void fail(Errors& errors, const std::string& at, const std::string& what) { errors.push_back((at.empty() ? "/" : at) + ": " + what); }

inline bool isType(const json& v, const std::string& type)
{
    if (type == "integer") return v.is_number() && std::trunc(v.get<double>()) == v.get<double>();
    if (type == "number") return v.is_number();
    return type == (v.is_null() ? "null" : v.is_array() ? "array" : v.is_object() ? "object" : v.is_boolean() ? "boolean" : v.is_string() ? "string" : "number");
}

// (false: of none of the types it may be, and nothing more of it checked)
inline bool typed(const json& schema, const json& value, const std::string& at, Errors& errors)
{
    const auto type = schema.find("type");
    if (type == schema.end()) return true;
    for (const json& t : type->is_array() ? *type : json::array({ *type }))
        if (t.is_string() && isType(value, t.get<std::string>())) return true;
    fail(errors, at, "not of type " + type->dump());
    return false;
}

inline void bound(const json& schema, const char* key, bool broken(double, double), double value, const std::string& at, Errors& errors)
{
    const auto b = schema.find(key);
    if (b != schema.end() && b->is_number() && broken(value, b->get<double>())) fail(errors, at, std::to_string(value) + " breaks " + key + " " + b->dump());
}

inline void number(const json& schema, double v, const std::string& at, Errors& errors)
{
    bound(schema, "minimum", [](double x, double b) { return x < b; }, v, at, errors);
    bound(schema, "maximum", [](double x, double b) { return x > b; }, v, at, errors);
    bound(schema, "exclusiveMinimum", [](double x, double b) { return x <= b; }, v, at, errors);
    bound(schema, "exclusiveMaximum", [](double x, double b) { return x >= b; }, v, at, errors);
    bound(schema, "multipleOf", [](double x, double b) { return b > 0 && std::abs(std::round(x / b) * b - x) > 1e-9; }, v, at, errors);
}

// (a string's characters or an array's items, between minKey's and maxKey's)
inline void counted(const json& schema, const char* minKey, const char* maxKey, double count, const std::string& at, Errors& errors)
{
    bound(schema, minKey, [](double x, double b) { return x < b; }, count, at, errors);
    bound(schema, maxKey, [](double x, double b) { return x > b; }, count, at, errors);
}

inline void array(const json& schema, const json& value, const std::string& at, Errors& errors)
{
    counted(schema, "minItems", "maxItems", (double)value.size(), at, errors);
    if (const auto items = schema.find("items"); items != schema.end())
        for (size_t i = 0; i < value.size(); ++i) check(*items, value[i], at + "/" + std::to_string(i), errors);
}

// (a member against the schema `properties` declares for it, else against `others` - additionalProperties; null: any)
inline void member(const json* properties, const json* others, const std::string& name, const json& value, const std::string& at, Errors& errors)
{
    const std::string here = at + "/" + name;
    if (properties)
        if (const auto p = properties->find(name); p != properties->end()) return check(*p, value, here, errors);
    if (!others) return;
    if (*others == false) fail(errors, here, "not a declared property");
    else check(*others, value, here, errors);
}

inline const json* found(const json& schema, const char* keyword)
{
    const auto at = schema.find(keyword);
    return at == schema.end() ? nullptr : &*at;
}

inline void object(const json& schema, const json& value, const std::string& at, Errors& errors)
{
    if (const json* required = found(schema, "required"); required && required->is_array())
        for (const json& key : *required)
            if (key.is_string() && !value.contains(key.get_ref<const std::string&>())) fail(errors, at + "/" + key.get_ref<const std::string&>(), "required");
    const json* properties = found(schema, "properties");
    const json* others = found(schema, "additionalProperties");
    for (const auto& [name, held] : value.items()) member(properties, others, name, held, at, errors);
}
}

// what of value breaks schema added to errors, each with its place under `at`
inline void check(const json& schema, const json& value, const std::string& at, Errors& errors)
{
    if (schema == false) return detail::fail(errors, at, "nothing is allowed here");
    if (!schema.is_object() || !detail::typed(schema, value, at, errors)) return;
    if (const auto e = schema.find("enum"); e != schema.end() && e->is_array() && std::find(e->begin(), e->end(), value) == e->end()) detail::fail(errors, at, "not one of " + e->dump());
    if (const auto c = schema.find("const"); c != schema.end() && *c != value) detail::fail(errors, at, "not " + c->dump());
    if (value.is_number()) detail::number(schema, value.get<double>(), at, errors);
    if (value.is_string()) {   // (its characters: UTF-8's lead bytes)
        const std::string& s = value.get_ref<const std::string&>();
        const auto characters = std::count_if(s.begin(), s.end(), [](char c) { return (c & 0xC0) != 0x80; });
        detail::counted(schema, "minLength", "maxLength", (double)characters, at, errors);
    }
    if (value.is_array()) detail::array(schema, value, at, errors);
    if (value.is_object()) detail::object(schema, value, at, errors);
}

// a host's patch (an object) against a component's "interface.props": every error, none when it may be set. A component
// without props - none, or no object of them - takes any patch. A member whose name begins with "#" is the runtime's
// own (its children's state, given back): no prop, and not checked.
inline Errors patchErrors(const json& component, const json& patch)
{
    static const json undeclared = false;
    Errors errors;
    const auto of = component.find("interface");
    if (of == component.end() || !of->is_object()) return errors;
    const json* props = detail::found(*of, "props");
    if (!props || !props->is_object()) return errors;
    for (const auto& [name, value] : patch.items())
        if (!name.starts_with('#')) detail::member(props, &undeclared, name, value, "", errors);
    return errors;
}
}
