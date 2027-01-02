#include "bind_stage_controller.hpp"
#include "audio_spatial_options.hpp"
#include "lua_binding_helpers.hpp"
#include "model_humanoid_options.hpp"

#include "noveltea/core/feature_contract_graph.hpp"
#include "noveltea/core/message_realization.hpp"
#include "noveltea/core/stage_node_key.hpp"

#include <lua.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <new>
#include <utility>

namespace noveltea::script {
namespace {

void merge_transform(core::TransformOverride& target, const core::TransformOverride& source)
{
    if (source.position)
        target.position = source.position;
    if (source.rotation)
        target.rotation = source.rotation;
    if (source.scale)
        target.scale = source.scale;
    if (source.pivot)
        target.pivot = source.pivot;
    if (source.billboard)
        target.billboard = source.billboard;
}

const core::MountedStageNode* find_node(const core::StageSnapshot& snapshot,
                                        core::StageOccurrenceId id)
{
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (node.occurrence == id)
                return &node;
    return nullptr;
}

template<class T> const T* attachment(const core::MountedStageNode* node)
{
    if (node)
        for (const auto& item : node->attachments)
            if (const auto* value = std::get_if<T>(&item))
                return value;
    return nullptr;
}

const core::compiled::MaterialApplication* material_application(const core::MountedStageNode* node)
{
    if (!node)
        return nullptr;
    if (const auto* surface = attachment<core::LayoutSurface>(node); surface && surface->material)
        return &*surface->material;
    const auto* visual = attachment<core::Visual>(node);
    const auto* mesh = attachment<core::Mesh>(node);
    if (node->flatten_material && visual && visual->material)
        return nullptr; // Ambiguous application on a single Node.
    if (node->flatten_material)
        return &*node->flatten_material;
    if (visual && visual->material)
        return &*visual->material;
    if (mesh && mesh->material)
        return &*mesh->material;
    return nullptr;
}

bool unit_value(double value) { return std::isfinite(value) && value >= 0 && value <= 1; }

bool valid_text_utf8(std::string_view value)
{
    for (std::size_t i = 0; i < value.size();) {
        const auto lead = static_cast<unsigned char>(value[i++]);
        if (lead < 0x80) {
            if (lead == 0)
                return false;
            continue;
        }
        const unsigned count = lead >= 0xc2 && lead <= 0xdf   ? 1
                               : lead >= 0xe0 && lead <= 0xef ? 2
                               : lead >= 0xf0 && lead <= 0xf4 ? 3
                                                              : 0;
        if (!count || count > value.size() - i)
            return false;
        unsigned code = lead & (0x7fU >> (count + 1));
        for (unsigned j = 0; j < count; ++j) {
            const auto next = static_cast<unsigned char>(value[i++]);
            if ((next & 0xc0U) != 0x80U)
                return false;
            code = (code << 6U) | (next & 0x3fU);
        }
        if ((count == 1 && code < 0x80) || (count == 2 && code < 0x800) ||
            (count == 3 && code < 0x10000) || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
            return false;
    }
    return true;
}

constexpr const char* context_type = "noveltea.stage-controller.context";
constexpr const char* node_type = "noveltea.stage-controller.node";
constexpr const char* collider_identity_type = "noveltea.stage-controller.collider-identity";
constexpr const char* model_node_type = "noveltea.stage-controller.model-node";
struct ContextHandle {
    std::shared_ptr<StageControllerContext> context;
};
struct NodeHandle {
    std::shared_ptr<StageControllerContext> context;
    core::StageOccurrenceId id;
};
// Carries no context, so it never grants access and stays comparable after its Node is gone.
struct ColliderIdentity {
    core::StageColliderKey key;
};
struct ModelNodeHandle {
    std::shared_ptr<StageControllerContext> context;
    core::StageOccurrenceId id;
    std::uint32_t index;
};

template<class T> int destroy(lua_State* state)
{
    static_cast<T*>(lua_touserdata(state, 1))->~T();
    return 0;
}

int rejected(lua_State* state, const char* message)
{
    lua_pushnil(state);
    lua_pushstring(state, message);
    return 2;
}

int push_node(lua_State* state, const ContextHandle& context, const core::MountedStageNode* node)
{
    if (!node)
        return rejected(state, "spatial.stale_or_outside_controller_subtree");
    new (lua_newuserdatauv(state, sizeof(NodeHandle), 0))
        NodeHandle{context.context, node->occurrence};
    luaL_setmetatable(state, node_type);
    return 1;
}

int root(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    return handle ? push_node(state, *handle, handle->context->resolve(handle->context->owner()))
                  : rejected(state, "spatial.invalid_controller_context");
}

int node(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    std::size_t size = 0;
    const auto* path = lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    return handle && path ? push_node(state, *handle, handle->context->node({path, size}))
                          : rejected(state, "spatial.invalid_controller_path");
}

int pointer_target(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    return handle ? push_node(state, *handle, handle->context->pointer_target())
                  : rejected(state, "spatial.invalid_controller_context");
}

void push_vec(lua_State* state, Vec3 value)
{
    lua_createtable(state, 0, 3);
    lua_pushnumber(state, value.x);
    lua_setfield(state, -2, "x");
    lua_pushnumber(state, value.y);
    lua_setfield(state, -2, "y");
    lua_pushnumber(state, value.z);
    lua_setfield(state, -2, "z");
}

void push_quaternion(lua_State* state, const core::Quaternion& value)
{
    push_vec(state, {value.x, value.y, value.z});
    lua_pushnumber(state, value.w);
    lua_setfield(state, -2, "w");
}

void push_matrix(lua_State* state, const core::Mat4& matrix)
{
    lua_createtable(state, 16, 0);
    for (std::size_t i = 0; i < matrix.size(); ++i) {
        lua_pushnumber(state, matrix[i]);
        lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
    }
}

std::optional<float> number(lua_State* state, int index)
{
    if (lua_type(state, index) != LUA_TNUMBER)
        return std::nullopt;
    int valid = 0;
    const auto value = static_cast<float>(lua_tonumberx(state, index, &valid));
    if (!valid || !std::isfinite(value))
        return std::nullopt;
    return value;
}

std::optional<Vec3> vector_arg(lua_State* state)
{
    if (lua_istable(state, 2)) {
        // Raw reads avoid invoking an arbitrary metatable while C++ owns state.
        lua_pushliteral(state, "x");
        lua_rawget(state, 2);
        lua_pushliteral(state, "y");
        lua_rawget(state, 2);
        lua_pushliteral(state, "z");
        lua_rawget(state, 2);
        const auto x = number(state, -3), y = number(state, -2), z = number(state, -1);
        lua_pop(state, 3);
        if (x && y && z)
            return Vec3{*x, *y, *z};
    } else {
        const auto x = number(state, 2), y = number(state, 3), z = number(state, 4);
        if (x && y && z)
            return Vec3{*x, *y, *z};
    }
    return std::nullopt;
}

NodeHandle* node_handle(lua_State* state)
{
    return static_cast<NodeHandle*>(luaL_testudata(state, 1, node_type));
}

ModelNodeHandle* model_node_handle(lua_State* state)
{
    return static_cast<ModelNodeHandle*>(luaL_testudata(state, 1, model_node_type));
}

int model_node(lua_State* state)
{
    const auto* handle = node_handle(state);
    std::size_t size = 0;
    const auto* name = lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    std::optional<std::uint32_t> index;
    if (handle && name)
        index = handle->context->model_node(handle->id, {name, size});
    else if (handle && lua_isinteger(state, 2) && lua_tointeger(state, 2) >= 0 &&
             lua_tointeger(state, 2) < core::model_limits::asset_nodes) {
        const auto candidate = static_cast<std::uint32_t>(lua_tointeger(state, 2));
        if (handle->context->model_pose(handle->id, candidate))
            index = candidate;
    }
    if (!index)
        return rejected(state, "model.invalid_controller_node");
    new (lua_newuserdatauv(state, sizeof(ModelNodeHandle), 0))
        ModelNodeHandle{handle->context, handle->id, *index};
    luaL_setmetatable(state, model_node_type);
    return 1;
}

template<core::Mat4 core::PreparedModelNodePose::*Field> int model_matrix(lua_State* state)
{
    const auto* handle = model_node_handle(state);
    const auto pose =
        handle ? handle->context->model_pose(handle->id, handle->index) : std::nullopt;
    if (!pose)
        return rejected(state, "model.stale_controller_node");
    push_matrix(state, (*pose).*Field);
    return 1;
}

template<std::optional<Vec3> core::TransformOverride::*Field>
int model_write_vector(lua_State* state)
{
    const auto* handle = model_node_handle(state);
    const auto value = vector_arg(state);
    core::TransformOverride transform;
    transform.*Field = value;
    if (!handle || !value ||
        !handle->context->write_model_node(handle->id, handle->index, transform))
        return rejected(state, "model.invalid_controller_transform");
    lua_pushboolean(state, true);
    return 1;
}

int model_set_rotation(lua_State* state)
{
    const auto* handle = model_node_handle(state);
    const auto value = vector_arg(state);
    std::optional<float> w;
    if (lua_istable(state, 2)) {
        lua_pushliteral(state, "w");
        lua_rawget(state, 2);
        w = number(state, -1);
        lua_pop(state, 1);
    } else
        w = number(state, 5);
    if (!handle || !value || !w)
        return rejected(state, "model.invalid_controller_transform");
    core::TransformOverride transform;
    transform.rotation = core::Quaternion{value->x, value->y, value->z, *w};
    if (!handle->context->write_model_node(handle->id, handle->index, transform))
        return rejected(state, "model.invalid_controller_transform");
    lua_pushboolean(state, true);
    return 1;
}

int model_commit_transform(lua_State* state)
{
    const auto* handle = model_node_handle(state);
    if (!handle || !handle->context->commit_model_node(handle->id, handle->index))
        return rejected(state, "model.controller_commit_denied");
    lua_pushboolean(state, true);
    return 1;
}

template<bool Morph> int model_read_override(lua_State* state)
{
    const auto* handle = node_handle(state);
    std::size_t size = 0;
    const auto* key = lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    if (!handle || !key)
        return rejected(state, "model.invalid_controller_key");
    if constexpr (Morph) {
        const auto value = handle->context->morph_weight(handle->id, {key, size});
        if (!value)
            return rejected(state, "model.invalid_controller_morph");
        lua_pushnumber(state, *value);
    } else {
        const auto value = handle->context->node_visibility(handle->id, {key, size});
        if (!value)
            return rejected(state, "model.invalid_controller_node");
        lua_pushboolean(state, *value);
    }
    return 1;
}

template<bool Morph, bool Durable> int model_write_override(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto* target = handle ? handle->context->resolve(handle->id) : nullptr;
    std::size_t size = 0;
    const auto* key = lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    const auto reject = [&] {
        lua_pushboolean(state, false);
        lua_pushstring(state, Durable ? "model.controller_commit_denied"
                                      : "model.invalid_controller_override");
        return 2;
    };
    if (!target || !key || !size)
        return reject();
    using Action = core::compiled::ModelPlaybackAction;
    core::compiled::ModelPlaybackCommand command{
        .target = {target->key.mount.slot, target->key.address}};
    if constexpr (Morph) {
        if (lua_type(state, 3) != LUA_TNUMBER)
            return reject();
        const double value = lua_tonumber(state, 3);
        if (!std::isfinite(value) || value < -4.0 || value > 4.0)
            return reject();
        command.action = Action::SetMorphWeight;
        command.morph_target = std::string(key, size);
        command.morph_weight = value;
    } else {
        if (!lua_isboolean(state, 3))
            return reject();
        command.action = Action::SetNodeVisibility;
        command.node = std::string(key, size);
        command.visible = lua_toboolean(state, 3) != 0;
    }
    const bool accepted =
        Durable ? handle->context->commit_model_command(handle->id, std::move(command))
                : handle->context->disposable_model_command(handle->id, std::move(command));
    if (!accepted)
        return reject();
    lua_pushboolean(state, true);
    return 1;
}

template<bool Durable> int model_clip_command(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto* target = handle ? handle->context->resolve(handle->id) : nullptr;
    if (!target || !lua_istable(state, 2))
        return rejected(state, "model.invalid_controller_command");
    core::compiled::ModelPlaybackCommand command{
        .target = {target->key.mount.slot, target->key.address}};
    using Action = core::compiled::ModelPlaybackAction;
    std::optional<Action> action;
    const auto string = [&](int index) -> std::optional<std::string_view> {
        std::size_t size = 0;
        const auto* value =
            lua_type(state, index) == LUA_TSTRING ? lua_tolstring(state, index, &size) : nullptr;
        return value ? std::optional{std::string_view(value, size)} : std::nullopt;
    };
    lua_pushnil(state);
    while (lua_next(state, 2) != 0) {
        const auto key = string(-2);
        const auto value = string(-1);
        bool valid = true;
        if (key == "action") {
            if (value == "play")
                action = Action::Play;
            else if (value == "pause")
                action = Action::Pause;
            else if (value == "resume")
                action = Action::Resume;
            else if (value == "seek")
                action = Action::Seek;
            else if (value == "stop")
                action = Action::Stop;
            else if (value == "set-layer")
                action = Action::SetLayer;
            else if (value == "set-node-visibility")
                action = Action::SetNodeVisibility;
            else if (value == "clear-node-visibility")
                action = Action::ClearNodeVisibility;
            else if (value == "set-morph-weight")
                action = Action::SetMorphWeight;
            else if (value == "clear-morph-weight")
                action = Action::ClearMorphWeight;
            else if (value == "set-gaze")
                action = Action::SetGaze;
            else if (value == "clear-gaze")
                action = Action::ClearGaze;
            else if (value == "set-ik")
                action = Action::SetIk;
            else if (value == "clear-ik")
                action = Action::ClearIk;
            else if (value == "set-expression")
                action = Action::SetExpression;
            else
                valid = false;
        } else if (key == "clip" || key == "node") {
            auto& selector = key == "clip" ? command.clip : command.node;
            const auto limit =
                key == "clip" ? core::model_limits::clips : core::model_limits::asset_nodes;
            if (value && !value->empty())
                selector = std::string(*value);
            else if (lua_isinteger(state, -1) && lua_tointeger(state, -1) >= 0 &&
                     lua_tointeger(state, -1) < limit)
                selector = static_cast<std::uint32_t>(lua_tointeger(state, -1));
            else
                valid = false;
        } else if (key == "gaze") {
            command.gaze = detail::humanoid_options::gaze(state, -1, !Durable);
            valid = command.gaze.has_value();
        } else if (key == "ik") {
            command.ik = detail::humanoid_options::ik_list(state, -1);
            valid = command.ik.has_value();
        } else if (key == "expression") {
            if (value && !value->empty())
                command.expression = std::string(*value);
            else
                valid = false;
        } else if (key == "expression_weight") {
            const auto weight = detail::humanoid_options::number(state, -1);
            if (weight && *weight >= 0 && *weight <= 1)
                command.expression_weight = *weight;
            else
                valid = false;
        } else if (key == "clip_asset") {
            if (!value)
                valid = false;
            else {
                auto id = core::AssetId::create(std::string(*value));
                if (!id)
                    valid = false;
                else
                    command.clip_asset = std::move(id).value();
            }
        } else if (key == "fade_ms") {
            const auto duration = lua_tointeger(state, -1);
            if (!lua_isinteger(state, -1) || duration < 0 || duration > 10000)
                valid = false;
            else
                command.fade_ms = static_cast<std::uint32_t>(duration);
        } else if (key == "layer") {
            const auto layer = lua_tointeger(state, -1);
            if (!lua_isinteger(state, -1) || layer < 0 || layer >= core::model_layer_count)
                valid = false;
            else
                command.layer = static_cast<std::uint8_t>(layer);
        } else if (key == "mode") {
            if (value == "override")
                command.mode = core::ModelLayerMode::Override;
            else if (value == "additive")
                command.mode = core::ModelLayerMode::Additive;
            else
                valid = false;
        } else if (key == "weight" || key == "morph_weight") {
            const auto n = lua_tonumber(state, -1);
            if (lua_type(state, -1) != LUA_TNUMBER || !std::isfinite(n) ||
                (key == "weight" ? (n < 0 || n > 1) : (n < -4 || n > 4)))
                valid = false;
            else
                (key == "weight" ? command.weight : command.morph_weight) = n;
        } else if (key == "morph_target") {
            if (!value || value->empty())
                valid = false;
            else
                command.morph_target = std::string(*value);
        } else if (key == "visible") {
            if (!lua_isboolean(state, -1))
                valid = false;
            else
                command.visible = lua_toboolean(state, -1) != 0;
        } else if (key == "mask") {
            if (!lua_istable(state, -1)) {
                valid = false;
            } else {
                const auto length = lua_rawlen(state, -1);
                valid = length <= core::model_limits::scene_nodes;
                std::size_t count = 0;
                const auto table = lua_absindex(state, -1);
                lua_pushnil(state);
                while (lua_next(state, table) != 0) {
                    const auto index = lua_tointeger(state, -2);
                    const auto name = string(-1);
                    if (!lua_isinteger(state, -2) || index < 1 ||
                        static_cast<std::size_t>(index) > length || !name || name->empty())
                        valid = false;
                    ++count;
                    lua_pop(state, 1);
                }
                if (count != length)
                    valid = false;
                if (valid) {
                    command.mask.emplace();
                    for (std::size_t i = 1; i <= length; ++i) {
                        lua_rawgeti(state, table, static_cast<lua_Integer>(i));
                        command.mask->emplace_back(std::string(*string(-1)));
                        lua_pop(state, 1);
                    }
                }
            }
        } else if (key == "loop_mode") {
            if (value == "once")
                command.loop = core::MotionTrackLoop::Once;
            else if (value == "loop")
                command.loop = core::MotionTrackLoop::Loop;
            else if (value == "ping-pong")
                command.loop = core::MotionTrackLoop::PingPong;
            else
                valid = false;
        } else if (key == "clock") {
            if (value == "gameplay")
                command.clock = core::ModelClock::Gameplay;
            else if (value == "ambient")
                command.clock = core::ModelClock::Ambient;
            else
                valid = false;
        } else if (key == "rate" || key == "seconds") {
            const auto n = lua_tonumber(state, -1);
            if (lua_type(state, -1) != LUA_TNUMBER || !std::isfinite(n))
                valid = false;
            else if (key == "rate")
                command.rate = n;
            else
                command.seconds = n;
        } else if (key == "paused" || key == "replace") {
            if (!lua_isboolean(state, -1))
                valid = false;
            else if (key == "paused")
                command.paused = lua_toboolean(state, -1) != 0;
            else
                command.replace = lua_toboolean(state, -1) != 0;
        } else
            valid = false;
        if (!valid) {
            lua_pop(state, 2);
            return rejected(state, "model.invalid_controller_command");
        }
        lua_pop(state, 1);
    }
    if (!action)
        return rejected(state, "model.invalid_controller_command");
    command.action = *action;
    const bool accepted =
        Durable ? handle->context->commit_model_command(handle->id, std::move(command))
                : handle->context->disposable_model_command(handle->id, std::move(command));
    if (!accepted)
        return rejected(state, "model.controller_commit_denied");
    lua_pushboolean(state, true);
    return 1;
}

int set_model_wind(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle || lua_gettop(state) != 2)
        return rejected(state, "model.invalid_wind");
    std::optional<Vec3> wind;
    if (!lua_isnil(state, 2)) {
        wind = detail::humanoid_options::vector(state, 2);
        if (!wind)
            return rejected(state, "model.invalid_wind");
    }
    if (!handle->context->set_model_wind(handle->id, wind))
        return rejected(state, "model.invalid_wind");
    lua_pushboolean(state, true);
    return 1;
}

template<Vec3 core::Transform::*Field> int read_vector(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto transform = handle ? handle->context->transform(handle->id) : std::nullopt;
    if (!transform)
        return rejected(state, "spatial.stale_node");
    push_vec(state, (*transform).*Field);
    return 1;
}

template<std::optional<Vec3> core::TransformOverride::*Field> int write_vector(lua_State* state)
{
    auto* handle = node_handle(state);
    const auto value = vector_arg(state);
    core::TransformOverride transform;
    transform.*Field = value;
    if (!handle || !value || !handle->context->write(handle->id, transform))
        return rejected(state, "spatial.invalid_controller_transform");
    lua_pushboolean(state, true);
    return 1;
}

int rotation(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto transform = handle ? handle->context->transform(handle->id) : std::nullopt;
    if (!transform)
        return rejected(state, "spatial.stale_node");
    push_quaternion(state, transform->rotation);
    return 1;
}

int set_rotation(lua_State* state)
{
    auto* handle = node_handle(state);
    const auto value = vector_arg(state);
    if (!handle || !value)
        return rejected(state, "spatial.invalid_controller_rotation");
    core::TransformOverride transform;
    std::optional<float> w;
    if (lua_istable(state, 2)) {
        lua_pushliteral(state, "w");
        lua_rawget(state, 2);
        w = number(state, -1);
        const bool invalid = !lua_isnil(state, -1) && !w;
        lua_pop(state, 1);
        if (invalid)
            return rejected(state, "spatial.invalid_controller_rotation");
    } else {
        w = number(state, 5);
        if (!lua_isnoneornil(state, 5) && !w)
            return rejected(state, "spatial.invalid_controller_rotation");
    }
    transform.rotation =
        w ? core::Quaternion{value->x, value->y, value->z, *w} : core::euler_yxz_degrees(*value);
    if (!handle->context->write(handle->id, transform))
        return rejected(state, "spatial.invalid_controller_rotation");
    lua_pushboolean(state, true);
    return 1;
}

// A Canvas vector may omit z, which must then be zero.
std::optional<Vec3> query_vector(lua_State* state, int index, bool canvas)
{
    if (!lua_istable(state, index))
        return std::nullopt;
    std::array<std::optional<float>, 3> axes;
    bool missing_z = false;
    constexpr std::array names{"x", "y", "z"};
    for (std::size_t i = 0; i < axes.size(); ++i) {
        lua_pushstring(state, names[i]);
        lua_rawget(state, index);
        axes[i] = number(state, -1);
        missing_z = lua_isnil(state, -1);
        lua_pop(state, 1);
    }
    if (canvas && (missing_z || axes[2] == 0.f))
        axes[2] = 0.f;
    else if (canvas)
        return std::nullopt;
    return axes[0] && axes[1] && axes[2] ? std::optional{Vec3{*axes[0], *axes[1], *axes[2]}}
                                         : std::nullopt;
}

int world_position(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle || !handle->context->resolve(handle->id))
        return rejected(state, "spatial.stale_node");
    const auto transform = handle->context->transform(handle->id);
    const auto world = handle->context->world_matrix(handle->id);
    if (!transform || !world)
        return rejected(state, "spatial.invalid_world_transform");
    push_vec(state, core::transform_point(*world, transform->pivot));
    return 1;
}

int world_rotation(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle || !handle->context->resolve(handle->id))
        return rejected(state, "spatial.stale_node");
    const auto world = handle->context->world_matrix(handle->id);
    const auto pose = world ? core::camera_world_pose(*world) : std::nullopt;
    if (!pose)
        return rejected(state, "spatial.invalid_world_transform");
    push_quaternion(state, pose->rotation);
    return 1;
}

int world_matrix(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle || !handle->context->resolve(handle->id))
        return rejected(state, "spatial.stale_node");
    const auto world = handle->context->world_matrix(handle->id);
    if (!world)
        return rejected(state, "spatial.invalid_world_transform");
    push_matrix(state, *world);
    return 1;
}

template<bool ToWorld> int convert_point(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle || !handle->context->resolve(handle->id))
        return rejected(state, "spatial.stale_node");
    auto point = query_vector(state, 2, false);
    if (!point && handle->context->stage_space() == core::StageSpace::Canvas2D)
        point = query_vector(state, 2, true);
    if (!point)
        return rejected(state, "spatial.invalid_point");
    auto matrix = handle->context->world_matrix(handle->id);
    if (!ToWorld && matrix)
        matrix = core::inverse_affine(*matrix);
    if (!matrix)
        return rejected(state, "spatial.invalid_world_transform");
    const auto converted = core::transform_point(*matrix, *point);
    if (!std::isfinite(converted.x) || !std::isfinite(converted.y) || !std::isfinite(converted.z))
        return rejected(state, "spatial.invalid_point");
    push_vec(state, converted);
    return 1;
}

int look_at(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle || !handle->context->resolve(handle->id))
        return rejected(state, "spatial.stale_node");
    Vec3 up{0, 1, 0};
    if (!lua_isnoneornil(state, 3)) {
        const auto given = query_vector(state, 3, false);
        if (!given)
            return rejected(state, "spatial.invalid_look_at_up");
        up = *given;
    }
    const char* failure = "spatial.invalid_look_at_target";
    if (const auto* target = static_cast<NodeHandle*>(luaL_testudata(state, 2, node_type))) {
        if (target->context == handle->context)
            failure = handle->context->look_at(handle->id, target->id, up);
    } else if (const auto point = query_vector(state, 2, false)) {
        failure = handle->context->look_at(handle->id, *point, up);
    }
    if (failure)
        return rejected(state, failure);
    lua_pushboolean(state, true);
    return 1;
}

// Returns the one live userdata for this Collider, so it works as a Lua table key. Once Lua
// drops every reference the cache lets go, and nothing can tell a new userdata from the old one.
void push_collider_identity(lua_State* state, const core::StageColliderKey& key)
{
    static const char cache_key = 0;
    luaL_checkstack(state, 5, nullptr);
    if (lua_rawgetp(state, LUA_REGISTRYINDEX, &cache_key) != LUA_TTABLE) {
        lua_pop(state, 1);
        lua_newtable(state);
        lua_createtable(state, 0, 1);
        lua_pushliteral(state, "v");
        lua_setfield(state, -2, "__mode");
        lua_setmetatable(state, -2);
        lua_pushvalue(state, -1);
        lua_rawsetp(state, LUA_REGISTRYINDEX, &cache_key);
    }
    // Collider IDs never contain ':'.
    lua_pushfstring(state, "%s:%I", key.collider.text().c_str(),
                    static_cast<LUAI_UACINT>(key.occurrence.number()));
    lua_pushvalue(state, -1);
    if (lua_rawget(state, -3) != LUA_TUSERDATA) {
        lua_pop(state, 1);
        new (lua_newuserdatauv(state, sizeof(ColliderIdentity), 0)) ColliderIdentity{key};
        luaL_setmetatable(state, collider_identity_type);
        lua_pushvalue(state, -2);
        lua_pushvalue(state, -2);
        lua_rawset(state, -5);
    }
    lua_replace(state, -3);
    lua_pop(state, 1);
}

