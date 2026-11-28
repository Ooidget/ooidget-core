// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The OoidOS Contributors
//
// ooidget_plugin.hpp - a C++ convenience over ooidget_plugin.h, header-only: what a plugin registers given as lambdas over
// JSON values, the C callbacks and buffers handled here. Only the C contract crosses the boundary, so a plugin built with
// it loads in any host of the ABI. Exceptions stop here: a callback that throws, or answers nothing, fails its call.
#pragma once
#include "ooidget_plugin.h"
#include <nlohmann/json.hpp>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace ooidget::plugin {

using json = nlohmann::json;
using Answer = std::optional<json>;

class Registry {
public:
    using Layer = std::function<Answer(const json& layer, float w, float h, const json& state)>;
    using Call = std::function<Answer(const json& in)>;
    using Operation = std::function<Answer(const json& inputs, const json& params)>;

    Registry(const OoHost* host, const OoRegistry* registry, const OoPoints* points) : host_(host), reg_(registry), points_(points) {}
    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;

    OoStatus layer(const char* extension, const char* kind, Layer fn) { return reg_->layer_kind(reg_->registry, extension, kind, &layerThunk, keep(fn)); }
    OoStatus function(const char* extension, const char* name, Call fn) { return reg_->function(reg_->registry, extension, name, &callThunk, keep(fn)); }
    OoStatus command(const char* extension, const char* name, Call fn) { return reg_->command(reg_->registry, extension, name, &callThunk, keep(fn)); }
    OoStatus contribute(const char* extension, const char* point, Call fn) { return reg_->contribute(reg_->registry, extension, point, &callThunk, keep(fn)); }
    OoStatus operation(const char* extension, const char* name, Operation fn) { return reg_->operation(reg_->registry, extension, name, &operationThunk, keep(fn)); }
    OoStatus point(const char* extension, const char* name, const json& schema = json::object())
    {
        const std::string s = schema.dump();
        return reg_->point(reg_->registry, extension, name, s.c_str());
    }
    OoStatus editor(const char* extension, const char* what, const json& description)
    {
        const std::string s = description.dump();
        return reg_->editor(reg_->registry, extension, what, s.c_str());
    }

    uint32_t granted() const { return host_->granted; }
    void diagnostic(OoLevel level, const std::string& message) const { host_->diagnostic(host_->host, level, message.c_str()); }
    // another extension's version, when the runtime supports it
    std::optional<std::string> peer(const char* extension) const
    {
        std::optional<std::string> out;
        read([&](OoBuffer* b) { return host_->peer(host_->host, extension, b); }, [&](std::string s) { out = std::move(s); });
        return out;
    }
    // a point of this plugin's own: each contribution's answer to the input
    std::vector<json> contributions(const char* point, const json& input) const
    {
        std::vector<json> out;
        const std::string in = input.dump();
        const size_t n = points_->count(points_->points, point);
        for (size_t i = 0; i < n; ++i)
            read([&](OoBuffer* b) { return points_->call(points_->points, point, i, in.c_str(), b); },
                 [&](std::string s) {
                     json j = json::parse(s, nullptr, false);
                     if (!j.is_discarded()) out.push_back(std::move(j));
                 });
        return out;
    }

private:
    // a host call that writes into a buffer of ours: its text, when it went well
    template <class Call_, class Use> void read(Call_ call, Use use) const
    {
        OoBuffer* b = host_->buffer_new(host_->host);
        if (call(b) == OO_OK) {
            size_t n = 0;
            const char* d = host_->buffer_data(host_->host, b, &n);
            if (d) use(std::string(d, n));
        }
        host_->buffer_free(host_->host, b);
    }
    struct Held {
        const OoHost* host;
        Layer layer;
        Call call;
        Operation operation;
    };
    template <class Fn> void* keep(Fn fn)
    {
        Held h{ host_, {}, {}, {} };
        if constexpr (std::is_same_v<Fn, Layer>) h.layer = std::move(fn);
        else if constexpr (std::is_same_v<Fn, Call>) h.call = std::move(fn);
        else h.operation = std::move(fn);
        held_.push_back(std::move(h));
        return &held_.back();
    }
    template <class F> static OoStatus answer(void* self, OoBuffer* out, F f)
    {
        const Held& h = *static_cast<const Held*>(self);
        try {
            const Answer a = f(h);
            if (!a) return OO_ERROR;
            const std::string s = a->dump();
            h.host->buffer_set(h.host->host, out, s.c_str(), s.size());
            return OO_OK;
        } catch (...) {
            return OO_ERROR;
        }
    }
    static OoStatus layerThunk(void* self, const char* layer, float w, float h, const char* state, OoBuffer* out)
    {
        return answer(self, out, [&](const Held& x) { return x.layer(json::parse(layer), w, h, json::parse(state)); });
    }
    static OoStatus callThunk(void* self, const char* in, OoBuffer* out)
    {
        return answer(self, out, [&](const Held& x) { return x.call(json::parse(in)); });
    }
    static OoStatus operationThunk(void* self, const char* inputs, const char* params, OoBuffer* out)
    {
        return answer(self, out, [&](const Held& x) { return x.operation(json::parse(inputs), json::parse(params)); });
    }

    const OoHost* host_;
    const OoRegistry* reg_;
    const OoPoints* points_;
    std::deque<Held> held_;   // (a deque: what the host holds pointers to never moves)
};

}
