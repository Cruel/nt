#include "bind_stage_controller.hpp"

#include "noveltea/core/stage_node_key.hpp"

#include <lua.hpp>

#include <algorithm>
#include <cmath>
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

constexpr const char* context_type = "noveltea.stage-controller.context";
constexpr const char* node_type = "noveltea.stage-controller.node";
struct ContextHandle {
    std::shared_ptr<StageControllerContext> context;
};
struct NodeHandle {
    std::shared_ptr<StageControllerContext> context;
    core::StageOccurrenceId id;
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

std::optional<float> number(lua_State* state, int index)
{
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
    const auto& q = transform->rotation;
    push_vec(state, {q.x, q.y, q.z});
    lua_pushnumber(state, q.w);
    lua_setfield(state, -2, "w");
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
        lua_pop(state, 1);
    } else {
        w = number(state, 5);
    }
    transform.rotation =
        w ? core::Quaternion{value->x, value->y, value->z, *w} : core::euler_yxz_degrees(*value);
    if (!handle->context->write(handle->id, transform))
        return rejected(state, "spatial.invalid_controller_rotation");
    lua_pushboolean(state, true);
    return 1;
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

int commit_transform(lua_State* state)
{
    auto* handle = node_handle(state);
    if (!handle || !handle->context->commit_transform(handle->id))
        return rejected(state, "spatial.controller_transform_commit_denied");
    lua_pushboolean(state, true);
    return 1;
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

int context_index(lua_State* state)
{
    std::size_t size = 0;
    const auto* key = lua_type(state, 2) == LUA_TSTRING ? lua_tolstring(state, 2, &size) : nullptr;
    if (key && std::string_view(key, size) == "input") {
        lua_pushvalue(state, 1);
        return 1;
    }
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
        if (std::string_view(name) == context_type)
            lua_pushcclosure(state, context_index, 1);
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
        if (value.visible)
            destination.visible = value.visible;
        for (const auto& [region, admits] : value.region_admission)
            destination.region_admission.insert_or_assign(region, admits);
    }
}

void StageControllerContext::begin(const core::StageSnapshot& snapshot,
                                   const core::StageEvaluationSamples& samples,
                                   std::shared_ptr<runtime::ControllerCommandBatch> batch) noexcept
{
    m_snapshot = &snapshot;
    m_base_samples = &samples;
    m_batch = std::move(batch);
    std::erase_if(m_writes, [&](const auto& entry) { return !resolve(entry.first); });
}

void StageControllerContext::end() noexcept
{
    m_snapshot = nullptr;
    m_base_samples = nullptr;
    m_batch.reset();
}

void StageControllerContext::retire() noexcept
{
    end();
    m_writes.clear();
    clear_input();
}

void StageControllerContext::clear_input() noexcept
{
    m_held.clear();
    m_pointer.reset();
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

std::optional<Vec2> StageControllerContext::pointer() const noexcept
{
    return m_snapshot ? m_pointer : std::nullopt;
}

const core::MountedStageNode* StageControllerContext::resolve(core::StageOccurrenceId id) const
{
    if (!m_snapshot)
        return nullptr;
    const auto* target = find_node(*m_snapshot, id);
    auto* ancestor = target;
    while (ancestor) {
        if (ancestor->occurrence == m_owner)
            return target;
        ancestor = ancestor->parent ? find_node(*m_snapshot, *ancestor->parent) : nullptr;
    }
    return nullptr;
}

const core::MountedStageNode* StageControllerContext::node(std::string_view path) const
{
    auto* current = resolve(m_owner);
    while (current && !path.empty()) {
        const auto slash = path.find('/');
        const auto segment = path.substr(0, slash);
        if (segment.empty() || segment == "." || segment == "..")
            return nullptr;
        const core::MountedStageNode* child = nullptr;
        for (const auto& stage : m_snapshot->stages)
            for (const auto& candidate : stage.nodes)
                if (candidate.parent == current->occurrence && !candidate.authored.path.empty() &&
                    candidate.authored.path.back().text() == segment) {
                    if (child)
                        return nullptr;
                    child = &candidate;
                }
        current = child;
        if (slash == std::string_view::npos)
            return current;
        path.remove_prefix(slash + 1);
    }
    return nullptr;
}

std::optional<core::Transform> StageControllerContext::transform(core::StageOccurrenceId id) const
{
    const auto* target = resolve(id);
    if (!target)
        return std::nullopt;
    const core::TransformOverride empty;
    const auto desired = m_snapshot->desired.find(target->key);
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
    // Local pose evaluation does not require rebuilding the Stage tree. The
    // inherited Camera offset is projection-only, not a durable local field.
    auto evaluated = core::evaluate_transform(
        target->authored_transform, desired == m_snapshot->desired.end() ? empty : desired->second,
        layer(m_base_samples->motion_replace), layer(m_base_samples->finite),
        layer(m_base_samples->motion_additive), layer(m_base_samples->disposable), controller,
        core::identity_matrix);
    return evaluated ? std::optional{evaluated->local} : std::nullopt;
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
    return true;
}

bool StageControllerContext::set_visible(core::StageOccurrenceId id, bool value)
{
    if (!resolve(id))
        return false;
    m_writes[id].visible = value;
    return true;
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
    if (!m_batch || !target || !target->key.address.composition_instances.empty())
        return false;
    const auto pose = transform(id);
    if (!pose)
        return false;
    return static_cast<bool>(m_batch->append(core::ControllerTransformCommand{
        id,
        target->key,
        {pose->position, pose->rotation, pose->scale, pose->pivot, pose->billboard}}));
}

void bind_stage_controller_context(lua_State* state, int environment,
                                   const std::shared_ptr<StageControllerContext>& context)
{
    static const luaL_Reg context_methods[] = {{"root", root},       {"node", node},
                                               {"is_down", is_down}, {"axis", axis},
                                               {"pointer", pointer}, {nullptr, nullptr}};
    static const luaL_Reg node_methods[] = {
        {"position", read_vector<&core::Transform::position>},
        {"set_position", write_vector<&core::TransformOverride::position>},
        {"scale", read_vector<&core::Transform::scale>},
        {"set_scale", write_vector<&core::TransformOverride::scale>},
        {"pivot", read_vector<&core::Transform::pivot>},
        {"set_pivot", write_vector<&core::TransformOverride::pivot>},
        {"rotation", rotation},
        {"set_rotation", set_rotation},
        {"billboard", billboard},
        {"set_billboard", set_billboard},
        {"visible", visible},
        {"set_visible", set_visible},
        {"set_admits_input", set_region_admission},
        {"commit_transform", commit_transform},
        {nullptr, nullptr}};
    metatable(state, context_type, destroy<ContextHandle>, context_methods);
    metatable(state, node_type, destroy<NodeHandle>, node_methods);
    lua_pushliteral(state, "__nt_controller_ctx");
    new (lua_newuserdatauv(state, sizeof(ContextHandle), 0)) ContextHandle{context};
    luaL_setmetatable(state, context_type);
    lua_rawset(state, environment);
}

} // namespace noveltea::script