// The Collider named by argument 2, or null with the error code in `problem`.
const core::Collider* collider_arg(lua_State* state, const NodeHandle* handle, const char*& problem)
{
    problem = "spatial.stale_node";
    if (!handle || !handle->context->resolve(handle->id))
        return nullptr;
    problem = "spatial.unknown_collider";
    std::size_t size = 0;
    const auto* text = lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    return text ? handle->context->collider(handle->id, std::string_view{text, size}) : nullptr;
}

int collider_identity(lua_State* state)
{
    const auto* handle = node_handle(state);
    const char* problem = nullptr;
    const auto* collider = collider_arg(state, handle, problem);
    if (!collider)
        return rejected(state, problem);
    push_collider_identity(state, {handle->id, collider->id});
    return 1;
}

const char* collider_role_name(core::ColliderRole role)
{
    switch (role) {
    case core::ColliderRole::Solid:
        return "solid";
    case core::ColliderRole::Trigger:
        return "trigger";
    case core::ColliderRole::Containment:
        return "containment";
    }
    return "";
}

bool add_query_role(lua_State* state, int index, std::uint8_t& roles)
{
    if (lua_type(state, index) != LUA_TSTRING)
        return false;
    const std::string_view name = lua_tostring(state, index);
    for (const auto role :
         {core::ColliderRole::Solid, core::ColliderRole::Trigger, core::ColliderRole::Containment})
        if (name == collider_role_name(role)) {
            roles |= core::collider_role_bit(role);
            return true;
        }
    return false;
}

bool add_query_exclusion(lua_State* state, int index, std::vector<core::StageColliderKey>& excluded)
{
    const auto* identity =
        static_cast<ColliderIdentity*>(luaL_testudata(state, index, collider_identity_type));
    if (identity)
        excluded.push_back(identity->key);
    return identity != nullptr;
}

// Reads one value or a plain array of them.
template<class Add> bool one_or_many(lua_State* state, int index, const Add& add)
{
    if (!lua_istable(state, index))
        return add(index);
    const auto count = lua_rawlen(state, index);
    std::size_t visited = 0;
    lua_pushnil(state);
    while (lua_next(state, index)) {
        const bool valid = lua_isinteger(state, -2) && lua_tointeger(state, -2) >= 1 &&
                           static_cast<lua_Unsigned>(lua_tointeger(state, -2)) <= count &&
                           add(lua_gettop(state));
        if (!valid) {
            lua_pop(state, 2);
            return false;
        }
        lua_pop(state, 1);
        ++visited;
    }
    return visited == count;
}

std::optional<std::uint32_t> layer_mask(lua_State* state, int index)
{
    int integral = 0;
    const auto layers =
        lua_type(state, index) == LUA_TNUMBER ? lua_tointegerx(state, index, &integral) : 0;
    return integral && layers >= 0 && layers <= 0xffffffffLL
               ? std::optional{static_cast<std::uint32_t>(layers)}
               : std::nullopt;
}

int collider_enabled(lua_State* state)
{
    const auto* handle = node_handle(state);
    const char* problem = nullptr;
    const auto* collider = collider_arg(state, handle, problem);
    if (!collider)
        return rejected(state, problem);
    lua_pushboolean(state, *handle->context->collider_state(handle->id, *collider).enabled);
    return 1;
}

int set_collider_enabled(lua_State* state)
{
    const auto* handle = node_handle(state);
    const char* problem = nullptr;
    const auto* collider = collider_arg(state, handle, problem);
    if (!collider)
        return rejected(state, problem);
    if (!lua_isboolean(state, 3))
        return rejected(state, "spatial.invalid_collider_enabled");
    handle->context->override_collider(handle->id, *collider,
                                       {.enabled = lua_toboolean(state, 3) != 0});
    lua_pushboolean(state, true);
    return 1;
}

int collider_layers(lua_State* state)
{
    const auto* handle = node_handle(state);
    const char* problem = nullptr;
    const auto* collider = collider_arg(state, handle, problem);
    if (!collider)
        return rejected(state, problem);
    lua_pushinteger(state, *handle->context->collider_state(handle->id, *collider).layers);
    return 1;
}

int set_collider_layers(lua_State* state)
{
    const auto* handle = node_handle(state);
    const char* problem = nullptr;
    const auto* collider = collider_arg(state, handle, problem);
    if (!collider)
        return rejected(state, problem);
    const auto layers = layer_mask(state, 3);
    if (layers.value_or(0) == 0)
        return rejected(state, "spatial.invalid_collider_layers");
    handle->context->override_collider(handle->id, *collider, {.layers = layers});
    lua_pushboolean(state, true);
    return 1;
}

struct ColliderQueryFields {
    double* maximum_distance = nullptr;
    bool roles = true;
    unsigned* max_slides = nullptr;
    float *y_min = nullptr, *y_max = nullptr; // Together.
};

bool collider_query_options(lua_State* state, int index, core::ColliderFilter& filter,
                            const ColliderQueryFields& fields)
{
    if (lua_isnoneornil(state, index))
        return true;
    if (!lua_istable(state, index))
        return false;
    lua_pushnil(state);
    while (lua_next(state, index)) {
        const int value = lua_gettop(state);
        bool valid = false;
        if (lua_type(state, -2) == LUA_TSTRING) {
            const std::string_view key = lua_tostring(state, -2);
            if (key == "layers") {
                const auto layers = layer_mask(state, value);
                valid = layers.has_value();
                filter.layers = layers.value_or(0);
            } else if (key == "roles" && fields.roles) {
                filter.roles = 0;
                valid = one_or_many(
                    state, value, [&](int at) { return add_query_role(state, at, filter.roles); });
            } else if (key == "exclude") {
                valid = one_or_many(state, value, [&](int at) {
                    return add_query_exclusion(state, at, filter.excluded);
                });
            } else if (key == "max_distance" && fields.maximum_distance) {
                auto& distance = *fields.maximum_distance;
                distance = lua_type(state, value) == LUA_TNUMBER ? lua_tonumber(state, value) : -1;
                valid = std::isfinite(distance) && distance >= 0;
            } else if (key == "max_slides" && fields.max_slides) {
                const auto slides = lua_type(state, value) == LUA_TNUMBER
                                        ? lua_tointegerx(state, value, nullptr)
                                        : 0;
                valid = slides >= 1 && slides <= lua_Integer{core::max_movement_slides};
                if (valid)
                    *fields.max_slides = static_cast<unsigned>(slides);
            } else if ((key == "y_min" || key == "y_max") && fields.y_min) {
                const auto offset = number(state, value);
                valid = offset.has_value();
                *(key == "y_min" ? fields.y_min : fields.y_max) = offset.value_or(0);
            }
        }
        lua_settop(state, value - 1);
        if (!valid) {
            lua_pop(state, 1);
            return false;
        }
    }
    return !fields.y_min || *fields.y_min <= *fields.y_max;
}

void push_collider_hit(lua_State* state, const ContextHandle& handle,
                       const core::StageColliderHit& hit)
{
    lua_createtable(state, 0, 9);
    push_collider_identity(state, {hit.occurrence, hit.collider->id});
    lua_setfield(state, -2, "identity");
    lua_pushstring(state, hit.collider->id.text().c_str());
    lua_setfield(state, -2, "collider_id");
    if (hit.collider->tag) {
        lua_pushlstring(state, hit.collider->tag->data(), hit.collider->tag->size());
        lua_setfield(state, -2, "tag");
    }
    lua_pushinteger(state, static_cast<lua_Integer>(hit.layers));
    lua_setfield(state, -2, "layers");
    lua_pushstring(state, collider_role_name(hit.collider->role));
    lua_setfield(state, -2, "role");
    push_vec(state, hit.geometry.point);
    lua_setfield(state, -2, "point");
    push_vec(state, hit.geometry.normal);
    lua_setfield(state, -2, "normal");
    lua_pushnumber(state, hit.geometry.distance);
    lua_setfield(state, -2, "distance");
    if (const auto* node = handle.context->resolve(hit.occurrence)) {
        push_node(state, handle, node);
        lua_setfield(state, -2, "node");
    }
}

int raycast(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto space = handle ? handle->context->stage_space() : std::nullopt;
    if (!space)
        return rejected(state, "spatial.invalid_controller_context");
    luaL_checkstack(state, 12, nullptr);
    std::optional<core::StageColliderRayResult> result;
    {
        const bool canvas = *space == core::StageSpace::Canvas2D;
        const auto origin = query_vector(state, 2, canvas);
        const auto direction = query_vector(state, 3, canvas);
        if (!origin || !direction || *direction == Vec3{})
            return rejected(state, "spatial.invalid_ray");
        core::ColliderRay ray{*origin, *direction, std::numeric_limits<double>::infinity()};
        core::ColliderFilter filter;
        if (!collider_query_options(state, 4, filter, {.maximum_distance = &ray.maximum_distance}))
            return rejected(state, "spatial.invalid_query_options");
        result = handle->context->raycast(ray, filter);
    }
    if (!result)
        return rejected(state, "spatial.invalid_controller_context");
    if (std::holds_alternative<core::InvalidColliderTransform>(*result))
        return rejected(state, "spatial.invalid_collider_transform");
    const auto* hit = std::get_if<core::StageColliderHit>(&*result);
    if (!hit) {
        lua_pushnil(state);
        return 1;
    }
    push_collider_hit(state, *handle, *hit);
    return 1;
}

enum class OverlapKind {
    Point,
    Sphere,
    Box
};

template<OverlapKind Kind> int overlap(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto space = handle ? handle->context->stage_space() : std::nullopt;
    if (!space)
        return rejected(state, "spatial.invalid_controller_context");
    luaL_checkstack(state, 12, nullptr);
    const bool canvas = *space == core::StageSpace::Canvas2D;
    const auto center = query_vector(state, 2, canvas);
    if (!center)
        return rejected(state, "spatial.invalid_overlap");
    core::ColliderVolume volume{.center = *center};
    if constexpr (Kind == OverlapKind::Sphere) {
        const auto radius = number(state, 3);
        if (!radius || !(*radius > 0))
            return rejected(state, "spatial.invalid_overlap");
        volume.radius = *radius;
    } else if constexpr (Kind == OverlapKind::Box) {
        const auto size = query_vector(state, 3, canvas);
        if (!size || !(size->x > 0) || !(size->y > 0) || (!canvas && !(size->z > 0)))
            return rejected(state, "spatial.invalid_overlap");
        volume.size = *size;
    }
    std::optional<core::StageColliderOverlapResult> result;
    {
        core::ColliderFilter filter;
        filter.roles = core::collider_role_bit(core::ColliderRole::Solid) |
                       core::collider_role_bit(core::ColliderRole::Trigger);
        if (!collider_query_options(state, Kind == OverlapKind::Point ? 3 : 4, filter, {}))
            return rejected(state, "spatial.invalid_query_options");
        result = handle->context->overlap(volume, filter);
    }
    if (!result)
        return rejected(state, "spatial.invalid_controller_context");
    if (std::holds_alternative<core::InvalidColliderTransform>(*result))
        return rejected(state, "spatial.invalid_collider_transform");
    const auto& hits = std::get<std::vector<core::StageColliderHit>>(*result);
    lua_createtable(state, static_cast<int>(hits.size()), 0);
    for (std::size_t i = 0; i < hits.size(); ++i) {
        push_collider_hit(state, *handle, hits[i]);
        lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int move_and_slide(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto space = handle ? handle->context->stage_space() : std::nullopt;
    if (!space)
        return rejected(state, "spatial.invalid_controller_context");
    luaL_checkstack(state, 14, nullptr);
    const bool canvas = *space == core::StageSpace::Canvas2D;
    const auto origin = query_vector(state, 2, canvas);
    const auto delta = query_vector(state, 3, canvas);
    const auto radius = number(state, 4);
    if (!origin || !delta || !radius || !(*radius > 0) || (!canvas && delta->y != 0))
        return rejected(state, "spatial.invalid_movement");
    std::optional<core::StageMovementResult> result;
    {
        core::StageMovement movement{.origin = *origin, .delta = *delta, .radius = *radius};
        core::ColliderFilter filter;
        if (!collider_query_options(state, 5, filter,
                                    {.roles = false,
                                     .max_slides = &movement.max_slides,
                                     .y_min = canvas ? nullptr : &movement.y_min,
                                     .y_max = canvas ? nullptr : &movement.y_max}))
            return rejected(state, "spatial.invalid_query_options");
        result = handle->context->move_and_slide(movement, filter);
    }
    if (!result)
        return rejected(state, "spatial.invalid_controller_context");
    if (std::holds_alternative<core::InvalidColliderTransform>(*result))
        return rejected(state, "spatial.invalid_collider_transform");
    if (std::holds_alternative<core::NonplanarStageCollider>(*result))
        return rejected(state, "spatial.nonplanar_collider");
    if (std::holds_alternative<core::ColliderBudgetExceeded>(*result))
        return rejected(state, "spatial.query_budget_exceeded");
    const auto& outcome = std::get<core::StageMovementOutcome>(*result);
    lua_createtable(state, 0, 6);
    push_vec(state, outcome.position);
    lua_setfield(state, -2, "position");
    push_vec(state, outcome.travel);
    lua_setfield(state, -2, "travel");
    push_vec(state, outcome.remainder);
    lua_setfield(state, -2, "remainder");
    lua_pushboolean(state, outcome.blocked);
    lua_setfield(state, -2, "blocked");
    lua_pushboolean(state, outcome.invalid_start);
    lua_setfield(state, -2, "invalid_start");
    lua_createtable(state, static_cast<int>(outcome.contacts.size()), 0);
    for (std::size_t i = 0; i < outcome.contacts.size(); ++i) {
        push_collider_hit(state, *handle, outcome.contacts[i]);
        lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
    }
    lua_setfield(state, -2, "contacts");
    return 1;
}

int nearest_valid_position(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto space = handle ? handle->context->stage_space() : std::nullopt;
    if (!space)
        return rejected(state, "spatial.invalid_controller_context");
    luaL_checkstack(state, 14, nullptr);
    const bool canvas = *space == core::StageSpace::Canvas2D;
    const auto origin = query_vector(state, 2, canvas);
    const auto radius = number(state, 3);
    const double distance = lua_type(state, 4) == LUA_TNUMBER ? lua_tonumber(state, 4) : 0;
    const double furthest =
        canvas ? core::max_canvas_recovery_distance : core::max_world_recovery_distance;
    if (!origin || !radius || !(*radius > 0) || !(distance > 0) || !(distance <= furthest))
        return rejected(state, "spatial.invalid_recovery");
    std::optional<core::StageRecoveryResult> result;
    {
        core::StageRecovery recovery{
            .origin = *origin, .radius = *radius, .max_distance = distance};
        core::ColliderFilter filter;
        if (!collider_query_options(state, 5, filter,
                                    {.roles = false,
                                     .y_min = canvas ? nullptr : &recovery.y_min,
                                     .y_max = canvas ? nullptr : &recovery.y_max}))
            return rejected(state, "spatial.invalid_query_options");
        result = handle->context->nearest_valid_position(recovery, filter);
    }
    if (!result)
        return rejected(state, "spatial.invalid_controller_context");
    if (std::holds_alternative<core::InvalidColliderTransform>(*result))
        return rejected(state, "spatial.invalid_collider_transform");
    if (std::holds_alternative<core::NonplanarStageCollider>(*result))
        return rejected(state, "spatial.nonplanar_collider");
    if (std::holds_alternative<core::ColliderBudgetExceeded>(*result))
        return rejected(state, "spatial.query_budget_exceeded");
    if (const auto& position = std::get<core::StageRecoveryOutcome>(*result).position)
        push_vec(state, *position);
    else
        lua_pushnil(state);
    return 1;
}

struct OutputQuery {
    std::optional<core::StageOutputId> output;
    core::CanvasDepth depth;
};

// `depth` admits the Canvas-only fields.
bool output_query_options(lua_State* state, int index, bool depth, OutputQuery& query)
{
    if (lua_isnoneornil(state, index))
        return true;
    if (!lua_istable(state, index))
        return false;
    lua_pushnil(state);
    while (lua_next(state, index)) {
        bool valid = false;
        if (lua_type(state, -2) == LUA_TSTRING) {
            const std::string_view key = lua_tostring(state, -2);
            if (key == "output" && lua_type(state, -1) == LUA_TSTRING) {
                std::size_t size = 0;
                const auto* text = lua_tolstring(state, -1, &size);
                if (auto id = core::StageOutputId::create(std::string(text, size))) {
                    query.output = std::move(id).value();
                    valid = true;
                }
            } else if (depth && key == "zpos") {
                if (const auto zpos = number(state, -1)) {
                    query.depth.zpos = *zpos;
                    valid = true;
                }
            } else if (depth && key == "zzoom" && lua_isboolean(state, -1)) {
                query.depth.zzoom = lua_toboolean(state, -1) != 0;
                valid = true;
            }
        }
        lua_pop(state, 1);
        if (!valid) {
            lua_pop(state, 1);
            return false;
        }
    }
    return true;
}

// `{x, y}` in output pixels, or `{u, v}` relative to the viewport. Not both.
std::optional<Vec2> query_output_position(lua_State* state, int index, Rect viewport)
{
    if (!lua_istable(state, index))
        return std::nullopt;
    std::array<std::optional<float>, 4> axes;
    std::array<bool, 4> present{};
    constexpr std::array names{"x", "y", "u", "v"};
    for (std::size_t i = 0; i < axes.size(); ++i) {
        lua_pushstring(state, names[i]);
        lua_rawget(state, index);
        axes[i] = number(state, -1);
        present[i] = !lua_isnil(state, -1);
        lua_pop(state, 1);
    }
    if (axes[0] && axes[1] && !present[2] && !present[3])
        return Vec2{*axes[0], *axes[1]};
    if (axes[2] && axes[3] && !present[0] && !present[1])
        return core::output_position(viewport, {*axes[2], *axes[3]});
    return std::nullopt;
}

void set_number(lua_State* state, const char* name, double value)
{
    lua_pushnumber(state, value);
    lua_setfield(state, -2, name);
}

void push_vec2(lua_State* state, Vec2 value)
{
    lua_createtable(state, 0, 2);
    set_number(state, "x", value.x);
    set_number(state, "y", value.y);
}

int rejected(lua_State* state, core::StageOutputFailure failure)
{
    return rejected(state, core::stage_output_failure_code(failure));
}

// Runs one output query. `run` gets the handle, its options and the evaluated view.
template<class Run> int output_query(lua_State* state, int options, bool depth, const Run& run)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto space = handle ? handle->context->stage_space() : std::nullopt;
    if (!space)
        return rejected(state, "spatial.invalid_controller_context");
    OutputQuery query;
    if (!output_query_options(state, options, depth && *space == core::StageSpace::Canvas2D, query))
        return rejected(state, "spatial.invalid_output_options");
    const auto view = handle->context->output_view(query.output);
    if (!view)
        return rejected(state, view.error());
    return run(*handle, query, view.value());
}

int viewport(lua_State* state)
{
    return output_query(state, 2, false,
                        [&](const auto&, const auto&, const core::StageOutputView& view) {
                            lua_createtable(state, 0, 4);
                            set_number(state, "x", view.viewport.x);
                            set_number(state, "y", view.viewport.y);
                            set_number(state, "width", view.viewport.width);
                            set_number(state, "height", view.viewport.height);
                            return 1;
                        });
}

int world_to_screen(lua_State* state)
{
    return output_query(
        state, 3, true,
        [&](const ContextHandle& handle, const OutputQuery& query,
            const core::StageOutputView& view) {
            const auto point =
                query_vector(state, 2, handle.context->stage_space() == core::StageSpace::Canvas2D);
            if (!point)
                return rejected(state, core::StageOutputFailure::InvalidPoint);
            const auto projected = core::project_stage_point(view, *point, query.depth);
            if (!projected)
                return rejected(state, projected.error());
            const auto& result = projected.value();
            lua_createtable(state, 0, 7);
            if (result.position && result.uv) {
                set_number(state, "x", result.position->x);
                set_number(state, "y", result.position->y);
                set_number(state, "u", result.uv->x);
                set_number(state, "v", result.uv->y);
            }
            if (result.depth)
                set_number(state, "depth", *result.depth);
            lua_pushboolean(state, result.in_front);
            lua_setfield(state, -2, "in_front");
            lua_pushboolean(state, result.inside);
            lua_setfield(state, -2, "inside");
            return 1;
        });
}

int screen_to_ray(lua_State* state)
{
    return output_query(
        state, 3, false,
        [&](const ContextHandle&, const OutputQuery&, const core::StageOutputView& view) {
            const auto position = query_output_position(state, 2, view.viewport);
            if (!position)
                return rejected(state, core::StageOutputFailure::InvalidPoint);
            const auto ray = core::stage_output_ray(view, *position);
            if (!ray)
                return rejected(state, ray.error());
            lua_createtable(state, 0, 4);
            push_vec(state, ray.value().origin);
            lua_setfield(state, -2, "origin");
            push_vec(state, ray.value().direction);
            lua_setfield(state, -2, "direction");
            set_number(state, "min_distance", ray.value().minimum_distance);
            set_number(state, "max_distance", ray.value().maximum_distance);
            return 1;
        });
}

int screen_to_world(lua_State* state)
{
    return output_query(
        state, 3, true,
        [&](const ContextHandle&, const OutputQuery& query, const core::StageOutputView& view) {
            const auto position = query_output_position(state, 2, view.viewport);
            if (!position)
                return rejected(state, core::StageOutputFailure::InvalidPoint);
            const auto point = core::stage_output_canvas_point(view, *position, query.depth);
            if (!point)
                return rejected(state, point.error());
            push_vec(state, {point.value().x, point.value().y, 0});
            return 1;
        });
}

int pick_at(lua_State* state)
{
    return output_query(state, 3, false,
                        [&](const ContextHandle& handle, const OutputQuery& query,
                            const core::StageOutputView& view) {
                            const auto position = query_output_position(state, 2, view.viewport);
                            if (!position)
                                return rejected(state, core::StageOutputFailure::InvalidPoint);
                            const auto picked = handle.context->pick_at(query.output, *position);
                            if (!picked)
                                return rejected(state, picked.error());
                            if (!picked.value()) {
                                lua_pushnil(state);
                                return 1;
                            }
                            const auto& hit = *picked.value();
                            lua_createtable(state, 0, 7);
                            lua_pushstring(state, hit.region.text().c_str());
                            lua_setfield(state, -2, "region");
                            push_vec(state, hit.local_position);
                            lua_setfield(state, -2, "local_position");
                            push_vec(state, hit.world_position);
                            lua_setfield(state, -2, "world_position");
                            if (hit.uv) {
                                push_vec2(state, *hit.uv);
                                lua_setfield(state, -2, "uv");
                            }
                            if (hit.ray_distance)
                                set_number(state, "ray_distance", *hit.ray_distance);
                            if (hit.surface_normal) {
                                push_vec(state, *hit.surface_normal);
                                lua_setfield(state, -2, "surface_normal");
                            }
                            if (const auto* node = handle.context->resolve(hit.node)) {
                                push_node(state, handle, node);
                                lua_setfield(state, -2, "node");
                            }
                            return 1;
                        });
}

int billboard(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto transform = handle ? handle->context->transform(handle->id) : std::nullopt;
    if (!transform)
        return rejected(state, "spatial.stale_node");
    switch (transform->billboard) {
    case core::Billboard::None:
        lua_pushliteral(state, "none");
        break;
    case core::Billboard::YAxis:
        lua_pushliteral(state, "y-axis");
        break;
    case core::Billboard::Full:
        lua_pushliteral(state, "full");
        break;
    }
    return 1;
}

int set_billboard(lua_State* state)
{
    auto* handle = node_handle(state);
    std::size_t size = 0;
    const auto* text = lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    if (!handle || !text)
        return rejected(state, "spatial.invalid_controller_billboard");
    const std::string_view value(text, size);
    core::TransformOverride transform;
    if (value == "none")
        transform.billboard = core::Billboard::None;
    else if (value == "y-axis")
        transform.billboard = core::Billboard::YAxis;
    else if (value == "full")
        transform.billboard = core::Billboard::Full;
    else
        return rejected(state, "spatial.invalid_controller_billboard");
    if (!handle->context->write(handle->id, transform))
        return rejected(state, "spatial.invalid_controller_billboard");
    lua_pushboolean(state, true);
    return 1;
}

int visible(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto value = handle ? handle->context->visible(handle->id) : std::nullopt;
    if (!value)
        return rejected(state, "spatial.stale_node");
    lua_pushboolean(state, *value);
    return 1;
}

int set_visible(lua_State* state)
{
    auto* handle = node_handle(state);
    if (!handle || !lua_isboolean(state, 2) ||
        !handle->context->set_visible(handle->id, lua_toboolean(state, 2) != 0))
        return rejected(state, "spatial.invalid_controller_visibility");
    lua_pushboolean(state, true);
    return 1;
}

template<class T, std::optional<T> (StageControllerContext::*Read)(core::StageOccurrenceId) const>
int read_scalar(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto value = handle ? ((*handle->context).*Read)(handle->id) : std::nullopt;
    if (!value)
        return rejected(state, "spatial.controller_property_unavailable");
    lua_pushnumber(state, *value);
    return 1;
}

template<class T, bool (StageControllerContext::*Write)(core::StageOccurrenceId, T)>
int write_scalar(lua_State* state)
{
    auto* handle = node_handle(state);
    const auto value = number(state, 2);
    if (!handle || !value || !((*handle->context).*Write)(handle->id, static_cast<T>(*value)))
        return rejected(state, "spatial.invalid_controller_property");
    lua_pushboolean(state, true);
    return 1;
}

int read_text(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto value = handle ? handle->context->text_content(handle->id) : std::nullopt;
    if (!value)
        return rejected(state, "spatial.controller_text_unavailable");
    lua_pushlstring(state, value->data(), value->size());
    return 1;
}

std::optional<std::string_view> string_arg(lua_State* state, int index)
{
    std::size_t size = 0;
    const auto* value =
        lua_type(state, index) == LUA_TSTRING ? lua_tolstring(state, index, &size) : nullptr;
    return value ? std::optional{std::string_view(value, size)} : std::nullopt;
}

int write_text(lua_State* state)
{
    auto* handle = node_handle(state);
    const auto value = string_arg(state, 2);
    if (!handle || !value || !handle->context->set_text_content(handle->id, *value))
        return rejected(state, "spatial.invalid_controller_text");
    lua_pushboolean(state, true);
    return 1;
}

using MaterialValue = core::compiled::MaterialParameterValue;
using MaterialType = core::compiled::MaterialParameterType;

template<std::size_t N>
std::optional<std::array<double, N>> material_vector(lua_State* state, int table)
{
    table = lua_absindex(state, table);
    if (!lua_istable(state, table) || lua_rawlen(state, table) != N)
        return std::nullopt;
    std::array<double, N> values{};
    for (std::size_t index = 0; index < N; ++index) {
        lua_rawgeti(state, table, static_cast<lua_Integer>(index + 1));
        const auto component = number(state, -1);
        lua_pop(state, 1);
        if (!component)
            return std::nullopt;
        values[index] = *component;
    }
    return values;
}

std::optional<MaterialValue> material_arg(lua_State* state, MaterialType type, int index = 3)
{
    switch (type) {
    case MaterialType::Float:
        if (const auto value = number(state, index))
            return MaterialValue{static_cast<double>(*value)};
        break;
    case MaterialType::Vec2:
        if (const auto value = material_vector<2>(state, index))
            return MaterialValue{*value};
        break;
    case MaterialType::Vec3:
        if (const auto value = material_vector<3>(state, index))
            return MaterialValue{*value};
        break;
    case MaterialType::Vec4:
        if (const auto value = material_vector<4>(state, index))
            return MaterialValue{*value};
        break;
    case MaterialType::Color:
        if (const auto value = material_vector<4>(state, index))
            return MaterialValue{core::compiled::MaterialColorValue{(*value)[0], (*value)[1],
                                                                    (*value)[2], (*value)[3]}};
        break;
    case MaterialType::Int:
        if (lua_isinteger(state, index) &&
            core::compiled::material_int_is_exact(lua_tointeger(state, index)))
            return MaterialValue{static_cast<std::int64_t>(lua_tointeger(state, index))};
        break;
    case MaterialType::Bool:
        if (lua_isboolean(state, index))
            return MaterialValue{lua_toboolean(state, index) != 0};
        break;
    case MaterialType::Curve:
    case MaterialType::Gradient:
        break; // Authored data only.
    }
    return std::nullopt;
}

// Same stop fields as the authored value.
template<typename Lut> void push_lut_stops(lua_State* state, const Lut& lut)
{
    lua_createtable(state, static_cast<int>(lut.stops.size()), 0);
    lua_Integer index = 0;
    for (const auto& stop : lut.stops) {
        lua_createtable(state, 0, 3);
        lua_pushnumber(state, stop.t);
        lua_setfield(state, -2, "t");
        if constexpr (std::is_same_v<Lut, core::MaterialCurveValue>) {
            lua_pushnumber(state, stop.value);
            lua_setfield(state, -2, "value");
            lua_pushstring(state,
                           stop.mode == core::MaterialCurveMode::Smooth ? "smooth" : "linear");
            lua_setfield(state, -2, "mode");
        } else {
            lua_createtable(state, 4, 0);
            for (std::size_t channel = 0; channel < stop.rgba.size(); ++channel) {
                lua_pushnumber(state, stop.rgba[channel]);
                lua_rawseti(state, -2, static_cast<lua_Integer>(channel + 1));
            }
            lua_setfield(state, -2, "rgba");
        }
        lua_rawseti(state, -2, ++index);
    }
}

void push_material_value(lua_State* state, const MaterialValue& value)
{
    std::visit(
        [&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, double>)
                lua_pushnumber(state, item);
            else if constexpr (std::is_same_v<T, std::int64_t>)
                lua_pushinteger(state, static_cast<lua_Integer>(item));
            else if constexpr (std::is_same_v<T, bool>)
                lua_pushboolean(state, item);
            else if constexpr (std::is_same_v<T, core::MaterialCurveValue> ||
                               std::is_same_v<T, core::MaterialGradientValue>)
                push_lut_stops(state, item);
            else {
                const auto values = [&] {
                    if constexpr (std::is_same_v<T, core::compiled::MaterialColorValue>)
                        return std::array<double, 4>{item.r, item.g, item.b, item.a};
                    else
                        return item;
                }();
                lua_createtable(state, static_cast<int>(values.size()), 0);
                for (std::size_t i = 0; i < values.size(); ++i) {
                    lua_pushnumber(state, values[i]);
                    lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
                }
            }
        },
        value);
}

