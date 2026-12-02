#pragma once

#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"

#include <lua.hpp>

#include <algorithm>
#include <limits>
#include <memory>

namespace noveltea::script::test {

// Disposable frame adapter owned exclusively by the tests. It consumes immutable live
// publications and never supplies its augmented graph back to the RuntimeSession.
class StageLuaProbe {
public:
    StageLuaProbe() : m_lua(luaL_newstate(), lua_close)
    {
        luaL_openlibs(m_lua.get());
        lua_newtable(m_lua.get());
        bind<&StageLuaProbe::read>("read");
        bind<&StageLuaProbe::write>("write");
        bind<&StageLuaProbe::spawn>("spawn");
        bind<&StageLuaProbe::remove>("remove");
        bind<&StageLuaProbe::permanent>("permanent");
        bind<&StageLuaProbe::listen>("listen");
        lua_setglobal(m_lua.get(), "probe");
    }
    StageLuaProbe(const StageLuaProbe&) = delete;
    StageLuaProbe& operator=(const StageLuaProbe&) = delete;

    void publish(const core::StageSnapshot& snapshot, runtime::RuntimeCommandGateway& gateway)
    {
        m_snapshot = snapshot;
        m_gateway = &gateway;
        std::erase_if(m_children,
                      [&](const auto& entry) { return !authored(entry.second.parent.value()); });
        std::erase_if(m_samples, [&](const auto& entry) { return !resolve(entry.first); });
        std::erase_if(m_finite, [&](const auto& entry) { return !authored(entry.first); });
        std::erase_if(m_callbacks, [&](const auto& entry) {
            if (resolve(entry.first))
                return false;
            luaL_unref(m_lua.get(), LUA_REGISTRYINDEX, entry.second);
            return true;
        });
    }

    void discard()
    {
        for (const auto& [handle, reference] : m_callbacks) {
            (void)handle;
            luaL_unref(m_lua.get(), LUA_REGISTRYINDEX, reference);
        }
        m_callbacks.clear();
        m_children.clear();
        m_samples.clear();
        m_finite.clear();
        m_snapshot = {};
        m_gateway = nullptr;
    }

    [[nodiscard]] lua_State* state() const { return m_lua.get(); }
    [[nodiscard]] std::size_t child_count() const { return m_children.size(); }
    [[nodiscard]] std::size_t callback_count() const { return m_callbacks.size(); }
    [[nodiscard]] std::size_t sample_count() const { return m_samples.size(); }

    void finite_samples(core::StageTransformSamples samples) { m_finite = std::move(samples); }

    void advance(const core::RuntimeClockUpdate& clocks)
    {
        for (auto& [handle, sample] : m_samples) {
            (void)handle;
            const auto delta =
                sample.unscaled ? clocks.unscaled_presentation_delta : clocks.gameplay_delta;
            sample.transform.position->x += std::chrono::duration<float>(delta).count();
        }
    }

    [[nodiscard]] core::MountedStage frame(const core::MountedStage& source) const
    {
        auto result = source;
        for (const auto& [handle, node] : m_children) {
            (void)handle;
            if (node.key.mount == source.key)
                result.nodes.push_back(node);
        }
        return result;
    }

    [[nodiscard]] core::StageTransformSamples samples() const
    {
        core::StageTransformSamples result;
        for (const auto& [handle, sample] : m_samples)
            result.emplace(handle, sample.transform);
        return result;
    }

    // The hit is produced by the real Stage picker, not reconstructed by Lua.
    [[nodiscard]] bool deliver(const core::SpatialHitResult& hit)
    {
        const auto callback = m_callbacks.find(hit.node);
        if (!resolve(hit.node) || callback == m_callbacks.end())
            return false;
        auto* lua = m_lua.get();
        lua_rawgeti(lua, LUA_REGISTRYINDEX, callback->second);
        lua_newtable(lua);
        lua_pushinteger(lua, static_cast<lua_Integer>(hit.node.number()));
        lua_setfield(lua, -2, "node");
        lua_pushstring(lua, hit.region.text().c_str());
        lua_setfield(lua, -2, "region");
        vector(lua, hit.local_position);
        lua_setfield(lua, -2, "local_position");
        vector(lua, hit.world_position);
        lua_setfield(lua, -2, "world_position");
        if (hit.ray_distance) {
            lua_pushnumber(lua, *hit.ray_distance);
            lua_setfield(lua, -2, "ray_distance");
        }
        if (hit.uv) {
            lua_newtable(lua);
            lua_pushnumber(lua, hit.uv->x);
            lua_setfield(lua, -2, "x");
            lua_pushnumber(lua, hit.uv->y);
            lua_setfield(lua, -2, "y");
            lua_setfield(lua, -2, "uv");
        }
        if (hit.surface_normal) {
            vector(lua, *hit.surface_normal);
            lua_setfield(lua, -2, "surface_normal");
        }
        if (lua_pcall(lua, 1, 0, 0) == LUA_OK)
            return true;
        lua_pop(lua, 1);
        return false;
    }

private:
    struct Sample {
        core::TransformOverride transform;
        bool unscaled;
    };

    template<int (StageLuaProbe::*Method)(lua_State*)> void bind(const char* name)
    {
        auto* lua = m_lua.get();
        lua_pushlightuserdata(lua, this);
        lua_pushcclosure(
            lua,
            [](lua_State* state) {
                auto* self =
                    static_cast<StageLuaProbe*>(lua_touserdata(state, lua_upvalueindex(1)));
                return (self->*Method)(state);
            },
            1);
        lua_setfield(lua, -2, name);
    }

    static core::StageOccurrenceId handle(lua_State* lua)
    {
        return core::StageOccurrenceId::from_number(
            static_cast<std::uint64_t>(luaL_checkinteger(lua, 1)));
    }

