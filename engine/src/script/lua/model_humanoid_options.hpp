#pragma once
#include "noveltea/core/model_humanoid_intent.hpp"
#include <lua.hpp>
#include <algorithm>
#include <array>
#include <type_traits>
#include <utility>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <string_view>
#include <vector>

namespace noveltea::script::detail {

namespace humanoid_options {
struct StackGuard {
    lua_State* lua;
    int top;
    explicit StackGuard(lua_State* state) : lua(state), top(lua_gettop(state)) {}
    ~StackGuard() { lua_settop(lua, top); }
};
inline std::optional<std::string_view> text(lua_State* lua, int index)
{
    if (lua_type(lua, index) != LUA_TSTRING)
        return std::nullopt;
    std::size_t size{};
    const auto* value = lua_tolstring(lua, index, &size);
    return std::string_view(value, size);
}
inline void field(lua_State* lua, int index, const char* name)
{
    index = lua_absindex(lua, index);
    lua_pushstring(lua, name);
    lua_rawget(lua, index);
}
inline bool fields(lua_State* lua, int index, std::initializer_list<std::string_view> allowed)
{
    if (!lua_istable(lua, index))
        return false;
    StackGuard guard(lua);
    index = lua_absindex(lua, index);
    lua_pushnil(lua);
    while (lua_next(lua, index)) {
        const auto key = text(lua, -2);
        if (!key || std::ranges::find(allowed, *key) == allowed.end())
            return false;
        lua_pop(lua, 1);
    }
    return true;
}
inline std::optional<std::size_t> array(lua_State* lua, int index, std::size_t min, std::size_t max)
{
    if (!lua_istable(lua, index))
        return std::nullopt;
    index = lua_absindex(lua, index);
    const auto size = lua_rawlen(lua, index);
    if (size < min || size > max)
        return std::nullopt;
    StackGuard guard(lua);
    std::size_t count = 0;
    lua_pushnil(lua);
    while (lua_next(lua, index)) {
        if (!lua_isinteger(lua, -2) || lua_tointeger(lua, -2) < 1 ||
            static_cast<std::size_t>(lua_tointeger(lua, -2)) > size)
            return std::nullopt;
        ++count;
        lua_pop(lua, 1);
    }
    return count == size ? std::optional{size} : std::nullopt;
}
inline std::optional<float> number(lua_State* lua, int index)
{
    if (lua_type(lua, index) != LUA_TNUMBER)
        return std::nullopt;
    const double value = lua_tonumber(lua, index);
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
        return std::nullopt;
    return static_cast<float>(value);
}
inline std::optional<std::uint32_t> integer(lua_State* lua, int index, std::uint32_t max)
{
    if (!lua_isinteger(lua, index) || lua_tointeger(lua, index) < 0 ||
        static_cast<std::uint64_t>(lua_tointeger(lua, index)) > max)
        return std::nullopt;
    return static_cast<std::uint32_t>(lua_tointeger(lua, index));
}
inline std::optional<Vec3> vector(lua_State* lua, int index)
{
    if (!array(lua, index, 3, 3))
        return std::nullopt;
    StackGuard guard(lua);
    index = lua_absindex(lua, index);
    std::array<float, 3> values{};
    for (int i = 0; i < 3; ++i) {
        lua_rawgeti(lua, index, i + 1);
        const auto value = number(lua, -1);
        if (!value)
            return std::nullopt;
        values[i] = *value;
        lua_pop(lua, 1);
    }
    return Vec3{values[0], values[1], values[2]};
}
inline std::optional<core::StageNodePath> path(lua_State* lua, int index)
{
    auto size = array(lua, index, 1, 128);
    if (!size)
        return std::nullopt;
    StackGuard guard(lua);
    index = lua_absindex(lua, index);
    core::StageNodePath result;
    for (std::size_t i = 1; i <= *size; ++i) {
        lua_rawgeti(lua, index, static_cast<lua_Integer>(i));
        const auto name = text(lua, -1);
        if (!name)
            return std::nullopt;
        auto id = core::StageNodeId::create(std::string(*name));
        if (!id)
            return std::nullopt;
        result.push_back(std::move(id).value());
        lua_pop(lua, 1);
    }
    return result;
}
inline std::optional<core::StageNodeAddress> address(lua_State* lua, int index)
{
    if (!fields(lua, index, {"terminal", "composition_instances"}))
        return std::nullopt;
    StackGuard guard(lua);
    index = lua_absindex(lua, index);
    field(lua, index, "terminal");
    auto terminal = path(lua, -1);
    if (!terminal)
        return std::nullopt;
    lua_pop(lua, 1);
    core::StageNodeAddress result{{}, std::move(*terminal)};
    field(lua, index, "composition_instances");
    if (!lua_isnil(lua, -1)) {
        auto count = array(lua, -1, 0, 16);
        if (!count)
            return std::nullopt;
        const auto list = lua_absindex(lua, -1);
        for (std::size_t i = 1; i <= *count; ++i) {
            lua_rawgeti(lua, list, static_cast<lua_Integer>(i));
            auto instance = path(lua, -1);
            if (!instance)
                return std::nullopt;
            result.composition_instances.push_back(std::move(*instance));
            lua_pop(lua, 1);
        }
    }
    return result;
}
inline std::optional<core::ModelGazeIntent> gaze(lua_State* lua, int index, bool pointer,
                                                 bool damping = true)
{
    if (!lua_istable(lua, index))
        return std::nullopt;
    StackGuard guard(lua);
    index = lua_absindex(lua, index);
    field(lua, index, "kind");
    const auto kind = text(lua, -1);
    if (!kind)
        return std::nullopt;
    core::ModelGazeIntent result;
    if (*kind == "none" || *kind == "activeCamera" || (*kind == "pointer" && pointer)) {
        if (!fields(lua, index,
                    {"kind", "smooth_ms", "head_weight", "neck_weight", "chest_weight",
                     "eye_offset_deg"}))
            return std::nullopt;
        if (*kind == "activeCamera")
            result.target = core::ModelGazeActiveCamera{};
        else if (*kind == "pointer")
            result.target = core::ModelGazePointer{};
    } else if (*kind == "worldPoint") {
        if (!fields(lua, index,
                    {"kind", "position", "smooth_ms", "head_weight", "neck_weight", "chest_weight",
                     "eye_offset_deg"}))
            return std::nullopt;
        field(lua, index, "position");
        auto point = vector(lua, -1);
        if (!point)
            return std::nullopt;
        result.target = core::ModelWorldPointTarget{*point};
    } else if (*kind == "stageNode" || *kind == "anchor") {
        std::optional<Vec3> offset;
        field(lua, index, "offset");
        if (!lua_isnil(lua, -1)) {
            offset = vector(lua, -1);
            if (!offset)
                return std::nullopt;
        }
        if (*kind == "stageNode") {
            if (!fields(lua, index,
                        {"kind", "address", "offset", "smooth_ms", "head_weight", "neck_weight",
                         "chest_weight", "eye_offset_deg"}))
                return std::nullopt;
            field(lua, index, "address");
            auto target = address(lua, -1);
            if (!target)
                return std::nullopt;
            result.target = core::ModelStageNodeTarget{std::move(*target), offset};
        } else {
            if (!fields(lua, index,
                        {"kind", "anchor", "offset", "smooth_ms", "head_weight", "neck_weight",
                         "chest_weight", "eye_offset_deg"}))
                return std::nullopt;
            field(lua, index, "anchor");
            auto name = text(lua, -1);
            if (!name)
                return std::nullopt;
            auto id = core::RoomAnchorId::create(std::string(*name));
            if (!id)
                return std::nullopt;
            result.target = core::ModelAnchorTarget{std::move(id).value(), offset};
        }
    } else
        return std::nullopt;
    field(lua, index, "smooth_ms");
    if (!lua_isnil(lua, -1)) {
        result.smooth_ms = integer(lua, -1, UINT32_MAX);
        if (!damping || !result.smooth_ms)
            return std::nullopt;
    }
    lua_pop(lua, 1);
    for (const auto& [name, dest] : {std::pair{"head_weight", &result.head_weight},
                                     {"neck_weight", &result.neck_weight},
                                     {"chest_weight", &result.chest_weight}}) {
        field(lua, index, name);
        if (!lua_isnil(lua, -1)) {
            const auto value = number(lua, -1);
            if (!damping || !value || *value < 0.0f || *value > 1.0f)
                return std::nullopt;
            *dest = *value;
        }
        lua_pop(lua, 1);
    }
    field(lua, index, "eye_offset_deg");
    if (!lua_isnil(lua, -1)) {
        if (!damping || !fields(lua, -1, {"yaw", "pitch"}))
            return std::nullopt;
        const auto offset_idx = lua_absindex(lua, -1);
        field(lua, offset_idx, "yaw");
        const auto yaw = number(lua, -1);
        lua_pop(lua, 1);
        field(lua, offset_idx, "pitch");
        const auto pitch = number(lua, -1);
        lua_pop(lua, 1);
        if (!yaw || !pitch || *yaw < -core::model_gaze_eye_offset_limit_deg ||
            *yaw > core::model_gaze_eye_offset_limit_deg ||
            *pitch < -core::model_gaze_eye_offset_limit_deg ||
            *pitch > core::model_gaze_eye_offset_limit_deg)
            return std::nullopt;
        result.eye_offset_deg = core::ModelGazeEyeOffset{*yaw, *pitch};
    }
    return result;
}
inline std::optional<core::ModelIkIntent> ik(lua_State* lua, int index)
{
    if (!fields(lua, index,
                {"binding", "target", "pole_vector", "weight", "twist_angle_deg", "soften",
                 "smooth_ms"}))
        return std::nullopt;
    StackGuard guard(lua);
    index = lua_absindex(lua, index);
    core::ModelIkIntent result;
    field(lua, index, "binding");
    if (!lua_istable(lua, -1))
        return std::nullopt;
    const auto binding = lua_absindex(lua, -1);
    field(lua, binding, "limb");
    if (!lua_isnil(lua, -1)) {
        if (!fields(lua, binding, {"limb"}))
            return std::nullopt;
        const auto limb = text(lua, -1);
        using Limb = core::ModelHumanoidLimb;
        if (limb == "leftArm")
            result.chain.binding = Limb::LeftArm;
        else if (limb == "rightArm")
            result.chain.binding = Limb::RightArm;
        else if (limb == "leftLeg")
            result.chain.binding = Limb::LeftLeg;
        else if (limb == "rightLeg")
            result.chain.binding = Limb::RightLeg;
        else
            return std::nullopt;
    } else {
        if (!fields(lua, binding, {"start", "mid", "end"}))
            return std::nullopt;
        const auto read = [&](const char* name) {
            field(lua, binding, name);
            const auto value = integer(lua, -1, 1023);
            lua_pop(lua, 1);
            return value;
        };
        auto a = read("start"), b = read("mid"), c = read("end");
        if (!a || !b || !c)
            return std::nullopt;
        result.chain.binding = core::ModelIkNodes{*a, *b, *c};
    }
    field(lua, index, "target");
    auto target = gaze(lua, -1, false, false);
    if (!target || !std::visit(
                       [&](const auto& item) {
                           using T = std::decay_t<decltype(item)>;
                           if constexpr (std::is_same_v<T, core::ModelWorldPointTarget> ||
                                         std::is_same_v<T, core::ModelStageNodeTarget> ||
                                         std::is_same_v<T, core::ModelAnchorTarget>) {
                               result.chain.target = item;
                               return true;
                           }
                           return false;
                       },
                       target->target))
        return std::nullopt;
    field(lua, index, "pole_vector");
    if (!lua_isnil(lua, -1)) {
        result.chain.pole = vector(lua, -1);
        if (!result.chain.pole)
            return std::nullopt;
    }
    for (const auto& [name, dest] : {std::pair{"weight", &result.chain.weight},
                                     {"twist_angle_deg", &result.chain.twist_angle_deg},
                                     {"soften", &result.chain.soften}}) {
        field(lua, index, name);
        if (!lua_isnil(lua, -1)) {
            auto value = number(lua, -1);
            if (!value)
                return std::nullopt;
            *dest = *value;
        }
        lua_pop(lua, 1);
    }
    field(lua, index, "smooth_ms");
    if (!lua_isnil(lua, -1)) {
        result.smooth_ms = integer(lua, -1, UINT32_MAX);
        if (!result.smooth_ms)
            return std::nullopt;
    }
    return result;
}
inline std::optional<std::vector<core::ModelIkIntent>> ik_list(lua_State* lua, int index)
{
    auto count = array(lua, index, 1, core::model_ik_chain_limit);
    if (!count)
        return std::nullopt;
    StackGuard guard(lua);
    index = lua_absindex(lua, index);
    std::vector<core::ModelIkIntent> result;
    for (std::size_t i = 1; i <= *count; ++i) {
        lua_rawgeti(lua, index, static_cast<lua_Integer>(i));
        auto intent = ik(lua, -1);
        if (!intent)
            return std::nullopt;
        result.push_back(std::move(*intent));
        lua_pop(lua, 1);
    }
    return result;
}
} // namespace humanoid_options
} // namespace noveltea::script::detail