int read_material(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto parameter = string_arg(state, 2);
    const auto value = handle && parameter
                           ? handle->context->material_parameter(handle->id, *parameter)
                           : std::nullopt;
    if (!value)
        return rejected(state, "spatial.controller_material_parameter_unavailable");
    push_material_value(state, *value);
    return 1;
}

int write_material(lua_State* state)
{
    auto* handle = node_handle(state);
    const auto parameter = string_arg(state, 2);
    const auto type =
        handle && parameter ? handle->context->material_type(handle->id, *parameter) : std::nullopt;
    const auto value = type ? material_arg(state, *type) : std::nullopt;
    if (!value || !handle->context->set_material_parameter(handle->id, *parameter, *value))
        return rejected(state, "spatial.invalid_controller_material_parameter");
    lua_pushboolean(state, true);
    return 1;
}

int read_region_admission(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto region = string_arg(state, 2);
    const auto value =
        handle && region ? handle->context->region_admission(handle->id, *region) : std::nullopt;
    if (!value)
        return rejected(state, "spatial.controller_region_unavailable");
    lua_pushboolean(state, *value);
    return 1;
}

int set_region_admission(lua_State* state)
{
    auto* handle = node_handle(state);
    std::size_t size = 0;
    const auto* region =
        lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    if (!handle || !region || !lua_isboolean(state, 3) ||
        !handle->context->set_region_admission(handle->id, {region, size},
                                               lua_toboolean(state, 3) != 0))
        return rejected(state, "spatial.invalid_controller_region");
    lua_pushboolean(state, true);
    return 1;
}

std::optional<core::ReactiveValue> spring_velocity(lua_State* state, int index)
{
    if (const auto scalar = number(state, index))
        return static_cast<double>(*scalar);
    if (!lua_istable(state, index))
        return std::nullopt;
    const auto count = lua_rawlen(state, index);
    if (count != 2 && count != 3)
        return std::nullopt;
    std::array<float, 3> values{};
    for (std::size_t i = 0; i < count; ++i) {
        lua_rawgeti(state, index, static_cast<lua_Integer>(i + 1));
        const auto component = number(state, -1);
        lua_pop(state, 1);
        if (!component)
            return std::nullopt;
        values[i] = *component;
    }
    if (count == 2)
        return Vec2{values[0], values[1]};
    return Vec3{values[0], values[1], values[2]};
}

int inject_impulse(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle || !handle->context->resolve(handle->id))
        return rejected(state, "spatial.stale_node");
    if (!lua_istable(state, 2))
        return rejected(state, "spatial.invalid_impulse");
    const auto read = [&](const char* key, bool optional = false) {
        lua_pushstring(state, key);
        lua_rawget(state, 2);
        const auto value =
            optional && lua_isnil(state, -1) ? std::optional{0.f} : number(state, -1);
        lua_pop(state, 1);
        return value;
    };
    const auto u = read("u"), v = read("v"), radius = read("radius"), strength = read("strength");
    const auto x = read("dirX", true), y = read("dirY", true), z = read("dirZ", true);
    const auto flags = read("flags", true);
    if (!u || !v || !radius || !strength || !x || !y || !z || !flags)
        return rejected(state, "spatial.invalid_impulse");
    core::SpatialImpulse impulse{{*u, *v, *radius, *strength}, {*x, *y, *z, *flags}};
    if (!handle->context->queue_stage_impulse(handle->id, impulse))
        return rejected(state, "spatial.invalid_impulse");
    lua_pushboolean(state, true);
    return 1;
}

int kick_spring(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle || !handle->context->resolve(handle->id))
        return rejected(state, "spatial.stale_node");
    if (!lua_istable(state, 2))
        return rejected(state, "spatial.invalid_spring_kick");
    lua_pushliteral(state, "property");
    lua_rawget(state, 2);
    const auto name = string_arg(state, -1);
    const auto property = name ? core::reactive_property(*name) : std::nullopt;
    lua_pop(state, 1);
    lua_pushliteral(state, "parameter");
    lua_rawget(state, 2);
    const auto parameter = string_arg(state, -1);
    const bool valid_parameter = parameter || lua_isnil(state, -1);
    const std::string parameter_name(parameter.value_or(""));
    lua_pop(state, 1);
    const auto velocity = spring_velocity(state, 3);
    std::optional<std::size_t> index;
    if (!lua_isnoneornil(state, 4)) {
        if (!lua_isinteger(state, 4) || lua_tointeger(state, 4) < 1 || lua_tointeger(state, 4) > 64)
            return rejected(state, "spatial.invalid_spring_kick");
        index = static_cast<std::size_t>(lua_tointeger(state, 4) - 1);
    }
    if (!property || !valid_parameter || !velocity ||
        !handle->context->queue_stage_impulse(
            handle->id, core::ReactiveSpringKick{*property, parameter_name, *velocity, index}))
        return rejected(state, "spatial.invalid_spring_kick");
    lua_pushboolean(state, true);
    return 1;
}

int emit_burst(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle || !handle->context->resolve(handle->id))
        return rejected(state, "spatial.stale_node");
    if (!lua_isinteger(state, 2))
        return rejected(state, "spatial.invalid_particle_burst");
    const lua_Integer count = lua_tointeger(state, 2);
    if (count < 1 || count > static_cast<lua_Integer>(core::max_particle_count) ||
        !handle->context->queue_particle_burst(handle->id, static_cast<std::uint32_t>(count)))
        return rejected(state, "spatial.invalid_particle_burst");
    lua_pushboolean(state, true);
    return 1;
}

int trigger_audio(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle)
        return rejected(state, "spatial.stale_node");
    auto result = handle->context->trigger_audio(handle->id);
    if (!result) {
        auto diagnostics = std::move(result).error();
        const auto code = diagnostics.front().code;
        handle->context->report_rejection(std::move(diagnostics));
        return rejected(state, code.c_str());
    }
    lua_pushboolean(state, true);
    return 1;
}

int trigger_blink(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle)
        return rejected(state, "spatial.stale_node");
    auto result = handle->context->trigger_blink(handle->id);
    if (!result) {
        auto diagnostics = std::move(result).error();
        const auto code = diagnostics.front().code;
        handle->context->report_rejection(std::move(diagnostics));
        return rejected(state, code.c_str());
    }
    lua_pushboolean(state, true);
    return 1;
}

int commit_transform(lua_State* state)
{
    auto* handle = node_handle(state);
    if (!handle || !handle->context->commit_transform(handle->id))
        return rejected(state, "spatial.controller_transform_commit_denied");
    lua_pushboolean(state, true);
    return 1;
}

template<bool Durable> int light_patch(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto reject = [&] { return rejected(state, "spatial.controller_light_patch_denied"); };
    if (!handle || lua_type(state, 2) != LUA_TTABLE)
        return reject();
    core::LightOverride patch;
    lua_pushnil(state);
    while (lua_next(state, 2)) {
        const auto name = string_arg(state, -2);
        if (!name)
            return reject();
        if (*name == "enabled") {
            if (!lua_isboolean(state, -1))
                return reject();
            patch.enabled = lua_toboolean(state, -1) != 0;
        } else if (*name == "color" || *name == "groundColor") {
            const auto value = string_arg(state, -1);
            const auto color = value ? core::parse_light_color(*value) : std::nullopt;
            if (!color)
                return reject();
            (*name == "color" ? patch.color : patch.ground_color) = *color;
        } else {
            std::optional<float>* field = nullptr;
            if (*name == "intensity")
                field = &patch.intensity;
            else if (*name == "range")
                field = &patch.range;
            else if (*name == "innerConeAngleDeg")
                field = &patch.inner_cone_angle_deg;
            else if (*name == "outerConeAngleDeg")
                field = &patch.outer_cone_angle_deg;
            if (!field || lua_type(state, -1) != LUA_TNUMBER)
                return reject();
            const auto n = lua_tonumber(state, -1);
            if (!std::isfinite(n) || std::abs(n) > std::numeric_limits<float>::max())
                return reject();
            *field = static_cast<float>(n);
        }
        lua_pop(state, 1);
    }
    const bool accepted = Durable ? handle->context->commit_light(handle->id, patch)
                                  : handle->context->set_light(handle->id, patch);
    if (!accepted)
        return reject();
    lua_pushboolean(state, true);
    return 1;
}

int read_stage_parameter(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto path = string_arg(state, 2);
    const auto value =
        handle && path ? handle->context->stage_parameter(handle->id, *path) : std::nullopt;
    if (!value)
        return rejected(state, "spatial.controller_parameter_unavailable");
    if (const auto* number = std::get_if<double>(&*value)) {
        lua_pushnumber(state, *number);
        return 1;
    }
    if (const auto* rgb = std::get_if<core::StageRgb>(&*value)) {
        constexpr std::array names{"r", "g", "b"};
        lua_createtable(state, 0, 3);
        for (std::size_t i = 0; i < names.size(); ++i) {
            lua_pushnumber(state, (*rgb)[i]);
            lua_setfield(state, -2, names[i]);
        }
        return 1;
    }
    const auto pair = std::get<std::array<double, 2>>(*value);
    lua_createtable(state, 0, 2);
    lua_pushnumber(state, pair[0]);
    lua_setfield(state, -2, "x");
    lua_pushnumber(state, pair[1]);
    lua_setfield(state, -2, "y");
    return 1;
}

template<bool Durable> int stage_parameter_patch(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto reject = [&] {
        return rejected(state, "spatial.controller_parameter_patch_denied");
    };
    if (!handle || lua_type(state, 2) != LUA_TTABLE)
        return reject();
    core::StageParameterOverride patch;
    lua_pushnil(state);
    while (lua_next(state, 2)) {
        const auto path = string_arg(state, -2);
        if (!path)
            return reject();
        core::StageParameterValue parsed;
        if (lua_type(state, -1) == LUA_TNUMBER) {
            parsed = lua_tonumber(state, -1);
        } else if (lua_type(state, -1) == LUA_TTABLE) {
            constexpr std::string_view fields = "xyrgb";
            std::array<std::optional<double>, fields.size()> found;
            std::size_t count = 0;
            lua_pushnil(state);
            while (lua_next(state, -2)) {
                ++count;
                const auto field = string_arg(state, -2);
                if (!field || field->size() != 1 || lua_type(state, -1) != LUA_TNUMBER)
                    return reject();
                const auto index = fields.find(*field);
                if (index == fields.npos)
                    return reject();
                found[index] = lua_tonumber(state, -1);
                lua_pop(state, 1);
            }
            const auto& [x, y, r, g, b] = found;
            if (x && y && count == 2)
                parsed = std::array<double, 2>{*x, *y};
            else if (r && g && b && count == 3)
                parsed = core::StageRgb{*r, *g, *b};
            else
                return reject();
        } else {
            return reject();
        }
        if (!core::valid_stage_parameter(*path, parsed,
                                         stage_node_registry::ParameterWriter::stageController))
            return reject();
        patch.insert_or_assign(std::string(*path), parsed);
        lua_pop(state, 1);
    }
    const bool accepted = Durable ? handle->context->commit_stage_parameters(handle->id, patch)
                                  : handle->context->set_stage_parameters(handle->id, patch);
    if (!accepted)
        return reject();
    lua_pushboolean(state, true);
    return 1;
}

std::optional<std::string> signal_string(lua_State* state, int index)
{
    if (lua_type(state, index) != LUA_TSTRING)
        return std::nullopt;
    std::size_t size = 0;
    const auto* value = lua_tolstring(state, index, &size);
    if (size > 16384 || !valid_text_utf8({value, size}))
        return std::nullopt;
    return std::string(value, size);
}

enum class SpawnKind {
    Node,
    Sprite,
    Mesh,
    Model,
    Text,
    Region,
    Collider,
    Composition
};

template<class Id>
bool spawn_id(lua_State* state, const char* key, std::optional<Id>& result, int options = 2)
{
    lua_pushstring(state, key);
    lua_rawget(state, options);
    if (lua_isnil(state, -1)) {
        lua_pop(state, 1);
        return true;
    }
    auto text = signal_string(state, -1);
    lua_pop(state, 1);
    if (!text)
        return false;
    auto id = Id::create(*text);
    if (!id)
        return false;
    result = std::move(id).value();
    return true;
}

bool spawn_string(lua_State* state, const char* key, std::string& result, int options = 2)
{
    lua_pushstring(state, key);
    lua_rawget(state, options);
    const bool absent = lua_isnil(state, -1);
    auto text = signal_string(state, -1);
    lua_pop(state, 1);
    if (text)
        result = std::move(*text);
    return absent || text.has_value();
}

bool spawn_rect(lua_State* state, Rect& rect, int options = 2)
{
    lua_pushliteral(state, "bounds");
    lua_rawget(state, options);
    if (lua_isnil(state, -1)) {
        lua_pop(state, 1);
        return true;
    }
    if (!lua_istable(state, -1)) {
        lua_pop(state, 1);
        return false;
    }
    std::array<float, 4> values{};
    const std::array<const char*, 4> fields{"x", "y", "width", "height"};
    for (std::size_t i = 0; i < fields.size(); ++i) {
        lua_pushstring(state, fields[i]);
        lua_rawget(state, -2);
        auto value = number(state, -1);
        lua_pop(state, 1);
        if (!value) {
            lua_pop(state, 1);
            return false;
        }
        values[i] = *value;
    }
    lua_pop(state, 1);
    rect = {values[0], values[1], values[2], values[3]};
    return true;
}

bool spawn_vector(lua_State* state, const char* key, Vec3& vector, int options = 2)
{
    lua_pushstring(state, key);
    lua_rawget(state, options);
    if (lua_isnil(state, -1)) {
        lua_pop(state, 1);
        return true;
    }
    if (!lua_istable(state, -1)) {
        lua_pop(state, 1);
        return false;
    }
    std::array<float, 3> values{};
    const std::array<const char*, 3> fields{"x", "y", "z"};
    for (std::size_t i = 0; i < fields.size(); ++i) {
        lua_pushstring(state, fields[i]);
        lua_rawget(state, -2);
        auto value = number(state, -1);
        lua_pop(state, 1);
        if (!value) {
            lua_pop(state, 1);
            return false;
        }
        values[i] = *value;
    }
    lua_pop(state, 1);
    vector = {values[0], values[1], values[2]};
    return true;
}

// Iterate raw tables without invoking script metamethods and restore the stack
// on every rejection, including failures nested inside slot applications.
template<class F> bool model_spawn_table(lua_State* state, int index, F&& field)
{
    if (!lua_istable(state, index))
        return false;
    const auto table = lua_absindex(state, index);
    const auto top = lua_gettop(state);
    std::size_t count = 0;
    lua_pushnil(state);
    while (lua_next(state, table) != 0) {
        const auto key = signal_string(state, -2);
        if (!key || key->empty() || ++count > core::model_limits::texture_slots ||
            !field(*key, lua_absindex(state, -1))) {
            lua_settop(state, top);
            return false;
        }
        lua_pop(state, 1);
    }
    return true;
}

bool model_spawn_channels(lua_State* state, int index,
                          std::map<core::ModelTextureChannel, core::AssetId>& channels)
{
    return model_spawn_table(state, index, [&](const std::string& name, int value) {
        const auto channel = core::parse_model_texture_channel(name);
        const auto text = signal_string(state, value);
        const auto image = core::AssetId::create(text.value_or(""));
        return channel && image && channels.emplace(*channel, image.value()).second;
    });
}

bool model_spawn_parameter(
    lua_State* state, int index, const std::string& name,
    std::vector<core::compiled::MaterialApplicationParameterOverride>& parameters)
{
    if (!lua_istable(state, index))
        return false;
    std::string type_name;
    if (!spawn_string(state, "type", type_name, index))
        return false;
    const std::map<std::string, MaterialType> types{
        {"float", MaterialType::Float}, {"vec2", MaterialType::Vec2},
        {"vec3", MaterialType::Vec3},   {"vec4", MaterialType::Vec4},
        {"color", MaterialType::Color}, {"int", MaterialType::Int},
        {"bool", MaterialType::Bool}};
    const auto type = types.find(type_name);
    if (type == types.end() || !model_spawn_table(state, index, [](const std::string& field, int) {
            return field == "type" || field == "source";
        }))
        return false;
    lua_pushliteral(state, "source");
    lua_rawget(state, index);
    const auto source = lua_absindex(state, -1);
    std::string kind;
    bool valid = lua_istable(state, source) && spawn_string(state, "kind", kind, source);
    if (valid && kind == "literal") {
        valid = model_spawn_table(state, source, [](const std::string& field, int) {
            return field == "kind" || field == "value";
        });
        lua_pushliteral(state, "value");
        lua_rawget(state, source);
        auto value = material_arg(state, type->second, -1);
        lua_pop(state, 1);
        valid &= value.has_value();
        if (valid)
            parameters.push_back(
                {name, type->second,
                 core::compiled::MaterialApplicationLiteralSource{std::move(*value)}});
    } else if (valid && kind == "standard-facet") {
        using Facet = core::compiled::MaterialApplicationStandardFacet;
        const std::map<std::string, Facet> facets{
            {"occurrence-time", Facet::OccurrenceTime}, {"paint-width", Facet::PaintWidth},
            {"paint-height", Facet::PaintHeight},       {"viewport-width", Facet::ViewportWidth},
            {"viewport-height", Facet::ViewportHeight}, {"camera-zoom", Facet::CameraZoom}};
        std::string facet_name;
        valid = type->second == MaterialType::Float &&
                spawn_string(state, "facet", facet_name, source) &&
                model_spawn_table(state, source, [](const std::string& field, int) {
                    return field == "kind" || field == "facet";
                });
        const auto facet = facets.find(facet_name);
        valid &= facet != facets.end();
        if (valid)
            parameters.push_back(
                {name, type->second,
                 core::compiled::MaterialApplicationStandardFacetSource{facet->second}});
    } else
        valid = false;
    lua_pop(state, 1);
    return valid;
}

bool model_spawn_materials(lua_State* state, int index, core::NamedModelMaterials& materials,
                           core::NamedModelTextures& textures)
{
    return model_spawn_table(state, index, [&](const std::string& key, int value) {
        auto& slot = materials[key];
        return model_spawn_table(state, value, [&](const std::string& field, int member) {
            if (field == "material")
                return spawn_id(state, "material", slot.material, value);
            if (field == "alphaMode") {
                const auto mode = signal_string(state, member);
                if (mode == "opaque")
                    slot.alpha_mode = core::ModelAlphaMode::Opaque;
                else if (mode == "mask")
                    slot.alpha_mode = core::ModelAlphaMode::Mask;
                else if (mode == "blend")
                    slot.alpha_mode = core::ModelAlphaMode::Blend;
                else
                    return false;
                return true;
            }
            if (field == "alphaCutoff") {
                const auto cutoff = number(state, member);
                if (!cutoff || *cutoff < 0 || *cutoff > 1)
                    return false;
                slot.alpha_cutoff = *cutoff;
                return true;
            }
            if (field == "doubleSided") {
                if (!lua_isboolean(state, member))
                    return false;
                slot.double_sided = lua_toboolean(state, member) != 0;
                return true;
            }
            if (field == "textureOverrides")
                return model_spawn_channels(state, member, textures[key]);
            if (field == "parameters")
                return model_spawn_table(
                    state, member, [&](const std::string& name, int parameter) {
                        return model_spawn_parameter(state, parameter, name, slot.parameters);
                    });
            if (field == "textures")
                return model_spawn_table(state, member, [&](const std::string& name, int texture) {
                    std::optional<core::AssetId> image;
                    if (!model_spawn_table(
                            state, texture,
                            [](const std::string& field, int) { return field == "source"; }) ||
                        !spawn_id(state, "source", image, texture) || !image)
                        return false;
                    slot.textures.push_back({name, *image});
                    return true;
                });
            return false;
        });
    });
}