    static int error(lua_State* lua, const char* code)
    {
        lua_pushnil(lua);
        lua_newtable(lua);
        lua_pushstring(lua, code);
        lua_setfield(lua, -2, "code");
        return 2;
    }

    static int success(lua_State* lua)
    {
        lua_pushboolean(lua, true);
        return 1;
    }

    static void vector(lua_State* lua, Vec3 value)
    {
        lua_newtable(lua);
        lua_pushnumber(lua, value.x);
        lua_setfield(lua, -2, "x");
        lua_pushnumber(lua, value.y);
        lua_setfield(lua, -2, "y");
        lua_pushnumber(lua, value.z);
        lua_setfield(lua, -2, "z");
    }

    [[nodiscard]] const core::MountedStageNode* authored(core::StageOccurrenceId id) const
    {
        for (const auto& stage : m_snapshot.stages)
            for (const auto& node : stage.nodes)
                if (node.occurrence == id)
                    return &node;
        return nullptr;
    }

    [[nodiscard]] const core::MountedStageNode* resolve(core::StageOccurrenceId id) const
    {
        if (const auto* node = authored(id))
            return node;
        const auto child = m_children.find(id);
        return child == m_children.end() ? nullptr : &child->second;
    }

    int read(lua_State* lua)
    {
        const auto id = handle(lua);
        const auto* node = resolve(id);
        if (!node)
            return error(lua, "spatial.stale_node");
        for (const auto& stage : m_snapshot.stages) {
            if (stage.key != node->key.mount)
                continue;
            const auto evaluated =
                core::evaluate_stage(frame(stage), m_snapshot.desired, m_finite, samples());
            if (!evaluated)
                return error(lua, "spatial.invalid_evaluation");
            for (const auto& value : evaluated.value()) {
                if (value.occurrence != id)
                    continue;
                lua_newtable(lua);
                vector(lua, value.transform.local.position);
                lua_setfield(lua, -2, "position");
                vector(lua, core::transform_point(value.transform.world, {}));
                lua_setfield(lua, -2, "world_position");
                return 1;
            }
        }
        return error(lua, "spatial.stale_node");
    }

    int write(lua_State* lua)
    {
        const auto id = handle(lua);
        const Vec3 position{static_cast<float>(luaL_checknumber(lua, 2)), 0, 0};
        const bool unscaled = lua_toboolean(lua, 3);
        if (!resolve(id))
            return error(lua, "spatial.stale_node");
        if (!core::local_matrix(core::Transform{.position = position}))
            return error(lua, "spatial.invalid_transform");
        core::TransformOverride transform{};
        transform.position = position;
        m_samples.insert_or_assign(id, Sample{transform, unscaled});
        return success(lua);
    }

    int spawn(lua_State* lua)
    {
        const auto parent_id = handle(lua);
        const auto* parent = authored(parent_id);
        if (!parent)
            return error(lua, "spatial.stale_node");
        // Negative Lua handles occupy a probe-only namespace, never durable or registered IDs.
        const auto id = core::StageOccurrenceId::from_number(m_next_child--);
        if (resolve(id))
            return error(lua, "spatial.handle_collision");
        auto child = *parent;
        child.occurrence = id;
        child.parent = parent_id;
        child.key.address.terminal.push_back(
            core::StageNodeId::create("probe-child-" + std::to_string(id.number())).value());
        child.authored_transform = {};
        child.attachments.clear();
        child.canvas_bounds.reset();
        child.flatten = false;
        child.grid_mesh.reset();
        child.flatten_material.reset();
        m_children.emplace(id, std::move(child));
        lua_pushinteger(lua, static_cast<lua_Integer>(id.number()));
        return 1;
    }

    int remove(lua_State* lua)
    {
        const auto id = handle(lua);
        if (!m_children.erase(id))
            return error(lua, "spatial.stale_node");
        m_samples.erase(id);
        if (auto callback = m_callbacks.find(id); callback != m_callbacks.end()) {
            luaL_unref(lua, LUA_REGISTRYINDEX, callback->second);
            m_callbacks.erase(callback);
        }
        return success(lua);
    }

    int permanent(lua_State* lua)
    {
        const auto id = handle(lua);
        const Vec3 position{static_cast<float>(luaL_checknumber(lua, 2)), 0, 0};
        const auto* node = authored(id);
        if (!node || !m_gateway)
            return error(lua, "spatial.stale_node");
        core::TransformOverride transform{};
        transform.position = position;
        auto queued = m_gateway->request_stage_node_transform(id, node->key, transform);
        return queued ? success(lua) : error(lua, "spatial.command_rejected");
    }

    int listen(lua_State* lua)
    {
        const auto id = handle(lua);
        luaL_checktype(lua, 2, LUA_TFUNCTION);
        if (!resolve(id))
            return error(lua, "spatial.stale_node");
        if (const auto previous = m_callbacks.find(id); previous != m_callbacks.end())
            luaL_unref(lua, LUA_REGISTRYINDEX, previous->second);
        lua_pushvalue(lua, 2);
        m_callbacks.insert_or_assign(id, luaL_ref(lua, LUA_REGISTRYINDEX));
        return success(lua);
    }

    std::unique_ptr<lua_State, decltype(&lua_close)> m_lua;
    core::StageSnapshot m_snapshot;
    core::StageTransformSamples m_finite;
    runtime::RuntimeCommandGateway* m_gateway = nullptr;
    std::map<core::StageOccurrenceId, core::MountedStageNode> m_children;
    std::map<core::StageOccurrenceId, Sample> m_samples;
    std::map<core::StageOccurrenceId, int> m_callbacks;
    std::uint64_t m_next_child = std::numeric_limits<std::uint64_t>::max();
};

} // namespace noveltea::script::test
