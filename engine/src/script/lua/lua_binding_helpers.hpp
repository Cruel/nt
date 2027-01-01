#pragma once

#include "script/lua/script_runtime_internal.hpp"

#include <sol/sol.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace noveltea::script::detail {

// `shape` tells an empty table in an Array field from an empty object. It validates nothing else.
[[nodiscard]] core::Result<core::PersistableValue, core::Diagnostics>
persistable_value_at(lua_State* state, int index, const core::LayoutStateShape* shape = nullptr);

using ObjectResult = std::tuple<sol::object, sol::object>;
using MutationResult = std::tuple<bool, sol::object>;

[[nodiscard]] inline sol::object nil(sol::state_view lua)
{
    return sol::make_object(lua, sol::lua_nil);
}

[[nodiscard]] inline core::Diagnostics invalid_argument(std::string code, std::string message)
{
    return core::Diagnostics{
        core::Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

[[nodiscard]] inline core::Diagnostics capabilities_unavailable()
{
    return {
        core::Diagnostic{.code = "runtime.script_api_unavailable",
                         .message = "The runtime script API is not attached to a live session"}};
}

[[nodiscard]] inline std::string
diagnostic_message(const core::Diagnostics& diagnostics,
                   std::string_view fallback = "typed runtime operation failed")
{
    return diagnostics.empty() ? std::string(fallback) : diagnostics.front().message;
}

[[nodiscard]] inline ObjectResult
failure(sol::state_view lua, const core::Diagnostics& diagnostics,
        std::string_view fallback = "typed runtime operation failed")
{
    return {nil(lua), sol::make_object(lua, diagnostic_message(diagnostics, fallback))};
}

[[nodiscard]] inline MutationResult
mutation(sol::state_view lua, const core::Result<void, core::Diagnostics>& result,
         std::string_view fallback = "typed runtime operation failed")
{
    return result ? MutationResult{true, nil(lua)}
                  : MutationResult{
                        false, sol::make_object(lua, diagnostic_message(result.error(), fallback))};
}

template<class Id> [[nodiscard]] core::Result<Id, core::Diagnostics> parse_id(std::string value)
{
    return Id::create(std::move(value));
}

template<class T>
[[nodiscard]] sol::optional<T> table_option(const sol::table& table, std::string_view key)
{
    return table.raw_get<sol::optional<T>>(std::string{key});
}

template<class Fn>
[[nodiscard]] auto with_capabilities(const LuaRuntimeBindingState* binding, Fn&& fn)
{
    using Result = decltype(fn(*binding->capabilities));
    if (binding == nullptr || !binding->capabilities) {
        if (binding && binding->static_initialization && binding->static_failure.empty())
            binding->static_failure =
                "Static Layout initialization: runtime capability unavailable";
        return Result::failure(capabilities_unavailable());
    }
    auto result = fn(*binding->capabilities);
    if (!result && binding->preview_rejection)
        binding->preview_rejection(result.error());
    if (!result && binding->static_initialization && binding->static_failure.empty())
        binding->static_failure =
            "Static Layout initialization: " + diagnostic_message(result.error());
    return result;
}

[[nodiscard]] inline core::Result<core::RuntimeValue, core::Diagnostics>
parse_lua_runtime_value(const sol::object& object, bool allow_message_ref, std::string error_code,
                        std::string error_message)
{
    using Result = core::Result<core::RuntimeValue, core::Diagnostics>;
    if (!object.valid() || object == sol::lua_nil)
        return Result::success(core::RuntimeValue{std::monostate{}});
    switch (object.get_type()) {
    case sol::type::boolean:
        return Result::success(core::RuntimeValue{object.as<bool>()});
    case sol::type::number:
        if (object.is<std::int64_t>())
            return Result::success(core::RuntimeValue{object.as<std::int64_t>()});
        if (const double value = object.as<double>(); std::isfinite(value))
            return Result::success(core::RuntimeValue{value});
        break;
    case sol::type::string:
        return Result::success(core::RuntimeValue{object.as<std::string>()});
    case sol::type::userdata:
        if (allow_message_ref && object.is<RuntimeMessageReference>())
            return Result::success(core::RuntimeValue{object.as<RuntimeMessageReference>().value});
        break;
    default:
        break;
    }
    return Result::failure(invalid_argument(std::move(error_code), std::move(error_message)));
}

} // namespace noveltea::script::detail