// Reads the `spawn_collider` table at index 2. Unknown fields are errors, so that a misspelled
// filter cannot leave an unexpected barrier.
std::optional<core::Collider> spawn_collider_options(lua_State* state, bool canvas)
{
    constexpr std::array shapes{
        std::pair{std::string_view{"rectangle"}, core::ColliderShapeKind::Rectangle},
        std::pair{std::string_view{"circle"}, core::ColliderShapeKind::Circle},
        std::pair{std::string_view{"capsule"}, core::ColliderShapeKind::Capsule},
        std::pair{std::string_view{"polygon"}, core::ColliderShapeKind::Polygon},
        std::pair{std::string_view{"box"}, core::ColliderShapeKind::Box},
        std::pair{std::string_view{"sphere"}, core::ColliderShapeKind::Sphere},
        std::pair{std::string_view{"cylinder"}, core::ColliderShapeKind::Cylinder}};
    std::optional<core::ColliderId> id;
    std::string kind;
    if (!spawn_id(state, "id", id) || !id || !spawn_string(state, "shape", kind))
        return std::nullopt;
    const auto named = std::ranges::find(shapes, kind, [](const auto& item) { return item.first; });
    if (named == shapes.end())
        return std::nullopt;
    core::Collider result{std::move(*id), {.kind = named->second}};
    auto& shape = result.shape;
    using Kind = core::ColliderShapeKind;
    const bool sized = shape.kind == Kind::Rectangle || shape.kind == Kind::Box;
    const bool polygon = shape.kind == Kind::Polygon;
    const bool tall = shape.kind == Kind::Capsule || shape.kind == Kind::Cylinder;
    lua_pushnil(state);
    while (lua_next(state, 2)) {
        const int value = lua_gettop(state);
        bool valid = false;
        if (lua_type(state, -2) == LUA_TSTRING) {
            const std::string_view key = lua_tostring(state, -2);
            const auto read = [&](float& target) {
                const auto parsed = number(state, value);
                target = parsed.value_or(0);
                return parsed.has_value();
            };
            if (key == "id" || key == "shape" || key == "parent" || key == "position" ||
                key == "scale" || key == "pivot") {
                valid = true;
            } else if (key == "role") {
                std::uint8_t roles = 0;
                valid = add_query_role(state, value, roles);
                for (const auto role :
                     {core::ColliderRole::Trigger, core::ColliderRole::Containment})
                    if (roles == core::collider_role_bit(role))
                        result.role = role;
            } else if (key == "layers") {
                result.layers = layer_mask(state, value).value_or(0);
                valid = result.layers != 0;
            } else if (key == "enabled") {
                valid = lua_isboolean(state, value);
                result.enabled = lua_toboolean(state, value) != 0;
            } else if (key == "tag") {
                result.tag = signal_string(state, value);
                valid = result.tag.has_value();
            } else if (key == "center" || (key == "size" && sized)) {
                const auto vector = query_vector(state, value, canvas);
                valid = vector.has_value();
                (key == "center" ? shape.center : shape.size) = vector.value_or(Vec3{});
            } else if (key == "radius" && !sized && !polygon) {
                valid = read(shape.radius);
            } else if (key == "height" && tall) {
                valid = read(shape.height);
            } else if (key == "y_min" && polygon) {
                valid = read(shape.y_min.emplace());
            } else if (key == "y_max" && polygon) {
                valid = read(shape.y_max.emplace());
            } else if (key == "points" && polygon && lua_istable(state, value)) {
                const auto count = lua_rawlen(state, value);
                valid = count <= core::max_collider_polygon_vertices;
                for (std::size_t i = 1; valid && i <= count; ++i) {
                    lua_rawgeti(state, value, static_cast<lua_Integer>(i));
                    Vec2 point{};
                    valid = lua_istable(state, -1);
                    for (const auto& [axis, target] :
                         {std::pair{"x", &point.x}, std::pair{canvas ? "y" : "z", &point.y}}) {
                        if (!valid)
                            break;
                        lua_pushstring(state, axis);
                        lua_rawget(state, value + 1);
                        const auto parsed = number(state, -1);
                        valid = parsed.has_value();
                        *target = parsed.value_or(0);
                        lua_pop(state, 1);
                    }
                    lua_settop(state, value);
                    shape.points.push_back(point);
                }
            }
        }
        lua_settop(state, value - 1);
        if (!valid) {
            lua_pop(state, 1);
            return std::nullopt;
        }
    }
    return result;
}

template<SpawnKind Kind> int spawn(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    if (!handle)
        return rejected(state, "spatial.invalid_controller_context");
    if constexpr (Kind == SpawnKind::Node) {
        if (lua_isnoneornil(state, 2)) {
            lua_settop(state, 1);
            lua_newtable(state);
        }
    }
    if (!lua_istable(state, 2))
        return rejected(state, "spatial.invalid_spawn_options");

    std::optional<core::StageOccurrenceId> parent;
    lua_pushliteral(state, "parent");
    lua_rawget(state, 2);
    if (!lua_isnil(state, -1)) {
        const auto* node = static_cast<NodeHandle*>(luaL_testudata(state, -1, node_type));
        if (!node || node->context != handle->context) {
            lua_pop(state, 1);
            return rejected(state, "spatial.stale_node");
        }
        parent = node->id;
    }
    lua_pop(state, 1);
    core::StageNode root{.id = core::StageNodeId::create("transient").value()};
    if (!spawn_vector(state, "position", root.transform.position) ||
        !spawn_vector(state, "scale", root.transform.scale) ||
        !spawn_vector(state, "pivot", root.transform.pivot))
        return rejected(state, "spatial.invalid_spawn_options");
    std::vector<core::FeatureDependency> resources;
    std::optional<core::MaterialId> material;
    if constexpr (Kind == SpawnKind::Sprite || Kind == SpawnKind::Mesh) {
        if (!spawn_id(state, "material", material))
            return rejected(state, "spatial.invalid_spawn_options");
        if (material)
            resources.emplace_back(*material);
    }
    if constexpr (Kind == SpawnKind::Sprite) {
        std::optional<core::AssetId> asset;
        std::optional<core::AnimationId> animation;
        std::optional<core::AnimationMotionId> motion;
        core::Visual visual;
        if (!spawn_id(state, "asset", asset) || !spawn_id(state, "animation", animation) ||
            !spawn_id(state, "motion", motion) || (motion && !animation) ||
            !spawn_rect(state, visual.bounds) ||
            (asset.has_value() == animation.has_value() && !material) || (asset && animation))
            return rejected(state, "spatial.invalid_spawn_options");
        if (asset) {
            visual.source = core::compiled::ImageVisual{*asset};
            resources.emplace_back(*asset);
        }
        if (animation) {
            visual.source = core::compiled::AnimationVisual{*animation, motion};
            resources.emplace_back(*animation);
        }
        if (material)
            visual.material = core::compiled::MaterialApplication{*material, {}, {}};
        root.attachments.emplace_back(std::move(visual));
    } else if constexpr (Kind == SpawnKind::Mesh) {
        std::string primitive = "box";
        std::optional<core::AssetId> texture;
        if (!spawn_string(state, "primitive", primitive) ||
            (primitive != "box" && primitive != "plane") || !spawn_id(state, "texture", texture))
            return rejected(state, "spatial.invalid_spawn_options");
        core::Mesh mesh{primitive == "box" ? core::MeshPrimitive::Box : core::MeshPrimitive::Plane};
        if (!spawn_vector(state, "size", mesh.size))
            return rejected(state, "spatial.invalid_spawn_options");
        mesh.texture = texture;
        if (texture)
            resources.emplace_back(*texture);
        if (material)
            mesh.material = core::compiled::MaterialApplication{*material, {}, {}};
        root.attachments.emplace_back(std::move(mesh));
    } else if constexpr (Kind == SpawnKind::Model) {
        std::optional<core::AssetId> asset;
        if (!spawn_id(state, "asset", asset) || !asset)
            return rejected(state, "spatial.invalid_spawn_options");
        std::optional<std::string> scene;
        std::optional<core::ModelSceneOrdinal> ordinal;
        std::optional<std::vector<std::string>> roots;
        core::NamedModelTextures textures;
        core::NamedModelTextures material_textures;
        core::NamedModelMaterials materials;
        lua_pushnil(state);
        while (lua_next(state, 2) != 0) {
            const auto key = signal_string(state, -2);
            bool valid = key.has_value();
            if (key == "scene") {
                scene = signal_string(state, -1);
                valid = scene.has_value() && !scene->empty();
            } else if (key == "sceneOrdinal") {
                valid = lua_istable(state, -1);
                if (valid) {
                    const auto table = lua_absindex(state, -1);
                    std::optional<std::uint32_t> index;
                    std::optional<std::string> revision;
                    lua_pushnil(state);
                    while (lua_next(state, table) != 0) {
                        const auto field = signal_string(state, -2);
                        if (field == "index" && lua_isinteger(state, -1) &&
                            lua_tointeger(state, -1) >= 0 &&
                            lua_tointeger(state, -1) < core::model_limits::asset_scenes)
                            index = static_cast<std::uint32_t>(lua_tointeger(state, -1));
                        else if (field == "sourceRevision")
                            revision = signal_string(state, -1);
                        else
                            valid = false;
                        lua_pop(state, 1);
                    }
                    valid =
                        valid && index.has_value() && revision.has_value() && !revision->empty();
                    if (valid)
                        ordinal = core::ModelSceneOrdinal{*index, std::move(*revision)};
                }
            } else if (key == "roots") {
                const auto size = lua_rawlen(state, -1);
                valid =
                    lua_istable(state, -1) && size > 0 && size <= core::model_limits::scene_nodes;
                if (valid) {
                    roots.emplace();
                    const auto table = lua_absindex(state, -1);
                    lua_pushnil(state);
                    std::size_t entries = 0;
                    while (lua_next(state, table) != 0) {
                        valid &= lua_isinteger(state, -2) && lua_tointeger(state, -2) > 0 &&
                                 static_cast<std::size_t>(lua_tointeger(state, -2)) <= size;
                        ++entries;
                        lua_pop(state, 1);
                    }
                    valid &= entries == size;
                    for (std::size_t i = 1; valid && i <= size; ++i) {
                        lua_rawgeti(state, table, static_cast<lua_Integer>(i));
                        auto name = signal_string(state, -1);
                        lua_pop(state, 1);
                        if (!name || name->empty())
                            valid = false;
                        else
                            roots->push_back(std::move(*name));
                    }
                }
            } else if (key == "materialOverrides") {
                valid = model_spawn_materials(state, -1, materials, material_textures);
            } else if (key == "textureOverrides") {
                valid = lua_istable(state, -1);
                if (valid) {
                    const auto table = lua_absindex(state, -1);
                    std::size_t count = 0;
                    lua_pushnil(state);
                    while (lua_next(state, table) != 0) {
                        auto slot = signal_string(state, -2);
                        if (!slot || slot->empty() || !lua_istable(state, -1) ||
                            textures.size() >= core::model_limits::texture_slots) {
                            valid = false;
                        } else {
                            const auto channels = lua_absindex(state, -1);
                            auto& entries = textures[*slot];
                            lua_pushnil(state);
                            while (lua_next(state, channels) != 0) {
                                const auto name = signal_string(state, -2);
                                const auto channel =
                                    name ? core::parse_model_texture_channel(*name) : std::nullopt;
                                const auto image = signal_string(state, -1);
                                auto id = image ? core::AssetId::create(*image)
                                                : core::AssetId::create("");
                                if (!channel || !id || ++count > core::model_limits::texture_slots)
                                    valid = false;
                                else
                                    entries.emplace(*channel, std::move(id).value());
                                lua_pop(state, 1);
                                if (!valid) {
                                    lua_pop(state, 1);
                                    break;
                                }
                            }
                        }
                        lua_pop(state, 1);
                        if (!valid) {
                            lua_pop(state, 1);
                            break;
                        }
                    }
                }
            } else if (key != "asset" && key != "parent" && key != "position" && key != "scale" &&
                       key != "pivot" && key != "inputRegions")
                valid = false;
            if (!valid) {
                lua_pop(state, 2);
                return rejected(state, "spatial.invalid_spawn_options");
            }
            lua_pop(state, 1);
        }
        for (const auto& [key, channels] : textures)
            for (const auto& [channel, image] : channels)
                material_textures[key].insert_or_assign(channel, image);
        textures = std::move(material_textures);
        auto model = handle->context->prepare_spawn_model(
            *asset, scene ? std::optional<std::string_view>{*scene} : std::nullopt, roots, textures,
            ordinal, materials);
        if (!model) {
            auto diagnostics = std::move(model).error();
            const auto code = diagnostics.empty() ? std::string("model.spawn_rejected")
                                                  : diagnostics.front().code;
            handle->context->report_rejection(std::move(diagnostics));
            return rejected(state, code.c_str());
        }
        resources.emplace_back(*asset);
        for (const auto& [slot, channels] : textures) {
            (void)slot;
            for (const auto& [channel, image] : channels) {
                (void)channel;
                resources.emplace_back(image);
            }
        }
        auto selected = std::move(model).value();
        for (const auto& [slot, override] : materials) {
            (void)slot;
            if (override.material)
                resources.emplace_back(*override.material);
            for (const auto& texture : override.textures)
                resources.emplace_back(texture.source);
        }
        // Explicit region geometry is part of the same atomic spawn. Model
        // meshes/AABBs never implicitly become gameplay hit shapes.
        lua_pushliteral(state, "inputRegions");
        lua_rawget(state, 2);
        if (!lua_isnil(state, -1)) {
            const auto size = lua_rawlen(state, -1);
            if (!lua_istable(state, -1) || size > 64 || !selected.playback_catalog) {
                lua_pop(state, 1);
                return rejected(state, "spatial.invalid_spawn_options");
            }
            const auto table = lua_absindex(state, -1);
            bool valid = true;
            std::size_t entries = 0;
            lua_pushnil(state);
            while (lua_next(state, table) != 0) {
                valid &= lua_isinteger(state, -2) && lua_tointeger(state, -2) > 0 &&
                         static_cast<std::size_t>(lua_tointeger(state, -2)) <= size;
                ++entries;
                lua_pop(state, 1);
            }
            valid &= entries == size;
            for (std::size_t i = 1; valid && i <= size; ++i) {
                lua_rawgeti(state, table, static_cast<lua_Integer>(i));
                const auto options = lua_absindex(state, -1);
                std::optional<core::InputRegionId> id;
                std::string shape = "box";
                std::string selector;
                Rect bounds{-.5f, -.5f, 1, 1};
                valid = lua_istable(state, options) && spawn_id(state, "id", id, options) && id &&
                        spawn_string(state, "shape", shape, options) &&
                        spawn_string(state, "modelNode", selector, options);
                if (valid) {
                    core::InputRegion region{*id, bounds};
                    if (shape == "box") {
                        core::InputBox box{{-.5f, -.5f, -.5f}, {.5f, .5f, .5f}};
                        valid = spawn_vector(state, "minimum", box.minimum, options) &&
                                spawn_vector(state, "maximum", box.maximum, options);
                        region.shape = box;
                    } else if (shape == "rect") {
                        valid = spawn_rect(state, bounds, options);
                        region.shape = bounds;
                    } else
                        valid = false;
                    if (valid && !selector.empty()) {
                        region.model_node = selected.resolve_node(selector);
                        const auto ancestry =
                            region.model_node ? core::model_tracking_ancestry(
                                                    *selected.playback_catalog, *region.model_node)
                                              : std::nullopt;
                        valid = ancestry.has_value();
                        if (ancestry)
                            selected.playback_catalog->gameplay_tracked_ancestors.insert(
                                ancestry->begin(), ancestry->end());
                    }
                    if (valid)
                        root.attachments.emplace_back(std::move(region));
                }
                lua_pop(state, 1);
            }
            if (!valid) {
                lua_pop(state, 1);
                return rejected(state, "spatial.invalid_spawn_options");
            }
        }
        lua_pop(state, 1);
        root.attachments.emplace_back(std::move(selected));
    } else if constexpr (Kind == SpawnKind::Text) {
        std::string value;
        core::StageText text{.content = {core::InlineText{}}};
        if (!spawn_string(state, "text", value) || !spawn_id(state, "style", text.style) ||
            !spawn_rect(state, text.bounds))
            return rejected(state, "spatial.invalid_spawn_options");
        if (text.style)
            resources.emplace_back(*text.style);
        if (!spawn_id(state, "material", material))
            return rejected(state, "spatial.invalid_spawn_options");
        if (material) {
            text.transient_material = *material;
            resources.emplace_back(*material);
        }
        text.content.source = core::InlineText{std::move(value)};
        root.attachments.emplace_back(std::move(text));
    } else if constexpr (Kind == SpawnKind::Region) {
        std::optional<core::InputRegionId> region;
        std::string shape = "rect";
        Rect bounds{0, 0, 1, 1};
        if (!spawn_id(state, "id", region) || !spawn_string(state, "shape", shape) ||
            (shape != "rect" && shape != "box") || !spawn_rect(state, bounds))
            return rejected(state, "spatial.invalid_spawn_options");
        core::InputRegion input{region.value_or(core::InputRegionId::create("input").value()),
                                bounds};
        if (shape == "box") {
            core::InputBox box{{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}};
            if (!spawn_vector(state, "minimum", box.minimum) ||
                !spawn_vector(state, "maximum", box.maximum))
                return rejected(state, "spatial.invalid_spawn_options");
            input.shape = box;
        }
        root.attachments.emplace_back(std::move(input));
    } else if constexpr (Kind == SpawnKind::Collider) {
        const auto space = handle->context->stage_space();
        if (!space)
            return rejected(state, "spatial.transient_unavailable");
        luaL_checkstack(state, 12, nullptr);
        auto collider = spawn_collider_options(state, *space == core::StageSpace::Canvas2D);
        if (!collider)
            return rejected(state, "spatial.invalid_spawn_options");
        root.attachments.emplace_back(std::move(*collider));
    } else if constexpr (Kind == SpawnKind::Composition) {
        if (!spawn_id(state, "composition", root.composition) || !root.composition)
            return rejected(state, "spatial.invalid_spawn_options");
        resources.emplace_back(*root.composition);
    }
    auto spawned = handle->context->spawn(std::move(root), resources, parent);
    if (!spawned) {
        auto diagnostics = std::move(spawned).error();
        const auto code =
            diagnostics.empty() ? std::string("spatial.spawn_rejected") : diagnostics.front().code;
        handle->context->report_rejection(std::move(diagnostics));
        return rejected(state, code.c_str());
    }
    return push_node(state, *handle, handle->context->resolve(spawned.value()));
}

int destroy_node(lua_State* state)
{
    const auto* handle = node_handle(state);
    if (!handle)
        return rejected(state, "spatial.stale_node");
    auto result = handle->context->destroy(handle->id);
    if (!result) {
        auto diagnostics = std::move(result).error();
        const auto code = diagnostics.empty() ? std::string("spatial.destroy_rejected")
                                              : diagnostics.front().code;
        handle->context->report_rejection(std::move(diagnostics));
        return rejected(state, code.c_str());
    }
    lua_pushboolean(state, 1);
    return 1;
}

int child_node(lua_State* state)
{
    const auto* handle = node_handle(state);
    const auto path = signal_string(state, 2);
    return handle && path ? push_node(state, ContextHandle{handle->context},
                                      handle->context->node(handle->id, *path))
                          : rejected(state, "spatial.invalid_controller_path");
}

int play_sfx(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    if (!handle)
        return rejected(state, "spatial.invalid_controller_context");
    std::optional<core::AssetId> asset;
    if (lua_istable(state, 2)) {
        if (!spawn_id(state, "asset", asset))
            return rejected(state, "stage.sfx_options");
    } else {
        const auto id = signal_string(state, 2);
        if (id) {
            auto parsed = core::AssetId::create(*id);
            if (parsed)
                asset = std::move(parsed).value();
        }
        if (lua_isnoneornil(state, 3)) {
            lua_settop(state, 2);
            lua_newtable(state);
        }
        if (!lua_istable(state, 3))
            return rejected(state, "stage.sfx_options");
        lua_pushvalue(state, 3);
        lua_replace(state, 2);
        lua_settop(state, 2);
    }
    std::string clock;
    if (!asset || !spawn_string(state, "clock", clock))
        return rejected(state, "stage.sfx_options");
    std::optional<core::LayoutClockDomain> domain;
    if (clock == "gameplay")
        domain = core::LayoutClockDomain::Gameplay;
    else if (clock == "unscaled")
        domain = core::LayoutClockDomain::UnscaledPresentation;
    else if (!clock.empty())
        return rejected(state, "stage.sfx_options");
    const auto option = [&](const char* key, float fallback) -> std::optional<float> {
        lua_pushstring(state, key);
        lua_rawget(state, 2);
        auto value = lua_isnil(state, -1) ? std::optional{fallback} : number(state, -1);
        lua_pop(state, 1);
        return value;
    };
    const auto gain = option("gain", 1), pan = option("pan", 0);
    if (!gain || !pan)
        return rejected(state, "stage.sfx_options");
    std::optional<core::ControllerSfxSpatial> spatial;
    lua_pushliteral(state, "spatial_binding");
    lua_rawget(state, 2);
    if (!lua_isnil(state, -1)) {
        using namespace detail::audio_spatial_options;
        if (!fields(state, -1, {"node", "sampling", "mode", "attenuation", "cone"}))
            return rejected(state, "stage.sfx_options");
        lua_pushliteral(state, "node");
        lua_rawget(state, -2);
        const auto* node = static_cast<NodeHandle*>(luaL_testudata(state, -1, node_type));
        if (!node || node->context != handle->context)
            return rejected(state, "spatial.stale_node");
        lua_pop(state, 1);
        spatial.emplace(core::ControllerSfxSpatial{node->id});
        if (!settings(state, -1, *spatial))
            return rejected(state, "stage.sfx_options");
    }
    lua_pop(state, 1);
    auto result = handle->context->play_sfx(*asset, domain, *gain, *pan, spatial);
    if (!result) {
        auto diagnostics = std::move(result).error();
        const auto code =
            diagnostics.empty() ? std::string("stage.sfx_rejected") : diagnostics.front().code;
        handle->context->report_rejection(std::move(diagnostics));
        return rejected(state, code.c_str());
    }
    lua_pushboolean(state, true);
    return 1;
}

template<class Id> std::optional<core::CompositionValue> signal_id(lua_State* state, int index)
{
    auto text = signal_string(state, index);
    if (!text)
        return std::nullopt;
    auto id = Id::create(std::move(*text));
    return id ? std::optional<core::CompositionValue>{std::move(id).value()} : std::nullopt;
}

std::optional<core::CompositionValue> signal_value(lua_State* state, int index,
                                                   core::CompositionInputKind kind)
{
    using K = core::CompositionInputKind;
    using V = core::CompositionValue;
    index = lua_absindex(state, index);
    switch (kind) {
    case K::Boolean:
        if (lua_isboolean(state, index))
            return V{lua_toboolean(state, index) != 0};
        break;
    case K::Integer:
        if (lua_isinteger(state, index))
            return V{static_cast<std::int64_t>(lua_tointeger(state, index))};
        break;
    case K::Number:
        if (lua_type(state, index) == LUA_TNUMBER) {
            const auto value = static_cast<double>(lua_tonumber(state, index));
            if (std::isfinite(value))
                return V{value};
        }
        break;
    case K::String:
    case K::Enum:
        if (auto value = signal_string(state, index))
            return V{std::move(*value)};
        break;
    case K::Asset:
        return signal_id<core::AssetId>(state, index);
    case K::Animation:
        return signal_id<core::AnimationId>(state, index);
    case K::Material:
        return signal_id<core::MaterialId>(state, index);
    case K::MotionTrack:
        return signal_id<core::MotionTrackId>(state, index);
    case K::TextStyle:
        return signal_id<core::TextStyleId>(state, index);
    case K::Vec2:
    case K::Vec3:
    case K::Color: {
        const std::size_t size = kind == K::Vec2 ? 2 : kind == K::Vec3 ? 3 : 4;
        if (!lua_istable(state, index) || lua_rawlen(state, index) != size)
            break;
        std::array<float, 4> values{};
        for (std::size_t i = 0; i < size; ++i) {
            lua_rawgeti(state, index, static_cast<lua_Integer>(i + 1));
            const auto value = number(state, -1);
            lua_pop(state, 1);
            if (!value)
                return std::nullopt;
            values[i] = *value;
        }
        if (kind == K::Vec2)
            return V{Vec2{values[0], values[1]}};
        if (kind == K::Vec3)
            return V{Vec3{values[0], values[1], values[2]}};
        return V{Color{values[0], values[1], values[2], values[3]}};
    }
    }
    return std::nullopt;
}

int finish_hud_patch(lua_State* state, StageControllerContext& context,
                     core::PersistableValue::Object patch)
{
    const auto applied = context.patch_hud(std::move(patch));
    if (!applied)
        return rejected(state, applied.error().front().code.c_str());
    lua_pushboolean(state, true);
    return 1;
}

// The field's declared shape tells `{}` in an Array field from an empty object.
bool read_hud_field(lua_State* state, int index, const core::LayoutHudContract& hud,
                    std::string name, core::PersistableValue::Object& patch)
{
    const auto field = std::ranges::find(hud.fields, name, &core::LayoutHudFieldDefinition::id);
    auto value = detail::persistable_value_at(state, index,
                                              field != hud.fields.end() ? &field->shape : nullptr);
    if (!value)
        return false;
    patch.emplace_back(std::move(name), std::move(*value.value_if()));
    return true;
}

int set_hud_value(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto* hud = handle ? handle->context->hud_contract() : nullptr;
    if (!hud)
        return rejected(state, "layout.hud_unavailable");
    auto name = signal_string(state, 2);
    core::PersistableValue::Object patch;
    if (!name || lua_gettop(state) != 3 || !read_hud_field(state, 3, *hud, std::move(*name), patch))
        return rejected(state, "layout.hud_invalid_patch");
    return finish_hud_patch(state, *handle->context, std::move(patch));
}

int patch_hud(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto* hud = handle ? handle->context->hud_contract() : nullptr;
    if (!hud)
        return rejected(state, "layout.hud_unavailable");
    if (!lua_istable(state, 2))
        return rejected(state, "layout.hud_invalid_patch");
    core::PersistableValue::Object patch;
    lua_pushnil(state);
    while (lua_next(state, 2) != 0) {
        auto name = signal_string(state, -2);
        if (!name || !read_hud_field(state, lua_gettop(state), *hud, std::move(*name), patch)) {
            lua_pop(state, 2);
            return rejected(state, "layout.hud_invalid_patch");
        }
        lua_pop(state, 1);
    }
    return finish_hud_patch(state, *handle->context, std::move(patch));
}

int emit_signal(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    auto name = signal_string(state, 2);
    const auto* contract = handle && name ? handle->context->signal_contract(*name) : nullptr;
    if (!contract || (!lua_istable(state, 3) && !(lua_isnoneornil(state, 3) && contract->empty())))
        return rejected(state, "composition.invalid_controller_signal");
    core::CompositionInputs payload;
    if (lua_istable(state, 3)) {
        lua_pushnil(state);
        while (lua_next(state, 3) != 0) {
            auto key = signal_string(state, -2);
            const auto field = key ? contract->find(*key) : contract->end();
            auto value = field != contract->end() ? signal_value(state, -1, field->second.kind)
                                                  : std::nullopt;
            if (!value) {
                lua_pop(state, 2);
                return rejected(state, "composition.invalid_controller_signal_payload");
            }
            payload.emplace(std::move(*key), std::move(*value));
            lua_pop(state, 1);
        }
    }
    if (!handle->context->emit_signal(std::move(*name), std::move(payload)))
        return rejected(state, "composition.controller_signal_denied");
    lua_pushboolean(state, true);
    return 1;
}

