#pragma once

#include <cstddef>
#include <functional>
#include <optional>

#include "noveltea/core/runtime_value.hpp"
#include "noveltea/core/text_content.hpp"
#include "noveltea/runtime/runtime_capabilities.hpp"
#include "noveltea/script/script_runtime.hpp"

struct lua_State;

namespace noveltea::script {

class ScriptRuntime;

struct RuntimeMessageReference {
    core::MessageRef value;
};

struct LuaRuntimeBindingState {
    std::optional<runtime::RuntimeCapabilitySet> capabilities;
    core::PersistableValue startup_context{core::PersistableValue::Object{}};
    bool static_initialization = false;
    bool static_sealed = false;
    std::uint32_t static_instructions_remaining = 0;
    mutable std::string static_failure;
    std::function<void(const core::Diagnostics&)> preview_rejection;
    std::function<void(std::uint64_t, int)> register_playback_callback;
};

namespace detail {
struct ScriptRuntimeAccess {
    static lua_State* state(ScriptRuntime& runtime);
    static const lua_State* state(const ScriptRuntime& runtime);
    static std::size_t environment_count(const ScriptRuntime& runtime) noexcept;
    static const std::function<void(const ScriptDebugMessage&)>*
    debug_sink(const ScriptRuntime& runtime) noexcept;
};
} // namespace detail

void bind_noveltea(lua_State* state);
void install_host_print(lua_State* state,
                        const std::function<void(const ScriptDebugMessage&)>* debug_sink);
void install_debug_api(lua_State* state,
                       const std::function<void(const ScriptDebugMessage&)>* debug_sink);

} // namespace noveltea::script

namespace noveltea::script {

void bind_typed_script_host(lua_State* state, LuaRuntimeBindingState* binding);
void clear_typed_script_host(lua_State* state);
void bind_runtime_capabilities(lua_State* state, LuaRuntimeBindingState* binding);
void clear_runtime_capabilities(lua_State* state);

} // namespace noveltea::script