int finish_activity(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    auto name = signal_string(state, 2);
    const auto* contract = handle ? handle->context->activity_contract() : nullptr;
    if (!contract || !name)
        return rejected(state, "stage.activity_completion_denied");
    const auto found = contract->outcomes.find(*name);
    if (found == contract->outcomes.end())
        return rejected(state, "stage.invalid_activity_outcome");
    std::optional<core::CompositionValue> payload;
    if (found->second) {
        payload = signal_value(state, 3, found->second->kind);
        if (!payload)
            return rejected(state, "stage.invalid_activity_payload");
    } else if (!lua_isnoneornil(state, 3))
        return rejected(state, "stage.invalid_activity_payload");
    if (!handle->context->finish_activity(std::move(*name), std::move(payload)))
        return rejected(state, "stage.activity_completion_denied");
    lua_pushboolean(state, true);
    return 1;
}

int cancel_activity(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    if (!handle || !handle->context->cancel_activity())
        return rejected(state, "stage.activity_cancel_denied");
    lua_pushboolean(state, true);
    return 1;
}

void push_activity_value(lua_State* state, const core::CompositionValue& value)
{
    std::visit(
        [&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, bool>)
                lua_pushboolean(state, item);
            else if constexpr (std::is_same_v<T, std::int64_t>)
                lua_pushinteger(state, item);
            else if constexpr (std::is_same_v<T, double>)
                lua_pushnumber(state, item);
            else if constexpr (std::is_same_v<T, std::string>)
                lua_pushlstring(state, item.data(), item.size());
            else if constexpr (requires { item.text(); })
                lua_pushlstring(state, item.text().data(), item.text().size());
            else {
                const auto values = [&] {
                    if constexpr (std::is_same_v<T, Vec2>)
                        return std::array{item.x, item.y};
                    else if constexpr (std::is_same_v<T, Vec3>)
                        return std::array{item.x, item.y, item.z};
                    else
                        return std::array{item.r, item.g, item.b, item.a};
                }();
                lua_createtable(state, static_cast<int>(values.size()), 0);
                for (std::size_t i = 0; i < values.size(); ++i) {
                    lua_pushnumber(state, values[i]);
                    lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
                }
            }
        },
        value);
}

core::StageControllerKey input_key(lua_State* state, int index)
{
    std::size_t size = 0;
    const auto* value =
        lua_type(state, index) == LUA_TSTRING ? lua_tolstring(state, index, &size) : nullptr;
    return value ? core::stage_controller_key_from_name({value, size})
                 : core::StageControllerKey::Unknown;
}

int is_down(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto key = input_key(state, 2);
    if (!handle || key == core::StageControllerKey::Unknown)
        return rejected(state, "spatial.invalid_controller_key");
    lua_pushboolean(state, handle->context->is_down(key));
    return 1;
}

int axis(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto negative = input_key(state, 2), positive = input_key(state, 3);
    if (!handle || negative == core::StageControllerKey::Unknown ||
        positive == core::StageControllerKey::Unknown)
        return rejected(state, "spatial.invalid_controller_key");
    lua_pushinteger(state, static_cast<int>(handle->context->is_down(positive)) -
                               static_cast<int>(handle->context->is_down(negative)));
    return 1;
}

bool read_deadzone(lua_State* state, int index, float& out)
{
    if (lua_isnoneornil(state, index)) {
        out = 0.0f;
        return true;
    }
    if (lua_type(state, index) != LUA_TNUMBER)
        return false;
    const double value = lua_tonumber(state, index);
    if (!std::isfinite(value) || value < 0.0 || value >= 1.0)
        return false;
    out = static_cast<float>(value);
    return true;
}

int analog_axis(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    std::size_t size = 0;
    const auto* name = lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    const auto which = name ? core::stage_controller_analog_axis_from_name({name, size})
                            : core::StageControllerAnalogAxis::Unknown;
    if (!handle || which == core::StageControllerAnalogAxis::Unknown)
        return rejected(state, "spatial.invalid_analog_axis");
    float deadzone = 0.0f;
    if (!read_deadzone(state, 3, deadzone))
        return rejected(state, "spatial.invalid_deadzone");
    lua_pushnumber(state, handle->context->analog_axis(which, deadzone));
    return 1;
}

int stick(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    std::size_t size = 0;
    const auto* name = lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    const auto which = name ? core::stage_controller_stick_from_name({name, size})
                            : core::StageControllerStick::Unknown;
    if (!handle || which == core::StageControllerStick::Unknown)
        return rejected(state, "spatial.invalid_stick");
    float deadzone = 0.0f;
    if (!read_deadzone(state, 3, deadzone))
        return rejected(state, "spatial.invalid_deadzone");
    const auto value = handle->context->stick(which, deadzone);
    lua_createtable(state, 0, 2);
    lua_pushnumber(state, value.x);
    lua_setfield(state, -2, "x");
    lua_pushnumber(state, value.y);
    lua_setfield(state, -2, "y");
    return 1;
}

int is_action_down(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    std::size_t size = 0;
    const auto* name = lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    if (!handle || !name || !handle->context->knows_action({name, size}))
        return rejected(state, "stage.unknown_input_action");
    lua_pushboolean(state, handle->context->is_action_down({name, size}));
    return 1;
}

int pointer(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto value = handle ? handle->context->pointer() : std::nullopt;
    if (!value) {
        lua_pushnil(state);
        return 1;
    }
    lua_createtable(state, 0, 2);
    lua_pushnumber(state, value->x);
    lua_setfield(state, -2, "x");
    lua_pushnumber(state, value->y);
    lua_setfield(state, -2, "y");
    return 1;
}

ContextHandle* cursor_context(lua_State* state)
{
    return static_cast<ContextHandle*>(luaL_testudata(state, lua_upvalueindex(1), context_type));
}

int cursor_set(lua_State* state)
{
    auto* handle = cursor_context(state);
    auto name = signal_string(state, lua_istable(state, 1) ? 2 : 1);
    if (!handle || !name || !handle->context->set_cursor(std::move(*name)))
        return rejected(state, "stage.invalid_controller_cursor");
    lua_pushboolean(state, true);
    return 1;
}

int cursor_clear(lua_State* state)
{
    auto* handle = cursor_context(state);
    if (!handle || !handle->context->clear_cursor())
        return rejected(state, "stage.stale_controller_cursor");
    lua_pushboolean(state, true);
    return 1;
}

int cursor_set_image(lua_State* state)
{
    auto* handle = cursor_context(state);
    const int index = lua_istable(state, 1) ? 2 : 1;
    auto name = signal_string(state, index);
    if (!handle || !name)
        return rejected(state, "stage.invalid_controller_cursor");
    auto asset = core::AssetId::create(*name);
    if (!asset)
        return rejected(state, "stage.invalid_controller_cursor");
    std::optional<std::uint32_t> x, y;
    if (!lua_isnoneornil(state, index + 1)) {
        if (!lua_istable(state, index + 1))
            return rejected(state, "stage.invalid_controller_cursor_hotspot");
        const auto read = [&](const char* field, std::optional<std::uint32_t>& target) {
            lua_pushstring(state, field);
            lua_rawget(state, index + 1);
            const auto value = lua_tointeger(state, -1);
            const bool valid =
                lua_isnil(state, -1) ||
                (lua_isinteger(state, -1) && value >= 0 &&
                 static_cast<std::uint64_t>(value) <= std::numeric_limits<std::uint32_t>::max());
            if (valid && !lua_isnil(state, -1))
                target = static_cast<std::uint32_t>(value);
            lua_pop(state, 1);
            return valid;
        };
        if (!read("hotspot_x", x) || !read("hotspot_y", y) || x.has_value() != y.has_value())
            return rejected(state, "stage.invalid_controller_cursor_hotspot");
    }
    if (!handle->context->set_cursor_image(std::move(asset).value(), x, y))
        return rejected(state, "stage.controller_cursor_image_denied");
    lua_pushboolean(state, true);
    return 1;
}

int context_input(lua_State* state)
{
    lua_pushvalue(state, 1);
    return 1;
}

int context_inputs(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto* inputs = handle ? handle->context->activity_inputs() : nullptr;
    if (!inputs) {
        lua_pushnil(state);
        return 1;
    }
    lua_newtable(state);
    for (const auto& [name, value] : *inputs) {
        push_activity_value(state, value);
        lua_setfield(state, -2, name.c_str());
    }
    return 1;
}

int context_cursor(lua_State* state)
{
    lua_newtable(state);
    for (const auto& method : std::array<luaL_Reg, 3>{
             {{"set", cursor_set}, {"set_image", cursor_set_image}, {"clear", cursor_clear}}}) {
        lua_pushvalue(state, 1);
        lua_pushcclosure(state, method.func, 1);
        lua_setfield(state, -2, method.name);
    }
    return 1;
}

int context_index(lua_State* state)
{
    lua_pushvalue(state, 2);
    lua_rawget(state, lua_upvalueindex(2));
    if (auto getter = lua_tocfunction(state, -1)) {
        lua_pop(state, 1);
        return getter(state);
    }
    lua_pop(state, 1);
    lua_pushvalue(state, 2);
    lua_rawget(state, lua_upvalueindex(1));
    return 1;
}

void metatable(lua_State* state, const char* name, lua_CFunction gc, const luaL_Reg* methods)
{
    if (luaL_newmetatable(state, name)) {
        lua_pushcfunction(state, gc);
        lua_setfield(state, -2, "__gc");
        lua_pushliteral(state, "Stage Controller handle");
        lua_setfield(state, -2, "__metatable");
        lua_newtable(state);
        luaL_setfuncs(state, methods, 0);
        if (std::string_view(name) == context_type) {
            static constexpr luaL_Reg getters[] = {{"input", context_input},
                                                   {"inputs", context_inputs},
                                                   {"cursor", context_cursor},
                                                   {nullptr, nullptr}};
            luaL_newlib(state, getters);
            lua_pushcclosure(state, context_index, 2);
        }
        lua_setfield(state, -2, "__index");
    }
    lua_pop(state, 1);
}

} // namespace

void merge_controller_samples(ControllerSamples& target, const ControllerSamples& source)
{
    for (const auto& [id, value] : source) {
        auto& destination = target[id];
        merge_transform(destination.transform, value.transform);
        // Resolve each owner's clips before its manual writes, then merge that
        // owner's channels over earlier Controllers. Keeping two separately
        // accumulated layers would give a parent's manual writes precedence
        // over a child's clip on the same channel.
        for (const auto& [node, transform] : value.model_clip_nodes)
            merge_transform(destination.model_nodes[node], transform);
        for (const auto& [node, transform] : value.model_nodes)
            merge_transform(destination.model_nodes[node], transform);
        for (const auto& [node, visible] : value.model_node_visibility)
            destination.model_node_visibility.insert_or_assign(node, visible);
        // Each Controller's logical morph overrides have already been resolved
        // into its physical sample. Merge the resolved channels in owner order
        // so aliases and overlapping multi-mesh bindings arbitrate per target.
        for (const auto& [channel, weight] : value.model_clip_morphs)
            destination.model_clip_morphs.insert_or_assign(channel, weight);
        for (const auto& [name, weight] : value.model_humanoid.expressions)
            destination.model_humanoid.expressions.insert_or_assign(name, weight);
        if (value.model_humanoid.look_at)
            destination.model_humanoid.look_at = value.model_humanoid.look_at;
        if (value.model_gaze)
            destination.model_gaze = value.model_gaze;
        if (value.model_pointer_gaze)
            destination.model_pointer_gaze = value.model_pointer_gaze;
        if (!value.model_ik.empty())
            destination.model_ik = value.model_ik;
        if (value.model_wind)
            destination.model_wind = value.model_wind;
        destination.model_activity_local |= value.model_activity_local;
        if (value.visible)
            destination.visible = value.visible;
        if (value.opacity)
            destination.opacity = value.opacity;
        if (value.text_reveal)
            destination.text_reveal = value.text_reveal;
        if (value.text_content)
            destination.text_content = value.text_content;
        if (value.camera_zoom)
            destination.camera_zoom = value.camera_zoom;
        if (value.camera_fov)
            destination.camera_fov = value.camera_fov;
        core::merge_light_override(destination.light, value.light);
        core::merge_stage_parameters(destination.stage_parameters, value.stage_parameters);
        for (const auto& [parameter, parameter_value] : value.material_parameters)
            destination.material_parameters.insert_or_assign(parameter, parameter_value);
        for (const auto& [region, admits] : value.region_admission)
            destination.region_admission.insert_or_assign(region, admits);
        for (const auto& [collider, written] : value.colliders) {
            auto& merged = destination.colliders[collider];
            if (written.enabled)
                merged.enabled = written.enabled;
            if (written.layers)
                merged.layers = written.layers;
        }
    }
}

namespace {
template<class T>
core::Result<T, core::Diagnostics> transient_failure(std::string code, std::string message)
{
    return core::Result<T, core::Diagnostics>::failure(
        {{.code = std::move(code), .message = std::move(message)}});
}
} // namespace

core::StageSnapshot StageControllerTransientForest::compose(const core::StageSnapshot& base) const
{
    return compose_without(base, {});
}

core::StageSnapshot StageControllerTransientForest::compose_without(
    const core::StageSnapshot& base, const std::set<core::StageOccurrenceId>& excluded) const
{
    auto candidate = base;
    for (auto& stage : candidate.stages) {
        std::set<core::StageOccurrenceId> live;
        for (const auto& node : stage.nodes)
            live.insert(node.occurrence);
        for (const auto& [owner, tree] : m_owned) {
            if (!live.contains(owner))
                continue;
            for (const auto& node : tree.nodes) {
                if (excluded.contains(node.occurrence) || !node.parent ||
                    !live.contains(*node.parent))
                    continue;
                stage.nodes.push_back(node);
                live.insert(node.occurrence);
                if (const auto* composition =
                        std::get_if<core::CompositionId>(&node.authored.record))
                    if (const auto tracks = tree.composition_motion_tracks.find(*composition);
                        tracks != tree.composition_motion_tracks.end())
                        stage.composition_motion_tracks.try_emplace(*composition, tracks->second);
            }
        }
    }
    return candidate;
}

void StageControllerTransientForest::append_live(
    std::vector<const core::MountedStageNode*>& nodes) const
{
    if (m_owned.empty())
        return;
    std::set<core::StageOccurrenceId> live;
    for (const auto* node : nodes)
        live.insert(node->occurrence);
    for (const auto& [owner, tree] : m_owned) {
        if (!live.contains(owner))
            continue;
        for (const auto& node : tree.nodes)
            if (node.parent && live.contains(*node.parent)) {
                nodes.push_back(&node);
                live.insert(node.occurrence);
            }
    }
}

const core::MountedStageNode*
StageControllerTransientForest::resolve(core::StageOccurrenceId owner,
                                        core::StageOccurrenceId id) const
{
    const auto tree = m_owned.find(owner);
    if (tree == m_owned.end())
        return nullptr;
    const auto found =
        std::ranges::find(tree->second.nodes, id, &core::MountedStageNode::occurrence);
    return found == tree->second.nodes.end() ? nullptr : &*found;
}

void StageControllerTransientForest::prune(const core::StageSnapshot& base)
{
    if (m_owned.empty())
        return;
    std::set<core::StageOccurrenceId> live;
    for (const auto& stage : base.stages)
        for (const auto& node : stage.nodes)
            if (!node.transient)
                live.insert(node.occurrence);
    for (auto entry = m_owned.begin(); entry != m_owned.end();) {
        if (!live.contains(entry->first)) {
            entry = m_owned.erase(entry);
            continue;
        }
        auto& tree = entry->second;
        // Trees are parent-first. A removed parent cannot keep consuming the
        // owner's or aggregate budget, nor can its descendants become live again.
        auto parents = live;
        std::erase_if(tree.nodes, [&](const auto& node) {
            if (!node.parent || !parents.contains(*node.parent))
                return true;
            parents.insert(node.occurrence);
            return false;
        });
        std::erase_if(tree.composition_motion_tracks, [&](const auto& track) {
            return std::ranges::none_of(tree.nodes, [&](const auto& node) {
                const auto* composition = std::get_if<core::CompositionId>(&node.authored.record);
                return composition && *composition == track.first;
            });
        });
        if (tree.nodes.empty())
            entry = m_owned.erase(entry);
        else
            ++entry;
    }
}

core::Result<core::StageOccurrenceId, core::Diagnostics>
StageControllerTransientForest::spawn(const core::SpatialDefinitions& definitions,
                                      const core::StageSnapshot& base,
                                      core::StageOccurrenceId owner, core::StageOccurrenceId parent,
                                      core::StageNode root, std::size_t owner_limit)
{
    using Result = core::Result<core::StageOccurrenceId, core::Diagnostics>;
    if (!m_admit)
        return transient_failure<core::StageOccurrenceId>(
            "spatial.transient_unavailable", "Transient presentation admission unavailable");
    const auto weight = [](const auto& nodes) {
        std::pair<std::size_t, std::size_t> result{}; // weighted nodes, Model occurrences
        for (const auto& node : nodes) {
            const auto* model = attachment<core::Model>(&node);
            result.first += model ? std::max(1u, model->active_node_count.value_or(0)) : 1u;
            if (model)
                ++result.second;
        }
        return result;
    };
    std::size_t total = 0;
    for (const auto& [_, tree] : m_owned)
        total += weight(tree.nodes).first;
    const auto owned = m_owned.find(owner);
    const auto [count, models] = owned == m_owned.end() ? std::pair<std::size_t, std::size_t>{}
                                                        : weight(owned->second.nodes);
    if (count >= owner_limit || total >= core::max_stage_transient_nodes)
        return transient_failure<core::StageOccurrenceId>("spatial.node_limit",
                                                          "Transient node budget exhausted");
    const auto limit = std::min(owner_limit - count, core::max_stage_transient_nodes - total);
    auto candidate = compose(base);
    auto stage = std::ranges::find_if(candidate.stages, [&](const auto& mounted) {
        return std::ranges::any_of(mounted.nodes,
                                   [&](const auto& node) { return node.occurrence == owner; });
    });
    if (stage == candidate.stages.end())
        return transient_failure<core::StageOccurrenceId>("spatial.stale_node",
                                                          "Controller is not mounted");
    auto expanded =
        core::prepare_stage_transient_subtree(definitions, *stage, parent, std::move(root), limit);
    if (!expanded)
        return Result::failure(std::move(expanded).error());
    auto subtree = std::move(expanded).value();
    for (const auto& node : subtree.nodes)
        if (const auto* model = attachment<core::Model>(&node); model && !model->active_node_count)
            return transient_failure<core::StageOccurrenceId>(
                "model.spawn_catalog", "Transient Model is missing its certified node count.");
    const auto [new_nodes, new_models] = weight(subtree.nodes);
    if (new_nodes > limit || models + new_models > core::max_stage_controller_live_models)
        return transient_failure<core::StageOccurrenceId>(
            "spatial.node_limit", "Transient Model node or occurrence budget exhausted.");
    const auto id = subtree.nodes.front().occurrence;
    stage->nodes.insert(stage->nodes.end(), subtree.nodes.begin(), subtree.nodes.end());
    for (const auto& [composition, tracks] : subtree.composition_motion_tracks)
        stage->composition_motion_tracks.try_emplace(composition, tracks);
    auto admitted = m_admit(candidate);
    if (!admitted)
        return Result::failure(std::move(admitted).error());
    if (m_allocated_nodes)
        *m_allocated_nodes += static_cast<std::uint32_t>(subtree.nodes.size());
    auto& tree = m_owned[owner];
    tree.nodes.insert(tree.nodes.end(), std::make_move_iterator(subtree.nodes.begin()),
                      std::make_move_iterator(subtree.nodes.end()));
    tree.composition_motion_tracks.merge(subtree.composition_motion_tracks);
    return Result::success(id);
}

core::Result<void, core::Diagnostics>
StageControllerTransientForest::destroy(const core::StageSnapshot& base,
                                        core::StageOccurrenceId owner, core::StageOccurrenceId id)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto owned = m_owned.find(owner);
    if (!m_admit || owned == m_owned.end() || !resolve(owner, id))
        return transient_failure<void>("spatial.stale_node",
                                       "Node is not an owned transient occurrence");
    auto& tree = owned->second;
    std::set<core::StageOccurrenceId> removed{id};
    for (const auto& node : tree.nodes)
        if (node.parent && removed.contains(*node.parent))
            removed.insert(node.occurrence);
    auto candidate = compose_without(base, removed);
    auto admitted = m_admit(candidate);
    if (!admitted)
        return admitted;
    std::erase_if(tree.nodes, [&](const auto& node) { return removed.contains(node.occurrence); });
    if (tree.nodes.empty())
        m_owned.erase(owner);
    else
        std::erase_if(tree.composition_motion_tracks, [&](const auto& entry) {
            return std::ranges::none_of(tree.nodes, [&](const auto& node) {
                return node.authored.record == decltype(node.authored.record){entry.first};
            });
        });
    return Result::success();
}

core::Result<core::StageOccurrenceId, core::Diagnostics>
StageControllerContext::spawn(core::StageNode root,
                              std::span<const core::FeatureDependency> resources,
                              std::optional<core::StageOccurrenceId> parent)
{
    const auto* controller = attachment<core::StageControllerAttachment>(resolve(m_owner));
    if (!controller || !m_snapshot || !m_project || !m_project.spatial() || !m_transients)
        return transient_failure<core::StageOccurrenceId>("spatial.transient_unavailable",
                                                          "No live transient controller context");
    const auto target = parent.value_or(m_owner);
    if (!resolve(target))
        return transient_failure<core::StageOccurrenceId>("spatial.stale_node",
                                                          "Invalid transient parent");
    if (!resources.empty()) {
        const auto* graph = m_project.feature_contract();
        if (!graph)
            return transient_failure<core::StageOccurrenceId>(
                "spatial.resource_not_admitted", "Controller has no resource allowlist");
        const auto allowed = graph->controller_allowlist(*m_snapshot, m_owner);
        if (!allowed)
            return core::Result<core::StageOccurrenceId, core::Diagnostics>::failure(
                allowed.error());
        for (const auto& resource : resources) {
            if (!allowed.value().admitted.contains(resource))
                return transient_failure<core::StageOccurrenceId>(
                    "spatial.resource_not_admitted",
                    "Controller resource is not admitted: " +
                        std::visit([](const auto& id) { return id.text(); }, resource));
            // Direct Model identity is distinct from Image texture inputs.
            if (const auto* asset = std::get_if<core::AssetId>(&resource)) {
                const auto* record = m_project.find_asset(*asset);
                const auto* model = [&]() -> const core::Model* {
                    for (const auto& item : root.attachments)
                        if (const auto* value = std::get_if<core::Model>(&item))
                            return value;
                    return nullptr;
                }();
                const auto kind = model && model->asset == *asset
                                      ? core::compiled::AssetKind::Model
                                      : core::compiled::AssetKind::Image;
                if (!record || record->kind != kind)
                    return transient_failure<core::StageOccurrenceId>(
                        "spatial.resource_kind",
                        "Incorrect transient visual Asset kind: " + asset->text());
            }
        }
    }
    m_collider_nodes_changed = true; // Transient Nodes may move in memory.
    invalidate_geometry();
    return m_transients->spawn(*m_project.spatial(), *m_snapshot, m_owner, target, std::move(root),
                               controller->max_transient_nodes);
}

core::Result<core::Model, core::Diagnostics> StageControllerContext::prepare_spawn_model(
    const core::AssetId& asset, std::optional<std::string_view> scene,
    const std::optional<std::vector<std::string>>& roots, const core::NamedModelTextures& textures,
    const std::optional<core::ModelSceneOrdinal>& ordinal,
    const core::NamedModelMaterials& materials) const
{
    using Result = core::Result<core::Model, core::Diagnostics>;
    if (!resolve(m_owner) || !m_project.feature_contract())
        return transient_failure<core::Model>("spatial.transient_unavailable",
                                              "No live Model Controller context.");
    auto allowed = m_project.feature_contract()->controller_allowlist(*m_snapshot, m_owner);
    if (!allowed)
        return Result::failure(std::move(allowed).error());
    if (!allowed.value().admitted.contains(asset))
        return transient_failure<core::Model>("spatial.resource_not_admitted",
                                              "Model Asset is not admitted.");
    const auto* record = m_project.find_asset(asset);
    if (!record || record->kind != core::compiled::AssetKind::Model)
        return transient_failure<core::Model>("spatial.resource_kind", "Expected a Model Asset.");
    if (!record->model_spawn)
        return transient_failure<core::Model>("model.spawn_catalog",
                                              "Missing Model spawn catalog.");
    for (const auto& [key, channels] : textures) {
        (void)key;
        for (const auto& [channel, image] : channels) {
            (void)channel;
            if (!allowed.value().admitted.contains(image))
                return transient_failure<core::Model>("spatial.resource_not_admitted",
                                                      "Model texture override is not admitted.");
            const auto* source = m_project.find_asset(image);
            if (!source || source->kind != core::compiled::AssetKind::Image)
                return transient_failure<core::Model>("spatial.resource_kind",
                                                      "Expected an Image texture override.");
        }
    }
    for (const auto& [key, override] : materials) {
        (void)key;
        if (override.material && !allowed.value().admitted.contains(*override.material))
            return transient_failure<core::Model>("spatial.resource_not_admitted",
                                                  "Model Material is not admitted.");
        for (const auto& texture : override.textures) {
            if (!allowed.value().admitted.contains(texture.source))
                return transient_failure<core::Model>("spatial.resource_not_admitted",
                                                      "Model Material texture is not admitted.");
            const auto* image = m_project.find_asset(texture.source);
            if (!image || image->kind != core::compiled::AssetKind::Image)
                return transient_failure<core::Model>("spatial.resource_kind",
                                                      "Expected a Model Material Image.");
        }
    }
    auto selected =
        core::select_spawn_model(*record->model_spawn, scene, roots, textures, ordinal, materials);
    if (!selected)
        return selected;
    for (const auto& [slot, override] : selected.value().material_overrides) {
        if (!override.application)
            continue;
        const auto& app = *override.application;
        auto valid = core::validate_model_slot_application(
            selected.value(), slot, m_project.find_material_interface(app.material));
        if (!valid)
            return Result::failure(std::move(valid).error());
    }
    return selected;
}

core::Result<void, core::Diagnostics> StageControllerContext::destroy(core::StageOccurrenceId id)
{
    const auto* node = resolve(id);
    if (!node || !node->transient || !m_transients)
        return transient_failure<void>("spatial.stale_node",
                                       "Node is not an owned transient occurrence");
    m_collider_nodes_changed = true;
    invalidate_geometry();
    auto destroyed = m_transients->destroy(*m_snapshot, m_owner, id);
    if (destroyed) {
        std::erase_if(m_writes, [&](const auto& entry) { return !resolve(entry.first); });
        std::erase_if(m_model_clips, [&](const auto& entry) { return !resolve(entry.first); });
    }
    return destroyed;
}

void StageControllerContext::report_rejection(core::Diagnostics diagnostics)
{
    for (auto& diagnostic : diagnostics) {
        if (m_preview && (m_diagnostics.size() >= 32 ||
                          std::ranges::any_of(m_diagnostics, [&](const auto& existing) {
                              return existing.code == diagnostic.code &&
                                     existing.message == diagnostic.message;
                          })))
            continue;
        diagnostic.severity = core::ErrorSeverity::Warning;
        m_diagnostics.push_back(std::move(diagnostic));
    }
}

core::Result<void, core::Diagnostics> StageControllerContext::play_sfx(
    const core::AssetId& asset, std::optional<core::LayoutClockDomain> clock, double gain,
    double pan, const std::optional<core::ControllerSfxSpatial>& spatial)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* controller = attachment<core::StageControllerAttachment>(resolve(m_owner));
    if (!controller || !m_project || !m_sfx || !m_project.feature_contract())
        return transient_failure<void>("stage.sfx_unavailable", "No live SFX controller context");
    const auto allowed = m_project.feature_contract()->controller_allowlist(*m_snapshot, m_owner);
    if (!allowed)
        return Result::failure(allowed.error());
    if (!allowed.value().admitted.contains(core::FeatureDependency{asset}))
        return transient_failure<void>("spatial.resource_not_admitted",
                                       "Controller SFX Asset is not admitted: " + asset.text());
    const auto* resource = m_project.find_asset(asset);
    if (!resource || resource->kind != core::compiled::AssetKind::Audio)
        return transient_failure<void>("stage.sfx_asset_kind", "SFX requires an Audio Asset");
    if (spatial) {
        if (!resolve(spatial->node))
            return transient_failure<void>("spatial.stale_node",
                                           "SFX Audio Spatial Binding Node is no longer mounted");
        if (!core::compiled::valid_audio_spatial_settings(
                spatial->mode, spatial->attenuation, spatial->cone,
                core::compiled::AudioPurpose::SoundEffect, pan))
            return transient_failure<void>("stage.sfx_options",
                                           "SFX Audio Spatial Binding settings are invalid");
    }
    auto result = m_sfx(m_owner, asset, clock.value_or(controller->clock), gain, pan, spatial);
    if (!result)
        return Result::failure({std::move(result).error()});
    return Result::success();
}

core::Result<void, core::Diagnostics>
StageControllerContext::trigger_audio(core::StageOccurrenceId id)
{
    const auto* node = resolve(id);
    if (!node)
        return transient_failure<void>("spatial.stale_node", "Audio Source is no longer mounted");
    const auto* source = core::stage_audio_source(node->attachments);
    // Transient Nodes are not part of the published Stages, so they have no playback to fire.
    if (!source || node->transient ||
        !core::accepts_stage_audio_write(*source, core::StageAudioTrigger{}))
        return transient_failure<void>("spatial.invalid_audio_target",
                                       "Only a mounted one-shot Audio Source can be triggered");
    if (m_audio_trigger)
        m_audio_trigger(id);
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
StageControllerContext::trigger_blink(core::StageOccurrenceId id)
{
    const auto* node = resolve(id);
    if (!node)
        return transient_failure<void>("spatial.stale_node", "Node is no longer mounted");
    if (node->transient || !m_snapshot)
        return transient_failure<void>("character.blink_unavailable",
                                       "Transient nodes cannot trigger Character blinks");
    const auto is_character_node = [&](const core::StageNodeKey& key) {
        const auto binding = m_snapshot->semantic_bindings.find(key);
        return binding != m_snapshot->semantic_bindings.end() &&
               std::holds_alternative<core::StageCharacterBinding>(binding->second);
    };
    core::StageOccurrenceId target = node->occurrence;
    if (!is_character_node(node->key)) {
        const auto* spatial = m_project.spatial();
        const auto mount =
            std::ranges::find(m_snapshot->stages, node->key.mount, &core::MountedStage::key);
        const auto* cast =
            spatial && mount != m_snapshot->stages.end()
                ? core::find_stage_cast_model_target(*spatial, mount->stage, node->key.address)
                : nullptr;
        if (!cast)
            return transient_failure<void>(
                "character.blink_unavailable",
                "Only a Character node or unique cast anchor can trigger a blink");
        const auto cast_key = core::StageNodeKey{
            node->key.mount, core::stage_cast_model_address(mount->stage, *cast)};
        const auto* cast_node = core::mounted_stage_node(*m_snapshot, cast_key);
        if (!cast_node || !is_character_node(cast_node->key))
            return transient_failure<void>("character.blink_unavailable",
                                           "Cast anchor does not resolve to a mounted Character");
        target = cast_node->occurrence;
    }
    if (m_character_blink_trigger && !m_character_blink_trigger(target))
        return transient_failure<void>("character.blink_unavailable",
                                       "Target Character has no configured blink");
    return core::Result<void, core::Diagnostics>::success();
}

bool StageControllerContext::queue_stage_impulse(core::StageOccurrenceId id,
                                                 core::StageImpulse impulse)
{
    const auto* node = resolve(id);
    const auto* owner = resolve(m_owner);
    if (!node || !owner ||
        node->key.address.composition_instances != owner->key.address.composition_instances)
        return false;
    if (!core::accepts_stage_impulse(node->attachments, node->reactive_drivers, impulse))
        return false;
    // Per callback, only the first eight Simulation impulses for a Node can matter.
    if (std::holds_alternative<core::SpatialImpulse>(impulse) &&
        std::ranges::count_if(m_stage_impulses, [&](const auto& entry) {
            return entry.first == id && std::holds_alternative<core::SpatialImpulse>(entry.second);
        }) >= 8)
        return true;
    m_stage_impulses.emplace_back(id, std::move(impulse));
    return true;
}

void StageControllerContext::flush_stage_impulses(const ControllerStageImpulse& sink)
{
    auto impulses = std::exchange(m_stage_impulses, {});
    if (sink)
        for (const auto& [id, impulse] : impulses)
            sink(id, impulse);
}

bool StageControllerContext::queue_particle_burst(core::StageOccurrenceId id, std::uint32_t count)
{
    const auto* node = resolve(id);
    const auto* owner = resolve(m_owner);
    if (!node || !owner ||
        node->key.address.composition_instances != owner->key.address.composition_instances)
        return false;
    const auto* emitter = core::stage_particle_emitter(node->attachments);
    if (!emitter || count < 1 || count > emitter->max_particles)
        return false;
    m_particle_bursts.emplace_back(id, count);
    return true;
}

void StageControllerContext::flush_particle_bursts(const ControllerParticleBurst& sink)
{
    auto bursts = std::exchange(m_particle_bursts, {});
    if (sink)
        for (const auto& [id, count] : bursts)
            sink(id, count);
}

void StageControllerContext::set_hud_contract(const core::LayoutHudContract* contract)
{
    m_hud_contract = contract;
    m_hud_pending.reset();
    m_hud_values = contract ? core::layout_hud_defaults(*contract) : core::PersistableValue{};
}

core::Result<void, core::Diagnostics>
StageControllerContext::patch_hud(core::PersistableValue::Object patch)
{
    if (!m_hud_contract || !m_snapshot)
        return core::Result<void, core::Diagnostics>::failure({core::Diagnostic{
            .code = "layout.hud_unavailable", .message = "Controller declares no HUD Layout"}});
    if (!m_hud_pending)
        m_hud_pending = m_hud_values;
    return core::apply_layout_hud_patch(*m_hud_contract, *m_hud_pending, std::move(patch));
}

void StageControllerContext::commit_hud()
{
    if (m_hud_pending)
        m_hud_values = std::move(*std::exchange(m_hud_pending, std::nullopt));
}

void StageControllerContext::begin(const core::StageSnapshot& snapshot,
                                   const core::StageEvaluationSamples& samples,
                                   std::shared_ptr<runtime::ControllerCommandBatch> batch) noexcept
{
    if (m_retired)
        return;
    m_activity_completion.reset();
    m_hud_pending.reset();
    m_stage_impulses.clear();
    m_particle_bursts.clear();
    m_preview_signals.clear();
    m_preview_settlement.reset();
    m_snapshot = &snapshot;
    m_base_samples = &samples;
    m_socket_joints.clear();
    m_colliders.reset();
    invalidate_geometry();
    m_batch = std::move(batch);
    std::erase_if(m_writes, [&](const auto& entry) { return !resolve(entry.first); });
    std::erase_if(m_model_clips, [&](const auto& entry) { return !resolve(entry.first); });
}

void StageControllerContext::end() noexcept
{
    m_colliders.reset();
    invalidate_geometry();
    m_snapshot = nullptr;
    m_base_samples = nullptr;
    m_motion_samples = nullptr;
    m_locale = {};
    m_batch.reset();
    m_pointer_target.reset();
}

void StageControllerContext::clear_light_samples() noexcept
{
    for (auto& [_, sample] : m_writes) {
        sample.light = {};
        sample.stage_parameters.clear();
    }
    std::erase_if(m_writes,
                  [](const auto& entry) { return entry.second == core::StageControllerSample{}; });
}

void StageControllerContext::retire() noexcept
{
    if (m_retired)
        return;
    m_retired = true;
    m_activity_completion.reset();
    set_hud_contract(nullptr);
    m_preview_signals.clear();
    m_preview_settlement.reset();
    end();
    if (m_retire_sfx)
        m_retire_sfx(m_owner);
    if (m_transients)
        m_transients->retire(m_owner);
    m_stage_impulses.clear();
    m_particle_bursts.clear();
    m_writes.clear();
    m_model_clips.clear();
    m_cursor.reset();
    clear_input();
    m_project = {};
    m_preview_inputs.reset();
    m_cursor_image_ready = {};
    m_sfx = {};
    m_retire_sfx = {};
    m_transients.reset();
}

const core::StageActivityContract* StageControllerContext::activity_contract() const
{
    if (!m_snapshot || (!m_preview_inputs && !m_snapshot->activity))
        return nullptr;
    const auto* node = resolve(m_owner);
    if (!node || (!m_preview_inputs && node->key.mount != m_snapshot->activity->mount) ||
        !node->key.address.composition_instances.empty())
        return nullptr;
    const auto* controller = attachment<core::StageControllerAttachment>(node);
    return controller && controller->activity_contract ? &*controller->activity_contract : nullptr;
}

const core::CompositionInputs* StageControllerContext::activity_inputs() const
{
    if (!activity_contract())
        return nullptr;
    return m_preview_inputs ? &*m_preview_inputs : &m_snapshot->activity->inputs;
}

bool StageControllerContext::finish_activity(std::string outcome,
                                             std::optional<core::CompositionValue> payload)
{
    const auto* contract = activity_contract();
    if (!contract || m_activity_completion || m_preview_settlement)
        return false;
    const auto found = contract->outcomes.find(outcome);
    if (found == contract->outcomes.end() || found->second.has_value() != payload.has_value() ||
        (payload && !core::validate_composition_value(*found->second, *payload)))
        return false;
    if (m_preview_inputs) {
        m_preview_settlement = PreviewActivitySettlement{core::StageActivitySettlement::Finished,
                                                         std::move(outcome), std::move(payload)};
        return true;
    }
    const auto& activity = *m_snapshot->activity;
    m_activity_completion =
        core::CompleteStageActivityInput{activity.session,
                                         activity.owner,
                                         activity.handle,
                                         core::StageActivitySettlement::Finished,
                                         std::move(outcome),
                                         std::move(payload),
                                         {}};
    return true;
}

bool StageControllerContext::cancel_activity()
{
    const auto* contract = activity_contract();
    if (!contract || !contract->allow_cancel || m_activity_completion || m_preview_settlement)
        return false;
    if (m_preview_inputs) {
        m_preview_settlement =
            PreviewActivitySettlement{core::StageActivitySettlement::Cancelled, {}, {}};
        return true;
    }
    const auto& activity = *m_snapshot->activity;
    m_activity_completion =
        core::CompleteStageActivityInput{activity.session,
                                         activity.owner,
                                         activity.handle,
                                         core::StageActivitySettlement::Cancelled,
                                         {},
                                         {},
                                         {}};
    return true;
}

void StageControllerContext::clear_input() noexcept
{
    m_held.clear();
    m_held_actions.clear();
    m_analog.clear();
    m_pointer.reset();
}

void StageControllerContext::clear_held() noexcept
{
    m_held.clear();
    m_held_actions.clear();
    m_analog.clear();
}

void StageControllerContext::clear_analog() noexcept { m_analog.clear(); }

void StageControllerContext::set_analog(const core::StageControllerAnalogState& state) noexcept
{
    m_analog = state;
}

float StageControllerContext::analog_axis(core::StageControllerAnalogAxis axis,
                                          float deadzone) const noexcept
{
    if (!m_snapshot || axis == core::StageControllerAnalogAxis::Unknown ||
        axis == core::StageControllerAnalogAxis::Count)
        return 0.0f;
    return core::apply_scalar_deadzone(m_analog.get(axis), deadzone,
                                       !core::is_trigger_analog_axis(axis));
}

core::StageControllerStickValue StageControllerContext::stick(core::StageControllerStick which,
                                                              float deadzone) const noexcept
{
    if (!m_snapshot || which == core::StageControllerStick::Unknown ||
        which == core::StageControllerStick::Count)
        return {};
    const auto raw = m_analog.stick(which);
    return core::apply_radial_deadzone(raw.x, raw.y, deadzone);
}

bool StageControllerContext::set_key(core::StageControllerKey key, bool down)
{
    if (key == core::StageControllerKey::Unknown || key == core::StageControllerKey::Count)
        return false;
    return down ? m_held.insert(key).second : m_held.erase(key) != 0;
}

bool StageControllerContext::is_down(core::StageControllerKey key) const noexcept
{
    return m_snapshot && m_held.contains(key);
}

bool StageControllerContext::knows_action(std::string_view action) const
{
    return m_project.has_input_action(action);
}

bool StageControllerContext::set_action(std::string_view action, bool down)
{
    if (!knows_action(action))
        return false;
    if (down)
        return m_held_actions.emplace(action).second;
    const auto found = m_held_actions.find(action);
    if (found == m_held_actions.end())
        return false;
    m_held_actions.erase(found);
    return true;
}

bool StageControllerContext::is_action_down(std::string_view action) const noexcept
{
    return m_snapshot && m_held_actions.contains(action);
}

core::StagePointerLockState StageControllerContext::pointer_lock_state() const noexcept
{
    if (m_lock_request.acquire)
        return core::StagePointerLockState::Pending;
    return m_lock_request.release ? core::StagePointerLockState::Released : m_lock_state;
}

bool StageControllerContext::request_pointer_lock()
{
    using State = core::StagePointerLockState;
    const auto* stage = mounted_stage();
    const bool capturing = m_capture_request == CaptureRequest::Capture ||
                           (m_owns_capture && m_capture_request != CaptureRequest::Release);
    if (!stage || capturing || !m_lock_available)
        return false;
    const auto state = pointer_lock_state();
    if (state == State::Pending || state == State::Acquired)
        return true;
    const bool admitted = std::ranges::any_of(m_snapshot->outputs, [&](const auto& output) {
        const auto* viewport = std::get_if<core::ViewportOutput>(&output.target);
        return output.stage == stage->key && viewport && viewport->visible &&
               viewport->admits_input;
    });
    m_lock_request.acquire = admitted;
    return admitted;
}

bool StageControllerContext::release_pointer_lock() noexcept
{
    using State = core::StagePointerLockState;
    const auto state = pointer_lock_state();
    if (!m_snapshot || (state != State::Pending && state != State::Acquired))
        return false;
    m_lock_request.acquire = false;
    m_lock_request.release = m_lock_state == State::Pending || m_lock_state == State::Acquired;
    return true;
}

std::optional<Vec2> StageControllerContext::pointer() const noexcept
{
    return m_snapshot ? m_pointer : std::nullopt;
}

const core::MountedStageNode* StageControllerContext::resolve(core::StageOccurrenceId id) const
{
    if (!m_snapshot)
        return nullptr;
    const auto lookup = [&](core::StageOccurrenceId occurrence) {
        if (m_transients)
            if (const auto* transient = m_transients->resolve(m_owner, occurrence))
                return transient;
        const auto* authored = find_node(*m_snapshot, occurrence);
        return authored && !authored->transient ? authored : nullptr;
    };
    const auto* target = lookup(id);
    auto* ancestor = target;
    while (ancestor) {
        if (ancestor->occurrence == m_owner)
            return target;
        ancestor = ancestor->parent ? lookup(*ancestor->parent) : nullptr;
    }
    return nullptr;
}

const core::MountedStageNode* StageControllerContext::node(std::string_view path) const
{
    return node(m_owner, path);
}

const core::MountedStageNode* StageControllerContext::node(core::StageOccurrenceId root,
                                                           std::string_view path) const
{
    auto* current = resolve(root);
    // Resolve paths against the same presentation-local tree that provides handles.
    const auto augmented = m_snapshot && m_transients && !m_transients->empty()
                               ? std::optional{m_transients->compose(*m_snapshot)}
                               : std::nullopt;
    const auto* snapshot = augmented ? &*augmented : m_snapshot;
    while (current && !path.empty()) {
        const auto slash = path.find('/');
        const auto segment = path.substr(0, slash);
        if (segment.empty() || segment == "." || segment == "..")
            return nullptr;
        const core::MountedStageNode* child = nullptr;
        for (const auto& stage : snapshot->stages)
            for (const auto& candidate : stage.nodes)
                if (candidate.parent == current->occurrence && !candidate.authored.path.empty() &&
                    candidate.authored.path.back().text() == segment) {
                    if (child)
                        return nullptr;
                    child = &candidate;
                }
        current = child ? resolve(child->occurrence) : nullptr;
        if (slash == std::string_view::npos)
            return current;
        path.remove_prefix(slash + 1);
    }
    return nullptr;
}

std::optional<core::EvaluatedTransform>
StageControllerContext::logical_transform(const core::MountedStageNode& node,
                                          const core::Mat4& parent) const
{
    const auto id = node.occurrence;
    const core::TransformOverride empty;
    const auto desired = m_snapshot->desired.find(node.key);
    const auto layer = [&](const auto& values) -> const core::TransformOverride& {
        const auto found = values.find(id);
        return found != values.end() ? found->second : empty;
    };
    core::TransformOverride controller;
    if (const auto found = m_base_samples->controllers.find(id);
        found != m_base_samples->controllers.end())
        controller = found->second.transform;
    if (const auto found = m_writes.find(id); found != m_writes.end())
        merge_transform(controller, found->second.transform);
    return core::evaluate_transform(
        core::committed_transform(
            node, desired == m_snapshot->desired.end() ? empty : desired->second, *m_base_samples),
        empty, layer(m_base_samples->motion_replace), layer(m_base_samples->finite),
        layer(m_base_samples->motion_additive), layer(m_base_samples->disposable), controller,
        parent);
}

std::optional<core::Transform> StageControllerContext::transform(core::StageOccurrenceId id) const
{
    const auto* target = resolve(id);
    if (!target)
        return std::nullopt;
    // Local pose evaluation does not require rebuilding the Stage tree.
    const auto evaluated = logical_transform(*target, core::identity_matrix);
    return evaluated ? std::optional{evaluated->local} : std::nullopt;
}

std::optional<core::Mat4>
StageControllerContext::evaluated_parent(const core::MountedStageNode& node)
{
    if (!node.parent)
        return core::identity_matrix;
    // Ancestors above the owner place the Node but stay out of reach for Lua.
    const auto* parent = m_transients ? m_transients->resolve(m_owner, *node.parent) : nullptr;
    if (!parent)
        parent = find_node(*m_snapshot, *node.parent);
    const auto world = parent ? evaluated_world(*parent) : std::nullopt;
    return world ? socket_parent(node, *world) : std::nullopt;
}

std::optional<core::Mat4> StageControllerContext::socket_parent(const core::MountedStageNode& node,
                                                                const core::Mat4& parent) const
{
    if (!node.model_socket)
        return parent;
    // Controllers never move an authoritative pose, so joints last for the whole callback.
    if (!m_socket_joints.contains(node.occurrence)) {
        m_socket_joints.emplace(node.occurrence, std::nullopt);
        const auto augmented = m_transients && !m_transients->empty()
                                   ? std::optional{m_transients->compose(*m_snapshot)}
                                   : std::nullopt;
        const auto& snapshot = augmented ? *augmented : *m_snapshot;
        const auto stage =
            std::ranges::find(snapshot.stages, node.key.mount, &core::MountedStage::key);
        if (stage == snapshot.stages.end())
            return std::nullopt;
        auto samples = *m_base_samples;
        for (const auto& item : stage->nodes)
            if (item.model_socket)
                if (auto input = model_pose_input(*item.parent, samples))
                    samples.model_pose_inputs.insert_or_assign(*item.parent, std::move(input));
        if (const auto settled = core::evaluate_settled_stage(*stage, snapshot.desired, samples))
            for (const auto& item : settled.value())
                if (item.socket_joint)
                    m_socket_joints.insert_or_assign(item.occurrence, item.socket_joint);
    }
    const auto& joint = m_socket_joints.find(node.occurrence)->second;
    return joint ? std::optional{core::multiply(parent, *joint)} : std::nullopt;
}

const std::optional<core::Mat4>&
StageControllerContext::evaluated_world(const core::MountedStageNode& node)
{
    const auto [entry, added] = m_worlds.try_emplace(node.occurrence);
    auto& world = entry->second; // Map entries keep their address while parents are added.
    if (!added)
        return world;
    if (const auto parent = evaluated_parent(node))
        if (const auto evaluated = logical_transform(node, *parent))
            world = evaluated->world;
    return world;
}

std::optional<core::Mat4> StageControllerContext::world_matrix(core::StageOccurrenceId id)
{
    const auto* target = resolve(id);
    return target ? evaluated_world(*target) : std::nullopt;
}

const char* StageControllerContext::look_at(core::StageOccurrenceId id, Vec3 target, Vec3 up)
{
    const auto* turned = resolve(id);
    if (!turned)
        return "spatial.stale_node";
    if (stage_space() != core::StageSpace::World3D)
        return "spatial.look_at_requires_world";
    const auto local = transform(id);
    if (!local)
        return core::aim_failure_code(core::AimFailure::Unsatisfied);
    const auto parent = evaluated_parent(*turned);
    if (!parent)
        return core::aim_failure_code(core::AimFailure::SingularParent);
    const auto solution = core::solve_aim(*local, *parent, target, up);
    if (solution.failure)
        return core::aim_failure_code(*solution.failure);
    core::TransformOverride aimed;
    aimed.rotation = solution.rotation;
    return write(id, aimed) ? nullptr : "spatial.invalid_controller_transform";
}

const char* StageControllerContext::look_at(core::StageOccurrenceId id,
                                            core::StageOccurrenceId target, Vec3 up)
{
    if (!resolve(id))
        return "spatial.stale_node";
    const auto* aimed_at = resolve(target);
    if (!aimed_at)
        return "spatial.invalid_look_at_target";
    // Turning a Node also moves its own subtree, so an aim inside it would miss.
    for (const auto* node = aimed_at; node; node = node->parent ? resolve(*node->parent) : nullptr)
        if (node->occurrence == id)
            return "spatial.invalid_look_at_target";
    const auto local = transform(target);
    const auto& world = evaluated_world(*aimed_at);
    if (!local || !world)
        return "spatial.invalid_look_at_target";
    return look_at(id, core::transform_point(*world, local->pivot), up);
}

const core::MountedStage* StageControllerContext::mounted_stage() const
{
    if (!m_snapshot)
        return nullptr;
    for (const auto& stage : m_snapshot->stages)
        if (std::ranges::find(stage.nodes, m_owner, &core::MountedStageNode::occurrence) !=
            stage.nodes.end())
            return &stage;
    return nullptr;
}

std::optional<core::StageSpace> StageControllerContext::stage_space() const
{
    const auto* stage = mounted_stage();
    return stage ? std::optional{stage->space} : std::nullopt;
}

const core::Collider* StageControllerContext::collider(core::StageOccurrenceId id,
                                                       std::string_view collider_id) const
{
    if (const auto* target = resolve(id))
        for (const auto& item : target->attachments)
            if (const auto* value = std::get_if<core::Collider>(&item);
                value && value->id.text() == collider_id)
                return value;
    return nullptr;
}

core::ColliderOverride StageControllerContext::collider_state(core::StageOccurrenceId id,
                                                              const core::Collider& collider) const
{
    core::ColliderOverride result{collider.enabled, collider.layers};
    for (const auto* samples : {&m_base_samples->controllers, &m_writes})
        if (const auto found = samples->find(id); found != samples->end())
            if (const auto value = found->second.colliders.find(collider.id);
                value != found->second.colliders.end()) {
                if (value->second.enabled)
                    result.enabled = value->second.enabled;
                if (value->second.layers)
                    result.layers = value->second.layers;
            }
    return result;
}

void StageControllerContext::override_collider(core::StageOccurrenceId id,
                                               const core::Collider& collider,
                                               const core::ColliderOverride& value)
{
    auto& written = m_writes[id].colliders[collider.id];
    if (value.enabled)
        written.enabled = value.enabled;
    if (value.layers)
        written.layers = value.layers;
    if (m_colliders && !m_collider_nodes_changed)
        m_colliders->override_collider({id, collider.id}, value);
}

core::StageColliderQuery* StageControllerContext::collider_query()
{
    if (!m_snapshot || !m_base_samples)
        return nullptr;
    if (m_colliders && !m_collider_nodes_changed)
        return &*m_colliders;
    const auto* stage = mounted_stage();
    if (!stage)
        return nullptr;
    std::vector<const core::MountedStageNode*> nodes;
    nodes.reserve(stage->nodes.size());
    for (const auto& node : stage->nodes)
        if (!node.transient)
            nodes.push_back(&node);
    if (m_transients)
        m_transients->append_live(nodes);
    if (m_colliders)
        m_colliders->rebuild(nodes);
    else
        m_colliders.emplace(stage->space == core::StageSpace::Canvas2D ? core::ColliderSpace::Canvas
                                                                       : core::ColliderSpace::World,
                            nodes);
    m_collider_nodes_changed = false;
    for (const ControllerSamples* samples :
         {&m_base_samples->controllers, &std::as_const(m_writes)})
        for (const auto& [id, sample] : *samples)
            for (const auto& [collider, value] : sample.colliders)
                m_colliders->override_collider({id, collider}, value);
    return &*m_colliders;
}

core::StageColliderQuery::WorldTransform StageControllerContext::collider_transform() const
{
    return [this](const core::MountedStageNode& node,
                  const core::Mat4& parent) -> std::optional<core::Mat4> {
        const auto frame = socket_parent(node, parent);
        const auto evaluated = frame ? logical_transform(node, *frame) : std::nullopt;
        return evaluated ? std::optional{evaluated->world} : std::nullopt;
    };
}

std::optional<core::StageColliderRayResult>
StageControllerContext::raycast(const core::ColliderRay& ray, const core::ColliderFilter& filter)
{
    auto* query = collider_query();
    return query ? std::optional{query->raycast(ray, filter, collider_transform())} : std::nullopt;
}

std::optional<core::StageColliderOverlapResult>
StageControllerContext::overlap(const core::ColliderVolume& volume,
                                const core::ColliderFilter& filter)
{
    auto* query = collider_query();
    return query ? std::optional{query->overlap(volume, filter, collider_transform())}
                 : std::nullopt;
}

std::optional<core::StageMovementResult>
StageControllerContext::move_and_slide(const core::StageMovement& movement,
                                       const core::ColliderFilter& filter)
{
    auto* query = collider_query();
    return query ? std::optional{query->move_and_slide(movement, filter, collider_transform())}
                 : std::nullopt;
}
std::optional<core::StageRecoveryResult>
StageControllerContext::nearest_valid_position(const core::StageRecovery& recovery,
                                               const core::ColliderFilter& filter)
{
    auto* query = collider_query();
    return query ? std::optional{query->nearest_valid_position(recovery, filter,
                                                               collider_transform())}
                 : std::nullopt;
}

void StageControllerContext::invalidate_geometry() noexcept
{
    m_worlds.clear();
    m_views.clear();
}

core::StageEvaluationSamples StageControllerContext::logical_samples() const
{
    auto samples = *m_base_samples;
    merge_controller_samples(samples.controllers, m_writes);
    return samples;
}

core::Result<const core::StageOutputSnapshot*, core::StageOutputFailure>
StageControllerContext::mounted_output(const std::optional<core::StageOutputId>& selector) const
{
    using Result = core::Result<const core::StageOutputSnapshot*, core::StageOutputFailure>;
    const auto* stage = mounted_stage();
    if (!stage)
        return Result::failure(core::StageOutputFailure::Unavailable);
    const auto resolved = core::resolve_stage_output(stage->outputs, selector);
    if (!resolved)
        return Result::failure(core::StageOutputFailure::Missing);
    const auto output = std::ranges::find_if(m_snapshot->outputs, [&](const auto& item) {
        return item.stage == stage->key && item.authored_index == resolved->index;
    });
    if (output == m_snapshot->outputs.end())
        return Result::failure(core::StageOutputFailure::Unavailable);
    if (const auto* viewport = std::get_if<core::ViewportOutput>(&output->target);
        viewport && !viewport->visible)
        return Result::failure(core::StageOutputFailure::Hidden);
    return Result::success(&*output);
}

core::Result<core::StageOutputView, core::StageOutputFailure>
StageControllerContext::evaluate_view(const core::StageOutputSnapshot& output)
{
    using Result = core::Result<core::StageOutputView, core::StageOutputFailure>;
    const auto* stage = mounted_stage();
    const auto* camera = find_node(*m_snapshot, output.camera);
    const auto viewport = m_outputs ? m_outputs->viewport(output) : std::nullopt;
    if (!stage || !camera || !viewport)
        return Result::failure(core::StageOutputFailure::Unavailable);
    const auto world = evaluated_world(*camera);
    if (!world)
        return Result::failure(core::StageOutputFailure::Unavailable);
    // Only the Camera's own channels matter here, so the full samples need no copy.
    core::StageEvaluationSamples lens;
    if (const auto eased = m_base_samples->lens_finite.find(output.camera);
        eased != m_base_samples->lens_finite.end())
        lens.lens_finite.insert(*eased);
    const auto zoom = sample(output.camera, &core::StageControllerSample::camera_zoom);
    const auto fov = sample(output.camera, &core::StageControllerSample::camera_fov);
    if (zoom || fov) {
        auto& written = lens.controllers[output.camera];
        written.camera_zoom = zoom;
        written.camera_fov = fov;
    }
    const auto sampled = core::sample_camera_lens(*stage, output, lens, *world);
    if (!sampled)
        return Result::failure(core::StageOutputFailure::Unavailable);
    core::StageViewOverride view{sampled->projection, sampled->world};
    if (m_outputs->animates_view(output)) {
        auto displayed = m_outputs->displayed_view(output, view, logical_samples());
        if (!displayed)
            return Result::failure(core::StageOutputFailure::Unavailable);
        view = std::move(*displayed);
    }
    return Result::success({*viewport, std::holds_alternative<core::SurfaceOutput>(output.target),
                            view.projection, view.world});
}

core::Result<core::StageOutputView, core::StageOutputFailure>
StageControllerContext::output_view(const std::optional<core::StageOutputId>& selector)
{
    const auto output = mounted_output(selector);
    if (!output)
        return core::Result<core::StageOutputView, core::StageOutputFailure>::failure(
            output.error());
    const auto index = output.value()->authored_index;
    if (const auto found = m_views.find(index); found != m_views.end())
        return found->second;
    return m_views.emplace(index, evaluate_view(*output.value())).first->second;
}

core::Result<std::optional<core::SpatialHitResult>, core::StageOutputFailure>
StageControllerContext::pick_at(const std::optional<core::StageOutputId>& selector, Vec2 position)
{
    using Result = core::Result<std::optional<core::SpatialHitResult>, core::StageOutputFailure>;
    const auto output = mounted_output(selector);
    if (!output)
        return Result::failure(output.error());
    const auto view = output_view(selector);
    if (!view)
        return Result::failure(view.error());
    if (!view.value().viewport.contains(position))
        return Result::failure(core::StageOutputFailure::PointOutside);
    auto samples = logical_samples();
    std::optional<core::StageSnapshot> augmented;
    if (m_transients && !m_transients->empty()) {
        augmented = m_transients->compose(*m_snapshot);
        for (const auto& stage : augmented->stages)
            for (const auto& node : stage.nodes)
                if (attachment<core::Model>(&node))
                    if (auto input = model_pose_input(node.occurrence, samples))
                        samples.model_pose_inputs.insert_or_assign(node.occurrence,
                                                                   std::move(input));
    }
    auto hit =
        m_outputs->pick(augmented ? *augmented : *m_snapshot, samples, *output.value(), position);
    if (!hit || hit->stage != output.value()->stage ||
        hit->output != output.value()->authored_index)
        return Result::success(std::nullopt);
    return Result::success(std::move(hit->hit));
}

std::optional<core::PreparedModelStaticPose> StageControllerContext::evaluate_model(
    core::StageOccurrenceId id,
    std::optional<std::pair<std::uint32_t, core::TransformOverride>> write) const
{
    const auto* model = attachment<core::Model>(resolve(id));
    if (!model || !m_base_samples)
        return std::nullopt;
    auto samples = *m_base_samples;
    if (auto input = model_pose_input(id, samples))
        samples.model_pose_inputs.insert_or_assign(id, std::move(input));
    else
        return std::nullopt;
    merge_controller_samples(samples.controllers, m_writes);
    auto& controller = samples.controllers[id];
    if (write)
        merge_transform(controller.model_nodes[write->first], write->second);
    auto channels = controller.model_clip_nodes;
    for (const auto& [index, value] : controller.model_nodes)
        merge_transform(channels[index], value);
    const auto augmented = m_transients && !m_transients->empty()
                               ? std::optional{m_transients->compose(*m_snapshot)}
                               : std::nullopt;
    const auto& snapshot = augmented ? *augmented : *m_snapshot;
    for (const auto& stage : snapshot.stages) {
        if (std::ranges::find(stage.nodes, id, &core::MountedStageNode::occurrence) ==
            stage.nodes.end())
            continue;
        const auto evaluated = core::evaluate_stage(stage, snapshot.desired, samples);
        if (!evaluated)
            return std::nullopt;
        const auto target =
            std::ranges::find(evaluated.value(), id, &core::EvaluatedStageNode::occurrence);
        if (target == evaluated.value().end())
            return std::nullopt;
        const auto settled = core::evaluate_settled_stage(stage, snapshot.desired, samples);
        if (!settled)
            return std::nullopt;
        std::optional<core::StageOccurrenceId> camera;
        for (const auto& output : snapshot.outputs)
            if (output.stage == stage.key &&
                std::holds_alternative<core::ViewportOutput>(output.target) &&
                std::get<core::ViewportOutput>(output.target).visible) {
                camera = output.camera;
                break;
            }
        auto targets = core::model_pose_target_context(stage, settled.value(), id, camera);
        targets.visual_model_to_world = target->transform.world;
        if (const auto pointer = samples.model_pointer_targets.find(stage.key);
            pointer != samples.model_pointer_targets.end())
            targets.pointer = pointer->second;
        auto pose = core::evaluate_sampled_model_pose(*model, id, samples, target->transform.world,
                                                      channels, true, &targets);
        return pose ? std::optional{std::move(pose).value()} : std::nullopt;
    }
    return std::nullopt;
}

std::shared_ptr<const core::ModelPoseInputs>
StageControllerContext::model_pose_input(core::StageOccurrenceId id,
                                         const core::StageEvaluationSamples& samples) const
{
    const auto found = samples.model_pose_inputs.find(id);
    if (found != samples.model_pose_inputs.end() && found->second)
        return found->second;
    // The frame accumulator predates a synchronous transient admission. Its
    // newly committed geometry is immediately available from the live frame.
    return m_transients ? m_transients->model_pose_input(id) : nullptr;
}

std::optional<std::uint32_t> StageControllerContext::model_node(core::StageOccurrenceId id,
                                                                std::string_view selector) const
{
    const auto* model = attachment<core::Model>(resolve(id));
    const auto index = model ? model->resolve_node(selector) : std::nullopt;
    return index && model_pose(id, *index) ? index : std::nullopt;
}

std::optional<double> StageControllerContext::morph_weight(core::StageOccurrenceId id,
                                                           std::string_view key) const
{
    const auto* model = attachment<core::Model>(resolve(id));
    if (!model || !model->playback_catalog || !m_base_samples)
        return std::nullopt;
    const auto& keys = model->playback_catalog->morph_keys;
    const auto found = keys.find(std::string(key));
    if (found == keys.end() || found->second.empty())
        return std::nullopt;
    auto samples = *m_base_samples;
    const auto input = model_pose_input(id, samples);
    if (!input)
        return std::nullopt;
    samples.model_pose_inputs.insert_or_assign(id, input);
    merge_controller_samples(samples.controllers, m_writes);
    const auto pose = core::evaluate_sampled_model_morphs(*model, id, samples, true);
    if (!pose)
        return std::nullopt;
    // A logical binding can have different clip/default values per mesh.
    // Return the first physical channel in canonical mesh/target order.
    const auto weight = pose.value().find(*found->second.begin());
    return weight == pose.value().end() ? std::nullopt : std::optional<double>{weight->second};
}

std::optional<bool> StageControllerContext::node_visibility(core::StageOccurrenceId id,
                                                            std::string_view key) const
{
    const auto* model = attachment<core::Model>(resolve(id));
    const auto index = model ? model->resolve_node(key) : std::nullopt;
    if (!index || !m_base_samples)
        return std::nullopt;
    const auto input = model_pose_input(id, *m_base_samples);
    if (!input)
        return std::nullopt;
    for (const auto* samples : {&m_writes, &m_base_samples->controllers})
        if (const auto sample = samples->find(id); sample != samples->end())
            if (const auto value = sample->second.model_node_visibility.find(*index);
                value != sample->second.model_node_visibility.end())
                return value->second;
    if (const auto value = input->node_visibility.find(*index);
        value != input->node_visibility.end())
        return value->second;
    if (const auto value = model->node_visibility.find(*index);
        value != model->node_visibility.end())
        return value->second;
    return true;
}

std::optional<core::PreparedModelNodePose>
StageControllerContext::model_pose(core::StageOccurrenceId id, std::uint32_t index) const
{
    const auto pose = evaluate_model(id);
    if (!pose)
        return std::nullopt;
    const auto found = std::ranges::find(pose->nodes, index, &core::PreparedModelNodePose::node);
    return found == pose->nodes.end() ? std::nullopt : std::optional{*found};
}

bool StageControllerContext::write_model_node(core::StageOccurrenceId id, std::uint32_t index,
                                              const core::TransformOverride& value)
{
    const auto* model = attachment<core::Model>(resolve(id));
    if (!model || !model->playback_catalog || index >= model->playback_catalog->writable.size() ||
        !model->playback_catalog->writable[index] || value.pivot || value.billboard ||
        !core::valid_stage_transform_override(value) ||
        !evaluate_model(id, std::pair{index, value}))
        return false;
    merge_transform(m_writes[id].model_nodes[index], value);
    m_writes[id].model_activity_local =
        m_preview_inputs.has_value() ||
        (m_snapshot->activity && m_snapshot->activity->mount == resolve(id)->key.mount);
    return true;
}

bool StageControllerContext::commit_model_node(core::StageOccurrenceId id, std::uint32_t index)
{
    const auto* target = resolve(id);
    if (!target || m_preview || !m_batch || !m_batch->active() || target->transient)
        return false;
    const auto pose = model_pose(id, index);
    if (!pose)
        return false;
    const auto trs =
        pose->local_trs ? pose->local_trs : core::decompose_model_rest_matrix(pose->local);
    if (!trs)
        return false;
    core::compiled::ModelPlaybackCommand command{
        .target = {target->key.mount.slot, target->key.address}};
    command.action = core::compiled::ModelPlaybackAction::OverrideNode;
    command.node = index;
    command.transform = core::TransformOverride{trs->position, trs->rotation, trs->scale,
                                                std::nullopt, std::nullopt};
    return commit_model_command(id, std::move(command));
}

bool StageControllerContext::valid_model_socket_targets(const core::MountedStageNode& node,
                                                        const core::ModelPlayback& playback) const
{
    const auto stage =
        std::ranges::find(m_snapshot->stages, node.key.mount, &core::MountedStage::key);
    return stage == m_snapshot->stages.end() ||
           core::validate_model_socket_targets(*stage, playback);
}

bool StageControllerContext::commit_model_command(core::StageOccurrenceId id,
                                                  core::compiled::ModelPlaybackCommand command)
{
    const auto* target = resolve(id);
    const auto* model = attachment<core::Model>(target);
    if (m_preview || !m_batch || !m_batch->active() || !model || target->transient ||
        m_snapshot->activity || !target->key.address.composition_instances.empty())
        return false;
    if (command.clip_asset) {
        const auto* graph = m_project.feature_contract();
        if (!graph)
            return false;
        const auto allowed = graph->controller_allowlist(*m_snapshot, m_owner);
        if (!allowed ||
            !allowed.value().admitted.contains(core::FeatureDependency{*command.clip_asset}))
            return false;
    }
    command.target = {target->key.mount.slot, target->key.address};
    const auto source = m_base_samples ? model_pose_input(id, *m_base_samples) : nullptr;
    std::optional<core::ModelPlayback> projected;
    if (const auto found = m_snapshot->model_playback.find(target->key);
        found != m_snapshot->model_playback.end())
        projected = found->second;
    for (const auto& prior : m_batch->commands())
        if (const auto* item = std::get_if<core::ControllerModelCommand>(&prior);
            item && item->key == target->key && item->occurrence == id) {
            auto next = core::apply_model_playback_command(
                *model, projected ? &*projected : nullptr, item->command, false, source.get());
            if (!next)
                return false;
            projected = std::move(next).value();
        }
    const auto next = core::apply_model_playback_command(*model, projected ? &*projected : nullptr,
                                                         command, false, source.get());
    if (!next || !valid_model_socket_targets(*target, next.value()))
        return false;
    return static_cast<bool>(
        m_batch->append(core::ControllerModelCommand{id, target->key, std::move(command)}));
}

namespace {
std::optional<std::map<std::uint32_t, core::TransformOverride>>
disposable_clip_sample(const core::ModelPlayback& playback, const core::ModelPoseInputs& input)
{
    if (!input.model)
        return std::nullopt;
    auto pose =
        playback.sample_clips(*input.model, input.evaluator, true, input.animation_libraries);
    if (!pose)
        return std::nullopt;
    std::map<std::uint32_t, core::TransformOverride> result;
    for (std::uint32_t i = 0; i < pose->size(); ++i)
        if ((*pose)[i] != core::TransformOverride{})
            result.emplace(i, (*pose)[i]);
    return result;
}

std::optional<core::ModelMorphPose>
disposable_morph_sample(const core::ModelPlayback& playback, const core::ModelPoseInputs& input,
                        const core::ModelPlaybackCatalog& catalog)
{
    if (!input.model)
        return std::nullopt;
    const auto tracks =
        input.morph_tracks
            ? std::span<const std::vector<core::ModelMorphTrack>>(*input.morph_tracks)
            : std::span<const std::vector<core::ModelMorphTrack>>{};
    auto morphs = playback.sample_morphs(*input.model, tracks, input.morph_defaults, true);
    if (!morphs)
        return std::nullopt;
    return playback.compose_morph_overrides(catalog, std::move(*morphs));
}

bool disposable_humanoid_sample(const core::ModelPlayback& playback,
                                const core::ModelPoseInputs& input,
                                core::StageControllerSample& sample)
{
    if (!input.model)
        return false;
    auto channels = playback.sample_humanoid(*input.model, input.animation_libraries, true);
    if (!channels)
        return false;
    for (const auto& [name, weight] : playback.expression_weights())
        channels->expressions.insert_or_assign(name, static_cast<float>(weight));
    sample.model_humanoid = std::move(*channels);
    sample.model_gaze.reset();
    if (playback.gaze()) {
        core::ModelGazeIntent intent{
            std::visit([](const auto& value) -> core::ModelGazeTarget { return value; },
                       *playback.gaze()),
            playback.gaze_smooth_ms()};
        if (playback.gaze_settings())
            intent.set_settings(*playback.gaze_settings());
        sample.model_gaze = std::move(intent);
    }
    sample.model_pointer_gaze = playback.pointer_gaze();
    sample.model_ik = playback.ik();
    return true;
}
} // namespace

bool StageControllerContext::set_model_wind(core::StageOccurrenceId id, std::optional<Vec3> wind)
{
    if (!resolve(id) || !m_base_samples)
        return false;
    const auto input = model_pose_input(id, *m_base_samples);
    if (!input || !input->model || !input->model->spring_bones ||
        (wind && (!std::isfinite(wind->x) || !std::isfinite(wind->y) || !std::isfinite(wind->z))))
        return false;
    m_writes[id].model_wind = wind;
    return true;
}

bool StageControllerContext::disposable_model_command(core::StageOccurrenceId id,
                                                      core::compiled::ModelPlaybackCommand command)
{
    const auto* node = resolve(id);
    const auto* model = attachment<core::Model>(node);
    if (!model || !m_base_samples ||
        command.action == core::compiled::ModelPlaybackAction::OverrideNode ||
        command.action == core::compiled::ModelPlaybackAction::ClearNodeOverride)
        return false;
    if (command.clip_asset) {
        const auto* graph = m_project.feature_contract();
        if (!graph)
            return false;
        const auto allowed = graph->controller_allowlist(*m_snapshot, m_owner);
        if (!allowed ||
            !allowed.value().admitted.contains(core::FeatureDependency{*command.clip_asset}))
            return false;
    }
    const auto input = model_pose_input(id, *m_base_samples);
    if (!input)
        return false;
    // Disposable playback owns a distinct clock and writer registry. Never
    // initialize it from durable clips, even when both animate the same channel.
    auto definition = *model;
    definition.initial_clips.clear();
    const bool activity = m_preview_inputs.has_value() ||
                          (m_snapshot->activity && m_snapshot->activity->mount == node->key.mount);
    if ((node->transient || activity) && definition.playback_catalog)
        definition.playback_catalog->gameplay_tracked_ancestors.clear();
    const auto previous = m_model_clips.find(id);
    auto candidate = core::apply_model_playback_command(
        definition, previous == m_model_clips.end() ? nullptr : &previous->second, command, false,
        input.get(), true);
    if (!candidate || !valid_model_socket_targets(*node, candidate.value()))
        return false;
    auto sample = disposable_clip_sample(candidate.value(), *input);
    auto morphs =
        disposable_morph_sample(candidate.value(), *input, definition.effective_playback_catalog());
    core::StageControllerSample humanoid;
    if (!sample || !morphs || !disposable_humanoid_sample(candidate.value(), *input, humanoid))
        return false;
    auto channels = *sample;
    if (const auto writes = m_writes.find(id); writes != m_writes.end())
        for (const auto& [index, transform] : writes->second.model_nodes)
            merge_transform(channels[index], transform);
    auto samples = *m_base_samples;
    samples.model_pose_inputs.insert_or_assign(id, input);
    auto& candidate_sample = samples.controllers[id];
    candidate_sample.model_humanoid = humanoid.model_humanoid;
    candidate_sample.model_gaze = humanoid.model_gaze;
    candidate_sample.model_pointer_gaze = humanoid.model_pointer_gaze;
    candidate_sample.model_ik = humanoid.model_ik;
    for (const auto& [channel, weight] : *morphs)
        candidate_sample.model_clip_morphs.insert_or_assign(channel, weight);
    if (!core::evaluate_sampled_model_pose(*model, id, samples, core::identity_matrix, channels,
                                           true))
        return false;
    m_model_clips.insert_or_assign(id, std::move(candidate).value());
    m_writes[id].model_clip_nodes = std::move(*sample);
    m_writes[id].model_node_visibility = m_model_clips.find(id)->second.node_visibility();
    // The physical sample includes the logical overrides, including fan-out.
    // Retain only that sample in Controller arbitration, not a second writer.
    m_writes[id].model_morph_weights.clear();
    m_writes[id].model_clip_morphs = std::move(*morphs);
    m_writes[id].model_humanoid = std::move(humanoid.model_humanoid);
    m_writes[id].model_gaze = std::move(humanoid.model_gaze);
    m_writes[id].model_pointer_gaze = std::move(humanoid.model_pointer_gaze);
    m_writes[id].model_ik = std::move(humanoid.model_ik);
    m_writes[id].model_activity_local = activity;
    return true;
}

void StageControllerContext::advance_model_clips(const core::StageSnapshot& snapshot,
                                                 const core::StageEvaluationSamples& samples,
                                                 const core::RuntimeClockUpdate& clock)
{
    const auto gameplay = std::chrono::duration<double>(clock.gameplay_delta).count();
    const auto ambient = std::chrono::duration<double>(clock.unscaled_presentation_delta).count();
    for (auto it = m_model_clips.begin(); it != m_model_clips.end();) {
        const auto id = it->first;
        const auto* node = find_node(snapshot, id);
        if (!node && m_transients)
            node = m_transients->resolve(m_owner, id);
        if (!node) {
            if (auto sample = m_writes.find(id); sample != m_writes.end()) {
                sample->second.model_clip_nodes.clear();
                sample->second.model_node_visibility.clear();
                sample->second.model_morph_weights.clear();
                sample->second.model_clip_morphs.clear();
                sample->second.model_humanoid = {};
                sample->second.model_gaze.reset();
                sample->second.model_pointer_gaze.reset();
                sample->second.model_ik.clear();
                sample->second.model_wind.reset();
            }
            it = m_model_clips.erase(it);
            continue;
        }
        const auto input = model_pose_input(id, samples);
        const auto* model = attachment<core::Model>(node);
        if (input && model) {
            auto next = it->second;
            if (next.advance(gameplay, ambient)) {
                auto pose = disposable_clip_sample(next, *input);
                auto morphs =
                    disposable_morph_sample(next, *input, model->effective_playback_catalog());
                if (pose && morphs && disposable_humanoid_sample(next, *input, m_writes[id])) {
                    it->second = std::move(next);
                    m_writes[id].model_clip_nodes = std::move(*pose);
                    m_writes[id].model_clip_morphs = std::move(*morphs);
                }
            }
        }
        ++it;
    }
}

std::optional<bool> StageControllerContext::visible(core::StageOccurrenceId id) const
{
    const auto* target = resolve(id);
    if (!target)
        return std::nullopt;
    if (const auto found = m_writes.find(id); found != m_writes.end() && found->second.visible)
        return found->second.visible;
    if (const auto found = m_base_samples->controllers.find(id);
        found != m_base_samples->controllers.end() && found->second.visible)
        return found->second.visible;
    if (const auto found = m_base_samples->visibility.find(id);
        found != m_base_samples->visibility.end())
        return found->second;
    return target->visible;
}

bool StageControllerContext::write(core::StageOccurrenceId id, const core::TransformOverride& value)
{
    if (!resolve(id) || !core::valid_stage_transform_override(value))
        return false;
    auto candidate = m_writes[id].transform;
    merge_transform(candidate, value);
    if (!core::valid_stage_transform_override(candidate))
        return false;
    m_writes[id].transform = candidate;
    if (m_colliders)
        m_colliders->invalidate_transforms(id);
    invalidate_geometry();
    return true;
}

bool StageControllerContext::set_visible(core::StageOccurrenceId id, bool value)
{
    if (!resolve(id))
        return false;
    m_writes[id].visible = value;
    return true;
}

std::optional<double> StageControllerContext::opacity(core::StageOccurrenceId id) const
{
    const auto* node = resolve(id);
    if (!node)
        return std::nullopt;
    if (auto value = sample(id, &core::StageControllerSample::opacity))
        return value;
    std::optional<double> base;
    if (const auto* visual = attachment<core::Visual>(node)) {
        const auto inputs = m_base_samples->inputs.find(id);
        const auto& tint = inputs != m_base_samples->inputs.end() && inputs->second.tint
                               ? inputs->second.tint
                               : visual->color;
        base = tint ? tint->a : 1.0;
    } else if (attachment<core::Mesh>(node) || attachment<core::StageText>(node))
        base = 1.0;
    if (base && m_motion_samples)
        if (const auto found = m_motion_samples->opacity.find(id);
            found != m_motion_samples->opacity.end())
            base = found->second.apply(*base);
    return base;
}

bool StageControllerContext::set_opacity(core::StageOccurrenceId id, double value)
{
    if (!unit_value(value) || !opacity(id))
        return false;
    m_writes[id].opacity = value;
    return true;
}

std::optional<double> StageControllerContext::text_reveal(core::StageOccurrenceId id) const
{
    const auto* text = attachment<core::StageText>(resolve(id));
    if (!text)
        return std::nullopt;
    if (auto value = sample(id, &core::StageControllerSample::text_reveal))
        return value;
    if (m_motion_samples)
        if (const auto found = m_motion_samples->text_reveal.find(id);
            found != m_motion_samples->text_reveal.end())
            return found->second;
    if (const auto found = m_base_samples->inputs.find(id);
        found != m_base_samples->inputs.end() && found->second.text_reveal)
        return *found->second.text_reveal;
    return text->reveal;
}

bool StageControllerContext::set_text_reveal(core::StageOccurrenceId id, double value)
{
    if (!unit_value(value) || !attachment<core::StageText>(resolve(id)))
        return false;
    m_writes[id].text_reveal = value;
    return true;
}

std::optional<std::string> StageControllerContext::text_content(core::StageOccurrenceId id) const
{
    const auto* text = attachment<core::StageText>(resolve(id));
    if (!text)
        return std::nullopt;
    if (auto value = sample(id, &core::StageControllerSample::text_content))
        return value;
    if (const auto* literal = std::get_if<core::InlineText>(&text->content.source))
        return literal->value;
    if (m_project)
        if (const auto* message = std::get_if<core::MessageRef>(&text->content.source)) {
            const auto& localization = m_project.localization();
            const auto locale =
                m_locale.empty() ? std::string_view(localization.default_locale) : m_locale;
            const auto realized = core::MessageRealizer(localization)
                                      .realize({message->id, locale, {}, text->content.markup});
            if (realized)
                return realized->text;
        }
    return std::nullopt;
}

bool StageControllerContext::set_text_content(core::StageOccurrenceId id, std::string_view value)
{
    if (value.size() > 16 * 1024 || !valid_text_utf8(value) ||
        !attachment<core::StageText>(resolve(id)))
        return false;
    m_writes[id].text_content = std::string(value);
    return true;
}

std::optional<float> StageControllerContext::camera_zoom(core::StageOccurrenceId id) const
{
    const auto* camera = attachment<core::Camera>(resolve(id));
    if (!camera)
        return std::nullopt;
    if (const auto* canvas = std::get_if<core::Canvas2D>(&camera->projection))
        return sample(id, &core::StageControllerSample::camera_zoom).value_or(canvas->zoom);
    if (std::holds_alternative<core::Orthographic3D>(camera->projection))
        return sample(id, &core::StageControllerSample::camera_zoom).value_or(1.0f);
    return std::nullopt;
}

bool StageControllerContext::set_camera_zoom(core::StageOccurrenceId id, float value)
{
    const auto* camera = attachment<core::Camera>(resolve(id));
    if (!camera || !std::isfinite(value) || value <= 0)
        return false;
    auto projection = camera->projection;
    if (auto* canvas = std::get_if<core::Canvas2D>(&projection))
        canvas->zoom = value;
    else if (auto* orthographic = std::get_if<core::Orthographic3D>(&projection))
        orthographic->vertical_size /= value;
    else
        return false;
    if (!core::valid_projection(projection))
        return false;
    m_writes[id].camera_zoom = value;
    m_views.clear();
    return true;
}

std::optional<float> StageControllerContext::camera_fov(core::StageOccurrenceId id) const
{
    const auto* camera = attachment<core::Camera>(resolve(id));
    const auto* perspective =
        camera ? std::get_if<core::Perspective3D>(&camera->projection) : nullptr;
    return perspective ? std::optional{sample(id, &core::StageControllerSample::camera_fov)
                                           .value_or(perspective->vertical_fov_degrees)}
                       : std::nullopt;
}

bool StageControllerContext::set_camera_fov(core::StageOccurrenceId id, float value)
{
    if (!camera_fov(id) || !std::isfinite(value) || value <= 0 || value >= 180)
        return false;
    m_writes[id].camera_fov = value;
    m_views.clear();
    return true;
}

std::optional<MaterialType> StageControllerContext::material_type(core::StageOccurrenceId id,
                                                                  std::string_view parameter) const
{
    const auto* application = material_application(resolve(id));
    const auto* interface = application && m_project
                                ? m_project.find_material_interface(application->material)
                                : nullptr;
    if (!interface)
        return std::nullopt;
    for (const auto& declaration : interface->parameters)
        if (declaration.name == parameter && !declaration.renderer_binding)
            return declaration.type;
    return std::nullopt;
}

std::optional<MaterialValue>
StageControllerContext::material_parameter(core::StageOccurrenceId id,
                                           std::string_view parameter) const
{
    const auto* application = material_application(resolve(id));
    if (!application || !material_type(id, parameter))
        return std::nullopt;
    for (const auto* samples : {&m_writes, &m_base_samples->controllers})
        if (const auto found = samples->find(id); found != samples->end())
            if (const auto value = found->second.material_parameters.find(std::string(parameter));
                value != found->second.material_parameters.end())
                return value->second;
    if (m_motion_samples)
        if (const auto found = m_motion_samples->evaluated_material_parameters.find(id);
            found != m_motion_samples->evaluated_material_parameters.end())
            if (const auto value = found->second.find(std::string(parameter));
                value != found->second.end())
                return value->second;
    std::optional<MaterialValue> base;
    for (const auto& entry : application->parameters)
        if (entry.name == parameter)
            if (const auto* literal =
                    std::get_if<core::compiled::MaterialApplicationLiteralSource>(&entry.source))
                base = literal->value;
    if (m_motion_samples)
        if (const auto found = m_motion_samples->material_parameters.find(id);
            found != m_motion_samples->material_parameters.end()) {
            for (const auto& entry : found->second) {
                if (entry.parameter != parameter)
                    continue;
                auto motion_base = std::visit(
                    [](const auto& value) -> core::MotionValue {
                        using T = std::decay_t<decltype(value)>;
                        if constexpr (std::is_same_v<T, core::compiled::MaterialColorValue>)
                            return core::compiled::MaterialColorValue{0, 0, 0, 0};
                        else
                            return T{};
                    },
                    entry.value);
                if (base)
                    std::visit(
                        [&](const auto& value) {
                            using T = std::decay_t<decltype(value)>;
                            if constexpr (!std::is_same_v<T, std::int64_t> &&
                                          !std::is_same_v<T, core::MaterialCurveValue> &&
                                          !std::is_same_v<T, core::MaterialGradientValue>)
                                if (std::holds_alternative<T>(motion_base))
                                    motion_base = value;
                        },
                        *base);
                auto blended = core::blend_motion_value(core::MotionProperty::MaterialParameter,
                                                        motion_base, entry.value, entry.blend);
                if (blended)
                    std::visit(
                        [&](const auto& value) {
                            using T = std::decay_t<decltype(value)>;
                            if constexpr (std::is_constructible_v<MaterialValue, T>)
                                base = MaterialValue{value};
                        },
                        blended.value());
            }
        }
    return base;
}

bool StageControllerContext::set_material_parameter(core::StageOccurrenceId id,
                                                    std::string_view parameter, MaterialValue value)
{
    const auto type = material_type(id, parameter);
    if (!type || static_cast<std::size_t>(*type) != value.index())
        return false;
    const auto valid = std::visit(
        [](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            const auto finite = [](double v) {
                return std::isfinite(v) && std::abs(v) <= std::numeric_limits<float>::max();
            };
            if constexpr (std::is_same_v<T, double>)
                return finite(item);
            else if constexpr (std::is_same_v<T, std::int64_t>)
                return core::compiled::material_int_is_exact(item);
            else if constexpr (std::is_same_v<T, bool>)
                return true;
            else if constexpr (std::is_same_v<T, core::MaterialCurveValue> ||
                               std::is_same_v<T, core::MaterialGradientValue>)
                return false; // Authored data only.
            else if constexpr (std::is_same_v<T, core::compiled::MaterialColorValue>)
                return finite(item.r) && finite(item.g) && finite(item.b) && finite(item.a);
            else
                return std::ranges::all_of(item, finite);
        },
        value);
    if (!valid)
        return false;
    m_writes[id].material_parameters.insert_or_assign(std::string(parameter), std::move(value));
    return true;
}

std::optional<bool> StageControllerContext::region_admission(core::StageOccurrenceId id,
                                                             std::string_view region) const
{
    const auto* target = resolve(id);
    if (!target)
        return std::nullopt;
    for (const auto& item : target->attachments)
        if (const auto* input = std::get_if<core::InputRegion>(&item);
            input && input->id.text() == region) {
            for (const auto* samples : {&m_writes, &m_base_samples->controllers})
                if (const auto found = samples->find(id); found != samples->end())
                    if (const auto value = found->second.region_admission.find(input->id);
                        value != found->second.region_admission.end())
                        return value->second;
            return input->admits_input;
        }
    return std::nullopt;
}

bool StageControllerContext::set_region_admission(core::StageOccurrenceId id,
                                                  std::string_view region, bool value)
{
    const auto* target = resolve(id);
    if (!target)
        return false;
    for (const auto& attachment : target->attachments)
        if (const auto* input = std::get_if<core::InputRegion>(&attachment);
            input && input->id.text() == region) {
            m_writes[id].region_admission.insert_or_assign(input->id, value);
            return true;
        }
    return false;
}

bool StageControllerContext::commit_transform(core::StageOccurrenceId id)
{
    const auto* target = resolve(id);
    if (m_preview) {
        report_rejection(
            {core::Diagnostic{.code = "editor_preview.controller_mutation_rejected",
                              .message = "Preview Controllers cannot commit transforms.",
                              .severity = core::ErrorSeverity::Warning}});
        return false;
    }
    if (!m_batch || !target || target->transient ||
        !target->key.address.composition_instances.empty())
        return false;
    const auto pose = transform(id);
    if (!pose)
        return false;
    return static_cast<bool>(m_batch->append(core::ControllerTransformCommand{
        id,
        target->key,
        {pose->position, pose->rotation, pose->scale, pose->pivot, pose->billboard}}));
}

bool StageControllerContext::set_light(core::StageOccurrenceId id, const core::LightOverride& patch)
{
    const auto* target = resolve(id);
    const auto* light = attachment<core::Light>(target);
    if (!light || target->transient || !core::valid_sampled_light_override(light->kind, patch))
        return false;
    core::merge_light_override(m_writes[id].light, patch);
    return true;
}

bool StageControllerContext::commit_light(core::StageOccurrenceId id,
                                          const core::LightOverride& patch)
{
    const auto* target = resolve(id);
    const auto* light = attachment<core::Light>(target);
    if (m_preview || m_preview_inputs || !m_batch || !m_batch->active() || !light ||
        target->transient || m_snapshot->activity ||
        !target->key.address.composition_instances.empty() || !core::valid_light_override(patch))
        return false;
    auto combined = target->desired_light;
    for (const auto& prior : m_batch->commands())
        if (const auto* item = std::get_if<core::ControllerLightCommand>(&prior);
            item && item->key == target->key && item->occurrence == id) {
            if (item->patch == core::LightOverride{})
                combined = {};
            else
                core::merge_light_override(combined, item->patch);
        }
    const auto policy = !patch.range && !patch.inner_cone_angle_deg &&
                                !patch.outer_cone_angle_deg &&
                                !core::apply_light_override(*light, combined)
                            ? core::LightOverridePolicy::Sampled
                            : core::LightOverridePolicy::Strict;
    if (patch == core::LightOverride{})
        combined = {};
    else
        core::merge_light_override(combined, patch);
    if (!core::apply_light_override(*light, combined, policy))
        return false;
    return static_cast<bool>(m_batch->append(core::ControllerLightCommand{id, target->key, patch}));
}

std::optional<core::StageParameterValue>
StageControllerContext::stage_parameter(core::StageOccurrenceId id, std::string_view path) const
{
    const auto* owner = resolve(m_owner);
    const auto* target = resolve(id);
    if (!owner || !target || target->transient ||
        target->key.address.composition_instances != owner->key.address.composition_instances ||
        !core::stage_parameter_descriptor(path,
                                          stage_node_registry::ParameterWriter::stageController))
        return std::nullopt;
    const auto base = core::stage_parameter(target->attachments, target->flatten, path);
    if (!base)
        return std::nullopt;
    if (const auto written = m_writes.find(id); written != m_writes.end()) {
        if (const auto found = written->second.stage_parameters.find(path);
            found != written->second.stage_parameters.end())
            return core::constrain_stage_parameter(path, found->second, *base);
    }
    const auto evaluated = core::evaluate_stage_parameters(*target, *m_base_samples);
    if (const auto found = evaluated.find(path); found != evaluated.end())
        return found->second;
    return base;
}

bool StageControllerContext::set_stage_parameters(core::StageOccurrenceId id,
                                                  const core::StageParameterOverride& patch)
{
    const auto* owner = resolve(m_owner);
    const auto* target = resolve(id);
    if (!owner || !target || target->transient ||
        target->key.address.composition_instances != owner->key.address.composition_instances ||
        !core::valid_stage_parameters(patch, stage_node_registry::ParameterWriter::stageController))
        return false;
    auto attachments = target->attachments;
    if (!core::apply_stage_parameters(attachments, target->flatten, patch))
        return false;
    core::merge_stage_parameters(m_writes[id].stage_parameters, patch);
    return true;
}

bool StageControllerContext::commit_stage_parameters(core::StageOccurrenceId id,
                                                     const core::StageParameterOverride& patch)
{
    const auto* owner = resolve(m_owner);
    const auto* target = resolve(id);
    if (m_preview || m_preview_inputs || !m_batch || !m_batch->active() || !owner || !target ||
        target->transient || m_snapshot->activity ||
        !target->key.address.composition_instances.empty() ||
        !core::valid_stage_parameters(patch, stage_node_registry::ParameterWriter::stageController))
        return false;
    auto combined = target->desired_parameters;
    for (const auto& prior : m_batch->commands())
        if (const auto* item = std::get_if<core::ControllerStageParametersCommand>(&prior);
            item && item->key == target->key && item->occurrence == id) {
            if (item->patch.empty())
                combined.clear();
            else
                core::merge_stage_parameters(combined, item->patch);
        }
    if (patch.empty())
        combined.clear();
    else
        core::merge_stage_parameters(combined, patch);
    auto attachments = target->attachments;
    if (!core::apply_stage_parameters(attachments, target->flatten, combined))
        return false;
    return static_cast<bool>(
        m_batch->append(core::ControllerStageParametersCommand{id, target->key, patch}));
}

const core::CompositionSignal* StageControllerContext::signal_contract(std::string_view name) const
{
    const auto* owner = resolve(m_owner);
    if (!owner || !m_project || !m_project.spatial())
        return nullptr;
    auto key = owner->key;
    if (!owner->composition) {
        if (key.address.composition_instances.empty())
            return nullptr;
        key.address.terminal = std::move(key.address.composition_instances.back());
        key.address.composition_instances.pop_back();
    }
    const auto* mount = core::mounted_stage_node(*m_snapshot, key);
    if (!mount || !mount->composition)
        return nullptr;
    const auto& definitions = m_project.spatial()->compositions;
    const auto composition = definitions.find(*mount->composition);
    if (composition == definitions.end())
        return nullptr;
    const auto& signals = composition->second.contract.signals;
    const auto signal = signals.find(std::string(name));
    return signal == signals.end() ? nullptr : &signal->second;
}

bool StageControllerContext::set_cursor(std::string name)
{
    if (!resolve(m_owner) || !m_project)
        return false;
    constexpr std::array<std::string_view, 13> names{
        "default",     "pointer",   "text",      "wait",        "progress",    "crosshair", "move",
        "not-allowed", "ns-resize", "ew-resize", "nesw-resize", "nwse-resize", "none"};
    if (name == "auto" ||
        (std::ranges::find(names, name) == names.end() && !m_project.has_named_cursor(name)))
        return false;
    m_cursor = std::move(name);
    return true;
}

bool StageControllerContext::set_cursor_image(core::AssetId asset, std::optional<std::uint32_t> x,
                                              std::optional<std::uint32_t> y)
{
    if (!resolve(m_owner) || !m_project || !m_project.feature_contract())
        return false;
    const auto* image = m_project.find_asset(asset);
    if (!image || image->kind != core::compiled::AssetKind::Image || !image->width ||
        !image->height || *image->width == 0 || *image->height == 0 ||
        x.has_value() != y.has_value())
        return false;
    const auto hotspot_x = x.value_or(*image->width / 2);
    const auto hotspot_y = y.value_or(*image->height / 2);
    if (hotspot_x >= *image->width || hotspot_y >= *image->height)
        return false;
    const auto allowed = m_project.feature_contract()->controller_allowlist(*m_snapshot, m_owner);
    if (!allowed || !allowed.value().admitted.contains(core::FeatureDependency{asset}))
        return false;
    if (m_cursor_image_ready && !m_cursor_image_ready(asset))
        return false;
    m_cursor = core::StageControllerCursorImage{std::move(asset), hotspot_x, hotspot_y};
    return true;
}

bool StageControllerContext::clear_cursor() noexcept
{
    if (!m_snapshot)
        return false;
    m_cursor.reset();
    return true;
}

bool StageControllerContext::emit_signal(std::string name, core::CompositionInputs payload)
{
    const auto* owner = resolve(m_owner);
    if (!owner || (!m_batch && !m_preview) || !m_project)
        return false;
    core::CompositionSignalEmission emission{std::move(name), {}};
    for (auto& [key, value] : payload)
        emission.payload.emplace(key, std::move(value));
    auto mounted = core::resolve_mounted_composition_signal(*m_snapshot, owner->key, emission,
                                                            owner->composition.has_value());
    if (!mounted || !core::validate_mounted_composition_signal(m_project, *m_snapshot, *mounted))
        return false;
    if (m_preview) {
        m_preview_signals.push_back(std::move(*mounted));
        return true;
    }
    return static_cast<bool>(m_batch->append(std::move(*mounted)));
}

namespace {
int capture_pointer(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    if (!handle || !handle->context->request_pointer_capture())
        return rejected(state, "stage.pointer_capture_unavailable");
    lua_pushboolean(state, true);
    return 1;
}

int release_pointer(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    if (!handle || !handle->context->request_pointer_release())
        return rejected(state, "stage.pointer_capture_unavailable");
    lua_pushboolean(state, true);
    return 1;
}

int request_pointer_lock(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    if (!handle || !handle->context->request_pointer_lock())
        return rejected(state, "stage.pointer_lock_unavailable");
    lua_pushboolean(state, true);
    return 1;
}

int release_pointer_lock(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    if (!handle || !handle->context->release_pointer_lock())
        return rejected(state, "stage.pointer_lock_unavailable");
    lua_pushboolean(state, true);
    return 1;
}

int pointer_lock_state(lua_State* state)
{
    const auto* handle = static_cast<ContextHandle*>(luaL_testudata(state, 1, context_type));
    const auto name = core::stage_pointer_lock_state_name(
        handle ? handle->context->pointer_lock_state() : core::StagePointerLockState::Released);
    lua_pushlstring(state, name.data(), name.size());
    return 1;
}
} // namespace

void bind_stage_controller_context(lua_State* state, int environment,
                                   const std::shared_ptr<StageControllerContext>& context)
{
    static const luaL_Reg context_methods[] = {{"root", root},
                                               {"node", node},
                                               {"raycast", raycast},
                                               {"overlap_point", overlap<OverlapKind::Point>},
                                               {"overlap_sphere", overlap<OverlapKind::Sphere>},
                                               {"overlap_box", overlap<OverlapKind::Box>},
                                               {"move_and_slide", move_and_slide},
                                               {"nearest_valid_position", nearest_valid_position},
                                               {"viewport", viewport},
                                               {"world_to_screen", world_to_screen},
                                               {"screen_to_ray", screen_to_ray},
                                               {"screen_to_world", screen_to_world},
                                               {"pick_at", pick_at},
                                               {"is_down", is_down},
                                               {"is_action_down", is_action_down},
                                               {"axis", axis},
                                               {"analog_axis", analog_axis},
                                               {"stick", stick},
                                               {"pointer", pointer},
                                               {"set_hud_value", set_hud_value},
                                               {"patch_hud", patch_hud},
                                               {"emit_signal", emit_signal},
                                               {"pointer_target", pointer_target},
                                               {"capture_pointer", capture_pointer},
                                               {"release_pointer", release_pointer},
                                               {"request_pointer_lock", request_pointer_lock},
                                               {"release_pointer_lock", release_pointer_lock},
                                               {"pointer_lock_state", pointer_lock_state},
                                               {"spawn_node", spawn<SpawnKind::Node>},
                                               {"spawn_sprite", spawn<SpawnKind::Sprite>},
                                               {"spawn_mesh", spawn<SpawnKind::Mesh>},
                                               {"spawn_model", spawn<SpawnKind::Model>},
                                               {"spawn_text", spawn<SpawnKind::Text>},
                                               {"spawn_input_region", spawn<SpawnKind::Region>},
                                               {"spawn_collider", spawn<SpawnKind::Collider>},
                                               {"spawn_composition", spawn<SpawnKind::Composition>},
                                               {"play_sfx", play_sfx},
                                               {"finish", finish_activity},
                                               {"cancel", cancel_activity},
                                               {nullptr, nullptr}};
    static const luaL_Reg node_methods[] = {
        {"position", read_vector<&core::Transform::position>},
        {"set_position", write_vector<&core::TransformOverride::position>},
        {"scale", read_vector<&core::Transform::scale>},
        {"set_scale", write_vector<&core::TransformOverride::scale>},
        {"pivot", read_vector<&core::Transform::pivot>},
        {"set_pivot", write_vector<&core::TransformOverride::pivot>},
        {"rotation", rotation},
        {"set_rotation", set_rotation},
        {"look_at", look_at},
        {"world_position", world_position},
        {"world_rotation", world_rotation},
        {"world_matrix", world_matrix},
        {"local_to_world", convert_point<true>},
        {"world_to_local", convert_point<false>},
        {"billboard", billboard},
        {"set_billboard", set_billboard},
        {"visible", visible},
        {"set_visible", set_visible},
        {"opacity", read_scalar<double, &StageControllerContext::opacity>},
        {"set_opacity", write_scalar<double, &StageControllerContext::set_opacity>},
        {"text_reveal", read_scalar<double, &StageControllerContext::text_reveal>},
        {"set_text_reveal", write_scalar<double, &StageControllerContext::set_text_reveal>},
        {"text_content", read_text},
        {"set_text_content", write_text},
        {"zoom", read_scalar<float, &StageControllerContext::camera_zoom>},
        {"set_zoom", write_scalar<float, &StageControllerContext::set_camera_zoom>},
        {"fov", read_scalar<float, &StageControllerContext::camera_fov>},
        {"set_fov", write_scalar<float, &StageControllerContext::set_camera_fov>},
        {"material_parameter", read_material},
        {"set_material_parameter", write_material},
        {"admits_input", read_region_admission},
        {"set_admits_input", set_region_admission},
        {"commit_transform", commit_transform},
        {"set_light", light_patch<false>},
        {"commit_light", light_patch<true>},
        {"parameter", read_stage_parameter},
        {"set_parameters", stage_parameter_patch<false>},
        {"commit_parameters", stage_parameter_patch<true>},
        {"destroy", destroy_node},
        {"collider_identity", collider_identity},
        {"collider_enabled", collider_enabled},
        {"set_collider_enabled", set_collider_enabled},
        {"collider_layers", collider_layers},
        {"set_collider_layers", set_collider_layers},
        {"node", child_node},
        {"model_node", model_node},
        {"morph_weight", model_read_override<true>},
        {"node_visibility", model_read_override<false>},
        {"set_morph_weight", model_write_override<true, false>},
        {"set_node_visibility", model_write_override<false, false>},
        {"commit_morph_weight", model_write_override<true, true>},
        {"commit_node_visibility", model_write_override<false, true>},
        {"commit_model_clip", model_clip_command<true>},
        {"model_clip", model_clip_command<false>},
        {"set_wind", set_model_wind},
        {"trigger_audio", trigger_audio},
        {"trigger_blink", trigger_blink},
        {"emit_burst", emit_burst},
        {"inject_impulse", inject_impulse},
        {"kick_spring", kick_spring},
        {nullptr, nullptr}};
    static const luaL_Reg model_node_methods[] = {
        {"local_matrix", model_matrix<&core::PreparedModelNodePose::local>},
        {"world_matrix", model_matrix<&core::PreparedModelNodePose::world>},
        {"set_position", model_write_vector<&core::TransformOverride::position>},
        {"set_scale", model_write_vector<&core::TransformOverride::scale>},
        {"set_rotation", model_set_rotation},
        {"commit_transform", model_commit_transform},
        {nullptr, nullptr}};
    metatable(state, context_type, destroy<ContextHandle>, context_methods);
    metatable(state, node_type, destroy<NodeHandle>, node_methods);
    static const luaL_Reg identity_methods[] = {{nullptr, nullptr}};
    metatable(state, collider_identity_type, destroy<ColliderIdentity>, identity_methods);
    metatable(state, model_node_type, destroy<ModelNodeHandle>, model_node_methods);
    lua_pushliteral(state, "__nt_controller_ctx");
    new (lua_newuserdatauv(state, sizeof(ContextHandle), 0)) ContextHandle{context};
    luaL_setmetatable(state, context_type);
    lua_rawset(state, environment);
}

} // namespace noveltea::script
