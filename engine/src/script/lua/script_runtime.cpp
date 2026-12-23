#include "noveltea/script/script_runtime.hpp"
#include "noveltea/core/data_asset.hpp"
#include "noveltea/core/message_realization.hpp"

#include "noveltea/script/wall_clock.hpp"
#include "script/lua/bind_wall_clock.hpp"
#include "script/lua/bind_stage_controller.hpp"
#include "script/lua/sol_access.hpp"
#include "script/lua/script_runtime_internal.hpp"

#include <lua.hpp>
#include <sol/sol.hpp>

#include <cstdint>
#include <chrono>
#include <cstdio>
#include <algorithm>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <utility>

namespace noveltea::script {
namespace {

ScriptError make_error(ScriptErrorCode code, std::string message, std::string chunk,
                       std::string traceback = {})
{
    if (traceback.empty())
        traceback = message;
    return ScriptError{code, std::move(message), std::move(chunk), std::move(traceback)};
}

char data_null_sentinel;
char static_binding_key;
char controller_budget_key;
constexpr int static_hook_interval = 1000;
constexpr std::uint32_t static_instruction_budget = 1'000'000;

struct ControllerExecutionBudget {
    std::uint32_t remaining = stage_controller_instruction_budget;
    std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + stage_controller_call_time_budget;
    bool exhausted = false;
};

void controller_instruction_hook(lua_State* state, lua_Debug*)
{
    lua_rawgetp(state, LUA_REGISTRYINDEX, &controller_budget_key);
    auto* budget = static_cast<ControllerExecutionBudget*>(lua_touserdata(state, -1));
    lua_pop(state, 1);
    if (!budget)
        return;
    if (budget->exhausted || budget->remaining <= static_hook_interval ||
        std::chrono::steady_clock::now() >= budget->deadline) {
        budget->exhausted = true;
        // A protected call must not permit execution to continue after exhaustion.
        lua_sethook(state, controller_instruction_hook, LUA_MASKCOUNT, 1);
        luaL_error(state, "Stage Controller Lua execution budget exhausted");
        return;
    }
    budget->remaining -= static_hook_interval;
}

LuaRuntimeBindingState* static_binding(lua_State* state)
{
    lua_rawgetp(state, LUA_REGISTRYINDEX, &static_binding_key);
    auto* binding = static_cast<LuaRuntimeBindingState*>(lua_touserdata(state, -1));
    lua_pop(state, 1);
    return binding;
}

void static_instruction_hook(lua_State* state, lua_Debug*)
{
    auto* binding = static_binding(state);
    if (!binding)
        return;
    if (binding->static_sealed) {
        if (binding->static_failure.empty())
            binding->static_failure =
                "Static Layout initialization: post-initialization Lua is forbidden";
        luaL_error(state, "Static Layout initialization is sealed");
        return;
    }
    if (binding->static_instructions_remaining <= static_hook_interval) {
        binding->static_instructions_remaining = 0;
        if (binding->static_failure.empty())
            binding->static_failure =
                "Static Layout initialization: cumulative Lua instruction budget exhausted";
        luaL_error(state, "Static Layout Lua instruction budget exhausted");
        return;
    }
    binding->static_instructions_remaining -= static_hook_interval;
}

int static_forbidden(lua_State* state)
{
    auto* binding = static_binding(state);
    if (binding && binding->static_failure.empty())
        binding->static_failure =
            "Static Layout initialization: forbidden nondeterministic or dynamic Lua authority";
    return luaL_error(state, "Operation is forbidden in static Layout initialization");
}

bool push_data_value(lua_State* state, const core::PersistableValue& value)
{
    if (!lua_checkstack(state, 4))
        return false;
    return std::visit(
        [&](const auto& item) -> bool {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>)
                lua_pushlightuserdata(state, &data_null_sentinel);
            else if constexpr (std::is_same_v<T, bool>)
                lua_pushboolean(state, item);
            else if constexpr (std::is_same_v<T, std::int64_t>)
                lua_pushinteger(state, item);
            else if constexpr (std::is_same_v<T, double>)
                lua_pushnumber(state, item);
            else if constexpr (std::is_same_v<T, std::string>)
                lua_pushlstring(state, item.data(), item.size());
            else if constexpr (std::is_same_v<T, core::PersistableValue::Array>) {
                lua_createtable(state, static_cast<int>(item.size()), 0);
                lua_Integer index = 1;
                for (const auto& child : item) {
                    if (!push_data_value(state, child))
                        return false;
                    lua_rawseti(state, -2, index++);
                }
            } else {
                lua_createtable(state, 0, static_cast<int>(item.size()));
                for (const auto& [key, child] : item) {
                    lua_pushlstring(state, key.data(), key.size());
                    if (!push_data_value(state, child))
                        return false;
                    lua_rawset(state, -3);
                }
            }
            return true;
        },
        value.value);
}

int traceback_handler(lua_State* state)
{
    const char* message = lua_tostring(state, 1);
    if (!message) {
        if (luaL_callmeta(state, 1, "__tostring") && lua_type(state, -1) == LUA_TSTRING)
            message = lua_tostring(state, -1);
        else
            message = luaL_typename(state, 1);
    }
    luaL_traceback(state, state, message, 1);
    return 1;
}

int panic_handler(lua_State* state)
{
    const char* message = lua_tostring(state, -1);
    std::fprintf(stderr, "[lua] fatal panic: %s\n", message ? message : "unknown Lua panic");
    return 0;
}

std::optional<std::vector<core::MessageArgument>> message_arguments_from_lua(lua_State* state,
                                                                             int index)
{
    if (lua_isnoneornil(state, index))
        return std::vector<core::MessageArgument>{};
    if (!lua_istable(state, index))
        return std::nullopt;

    std::vector<core::MessageArgument> arguments;
    const int table_index = lua_absindex(state, index);
    lua_pushnil(state);
    while (lua_next(state, table_index) != 0) {
        if (lua_type(state, -2) != LUA_TSTRING) {
            lua_pop(state, 2);
            return std::nullopt;
        }
        std::size_t key_size = 0;
        const char* key = lua_tolstring(state, -2, &key_size);
        core::MessageArgumentValue value;
        switch (lua_type(state, -1)) {
        case LUA_TSTRING: {
            std::size_t size = 0;
            const char* text = lua_tolstring(state, -1, &size);
            value = std::string{text, size};
            break;
        }
        case LUA_TNUMBER:
            if (lua_isinteger(state, -1))
                value = static_cast<std::int64_t>(lua_tointeger(state, -1));
            else
                value = static_cast<double>(lua_tonumber(state, -1));
            break;
        case LUA_TBOOLEAN:
            value = lua_toboolean(state, -1) != 0;
            break;
        default:
            lua_pop(state, 2);
            return std::nullopt;
        }
        arguments.push_back({std::string{key, key_size}, std::move(value)});
        lua_pop(state, 1);
    }
    return arguments;
}

std::string lua_value_message(lua_State* state, int index)
{
    const char* message = lua_tostring(state, index);
    if (message)
        return message;
    return std::string(luaL_typename(state, index));
}

std::string lua_type_name(lua_State* state, int index)
{
    return lua_typename(state, lua_type(state, index));
}

std::string prefixed_chunk(std::string_view chunk_name)
{
    std::string name(chunk_name.empty() ? "chunk" : chunk_name);
    if (!name.empty() && (name.front() == '@' || name.front() == '='))
        return name;
    return "=" + name;
}

runtime::ProjectHookKind project_hook_kind(core::compiled::RoomScriptHookKind kind) noexcept
{
    using Compiled = core::compiled::RoomScriptHookKind;
    using Runtime = runtime::ProjectHookKind;
    switch (kind) {
    case Compiled::CanEnter:
        return Runtime::RoomCanEnter;
    case Compiled::CanLeave:
        return Runtime::RoomCanLeave;
    case Compiled::RejectEnter:
        return Runtime::RoomRejectEnter;
    case Compiled::RejectLeave:
        return Runtime::RoomRejectLeave;
    case Compiled::BeforeEnter:
        return Runtime::RoomBeforeEnter;
    case Compiled::AfterEnter:
        return Runtime::RoomAfterEnter;
    case Compiled::BeforeLeave:
        return Runtime::RoomBeforeLeave;
    case Compiled::AfterLeave:
        return Runtime::RoomAfterLeave;
    case Compiled::Resolve:
        return Runtime::RoomResolve;
    }
    return Runtime::RoomCanEnter;
}

runtime::RuntimeCapabilityProfile hook_capability_profile(runtime::ProjectHookKind kind) noexcept
{
    using Hook = runtime::ProjectHookKind;
    switch (kind) {
    case Hook::RoomCanEnter:
    case Hook::RoomCanLeave:
        return runtime::RuntimeCapabilityProfile::SynchronousExpression;
    case Hook::RoomResolve:
    case Hook::StageResolve:
        return runtime::RuntimeCapabilityProfile::RoomComposition;
    case Hook::RoomRejectEnter:
    case Hook::RoomRejectLeave:
    case Hook::RoomBeforeEnter:
    case Hook::RoomAfterEnter:
    case Hook::RoomBeforeLeave:
    case Hook::RoomAfterLeave:
        return runtime::RuntimeCapabilityProfile::GameplayLayoutEvent;
    }
    return runtime::RuntimeCapabilityProfile::SynchronousExpression;
}

std::optional<runtime::ProjectHookKind> parse_project_hook_kind(std::string_view value) noexcept
{
    using Hook = runtime::ProjectHookKind;
    if (value == "can-enter")
        return Hook::RoomCanEnter;
    if (value == "can-leave")
        return Hook::RoomCanLeave;
    if (value == "reject-enter")
        return Hook::RoomRejectEnter;
    if (value == "reject-leave")
        return Hook::RoomRejectLeave;
    if (value == "before-enter")
        return Hook::RoomBeforeEnter;
    if (value == "after-enter")
        return Hook::RoomAfterEnter;
    if (value == "before-leave")
        return Hook::RoomBeforeLeave;
    if (value == "after-leave")
        return Hook::RoomAfterLeave;
    if (value == "resolve")
        return Hook::RoomResolve;
    return std::nullopt;
}

std::optional<runtime::ProjectHookSelector> parse_room_hook_selector(std::string_view value)
{
    using Kind = runtime::ProjectHookSelectorKind;
    if (value == "*")
        return runtime::ProjectHookSelector{
            runtime::ProjectHookSemanticKind::Room, Kind::Catchall, {}};
    if (value.empty() || value.find('*') != std::string_view::npos) {
        if (value.size() > 2 && value.ends_with(".*") &&
            value.substr(0, value.size() - 2).find('*') == std::string_view::npos) {
            return runtime::ProjectHookSelector{runtime::ProjectHookSemanticKind::Room,
                                                Kind::QualifiedPrefix,
                                                std::string(value.substr(0, value.size() - 1))};
        }
        return std::nullopt;
    }
    return runtime::ProjectHookSelector{runtime::ProjectHookSemanticKind::Room, Kind::Exact,
                                        std::string(value)};
}

bool selector_matches(const runtime::ProjectHookSelector& selector,
                      std::string_view target) noexcept
{
    switch (selector.kind) {
    case runtime::ProjectHookSelectorKind::Exact:
        return target == selector.value;
    case runtime::ProjectHookSelectorKind::QualifiedPrefix:
        return target.starts_with(selector.value);
    case runtime::ProjectHookSelectorKind::Catchall:
        return true;
    }
    return false;
}

int selector_specificity(const runtime::ProjectHookSelector& selector) noexcept
{
    switch (selector.kind) {
    case runtime::ProjectHookSelectorKind::Exact:
        return 3;
    case runtime::ProjectHookSelectorKind::QualifiedPrefix:
        return 2;
    case runtime::ProjectHookSelectorKind::Catchall:
        return 1;
    }
    return 0;
}

std::string_view room_entry_cause_name(core::RoomEntryCause cause) noexcept
{
    switch (cause) {
    case core::RoomEntryCause::Entrypoint:
        return "entrypoint";
    case core::RoomEntryCause::NavigationAttempt:
        return "navigation-attempt";
    case core::RoomEntryCause::DirectedRoomChange:
        return "directed-room-change";
    }
    return "directed-room-change";
}

std::string_view room_rejection_stage_name(core::RoomRejectionStage stage) noexcept
{
    switch (stage) {
    case core::RoomRejectionStage::SourceCanLeave:
        return "source-can-leave";
    case core::RoomRejectionStage::ExitEligibility:
        return "exit-eligibility";
    case core::RoomRejectionStage::TargetCanEnter:
        return "target-can-enter";
    }
    return "source-can-leave";
}

void set_lua_string_field(lua_State* state, const char* field, std::string_view value)
{
    lua_pushlstring(state, value.data(), value.size());
    lua_setfield(state, -2, field);
}

void push_room_exit_ref(lua_State* state, const core::compiled::RoomExitRef& exit)
{
    lua_createtable(state, 0, 2);
    set_lua_string_field(state, "room", exit.room.text());
    set_lua_string_field(state, "exit", exit.exit_id.text());
}

void push_room_visit_context(lua_State* state, const core::RoomVisitContext& context)
{
    lua_createtable(state, 0, 7);
    set_lua_string_field(state, "room", context.room.text());
    if (context.source_room)
        set_lua_string_field(state, "source_room", context.source_room->text());
    if (context.entry_exit) {
        push_room_exit_ref(state, *context.entry_exit);
        lua_setfield(state, -2, "entry_exit");
    }
    set_lua_string_field(state, "entry_cause", room_entry_cause_name(context.entry_cause));
    lua_pushinteger(state, static_cast<lua_Integer>(context.entry_sequence));
    lua_setfield(state, -2, "entry_sequence");
    lua_pushinteger(state, static_cast<lua_Integer>(context.visit_index));
    lua_setfield(state, -2, "visit_index");
}

void push_project_hook_context(lua_State* state,
                               const runtime::ProjectHookInvocationRequest& request)
{
    lua_createtable(state, 0, 8);
    set_lua_string_field(state, "target", request.target);
    if (request.stage_slot)
        set_lua_string_field(state, "slot", request.stage_slot->text());
    if (request.room_transition) {
        const auto& transition = *request.room_transition;
        if (transition.origin)
            set_lua_string_field(state, "origin", transition.origin->text());
        set_lua_string_field(state, "target", transition.target.text());
        set_lua_string_field(state, "entry_cause", room_entry_cause_name(transition.entry_cause));
        if (transition.selected_exit) {
            push_room_exit_ref(state, *transition.selected_exit);
            lua_setfield(state, -2, "selected_exit");
        }
        if (transition.source_context) {
            push_room_visit_context(state, *transition.source_context);
            lua_setfield(state, -2, "source_context");
        }
    }
    if (request.active_room_context) {
        const auto& active = *request.active_room_context;
        if (request.hook == runtime::ProjectHookKind::RoomResolve ||
            request.hook == runtime::ProjectHookKind::StageResolve) {
            set_lua_string_field(state, "room", active.room.text());
            if (active.source_room)
                set_lua_string_field(state, "source_room", active.source_room->text());
            if (active.entry_exit) {
                push_room_exit_ref(state, *active.entry_exit);
                lua_setfield(state, -2, "entry_exit");
            }
            set_lua_string_field(state, "entry_cause", room_entry_cause_name(active.entry_cause));
            lua_pushinteger(state, static_cast<lua_Integer>(active.entry_sequence));
            lua_setfield(state, -2, "entry_sequence");
            lua_pushinteger(state, static_cast<lua_Integer>(active.visit_index));
            lua_setfield(state, -2, "visit_index");
        }
        push_room_visit_context(state, active);
        lua_setfield(state, -2, "active_room_context");
    }
    if (request.rejection_stage)
        set_lua_string_field(state, "rejection_stage",
                             room_rejection_stage_name(*request.rejection_stage));
}

int focused_load(lua_State* state)
{
    std::size_t size = 0;
    const char* source = luaL_checklstring(state, 1, &size);
    const char* chunk = luaL_optstring(state, 2, "=(load)");
    const char* mode = luaL_optstring(state, 3, "t");
    if (!lua_isnoneornil(state, 4)) {
        lua_pushvalue(state, lua_upvalueindex(1));
        const bool same = lua_rawequal(state, 4, -1) != 0;
        lua_pop(state, 1);
        if (!same)
            return luaL_error(state, "focused load rejects an explicit foreign environment");
    }
    if (static_binding(state) && std::string_view(mode) != "t")
        return static_forbidden(state);
    const int loaded = luaL_loadbufferx(state, source, size, chunk, mode);
    if (loaded != LUA_OK) {
        lua_pushnil(state);
        lua_insert(state, -2);
        return 2;
    }
    lua_pushvalue(state, lua_upvalueindex(1));
    if (lua_setupvalue(state, -2, 1) == nullptr)
        lua_pop(state, 1);
    return 1;
}

void clone_environment_value(lua_State* state, int index,
                             std::unordered_map<const void*, int>& cloned_references,
                             std::vector<int>& owned_references)
{
    index = lua_absindex(state, index);
    if (!lua_istable(state, index)) {
        lua_pushvalue(state, index);
        return;
    }
    const void* identity = lua_topointer(state, index);
    if (const auto found = cloned_references.find(identity); found != cloned_references.end()) {
        lua_rawgeti(state, LUA_REGISTRYINDEX, found->second);
        return;
    }
    lua_newtable(state);
    const int clone = lua_absindex(state, -1);
    lua_pushvalue(state, clone);
    const int reference = luaL_ref(state, LUA_REGISTRYINDEX);
    cloned_references.emplace(identity, reference);
    owned_references.push_back(reference);
    lua_pushnil(state);
    while (lua_next(state, index) != 0) {
        clone_environment_value(state, -2, cloned_references, owned_references);
        clone_environment_value(state, -2, cloned_references, owned_references);
        lua_rawset(state, clone);
        lua_pop(state, 1);
    }
    if (lua_getmetatable(state, index) != 0) {
        clone_environment_value(state, -1, cloned_references, owned_references);
        lua_setmetatable(state, clone);
        lua_pop(state, 1);
    }
}

core::Result<ScriptValue, ScriptError> to_script_value(lua_State* state, int returns,
                                                       const std::string& chunk)
{
    using Result = core::Result<ScriptValue, ScriptError>;
    if (returns == 0)
        return Result::success(std::monostate{});
    if (returns > 1) {
        return Result::failure(make_error(
            ScriptErrorCode::InvalidResult,
            "expression returned multiple values; ScriptRuntime::evaluate expects exactly one "
            "result",
            chunk));
    }

    const int index = lua_gettop(state);
    switch (lua_type(state, index)) {
    case LUA_TNIL:
        return Result::success(std::monostate{});
    case LUA_TBOOLEAN:
        return Result::success(lua_toboolean(state, index) != 0);
    case LUA_TNUMBER:
        if (lua_isinteger(state, index))
            return Result::success(static_cast<std::int64_t>(lua_tointeger(state, index)));
        return Result::success(static_cast<double>(lua_tonumber(state, index)));
    case LUA_TSTRING:
        return Result::success(std::string(lua_tostring(state, index)));
    default:
        return Result::failure(
            make_error(ScriptErrorCode::InvalidResult,
                       "unsupported Lua result type: " + lua_type_name(state, index), chunk));
    }
}

ScriptError lua_failure(lua_State* main, lua_State* thread, ScriptErrorCode code,
                        const std::string& chunk)
{
    const std::string raw = lua_value_message(thread, -1);
    luaL_traceback(main, thread, raw.c_str(), 1);
    const std::string traceback = lua_value_message(main, -1);
    lua_pop(main, 1);
    std::string message = raw;
    const std::size_t first_newline = message.find('\n');
    if (first_newline != std::string::npos)
        message.resize(first_newline);
    return make_error(code, std::move(message), chunk, traceback);
}

} // namespace

struct ScriptRuntime::Impl {
    struct InvocationRecord {
        core::FlowFrameId owner;
        int thread_reference;
        std::string chunk;
        runtime::RuntimeCapabilityProfile profile;
        runtime::CapabilityGeneration generation;
    };

    enum class ModuleStatus : std::uint8_t {
        Unloaded,
        Loading,
        Loaded,
        Failed,
    };

    struct ProjectModule {
        std::string source;
        std::optional<std::string> asset_path;
        ModuleStatus status = ModuleStatus::Unloaded;
        ScriptEnvironmentHandle environment{};
        int exports_reference = LUA_NOREF;
        std::string failure;
        std::vector<std::string> dependencies;
    };

    sol::state lua{panic_handler};
    const runtime::ScriptSourcePort* sources = nullptr;
    bool initialized = false;
    sol::protected_function traceback;
    std::unordered_map<std::uint64_t, InvocationRecord> invocations;
    std::unordered_map<std::uint64_t, int> playback_callbacks;
    LuaRuntimeBindingState runtime_binding;
    std::unordered_map<std::uint64_t, int> environments;
    std::unordered_set<std::uint64_t> controller_environments;
    std::uint64_t next_environment = 1;
    std::unordered_map<std::string, ProjectModule> project_modules;
    std::unordered_map<std::string, std::string> data_assets;
    std::optional<std::string> bootstrap_module;
    std::vector<runtime::ProjectHookRegistration> project_hooks;
    bool bootstrap_running = false;
    bool bootstrap_complete = false;
    bool hooks_frozen = false;
    bool game_ready_running = false;
    struct CapturedMessage {
        core::CapturedMessageOccurrence occurrence;
        std::string realized_text;
    };

    std::optional<core::compiled::Localization> localization;
    std::string runtime_locale;
    bool capture_managed_messages = false;
    core::TextMarkup captured_text_markup = core::TextMarkup::Plain;
    std::vector<CapturedMessage> captured_messages;

    [[nodiscard]] std::optional<core::CapturedMessageOccurrence>
    captured_occurrence_for(std::string_view text) const
    {
        std::optional<core::CapturedMessageOccurrence> candidate;
        for (const auto& captured : captured_messages) {
            if (captured.realized_text != text)
                continue;
            if (!candidate) {
                candidate = captured.occurrence;
                continue;
            }
            if (*candidate != captured.occurrence)
                return std::nullopt;
        }
        return candidate;
    }

    lua_State* thread(int reference)
    {
        lua_rawgeti(lua.lua_state(), LUA_REGISTRYINDEX, reference);
        lua_State* result = lua_tothread(lua.lua_state(), -1);
        lua_pop(lua.lua_state(), 1);
        return result;
    }

    void release(int reference) { luaL_unref(lua.lua_state(), LUA_REGISTRYINDEX, reference); }

    int environment_reference(ScriptEnvironmentHandle handle) const
    {
        const auto found = environments.find(handle.value);
        return found == environments.end() ? LUA_NOREF : found->second;
    }
};

ScriptRuntime::ScriptRuntime() = default;
ScriptRuntime::~ScriptRuntime() { shutdown(); }

ScriptRuntime::ScopedEnvironmentActivation::ScopedEnvironmentActivation(
    ScopedEnvironmentActivation&& other) noexcept
    : m_runtime(std::exchange(other.m_runtime, nullptr)),
      m_previous_reference(std::exchange(other.m_previous_reference, LUA_NOREF))
{
}

ScriptRuntime::ScopedEnvironmentActivation&
ScriptRuntime::ScopedEnvironmentActivation::operator=(ScopedEnvironmentActivation&& other) noexcept
{
    if (this == &other)
        return *this;
    reset();
    m_runtime = std::exchange(other.m_runtime, nullptr);
    m_previous_reference = std::exchange(other.m_previous_reference, LUA_NOREF);
    return *this;
}

void ScriptRuntime::ScopedEnvironmentActivation::reset() noexcept
{
    if (m_runtime == nullptr)
        return;
    m_runtime->restore_environment(m_previous_reference);
    m_runtime = nullptr;
    m_previous_reference = LUA_NOREF;
}

ScriptRuntime::ScopedSourceOverride::ScopedSourceOverride(ScopedSourceOverride&& other) noexcept
    : m_runtime(std::exchange(other.m_runtime, nullptr)),
      m_previous(std::exchange(other.m_previous, nullptr))
{
}

ScriptRuntime::ScopedSourceOverride&
ScriptRuntime::ScopedSourceOverride::operator=(ScopedSourceOverride&& other) noexcept
{
    if (this == &other)
        return *this;
    reset();
    m_runtime = std::exchange(other.m_runtime, nullptr);
    m_previous = std::exchange(other.m_previous, nullptr);
    return *this;
}

void ScriptRuntime::ScopedSourceOverride::reset() noexcept
{
    if (m_runtime == nullptr)
        return;
    m_runtime->restore_sources(m_previous);
    m_runtime = nullptr;
    m_previous = nullptr;
}

core::Result<void, ScriptError> ScriptRuntime::initialize(ScriptRuntimeConfig config)
{
    using Result = core::Result<void, ScriptError>;
    if (is_initialized())
        return Result::success();
    if (!config.sources) {
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime requires a script source port",
                                          "initialize"));
    }

    m_impl = std::make_unique<Impl>();
    m_impl->sources = config.sources;
    m_impl->lua.open_libraries(sol::lib::base, sol::lib::coroutine, sol::lib::table,
                               sol::lib::string, sol::lib::math, sol::lib::utf8);
    bind_wall_clock(m_impl->lua.lua_state(),
                    config.wall_clock ? *config.wall_clock : system_wall_clock());
    m_impl->lua["io"] = sol::lua_nil;
    m_impl->lua["debug"] = sol::lua_nil;
    m_impl->lua["package"] = sol::lua_nil;
    m_impl->lua["require"] = sol::lua_nil;
    m_impl->lua["dofile"] = sol::lua_nil;
    m_impl->lua["loadfile"] = sol::lua_nil;
    sol::table math = m_impl->lua["math"];
    math["random"] = sol::lua_nil;
    math["randomseed"] = sol::lua_nil;
    m_impl->lua.set_function("__noveltea_traceback", traceback_handler);
    m_impl->traceback = m_impl->lua["__noveltea_traceback"];
    sol::protected_function::set_default_handler(m_impl->traceback);
    bind_noveltea(m_impl->lua.lua_state());
    install_host_print(m_impl->lua.lua_state(), &m_debug_sink);
    install_debug_api(m_impl->lua.lua_state(), &m_debug_sink);
    lua_State* state = m_impl->lua.lua_state();
    lua_newtable(state);
    lua_pushlightuserdata(state, this);
    lua_pushcclosure(state, &ScriptRuntime::project_hook_register_callback, 1);
    lua_setfield(state, -2, "register");
    lua_setglobal(state, "hooks");
    lua_newtable(state);
    lua_pushlightuserdata(state, this);
    lua_pushcclosure(state, &ScriptRuntime::managed_message_callback, 1);
    lua_setfield(state, -2, "__message");
    lua_pushlightuserdata(state, this);
    lua_pushcclosure(state, &ScriptRuntime::message_ref_callback, 1);
    lua_setfield(state, -2, "msg_ref");
    lua_setglobal(state, "Text");
    lua_newtable(state);
    lua_pushlightuserdata(state, this);
    lua_pushcclosure(state, &ScriptRuntime::data_load_callback, 1);
    lua_setfield(state, -2, "load");
    lua_pushlightuserdata(state, &data_null_sentinel);
    lua_setfield(state, -2, "null");
    lua_setglobal(state, "Data");
    m_impl->runtime_binding = {};
    m_impl->runtime_binding.register_playback_callback = [impl = m_impl.get()](std::uint64_t id,
                                                                               int reference) {
        if (const auto existing = impl->playback_callbacks.find(id);
            existing != impl->playback_callbacks.end()) {
            impl->release(existing->second);
            existing->second = reference;
            return;
        }
        impl->playback_callbacks.emplace(id, reference);
    };
    bind_typed_script_host(m_impl->lua.lua_state(), &m_impl->runtime_binding);
    m_impl->initialized = true;
    return Result::success();
}

void ScriptRuntime::set_debug_sink(std::function<void(const ScriptDebugMessage&)> sink)
{
    m_debug_sink = std::move(sink);
}

void ScriptRuntime::shutdown()
{
    if (m_impl) {
        m_impl->runtime_binding.capabilities.reset();
        m_impl->runtime_binding.register_playback_callback = {};
        for (const auto& [_, reference] : m_impl->playback_callbacks)
            m_impl->release(reference);
        m_impl->playback_callbacks.clear();
        clear_project_modules();
        m_impl->initialized = false;
        m_impl->invocations.clear();
        for (const auto& [_, reference] : m_impl->environments)
            m_impl->release(reference);
        m_impl->environments.clear();
        m_impl.reset();
    }
}

bool ScriptRuntime::is_initialized() const { return m_impl && m_impl->initialized; }

void ScriptRuntime::set_startup_context(core::PersistableValue context)
{
    if (m_impl)
        m_impl->runtime_binding.startup_context = std::move(context);
}

core::PersistableValue ScriptRuntime::startup_context() const
{
    if (m_impl)
        return m_impl->runtime_binding.startup_context;
    return core::PersistableValue{core::PersistableValue::Object{}};
}

ScriptRuntime::ScopedSourceOverride
ScriptRuntime::override_sources(const runtime::ScriptSourcePort& sources) noexcept
{
    if (!m_impl)
        return {};
    const auto* previous = m_impl->sources;
    m_impl->sources = &sources;
    return ScopedSourceOverride(*this, previous);
}

void ScriptRuntime::restore_sources(const runtime::ScriptSourcePort* sources) noexcept
{
    if (m_impl)
        m_impl->sources = sources;
}

core::Result<void, ScriptError> ScriptRuntime::certify(std::string_view source,
                                                       std::string_view chunk_name)
{
    using Result = core::Result<void, ScriptError>;
    if (!is_initialized()) {
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized",
                                          std::string(chunk_name)));
    }

    const std::string chunk = prefixed_chunk(chunk_name);
    lua_State* state = m_impl->lua.lua_state();
    const int loaded = luaL_loadbufferx(state, source.data(), source.size(), chunk.c_str(), "t");
    if (loaded != LUA_OK) {
        const std::string message = lua_value_message(state, -1);
        lua_pop(state, 1);
        return Result::failure(make_error(ScriptErrorCode::LoadFailed, message, chunk, message));
    }
    lua_pop(state, 1);
    return Result::success();
}

core::Result<void, ScriptError> ScriptRuntime::certify_asset(std::string_view logical_asset_path)
{
    using Result = core::Result<void, ScriptError>;
    if (!is_initialized()) {
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized",
                                          std::string(logical_asset_path)));
    }
    auto text = m_impl->sources->read_script_source(logical_asset_path);
    if (!text) {
        return Result::failure(make_error(ScriptErrorCode::LoadFailed, text.error().message,
                                          std::string(logical_asset_path)));
    }
    return certify(*text.value_if(), "@" + std::string(logical_asset_path));
}

core::Result<void, runtime::ScriptInvocationError>
ScriptRuntime::certify_source(std::string_view source, std::string_view chunk_name)
{
    return certify(source, chunk_name);
}

core::Result<void, runtime::ScriptInvocationError>
ScriptRuntime::certify_asset_source(std::string_view logical_path)
{
    return certify_asset(logical_path);
}

int ScriptRuntime::data_load_callback(lua_State* state)
{
    auto fail = [&](std::string_view message) {
        lua_pushnil(state);
        lua_pushlstring(state, message.data(), message.size());
        return 2;
    };
    auto* runtime = static_cast<ScriptRuntime*>(lua_touserdata(state, lua_upvalueindex(1)));
    if (!runtime || !runtime->is_initialized())
        return fail("Data Asset provider is unavailable");
    if (lua_gettop(state) != 1 || lua_type(state, 1) != LUA_TSTRING)
        return fail("Data.load expects one registered JSON data Asset ID");
    std::size_t size = 0;
    const char* id = lua_tolstring(state, 1, &size);
    const std::string asset_id(id, size);
    std::string path;
    if (lua_istable(state, lua_upvalueindex(2))) {
        lua_pushvalue(state, 1);
        lua_rawget(state, lua_upvalueindex(2));
        if (lua_type(state, -1) == LUA_TSTRING) {
            std::size_t path_size = 0;
            const char* text = lua_tolstring(state, -1, &path_size);
            path.assign(text, path_size);
        }
        lua_pop(state, 1);
    } else if (const auto asset = runtime->m_impl->data_assets.find(asset_id);
               asset != runtime->m_impl->data_assets.end()) {
        path = asset->second;
    }
    if (path.empty())
        return fail("Data.load requires a registered JSON data Asset ID");
    auto value = runtime->m_impl->sources->read_data_asset(path);
    if (!value)
        return fail("Data Asset '" + asset_id + "': " + value.error());
    const int top = lua_gettop(state);
    if (!push_data_value(state, value.value())) {
        lua_settop(state, top);
        return fail("Data Asset exceeds the Lua stack capacity");
    }
    lua_pushnil(state);
    return 2;
}

void ScriptRuntime::clear_project_modules() noexcept
{
    if (!m_impl)
        return;
    // Occurrence imports belong to the prepared Project generation.
    while (!m_impl->controller_environments.empty())
        destroy_environment(ScriptEnvironmentHandle{*m_impl->controller_environments.begin()});
    for (auto& [_, module] : m_impl->project_modules) {
        if (module.exports_reference != LUA_NOREF)
            m_impl->release(module.exports_reference);
        if (module.environment)
            destroy_environment(module.environment);
    }
    m_impl->project_modules.clear();
    clear_project_data_assets();
    m_impl->bootstrap_module.reset();
    m_impl->localization.reset();
    m_impl->runtime_locale.clear();
    m_impl->capture_managed_messages = false;
    m_impl->captured_messages.clear();
    m_impl->project_hooks.clear();
    m_impl->bootstrap_running = false;
    m_impl->bootstrap_complete = false;
    m_impl->hooks_frozen = false;
    m_impl->game_ready_running = false;
}

core::Result<void, runtime::ScriptInvocationError>
ScriptRuntime::prepare_controller_modules(std::span<const core::compiled::ScriptResource> scripts,
                                          std::span<const core::compiled::AssetResource> assets,
                                          const core::compiled::Localization& localization)
{
    using Result = core::Result<void, runtime::ScriptInvocationError>;
    if (!is_initialized())
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized", "project-modules"));
    clear_project_modules();
    m_impl->runtime_binding.capabilities.reset();
    m_impl->localization = localization;
    m_impl->runtime_locale = localization.default_locale;
    m_impl->data_assets.clear();
    for (const auto& asset : assets)
        if (asset.kind == core::compiled::AssetKind::Data &&
            core::is_json_data_asset_path(asset.path))
            m_impl->data_assets.emplace(asset.id.text(), "project:/" + asset.path);
    for (const auto& resource : scripts) {
        Impl::ProjectModule module;
        if (const auto* inline_source =
                std::get_if<core::compiled::InlineLuaSource>(&resource.source)) {
            module.source = inline_source->source;
        } else if (const auto* file_source =
                       std::get_if<core::compiled::ProjectFileScriptSource>(&resource.source)) {
            module.asset_path = file_source->path;
        }
        m_impl->project_modules.emplace(resource.id.text(), std::move(module));
    }
    return Result::success();
}

core::Result<void, runtime::ScriptInvocationError>
ScriptRuntime::prepare_project_modules(const core::CompiledProject& project)
{
    using Result = core::Result<void, runtime::ScriptInvocationError>;
    auto prepared =
        prepare_controller_modules(project.scripts(), project.assets(), project.localization());
    if (!prepared)
        return prepared;
    m_impl->bootstrap_module = project.bootstrap_module().text();
    for (std::size_t room_index = 0; room_index < project.rooms().size(); ++room_index) {
        const auto& room = project.rooms()[room_index];
        for (std::size_t hook_index = 0; hook_index < room.script_hooks.size(); ++hook_index) {
            const auto& mapping = room.script_hooks[hook_index];
            m_impl->project_hooks.push_back(runtime::ProjectHookRegistration{
                .hook = project_hook_kind(mapping.hook),
                .selector = {runtime::ProjectHookSemanticKind::Room,
                             runtime::ProjectHookSelectorKind::Exact, room.identity.id.text()},
                .handler = {mapping.handler.module.text(), mapping.handler.export_name},
                .source = runtime::ProjectHookRegistrationSource::DirectDefinition,
                .source_path = "/definitions/rooms/" + std::to_string(room_index) +
                               "/scriptHooks/" + std::to_string(hook_index),
                .capability_profile = hook_capability_profile(project_hook_kind(mapping.hook)),
            });
        }
    }
    return Result::success();
}

int ScriptRuntime::managed_message_callback(lua_State* state)
{
    auto* runtime = static_cast<ScriptRuntime*>(lua_touserdata(state, lua_upvalueindex(1)));
    if (runtime == nullptr || runtime->m_impl == nullptr || !runtime->m_impl->localization)
        return luaL_error(state, "Managed Message localization is unavailable");
    const lua_Integer raw_id = luaL_checkinteger(state, 1);
    if (raw_id < 0 ||
        static_cast<std::uint64_t>(raw_id) > std::numeric_limits<core::MessageId>::max())
        return luaL_error(state, "Managed Message ID is out of range");

    const char* error_message = nullptr;
    {
        const auto arguments = message_arguments_from_lua(state, 2);
        if (!arguments) {
            error_message = "Managed Message arguments must be a table of printable values";
        } else {
            const core::MessageRealizer realizer(*runtime->m_impl->localization);
            const auto locale =
                runtime->m_impl->runtime_locale.empty()
                    ? std::string_view{runtime->m_impl->localization->default_locale}
                    : std::string_view{runtime->m_impl->runtime_locale};
            const auto realized =
                realizer.realize({static_cast<core::MessageId>(raw_id), locale, *arguments,
                                  runtime->m_impl->captured_text_markup});
            if (!realized) {
                error_message = "Managed Message could not be realized";
            } else {
                if (runtime->m_impl->capture_managed_messages)
                    runtime->m_impl->captured_messages.push_back(
                        {{static_cast<core::MessageId>(raw_id), *arguments}, realized->text});
                lua_pushlstring(state, realized->text.data(), realized->text.size());
            }
        }
    }
    if (error_message)
        return luaL_error(state, "%s", error_message);
    return 1;
}

int ScriptRuntime::message_ref_callback(lua_State* state)
{
    auto* runtime = static_cast<ScriptRuntime*>(lua_touserdata(state, lua_upvalueindex(1)));
    if (runtime == nullptr || runtime->m_impl == nullptr || !runtime->m_impl->localization)
        return luaL_error(state, "Message localization is unavailable");

    const char* error_message = nullptr;
    {
        auto reference = sol::stack::check_get<RuntimeMessageReference>(state, 1);
        if (!reference) {
            error_message = "Text.msg_ref requires a typed Message reference";
        } else {
            const auto arguments = message_arguments_from_lua(state, 2);
            if (!arguments) {
                error_message = "Text.msg_ref arguments must be a table of printable values";
            } else {
                const core::MessageRealizer realizer(*runtime->m_impl->localization);
                const auto locale =
                    runtime->m_impl->runtime_locale.empty()
                        ? std::string_view{runtime->m_impl->localization->default_locale}
                        : std::string_view{runtime->m_impl->runtime_locale};
                const auto realized = realizer.realize({reference->value.id, locale, *arguments,
                                                        runtime->m_impl->captured_text_markup});
                if (!realized) {
                    error_message = "Message reference could not be realized";
                } else {
                    if (runtime->m_impl->capture_managed_messages)
                        runtime->m_impl->captured_messages.push_back(
                            {{reference->value.id, *arguments}, realized->text});
                    lua_pushlstring(state, realized->text.data(), realized->text.size());
                }
            }
        }
    }
    if (error_message)
        return luaL_error(state, "%s", error_message);
    return 1;
}

int ScriptRuntime::project_import_callback(lua_State* state)
{
    auto* runtime = static_cast<ScriptRuntime*>(lua_touserdata(state, lua_upvalueindex(1)));
    if (runtime == nullptr)
        return luaL_error(state, "Project module loader is unavailable");

    std::size_t module_size = 0;
    const char* module = luaL_checklstring(state, 1, &module_size);
    std::optional<std::string_view> export_name;
    std::size_t export_size = 0;
    if (!lua_isnoneornil(state, 2)) {
        const char* export_text = luaL_checklstring(state, 2, &export_size);
        export_name = std::string_view(export_text, export_size);
    }
    std::optional<std::string_view> requester;
    std::size_t requester_size = 0;
    if (const char* requester_text = lua_tolstring(state, lua_upvalueindex(2), &requester_size))
        requester = std::string_view(requester_text, requester_size);
    if (auto error = runtime->push_project_import(state, std::string_view(module, module_size),
                                                  export_name, requester)) {
        lua_pushlstring(state, error->message.data(), error->message.size());
        // lua_error performs a non-local exit, so release C++ ownership before crossing it.
        error.reset();
        return lua_error(state);
    }
    return 1;
}

int ScriptRuntime::controller_import_callback(lua_State* state)
{
    auto* runtime = static_cast<ScriptRuntime*>(lua_touserdata(state, lua_upvalueindex(1)));
    if (!runtime || !runtime->is_initialized())
        return luaL_error(state, "Stage Controller module loader is unavailable");
    std::size_t size = 0;
    const char* module = luaL_checklstring(state, 1, &size);
    std::optional<std::string_view> export_name;
    if (!lua_isnoneornil(state, 2)) {
        std::size_t export_size = 0;
        const char* name = luaL_checklstring(state, 2, &export_size);
        export_name = std::string_view(name, export_size);
    }
    if (auto error = runtime->push_controller_import(state, {module, size}, export_name)) {
        lua_pushlstring(state, error->message.data(), error->message.size());
        error.reset();
        return lua_error(state);
    }
    return 1;
}

std::optional<ScriptError>
ScriptRuntime::push_controller_import(lua_State* state, std::string_view module_id,
                                      std::optional<std::string_view> export_name)
{
    const int cache = lua_upvalueindex(3);
    const std::string chunk = "@module:" + std::string(module_id);
    lua_pushlstring(state, module_id.data(), module_id.size());
    lua_rawget(state, cache);
    if (lua_isboolean(state, -1)) {
        lua_pop(state, 1);
        return make_error(ScriptErrorCode::RuntimeFailed,
                          "Stage Controller module import cycle or prior failure: " +
                              std::string(module_id),
                          chunk);
    }
    if (lua_isnil(state, -1)) {
        lua_pop(state, 1);
        const auto found = m_impl->project_modules.find(std::string(module_id));
        if (found == m_impl->project_modules.end())
            return make_error(ScriptErrorCode::LoadFailed,
                              "Script Module '" + std::string(module_id) + "' does not exist",
                              chunk);
        const auto& module = found->second;
        std::string asset_source;
        std::string_view source = module.source;
        if (module.asset_path) {
            auto text = m_impl->sources->read_script_source(*module.asset_path);
            if (!text)
                return make_error(ScriptErrorCode::LoadFailed, text.error().message,
                                  *module.asset_path);
            asset_source = std::move(*text.value_if());
            source = asset_source;
        }
        // The cache belongs to this occurrence, not to ProjectModule's gameplay exports.
        lua_pushlstring(state, module_id.data(), module_id.size());
        lua_pushboolean(state, false);
        lua_rawset(state, cache);
        const int base = lua_gettop(state);
        if (luaL_loadbufferx(state, source.data(), source.size(), chunk.c_str(), "t") != LUA_OK) {
            auto message = lua_value_message(state, -1);
            lua_settop(state, base);
            return make_error(ScriptErrorCode::LoadFailed, std::move(message), chunk);
        }
        lua_pushvalue(state, lua_upvalueindex(2));
        if (lua_setupvalue(state, -2, 1) == nullptr)
            lua_pop(state, 1);
        if (lua_pcall(state, 0, LUA_MULTRET, 0) != LUA_OK) {
            auto message = lua_value_message(state, -1);
            lua_settop(state, base);
            return make_error(ScriptErrorCode::RuntimeFailed, std::move(message), chunk);
        }
        if (lua_gettop(state) != base + 1 || !lua_istable(state, -1)) {
            lua_settop(state, base);
            return make_error(ScriptErrorCode::InvalidResult,
                              "Script Modules must return exactly one exports table", chunk);
        }
        lua_pushlstring(state, module_id.data(), module_id.size());
        lua_pushvalue(state, -2);
        lua_rawset(state, cache);
    }
    if (export_name) {
        lua_pushlstring(state, export_name->data(), export_name->size());
        lua_rawget(state, -2);
        lua_remove(state, -2);
        if (lua_isnil(state, -1)) {
            lua_pop(state, 1);
            return make_error(ScriptErrorCode::InvalidResult,
                              "Script Module has no export '" + std::string(*export_name) + "'",
                              chunk);
        }
    }
    return std::nullopt;
}

int ScriptRuntime::project_hook_register_callback(lua_State* state)
{
    auto* runtime = static_cast<ScriptRuntime*>(lua_touserdata(state, lua_upvalueindex(1)));
    if (runtime == nullptr || !runtime->m_impl)
        return luaL_error(state, "Project Hook Registry is unavailable");
    if (!runtime->m_impl->bootstrap_running || runtime->m_impl->hooks_frozen) {
        runtime->record_static_initialization_failure("Hook registration outside Bootstrap");
        return luaL_error(state, "Hook Registry registration is only available during Bootstrap");
    }

    std::size_t semantic_size = 0;
    std::size_t hook_size = 0;
    std::size_t selector_size = 0;
    std::size_t module_size = 0;
    std::size_t export_size = 0;
    const char* semantic_text = luaL_checklstring(state, 1, &semantic_size);
    const char* hook_text = luaL_checklstring(state, 2, &hook_size);
    const char* selector_text = luaL_checklstring(state, 3, &selector_size);
    const char* module_text = luaL_checklstring(state, 4, &module_size);
    const char* export_text = luaL_checklstring(state, 5, &export_size);
    const std::string_view semantic(semantic_text, semantic_size);
    const std::string_view hook_name(hook_text, hook_size);
    const std::string_view selector_name(selector_text, selector_size);
    const std::string_view module_id(module_text, module_size);
    const std::string_view export_name(export_text, export_size);

    if (semantic != "room" && semantic != "stage")
        return luaL_error(state, "Hook semantic kind '%s' is unsupported", semantic_text);
    if (module_id.empty() || export_name.empty())
        return luaL_error(state, "Hook handler module and export names must be non-empty");
    const auto hook =
        semantic == "stage"
            ? (hook_name == "resolve" ? std::optional{runtime::ProjectHookKind::StageResolve}
                                      : std::nullopt)
            : parse_project_hook_kind(hook_name);
    if (!hook)
        return luaL_error(state, "Room hook kind '%s' is unsupported", hook_text);
    auto selector = parse_room_hook_selector(selector_name);
    if (!selector)
        return luaL_error(
            state,
            "Room Hook Selector '%s' must be exact, a trailing qualified-prefix wildcard like "
            "chapter.*, or '*'",
            selector_text);

    if (semantic == "stage")
        selector->semantic_kind = runtime::ProjectHookSemanticKind::Stage;
    runtime->m_impl->project_hooks.push_back(runtime::ProjectHookRegistration{
        .hook = *hook,
        .selector = *selector,
        .handler = {std::string(module_id), std::string(export_name)},
        .source = runtime::ProjectHookRegistrationSource::Bootstrap,
        .source_path = "module:" + runtime->m_impl->bootstrap_module.value_or("bootstrap"),
        .capability_profile = hook_capability_profile(*hook),
    });
    return 0;
}

std::optional<ScriptError>
ScriptRuntime::push_project_import(lua_State* state, std::string_view module_id,
                                   std::optional<std::string_view> export_name,
                                   std::optional<std::string_view> requester)
{
    if (!is_initialized())
        return make_error(ScriptErrorCode::NotInitialized, "ScriptRuntime is not initialized",
                          "module:" + std::string(module_id));

    auto found = m_impl->project_modules.find(std::string(module_id));
    if (found == m_impl->project_modules.end())
        return make_error(ScriptErrorCode::LoadFailed,
                          "Script Module '" + std::string(module_id) + "' does not exist",
                          "module:" + std::string(module_id));
    auto& module = found->second;
    if (requester) {
        auto owner = m_impl->project_modules.find(std::string(*requester));
        if (owner != m_impl->project_modules.end() &&
            std::find(owner->second.dependencies.begin(), owner->second.dependencies.end(),
                      module_id) == owner->second.dependencies.end())
            owner->second.dependencies.emplace_back(module_id);
    }
    if (m_impl->game_ready_running && module.status == Impl::ModuleStatus::Unloaded)
        return make_error(ScriptErrorCode::RuntimeFailed,
                          "On Game Ready cannot initialize Script Module '" +
                              std::string(module_id) + "'; import it during Bootstrap",
                          "module:" + std::string(module_id));
    if (module.status == Impl::ModuleStatus::Loading)
        return make_error(ScriptErrorCode::RuntimeFailed,
                          "Script Module import cycle detected at '" + std::string(module_id) + "'",
                          "module:" + std::string(module_id));
    if (module.status == Impl::ModuleStatus::Failed)
        return make_error(ScriptErrorCode::RuntimeFailed,
                          "Script Module '" + std::string(module_id) +
                              "' previously failed initialization: " + module.failure,
                          "module:" + std::string(module_id));

    if (module.status == Impl::ModuleStatus::Unloaded) {
        module.status = Impl::ModuleStatus::Loading;
        auto environment = create_environment();
        if (!environment) {
            module.status = Impl::ModuleStatus::Failed;
            module.failure = environment.error().message;
            return std::move(environment).error();
        }
        module.environment = *environment.value_if();
        const int environment_reference = m_impl->environment_reference(module.environment);
        lua_rawgeti(state, LUA_REGISTRYINDEX, environment_reference);
        lua_pushliteral(state, "import");
        lua_pushlightuserdata(state, this);
        lua_pushlstring(state, module_id.data(), module_id.size());
        lua_pushcclosure(state, &ScriptRuntime::project_import_callback, 2);
        lua_rawset(state, -3);
        lua_pop(state, 1);

        std::string asset_source;
        std::string_view source = module.source;
        std::string chunk = "@module:" + std::string(module_id);
        if (module.asset_path) {
            auto text = m_impl->sources->read_script_source(*module.asset_path);
            if (!text) {
                module.status = Impl::ModuleStatus::Failed;
                module.failure = text.error().message;
                destroy_environment(module.environment);
                module.environment = {};
                return make_error(ScriptErrorCode::LoadFailed, module.failure, *module.asset_path);
            }
            asset_source = std::move(*text.value_if());
            source = asset_source;
            chunk = "@" + *module.asset_path;
        }

        const int stack_base = lua_gettop(state);
        const int loaded =
            luaL_loadbufferx(state, source.data(), source.size(), chunk.c_str(), "t");
        if (loaded != LUA_OK) {
            module.status = Impl::ModuleStatus::Failed;
            module.failure = lua_value_message(state, -1);
            lua_settop(state, stack_base);
            destroy_environment(module.environment);
            module.environment = {};
            return make_error(ScriptErrorCode::LoadFailed, module.failure, chunk, module.failure);
        }
        lua_rawgeti(state, LUA_REGISTRYINDEX, environment_reference);
        if (lua_setupvalue(state, -2, 1) == nullptr)
            lua_pop(state, 1);

        m_impl->runtime_binding.capabilities.reset();
        const int status = lua_pcall(state, 0, LUA_MULTRET, 0);
        if (status != LUA_OK) {
            const std::string raw = lua_value_message(state, -1);
            const auto error_code = status == LUA_YIELD ? ScriptErrorCode::YieldForbidden
                                                        : ScriptErrorCode::RuntimeFailed;
            luaL_traceback(state, state, raw.c_str(), 1);
            const std::string traceback = lua_value_message(state, -1);
            module.status = Impl::ModuleStatus::Failed;
            module.failure = raw;
            lua_settop(state, stack_base);
            destroy_environment(module.environment);
            module.environment = {};
            return make_error(error_code, raw, chunk, traceback);
        }
        const int returns = lua_gettop(state) - stack_base;
        if (returns != 1 || !lua_istable(state, -1)) {
            module.status = Impl::ModuleStatus::Failed;
            module.failure = "Script Modules must return exactly one exports table";
            lua_settop(state, stack_base);
            destroy_environment(module.environment);
            module.environment = {};
            return make_error(ScriptErrorCode::InvalidResult, module.failure, chunk);
        }
        module.exports_reference = luaL_ref(state, LUA_REGISTRYINDEX);
        module.status = Impl::ModuleStatus::Loaded;
    }

    lua_rawgeti(state, LUA_REGISTRYINDEX, module.exports_reference);
    if (export_name) {
        lua_pushlstring(state, export_name->data(), export_name->size());
        lua_rawget(state, -2);
        if (lua_isnil(state, -1)) {
            lua_pop(state, 2);
            return make_error(ScriptErrorCode::InvalidResult,
                              "Script Module '" + std::string(module_id) + "' has no export '" +
                                  std::string(*export_name) + "'",
                              "module:" + std::string(module_id));
        }
        lua_remove(state, -2);
    }
    return std::nullopt;
}

core::Result<void, runtime::ScriptInvocationError> ScriptRuntime::run_project_bootstrap()
{
    using Result = core::Result<void, runtime::ScriptInvocationError>;
    if (!is_initialized() || !m_impl->bootstrap_module)
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "Project Script Modules have not been prepared",
                                          "bootstrap"));
    if (m_impl->hooks_frozen)
        return Result::failure(make_error(ScriptErrorCode::RuntimeFailed,
                                          "Hook Registry is already frozen", "bootstrap"));
    m_impl->runtime_binding.capabilities.reset();
    m_impl->bootstrap_running = true;
    struct BootstrapScope final {
        bool& active;
        ~BootstrapScope() { active = false; }
    } bootstrap_scope{m_impl->bootstrap_running};
    lua_State* state = m_impl->lua.lua_state();
    const int stack_base = lua_gettop(state);
    // Static Room initialization may collect the canonical hook registry,
    // but never invoke OnGameReady or a lifecycle hook. Restore the narrow
    // bootstrap-only registration seam removed by begin_static_initialization.
    if (static_initialization_active()) {
        lua_newtable(state);
        lua_pushlightuserdata(state, this);
        lua_pushcclosure(state, &ScriptRuntime::project_hook_register_callback, 1);
        lua_setfield(state, -2, "register");
        lua_setglobal(state, "hooks");
    }
    auto error = push_project_import(state, *m_impl->bootstrap_module, std::nullopt);
    lua_settop(state, stack_base);
    if (static_initialization_active()) {
        lua_pushnil(state);
        lua_setglobal(state, "hooks");
    }
    if (error)
        return Result::failure(std::move(*error));
    m_impl->bootstrap_complete = true;
    return Result::success();
}

core::Result<void, runtime::ScriptInvocationError> ScriptRuntime::freeze_project_hooks()
{
    using Result = core::Result<void, runtime::ScriptInvocationError>;
    if (!is_initialized() || !m_impl->bootstrap_complete)
        return Result::failure(make_error(
            ScriptErrorCode::NotInitialized,
            "Project Bootstrap must complete before Hook Registry freeze", "hook-registry"));
    if (m_impl->hooks_frozen)
        return Result::success();

    if (static_initialization_active())
        std::erase_if(m_impl->project_hooks, [](const auto& registration) {
            return registration.hook != runtime::ProjectHookKind::RoomResolve &&
                   registration.hook != runtime::ProjectHookKind::StageResolve;
        });

    for (std::size_t index = 0; index < m_impl->project_hooks.size(); ++index) {
        const auto& candidate = m_impl->project_hooks[index];
        for (std::size_t previous = 0; previous < index; ++previous) {
            const auto& existing = m_impl->project_hooks[previous];
            if (candidate.hook == existing.hook &&
                candidate.selector.semantic_kind == existing.selector.semantic_kind &&
                candidate.selector.kind == existing.selector.kind &&
                candidate.selector.value == existing.selector.value) {
                return Result::failure(make_error(
                    ScriptErrorCode::RuntimeFailed,
                    "Duplicate Hook Registry mapping conflicts with '" + existing.source_path + "'",
                    candidate.source_path));
            }
        }
    }

    lua_State* state = m_impl->lua.lua_state();
    for (const auto& registration : m_impl->project_hooks) {
        const int stack_base = lua_gettop(state);
        auto error = push_project_import(state, registration.handler.module_id,
                                         registration.handler.export_name);
        if (error) {
            lua_settop(state, stack_base);
            error->chunk = registration.source_path;
            return Result::failure(std::move(*error));
        }
        if (!lua_isfunction(state, -1)) {
            const std::string type = lua_type_name(state, -1);
            lua_settop(state, stack_base);
            return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                              "Hook handler '" + registration.handler.module_id +
                                                  "#" + registration.handler.export_name +
                                                  "' must be a function, not " + type,
                                              registration.source_path));
        }
        lua_settop(state, stack_base);
    }

    m_impl->hooks_frozen = true;
    return Result::success();
}

core::Result<runtime::ProjectHookExplanation, runtime::ScriptInvocationError>
ScriptRuntime::explain_project_hook(runtime::ProjectHookSemanticKind semantic_kind,
                                    runtime::ProjectHookKind hook, std::string_view target) const
{
    using Result = core::Result<runtime::ProjectHookExplanation, runtime::ScriptInvocationError>;
    if (!is_initialized() || !m_impl->hooks_frozen)
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "Hook Registry is not frozen", "hook-registry"));

    runtime::ProjectHookExplanation explanation{
        .semantic_kind = semantic_kind,
        .hook = hook,
        .target = std::string(target),
        .winner = std::nullopt,
        .fallbacks = {},
        .frozen = true,
    };
    std::vector<const runtime::ProjectHookRegistration*> matches;
    for (const auto& registration : m_impl->project_hooks) {
        if (registration.hook == hook && registration.selector.semantic_kind == semantic_kind &&
            selector_matches(registration.selector, target))
            matches.push_back(&registration);
    }
    std::sort(matches.begin(), matches.end(), [](const auto* left, const auto* right) {
        const int left_specificity = selector_specificity(left->selector);
        const int right_specificity = selector_specificity(right->selector);
        if (left_specificity != right_specificity)
            return left_specificity > right_specificity;
        if (left->selector.kind == runtime::ProjectHookSelectorKind::QualifiedPrefix &&
            left->selector.value.size() != right->selector.value.size())
            return left->selector.value.size() > right->selector.value.size();
        return left->source_path < right->source_path;
    });
    if (!matches.empty()) {
        explanation.winner = *matches.front();
        for (std::size_t index = 1; index < matches.size(); ++index)
            explanation.fallbacks.push_back(*matches[index]);
    }
    return Result::success(std::move(explanation));
}

core::Result<runtime::ProjectHookInvocationResult, runtime::ScriptInvocationError>
ScriptRuntime::invoke_project_hook(const runtime::ProjectHookInvocationRequest& request,
                                   const runtime::RuntimeCapabilitySet& capabilities)
{
    using Result =
        core::Result<runtime::ProjectHookInvocationResult, runtime::ScriptInvocationError>;
    auto explained = explain_project_hook(request.semantic_kind, request.hook, request.target);
    if (!explained)
        return Result::failure(std::move(explained).error());
    const auto* winner = explained.value_if()->winner ? &*explained.value_if()->winner : nullptr;
    if (winner == nullptr)
        return Result::success(runtime::ProjectHookInvocationResult{});
    if (capabilities.profile() != winner->capability_profile)
        return Result::failure(make_error(
            ScriptErrorCode::InvalidResult,
            "Hook invocation capability profile does not match the frozen registry contract",
            winner->source_path));

    m_impl->runtime_binding.capabilities = capabilities;
    struct CapabilityScope final {
        LuaRuntimeBindingState& binding;
        ~CapabilityScope() { binding.capabilities.reset(); }
    } capability_scope{m_impl->runtime_binding};

    lua_State* state = m_impl->lua.lua_state();
    const int stack_base = lua_gettop(state);
    auto error = push_project_import(state, winner->handler.module_id, winner->handler.export_name);
    if (error) {
        lua_settop(state, stack_base);
        error->chunk = winner->source_path;
        return Result::failure(std::move(*error));
    }
    if (!lua_isfunction(state, -1)) {
        lua_settop(state, stack_base);
        return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                          "Frozen Hook Registry handler is no longer callable",
                                          winner->source_path));
    }

    push_project_hook_context(state, request);
    int argument_count = 1;
    if (request.hook == runtime::ProjectHookKind::RoomResolve ||
        request.hook == runtime::ProjectHookKind::StageResolve) {
        lua_getglobal(state, "noveltea");
        if (!lua_istable(state, -1)) {
            lua_settop(state, stack_base);
            return Result::failure(make_error(ScriptErrorCode::RuntimeFailed,
                                              "Room composition API is unavailable",
                                              winner->source_path));
        }
        lua_getfield(state, -1,
                     request.hook == runtime::ProjectHookKind::StageResolve ? "stage_presentation"
                                                                            : "room_presentation");
        lua_remove(state, -2);
        ++argument_count;
    }

    const int result_count =
        request.result_kind == runtime::ScriptInvocationResultKind::None ? 0 : 1;
    const int status = lua_pcall(state, argument_count, result_count, 0);
    if (status != LUA_OK) {
        const std::string raw = lua_value_message(state, -1);
        luaL_traceback(state, state, raw.c_str(), 1);
        const std::string traceback = lua_value_message(state, -1);
        lua_settop(state, stack_base);
        const auto code = status == LUA_YIELD || raw.find("yield") != std::string::npos
                              ? ScriptErrorCode::YieldForbidden
                              : ScriptErrorCode::RuntimeFailed;
        return Result::failure(make_error(code, raw, winner->source_path, traceback));
    }

    runtime::ScriptInvocationValue value = std::monostate{};
    if (request.result_kind == runtime::ScriptInvocationResultKind::Boolean) {
        if (!lua_isboolean(state, -1)) {
            const std::string type = lua_type_name(state, -1);
            lua_settop(state, stack_base);
            return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                              "Hook handler must return boolean, not " + type,
                                              winner->source_path));
        }
        value = lua_toboolean(state, -1) != 0;
    } else if (request.result_kind == runtime::ScriptInvocationResultKind::String) {
        if (!lua_isstring(state, -1)) {
            const std::string type = lua_type_name(state, -1);
            lua_settop(state, stack_base);
            return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                              "Hook handler must return string, not " + type,
                                              winner->source_path));
        }
        std::size_t size = 0;
        const char* text = lua_tolstring(state, -1, &size);
        value = std::string(text, size);
    }
    lua_settop(state, stack_base);
    return Result::success(runtime::ProjectHookInvocationResult{true, std::move(value)});
}

core::Result<void, runtime::ScriptInvocationError>
ScriptRuntime::run_project_on_game_ready(const runtime::RuntimeCapabilitySet& capabilities)
{
    using Result = core::Result<void, runtime::ScriptInvocationError>;
    if (!is_initialized())
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized", "on-game-ready"));
    if (!m_impl->hooks_frozen)
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "Hook Registry must be frozen before On Game Ready",
                                          "on-game-ready"));
    if (capabilities.profile() != runtime::RuntimeCapabilityProfile::OnGameReady)
        return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                          "On Game Ready requires its read-only capability profile",
                                          "on-game-ready"));

    std::vector<std::string> loaded;
    for (const auto& [id, module] : m_impl->project_modules)
        if (module.status == Impl::ModuleStatus::Loaded)
            loaded.push_back(id);
    std::sort(loaded.begin(), loaded.end());

    std::unordered_set<std::string> visited;
    std::vector<std::string> ordered;
    const auto visit = [&](const auto& self, const std::string& id) -> void {
        if (!visited.emplace(id).second)
            return;
        const auto found = m_impl->project_modules.find(id);
        if (found == m_impl->project_modules.end())
            return;
        auto dependencies = found->second.dependencies;
        std::sort(dependencies.begin(), dependencies.end());
        for (const auto& dependency : dependencies) {
            const auto dependency_module = m_impl->project_modules.find(dependency);
            if (dependency_module != m_impl->project_modules.end() &&
                dependency_module->second.status == Impl::ModuleStatus::Loaded)
                self(self, dependency);
        }
        ordered.push_back(id);
    };
    for (const auto& id : loaded)
        visit(visit, id);

    m_impl->runtime_binding.capabilities = capabilities;
    struct CapabilityScope final {
        LuaRuntimeBindingState& binding;
        ~CapabilityScope() { binding.capabilities.reset(); }
    } capability_scope{m_impl->runtime_binding};
    m_impl->game_ready_running = true;
    struct ReadyScope final {
        bool& active;
        ~ReadyScope() { active = false; }
    } ready_scope{m_impl->game_ready_running};

    lua_State* state = m_impl->lua.lua_state();
    for (const auto& id : ordered) {
        const auto found = m_impl->project_modules.find(id);
        if (found == m_impl->project_modules.end())
            continue;
        auto& module = found->second;
        const int stack_base = lua_gettop(state);
        lua_rawgeti(state, LUA_REGISTRYINDEX, module.exports_reference);
        lua_getfield(state, -1, "on_ready");
        if (lua_isnil(state, -1)) {
            lua_settop(state, stack_base);
            continue;
        }
        if (!lua_isfunction(state, -1)) {
            lua_settop(state, stack_base);
            return Result::failure(
                make_error(ScriptErrorCode::InvalidResult,
                           "Script Module '" + id + "' export 'on_ready' must be a function",
                           "module:" + id + "#on_ready"));
        }
        lua_remove(state, -2);
        const int status = lua_pcall(state, 0, 0, 0);
        if (status != LUA_OK) {
            const std::string raw = lua_value_message(state, -1);
            luaL_traceback(state, state, raw.c_str(), 1);
            const std::string traceback = lua_value_message(state, -1);
            lua_settop(state, stack_base);
            const auto code = raw.find("yield") != std::string::npos
                                  ? ScriptErrorCode::YieldForbidden
                                  : ScriptErrorCode::RuntimeFailed;
            return Result::failure(make_error(code, raw, "module:" + id + "#on_ready", traceback));
        }
        lua_settop(state, stack_base);
    }
    return Result::success();
}

core::Result<ScriptValue, ScriptError> ScriptRuntime::evaluate(std::string_view expression,
                                                               std::string_view chunk_name)
{
    using Result = core::Result<ScriptValue, ScriptError>;
    if (!is_initialized()) {
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized",
                                          std::string(chunk_name)));
    }

    std::string source = "return ";
    source += expression;
    const std::string chunk = prefixed_chunk(chunk_name);
    lua_State* main = m_impl->lua.lua_state();
    lua_State* thread = lua_newthread(main);
    const int reference = luaL_ref(main, LUA_REGISTRYINDEX);
    const int loaded = luaL_loadbufferx(thread, source.data(), source.size(), chunk.c_str(), "t");
    if (loaded != LUA_OK) {
        auto error = lua_failure(main, thread, ScriptErrorCode::LoadFailed, chunk);
        m_impl->release(reference);
        return Result::failure(std::move(error));
    }

    int returns = 0;
    const int status = lua_resume(thread, main, 0, &returns);
    if (status == LUA_YIELD) {
        m_impl->release(reference);
        return Result::failure(make_error(ScriptErrorCode::YieldForbidden,
                                          "synchronous Lua expression attempted to yield", chunk));
    }
    if (status != LUA_OK) {
        auto error = lua_failure(main, thread, ScriptErrorCode::RuntimeFailed, chunk);
        m_impl->release(reference);
        return Result::failure(std::move(error));
    }
    auto value = to_script_value(thread, returns, chunk);
    m_impl->release(reference);
    return value;
}

core::Result<void, ScriptError> ScriptRuntime::execute(std::string_view source,
                                                       std::string_view chunk_name)
{
    using Result = core::Result<void, ScriptError>;
    if (!is_initialized()) {
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized",
                                          std::string(chunk_name)));
    }

    const std::string chunk = prefixed_chunk(chunk_name);
    lua_State* main = m_impl->lua.lua_state();
    lua_State* thread = lua_newthread(main);
    const int reference = luaL_ref(main, LUA_REGISTRYINDEX);
    const int loaded = luaL_loadbufferx(thread, source.data(), source.size(), chunk.c_str(), "t");
    if (loaded != LUA_OK) {
        auto error = lua_failure(main, thread, ScriptErrorCode::LoadFailed, chunk);
        m_impl->release(reference);
        return Result::failure(std::move(error));
    }

    int returns = 0;
    const int status = lua_resume(thread, main, 0, &returns);
    if (status == LUA_YIELD) {
        m_impl->release(reference);
        return Result::failure(make_error(ScriptErrorCode::YieldForbidden,
                                          "synchronous Lua execution attempted to yield", chunk));
    }
    if (status != LUA_OK) {
        auto error = lua_failure(main, thread, ScriptErrorCode::RuntimeFailed, chunk);
        m_impl->release(reference);
        return Result::failure(std::move(error));
    }
    m_impl->release(reference);
    return Result::success();
}

core::Result<void, ScriptError> ScriptRuntime::execute_asset(std::string_view logical_asset_path)
{
    using Result = core::Result<void, ScriptError>;
    if (!is_initialized()) {
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized",
                                          std::string(logical_asset_path)));
    }
    auto text = m_impl->sources->read_script_source(logical_asset_path);
    if (!text) {
        return Result::failure(make_error(ScriptErrorCode::LoadFailed, text.error().message,
                                          std::string(logical_asset_path)));
    }
    return execute(*text.value_if(), "@" + std::string(logical_asset_path));
}

core::Result<bool, ScriptError> ScriptRuntime::evaluate_bool(std::string_view expression,
                                                             std::string_view chunk_name)
{
    using Result = core::Result<bool, ScriptError>;
    auto result = evaluate(expression, chunk_name);
    const auto* evaluated = result.value_if();
    if (evaluated == nullptr)
        return Result::failure(result.error());
    if (const auto* value = std::get_if<bool>(evaluated))
        return Result::success(*value);
    return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                      "expression did not evaluate to bool",
                                      std::string(chunk_name)));
}

core::Result<std::string, ScriptError> ScriptRuntime::evaluate_string(std::string_view expression,
                                                                      std::string_view chunk_name)
{
    using Result = core::Result<std::string, ScriptError>;
    auto result = evaluate(expression, chunk_name);
    const auto* evaluated = result.value_if();
    if (evaluated == nullptr)
        return Result::failure(result.error());
    if (const auto* value = std::get_if<std::string>(evaluated))
        return Result::success(*value);
    return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                      "expression did not evaluate to string",
                                      std::string(chunk_name)));
}

void ScriptRuntime::synchronize_project_data_assets(const core::CompiledProject& project)
{
    if (!m_impl)
        return;
    m_impl->data_assets.clear();
    for (const auto& asset : project.assets()) {
        if (asset.kind == core::compiled::AssetKind::Data &&
            core::is_json_data_asset_path(asset.path))
            m_impl->data_assets.emplace(asset.id.text(), "project:/" + asset.path);
    }
}

void ScriptRuntime::clear_project_data_assets() noexcept
{
    if (m_impl)
        m_impl->data_assets.clear();
}

core::Result<ScriptEnvironmentHandle, ScriptError>
ScriptRuntime::create_environment(std::span<const DataAssetBinding> data_assets)
{
    auto result = create_environment();
    if (!result)
        return result;
    lua_State* state = m_impl->lua.lua_state();
    lua_rawgeti(state, LUA_REGISTRYINDEX, m_impl->environment_reference(result.value()));
    lua_newtable(state);
    lua_pushlightuserdata(state, &data_null_sentinel);
    lua_setfield(state, -2, "null");
    lua_pushlightuserdata(state, this);
    lua_newtable(state);
    for (const auto& asset : data_assets) {
        lua_pushlstring(state, asset.id.text().data(), asset.id.text().size());
        lua_pushlstring(state, asset.logical_path.data(), asset.logical_path.size());
        lua_rawset(state, -3);
    }
    lua_pushcclosure(state, &ScriptRuntime::data_load_callback, 2);
    lua_setfield(state, -2, "load");
    lua_setfield(state, -2, "Data");
    lua_pop(state, 1);
    return result;
}

core::Result<ScriptEnvironmentHandle, ScriptError> ScriptRuntime::create_environment()
{
    using Result = core::Result<ScriptEnvironmentHandle, ScriptError>;
    if (!is_initialized())
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized", "environment"));
    lua_State* state = m_impl->lua.lua_state();
    lua_newtable(state);
    const int environment = lua_gettop(state);
    std::unordered_map<const void*, int> cloned_references;
    std::vector<int> owned_references;
    lua_pushglobaltable(state);
    lua_pushnil(state);
    while (lua_next(state, -2) != 0) {
        if (lua_type(state, -2) == LUA_TSTRING &&
            std::string_view(lua_tostring(state, -2)) == "_G") {
            lua_pop(state, 1);
            continue;
        }
        lua_pushvalue(state, -2);
        clone_environment_value(state, -2, cloned_references, owned_references);
        lua_rawset(state, environment);
        lua_pop(state, 1);
    }
    lua_pop(state, 1);
    for (const int reference : owned_references)
        luaL_unref(state, LUA_REGISTRYINDEX, reference);
    lua_pushliteral(state, "_G");
    lua_pushvalue(state, environment);
    lua_rawset(state, environment);
    lua_pushliteral(state, "load");
    lua_pushvalue(state, environment);
    lua_pushcclosure(state, focused_load, 1);
    lua_rawset(state, environment);
    const int reference = luaL_ref(state, LUA_REGISTRYINDEX);
    const ScriptEnvironmentHandle handle{m_impl->next_environment++};
    m_impl->environments.emplace(handle.value, reference);
    return Result::success(handle);
}

void ScriptRuntime::destroy_environment(ScriptEnvironmentHandle environment) noexcept
{
    if (!m_impl)
        return;
    const auto found = m_impl->environments.find(environment.value);
    if (found == m_impl->environments.end())
        return;
    m_impl->release(found->second);
    m_impl->environments.erase(found);
    m_impl->controller_environments.erase(environment.value);
}

core::Result<ScriptEnvironmentHandle, ScriptError> ScriptRuntime::create_controller_environment()
{
    auto result = create_environment();
    if (!result)
        return result;
    const auto handle = result.value();
    lua_State* state = m_impl->lua.lua_state();
    lua_rawgeti(state, LUA_REGISTRYINDEX, m_impl->environment_reference(handle));
    const int environment = lua_gettop(state);
    for (const char* name : {"coroutine", "hooks", "os", "debug", "collectgarbage"}) {
        lua_pushnil(state);
        lua_setfield(state, environment, name);
    }
    lua_pushlightuserdata(state, this);
    lua_pushvalue(state, environment);
    lua_newtable(state);
    lua_pushcclosure(state, &ScriptRuntime::controller_import_callback, 3);
    lua_setfield(state, environment, "import");
    lua_pop(state, 1);
    m_impl->controller_environments.insert(handle.value);
    return result;
}

ScriptRuntime::ScopedEnvironmentActivation
ScriptRuntime::activate_environment(ScriptEnvironmentHandle environment) noexcept
{
    // Controller chunks must enter through the guarded execution path, not the
    // unguarded global-table activation used by focused layout scripts.
    if (!m_impl || m_impl->controller_environments.contains(environment.value))
        return {};
    const int environment_reference = m_impl->environment_reference(environment);
    if (environment_reference == LUA_NOREF)
        return {};
    lua_State* state = m_impl->lua.lua_state();
    lua_pushglobaltable(state);
    const int previous = luaL_ref(state, LUA_REGISTRYINDEX);
    lua_rawgeti(state, LUA_REGISTRYINDEX, environment_reference);
    lua_rawseti(state, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
    return ScopedEnvironmentActivation(*this, previous);
}

void ScriptRuntime::restore_environment(int previous_reference) noexcept
{
    if (!m_impl || previous_reference == LUA_NOREF)
        return;
    lua_State* state = m_impl->lua.lua_state();
    lua_rawgeti(state, LUA_REGISTRYINDEX, previous_reference);
    lua_rawseti(state, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
    luaL_unref(state, LUA_REGISTRYINDEX, previous_reference);
}

namespace {
std::string string_chunk_expression(std::string_view source)
{
    std::string expression = "(function()\n";
    expression += source;
    expression += "\nend)()";
    return expression;
}

template<class RuntimeImpl>
core::Result<ScriptValue, ScriptError>
run_in_environment(RuntimeImpl& impl, ScriptEnvironmentHandle environment, std::string_view source,
                   std::string_view chunk_name, bool expression)
{
    using Result = core::Result<ScriptValue, ScriptError>;
    const int environment_reference = impl.environment_reference(environment);
    if (environment_reference == LUA_NOREF)
        return Result::failure(make_error(ScriptErrorCode::StaleInvocation,
                                          "Lua environment handle is not active",
                                          std::string(chunk_name)));
    const bool controller = impl.controller_environments.contains(environment.value);
    struct FaultQuarantine {
        RuntimeImpl& impl;
        ScriptEnvironmentHandle environment;
        bool armed;
        ~FaultQuarantine()
        {
            if (!armed)
                return;
            impl.release(impl.environment_reference(environment));
            impl.environments.erase(environment.value);
            impl.controller_environments.erase(environment.value);
        }
    } quarantine{impl, environment, controller};
    std::string buffer;
    if (expression) {
        buffer = "return ";
        buffer += source;
        source = buffer;
    }
    const std::string chunk = prefixed_chunk(chunk_name);
    lua_State* main = impl.lua.lua_state();
    lua_State* thread = lua_newthread(main);
    const int thread_reference = luaL_ref(main, LUA_REGISTRYINDEX);
    const int loaded = luaL_loadbufferx(thread, source.data(), source.size(), chunk.c_str(), "t");
    if (loaded != LUA_OK) {
        auto error = lua_failure(main, thread, ScriptErrorCode::LoadFailed, chunk);
        impl.release(thread_reference);
        return Result::failure(std::move(error));
    }
    lua_rawgeti(thread, LUA_REGISTRYINDEX, environment_reference);
    if (lua_setupvalue(thread, -2, 1) == nullptr)
        lua_pop(thread, 1);
    int returns = 0;
    ControllerExecutionBudget budget;
    if (controller) {
        lua_pushlightuserdata(thread, &budget);
        lua_rawsetp(thread, LUA_REGISTRYINDEX, &controller_budget_key);
        lua_sethook(thread, controller_instruction_hook, LUA_MASKCOUNT, static_hook_interval);
    }
    const int status = lua_resume(thread, main, 0, &returns);
    if (controller) {
        lua_sethook(thread, nullptr, 0, 0);
        lua_pushnil(thread);
        lua_rawsetp(thread, LUA_REGISTRYINDEX, &controller_budget_key);
        if (budget.exhausted || std::chrono::steady_clock::now() >= budget.deadline) {
            impl.release(thread_reference);
            return Result::failure(make_error(ScriptErrorCode::RuntimeFailed,
                                              "Stage Controller Lua execution budget exhausted",
                                              chunk));
        }
    }
    if (status == LUA_YIELD) {
        impl.release(thread_reference);
        return Result::failure(make_error(ScriptErrorCode::YieldForbidden,
                                          "synchronous focused Lua attempted to yield", chunk));
    }
    if (status != LUA_OK) {
        auto error = lua_failure(main, thread, ScriptErrorCode::RuntimeFailed, chunk);
        impl.release(thread_reference);
        return Result::failure(std::move(error));
    }
    auto value =
        expression ? to_script_value(thread, returns, chunk) : Result::success(std::monostate{});
    impl.release(thread_reference);
    if (value)
        quarantine.armed = false;
    return value;
}
} // namespace

core::Result<void, ScriptError>
ScriptRuntime::execute_in_environment(ScriptEnvironmentHandle environment, std::string_view source,
                                      std::string_view chunk_name)
{
    using Result = core::Result<void, ScriptError>;
    if (!is_initialized())
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized",
                                          std::string(chunk_name)));
    auto result = run_in_environment(*m_impl, environment, source, chunk_name, false);
    return result ? Result::success() : Result::failure(std::move(result).error());
}

core::Result<bool, ScriptError> ScriptRuntime::evaluate_bool_in_environment(
    ScriptEnvironmentHandle environment, std::string_view expression, std::string_view chunk_name)
{
    using Result = core::Result<bool, ScriptError>;
    if (!is_initialized())
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized",
                                          std::string(chunk_name)));
    auto result = run_in_environment(*m_impl, environment, expression, chunk_name, true);
    if (!result)
        return Result::failure(std::move(result).error());
    if (const auto* value = std::get_if<bool>(result.value_if()))
        return Result::success(*value);
    return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                      "expression did not evaluate to bool",
                                      std::string(chunk_name)));
}

core::Result<std::string, ScriptError> ScriptRuntime::evaluate_string_in_environment(
    ScriptEnvironmentHandle environment, std::string_view expression, std::string_view chunk_name)
{
    using Result = core::Result<std::string, ScriptError>;
    if (!is_initialized())
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized",
                                          std::string(chunk_name)));
    auto result = run_in_environment(*m_impl, environment, expression, chunk_name, true);
    if (!result)
        return Result::failure(std::move(result).error());
    if (const auto* value = std::get_if<std::string>(result.value_if()))
        return Result::success(*value);
    return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                      "expression did not evaluate to string",
                                      std::string(chunk_name)));
}

core::Result<std::string, runtime::ScriptSourceError>
ScriptRuntime::read_script_source(std::string_view logical_path) const
{
    if (!m_impl || !m_impl->sources)
        return core::Result<std::string, runtime::ScriptSourceError>::failure(
            runtime::ScriptSourceError{"Script source provider is unavailable"});
    return m_impl->sources->read_script_source(logical_path);
}

core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
ScriptRuntime::invoke_in_environment(ScriptEnvironmentHandle environment,
                                     const runtime::ScriptInvocationRequest& request,
                                     const runtime::RuntimeCapabilitySet& capabilities)
{
    using Result = core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>;
    if (!is_initialized())
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized", request.chunk_name));
    const bool controller = m_impl->controller_environments.contains(environment.value);
    const bool controller_profile =
        capabilities.profile() == runtime::RuntimeCapabilityProfile::StageControllerAmbient ||
        capabilities.profile() == runtime::RuntimeCapabilityProfile::StageControllerActivity;
    if (controller != controller_profile)
        return Result::failure(make_error(ScriptErrorCode::RuntimeFailed,
                                          "Controller capability/environment mismatch",
                                          request.chunk_name));
    if (request.owner || request.invocation)
        return Result::failure(make_error(ScriptErrorCode::YieldForbidden,
                                          "focused Lua invocation cannot yield",
                                          request.chunk_name));
    m_impl->runtime_binding.capabilities = capabilities;
    struct Scope final {
        LuaRuntimeBindingState& binding;
        ~Scope() { binding.capabilities.reset(); }
    } scope{m_impl->runtime_binding};
    if (request.result_kind == runtime::ScriptInvocationResultKind::Boolean) {
        auto value = evaluate_bool_in_environment(environment, request.source, request.chunk_name);
        return value ? Result::success(runtime::ScriptInvocationCompleted{*value.value_if()})
                     : Result::failure(std::move(value).error());
    }
    if (request.result_kind == runtime::ScriptInvocationResultKind::String) {
        const auto expression = string_chunk_expression(request.source);
        auto value = evaluate_string_in_environment(environment, expression, request.chunk_name);
        return value ? Result::success(runtime::ScriptInvocationCompleted{*value.value_if()})
                     : Result::failure(std::move(value).error());
    }
    if (request.result_kind == runtime::ScriptInvocationResultKind::Text) {
        m_impl->captured_messages.clear();
        m_impl->capture_managed_messages = true;
        m_impl->captured_text_markup = request.text_markup;
        const auto expression = string_chunk_expression(request.source);
        auto value = evaluate_string_in_environment(environment, expression, request.chunk_name);
        m_impl->capture_managed_messages = false;
        m_impl->captured_text_markup = core::TextMarkup::Plain;
        if (!value) {
            m_impl->captured_messages.clear();
            return Result::failure(std::move(value).error());
        }
        runtime::ScriptTextResult text{*value.value_if(),
                                       m_impl->captured_occurrence_for(*value.value_if())};
        m_impl->captured_messages.clear();
        return Result::success(runtime::ScriptInvocationCompleted{std::move(text)});
    }
    std::string asset_source;
    std::string_view source = request.source;
    std::string chunk_name = request.chunk_name;
    if (request.asset_path) {
        auto text = m_impl->sources->read_script_source(*request.asset_path);
        if (!text)
            return Result::failure(
                make_error(ScriptErrorCode::LoadFailed, text.error().message, *request.asset_path));
        asset_source = std::move(*text.value_if());
        source = asset_source;
        chunk_name = "@" + *request.asset_path;
    }
    auto executed = execute_in_environment(environment, source, chunk_name);
    return executed ? Result::success(runtime::ScriptInvocationCompleted{})
                    : Result::failure(std::move(executed).error());
}

core::Result<ControllerCallbackResult, runtime::ScriptInvocationError>
ScriptRuntime::invoke_controller_callback(
    ScriptEnvironmentHandle environment, const runtime::ScriptInvocationRequest& request,
    const runtime::RuntimeCapabilityIssuer& issuer,
    std::optional<core::ControllerCommandBatchInput> ambient_batch,
    const std::shared_ptr<StageControllerContext>& context, const core::StageSnapshot* snapshot,
    const core::StageEvaluationSamples* samples)
{
    using Result = core::Result<ControllerCallbackResult, runtime::ScriptInvocationError>;
    auto batch = ambient_batch
                     ? std::make_shared<runtime::ControllerCommandBatch>(std::move(*ambient_batch))
                     : nullptr;
    auto capabilities =
        batch ? issuer.issue_controller_ambient(batch)
              : *issuer.issue(runtime::RuntimeCapabilityProfile::StageControllerActivity);
    if (context && snapshot && samples && m_impl &&
        m_impl->controller_environments.contains(environment.value)) {
        context->set_locale(m_impl->runtime_locale);
        context->begin(*snapshot, *samples, batch);
        auto* state = m_impl->lua.lua_state();
        lua_rawgeti(state, LUA_REGISTRYINDEX, m_impl->environment_reference(environment));
        bind_stage_controller_context(state, lua_gettop(state), context);
        lua_pop(state, 1);
    }
    if (m_impl && context && context->is_preview()) {
        m_impl->runtime_binding.preview_rejection =
            [context](const core::Diagnostics& diagnostics) {
                for (const auto& diagnostic : diagnostics)
                    if (diagnostic.code == "runtime.capability_denied")
                        context->report_rejection(
                            {core::Diagnostic{.code = "editor_preview.controller_mutation_rejected",
                                              .message = "Read-only preview: " + diagnostic.message,
                                              .severity = core::ErrorSeverity::Warning}});
            };
    }
    auto invoked = invoke_in_environment(environment, request, capabilities);
    if (m_impl)
        m_impl->runtime_binding.preview_rejection = {};
    if (context)
        context->end();
    if (!invoked) {
        if (batch)
            batch->discard();
        if (context)
            context->retire();
        destroy_environment(environment);
        return Result::failure(std::move(invoked).error());
    }
    return Result::success({std::move(invoked).value(), batch ? batch->finish() : std::nullopt});
}

core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
ScriptRuntime::invoke(const runtime::ScriptInvocationRequest& request,
                      const runtime::RuntimeCapabilitySet& capabilities)
{
    using Result = core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>;
    if (!is_initialized()) {
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized", request.chunk_name));
    }
    const bool yielding = request.owner.has_value() || request.invocation.has_value();
    if (request.owner.has_value() != request.invocation.has_value()) {
        return Result::failure(make_error(
            ScriptErrorCode::InvalidResult,
            "Script invocation must provide both Flow owner and invocation handle or neither",
            request.chunk_name));
    }
    if (yielding && !runtime::describe(capabilities.profile()).may_yield) {
        return Result::failure(
            make_error(ScriptErrorCode::YieldForbidden,
                       "Script capability profile does not admit yield-capable invocation",
                       request.chunk_name));
    }

    m_impl->runtime_binding.capabilities = capabilities;
    struct CapabilityScope final {
        LuaRuntimeBindingState& binding;
        ~CapabilityScope() { binding.capabilities.reset(); }
    } capability_scope{m_impl->runtime_binding};
    if (yielding) {
        if (request.result_kind != runtime::ScriptInvocationResultKind::None) {
            return Result::failure(
                make_error(ScriptErrorCode::InvalidResult,
                           "Yield-capable script invocation cannot request a synchronous result",
                           request.chunk_name));
        }
        return begin_invocation(request.source, request.chunk_name, *request.owner,
                                *request.invocation, capabilities.profile(),
                                capabilities.generation());
    }

    switch (request.result_kind) {
    case runtime::ScriptInvocationResultKind::None: {
        auto result = request.asset_path ? execute_asset(*request.asset_path)
                                         : execute(request.source, request.chunk_name);
        return result ? Result::success(runtime::ScriptInvocationCompleted{})
                      : Result::failure(std::move(result).error());
    }
    case runtime::ScriptInvocationResultKind::Boolean: {
        auto result = evaluate_bool(request.source, request.chunk_name);
        const auto* value = result.value_if();
        return value ? Result::success(runtime::ScriptInvocationCompleted{*value})
                     : Result::failure(std::move(result).error());
    }
    case runtime::ScriptInvocationResultKind::String: {
        const auto expression = string_chunk_expression(request.source);
        auto result = evaluate_string(expression, request.chunk_name);
        const auto* value = result.value_if();
        return value ? Result::success(runtime::ScriptInvocationCompleted{*value})
                     : Result::failure(std::move(result).error());
    }
    case runtime::ScriptInvocationResultKind::Text: {
        m_impl->captured_messages.clear();
        m_impl->capture_managed_messages = true;
        m_impl->captured_text_markup = request.text_markup;
        const auto expression = string_chunk_expression(request.source);
        auto result = evaluate_string(expression, request.chunk_name);
        m_impl->capture_managed_messages = false;
        m_impl->captured_text_markup = core::TextMarkup::Plain;
        const auto* value = result.value_if();
        if (value == nullptr) {
            m_impl->captured_messages.clear();
            return Result::failure(std::move(result).error());
        }
        runtime::ScriptTextResult text{*value, m_impl->captured_occurrence_for(*value)};
        m_impl->captured_messages.clear();
        return Result::success(runtime::ScriptInvocationCompleted{std::move(text)});
    }
    }
    return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                      "Script invocation result kind is invalid",
                                      request.chunk_name));
}

core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
ScriptRuntime::resume(const core::ScriptInvocationHandle& invocation,
                      const runtime::RuntimeCapabilitySet& capabilities)
{
    using Result = core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>;
    if (!is_initialized()) {
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized", "resume"));
    }
    const auto found = m_impl->invocations.find(invocation.number());
    if (found == m_impl->invocations.end()) {
        return Result::failure(make_error(ScriptErrorCode::StaleInvocation,
                                          "Lua resume does not match an active invocation",
                                          "resume"));
    }
    if (found->second.profile != capabilities.profile() ||
        found->second.generation != capabilities.generation()) {
        return Result::failure(make_error(
            ScriptErrorCode::StaleInvocation,
            "Lua resume capability profile or generation does not match the active invocation",
            found->second.chunk));
    }
    m_impl->runtime_binding.capabilities = capabilities;
    struct CapabilityScope final {
        LuaRuntimeBindingState& binding;
        ~CapabilityScope() { binding.capabilities.reset(); }
    } capability_scope{m_impl->runtime_binding};
    return resume_invocation(invocation);
}

void ScriptRuntime::cancel(const core::ScriptInvocationHandle& invocation,
                           runtime::ScriptCancellationReason)
{
    cancel_invocation(invocation);
}

core::Result<void, runtime::ScriptInvocationError>
ScriptRuntime::invoke_playback_callback(const PlaybackEventPayload& payload,
                                        const runtime::RuntimeCapabilitySet& capabilities)
{
    using Result = core::Result<void, runtime::ScriptInvocationError>;
    if (!is_initialized())
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized", "playback-callback"));
    const auto found = m_impl->playback_callbacks.find(payload.subscription_id);
    if (found == m_impl->playback_callbacks.end())
        return Result::success();

    const auto previous_capabilities = m_impl->runtime_binding.capabilities;
    m_impl->runtime_binding.capabilities = capabilities;
    struct CapabilityScope final {
        LuaRuntimeBindingState& binding;
        std::optional<runtime::RuntimeCapabilitySet> previous;
        ~CapabilityScope() { binding.capabilities = std::move(previous); }
    } capability_scope{m_impl->runtime_binding, previous_capabilities};

    lua_State* state = m_impl->lua.lua_state();
    const int stack_base = lua_gettop(state);
    lua_rawgeti(state, LUA_REGISTRYINDEX, found->second);
    if (!lua_isfunction(state, -1)) {
        lua_settop(state, stack_base);
        return Result::failure(make_error(ScriptErrorCode::InvalidResult,
                                          "Playback callback is not callable",
                                          "playback-callback"));
    }

    sol::state_view view(state);
    sol::table event = view.create_table();
    event["subscription_id"] = payload.subscription_id;
    event["event"] = std::string(playback_event_name(payload.kind));
    event["position_ms"] = payload.position_ms;
    event["duration_ms"] = payload.duration_ms;
    event["speed"] = payload.speed;
    event["loop"] = payload.loop;
    event["loop_count"] = payload.loop_count;
    event["state"] = payload.state;
    event["owner"] = payload.owner;
    if (payload.marker)
        event["marker"] = *payload.marker;
    if (payload.error)
        event["error"] = *payload.error;
    if (payload.frame)
        event["frame"] = *payload.frame;
    if (payload.frame_count)
        event["frame_count"] = *payload.frame_count;
    event.push();

    const int status = lua_pcall(state, 1, 0, 0);
    if (status != LUA_OK) {
        const std::string raw = lua_value_message(state, -1);
        luaL_traceback(state, state, raw.c_str(), 1);
        const std::string traceback = lua_value_message(state, -1);
        lua_settop(state, stack_base);
        if (m_debug_sink) {
            m_debug_sink(ScriptDebugMessage{
                .severity = ScriptDebugSeverity::Warning,
                .message = "Playback callback failed: " + raw,
                .source = "playback-callback",
                .line = std::nullopt,
            });
        }
        const auto code = status == LUA_YIELD || raw.find("yield") != std::string::npos
                              ? ScriptErrorCode::YieldForbidden
                              : ScriptErrorCode::RuntimeFailed;
        return Result::failure(make_error(code, raw, "playback-callback", traceback));
    }
    lua_settop(state, stack_base);
    return Result::success();
}

void ScriptRuntime::disconnect_playback_callback(std::uint64_t subscription_id) noexcept
{
    if (!m_impl)
        return;
    const auto found = m_impl->playback_callbacks.find(subscription_id);
    if (found == m_impl->playback_callbacks.end())
        return;
    m_impl->release(found->second);
    m_impl->playback_callbacks.erase(found);
}

void ScriptRuntime::invalidate_capabilities(runtime::CapabilityGeneration) noexcept
{
    if (m_impl) {
        for (const auto& [_, reference] : m_impl->playback_callbacks)
            m_impl->release(reference);
        m_impl->playback_callbacks.clear();
    }
    clear_runtime_capabilities();
}

void ScriptRuntime::set_runtime_locale(std::string_view locale) noexcept
{
    if (m_impl)
        m_impl->runtime_locale = locale;
}

void ScriptRuntime::synchronize_runtime_localization(
    const core::compiled::Localization& localization)
{
    if (m_impl)
        m_impl->localization = localization;
}

void ScriptRuntime::replace_runtime_capabilities(
    runtime::RuntimeCapabilitySet capabilities) noexcept
{
    if (is_initialized())
        m_impl->runtime_binding.capabilities = std::move(capabilities);
}

void ScriptRuntime::clear_runtime_capabilities() noexcept
{
    if (is_initialized())
        m_impl->runtime_binding.capabilities.reset();
}

bool ScriptRuntime::begin_static_initialization()
{
    if (!is_initialized() || m_impl->runtime_binding.static_initialization)
        return false;
    auto& binding = m_impl->runtime_binding;
    binding.static_initialization = true;
    binding.static_instructions_remaining = static_instruction_budget;
    lua_State* state = m_impl->lua.lua_state();
    lua_pushlightuserdata(state, &binding);
    lua_rawsetp(state, LUA_REGISTRYINDEX, &static_binding_key);
    // No script-created coroutine can reset the instruction counter. The
    // host's synchronous invocation threads inherit the main state's hook.
    for (const char* name :
         {"coroutine", "os", "debug", "io", "package", "require", "dofile", "loadfile", "hooks"}) {
        lua_pushnil(state);
        lua_setglobal(state, name);
    }
    lua_getglobal(state, "string");
    lua_pushcfunction(state, static_forbidden);
    lua_setfield(state, -2, "dump");
    lua_pop(state, 1);
    // Protected Lua calls may handle errors, but cannot clear the exhaustion
    // or capability-failure latch. The supervising process also has a deadline.
    lua_pushcfunction(state, static_forbidden);
    lua_setglobal(state, "collectgarbage");
    lua_sethook(state, static_instruction_hook, LUA_MASKCOUNT, static_hook_interval);
    return true;
}

void ScriptRuntime::seal_static_initialization() noexcept
{
    if (!static_initialization_active())
        return;
    m_impl->runtime_binding.static_sealed = true;
    lua_sethook(m_impl->lua.lua_state(), static_instruction_hook, LUA_MASKCOUNT, 1);
}

void ScriptRuntime::record_static_initialization_failure(std::string message)
{
    if (static_initialization_active() && m_impl->runtime_binding.static_failure.empty()) {
        if (!message.starts_with("Static Layout initialization"))
            message = "Static Layout initialization: " + message;
        m_impl->runtime_binding.static_failure = std::move(message);
    }
}

std::string_view ScriptRuntime::static_initialization_failure() const noexcept
{
    return m_impl ? std::string_view(m_impl->runtime_binding.static_failure) : std::string_view{};
}

bool ScriptRuntime::static_initialization_active() const noexcept
{
    return m_impl && m_impl->runtime_binding.static_initialization;
}

core::Result<ScriptInvocationOutcome, ScriptError> ScriptRuntime::begin_invocation(
    std::string_view source, std::string_view chunk_name, const core::FlowFrameId& owner,
    const core::ScriptInvocationHandle& invocation, runtime::RuntimeCapabilityProfile profile,
    runtime::CapabilityGeneration generation)
{
    using Result = core::Result<ScriptInvocationOutcome, ScriptError>;
    if (!is_initialized()) {
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized",
                                          std::string(chunk_name)));
    }
    if (m_impl->invocations.contains(invocation.number())) {
        return Result::failure(make_error(ScriptErrorCode::StaleInvocation,
                                          "Lua invocation handle is already active",
                                          std::string(chunk_name)));
    }

    const std::string chunk = prefixed_chunk(chunk_name);
    lua_State* main = m_impl->lua.lua_state();
    lua_State* thread = lua_newthread(main);
    const int reference = luaL_ref(main, LUA_REGISTRYINDEX);
    const int loaded = luaL_loadbufferx(thread, source.data(), source.size(), chunk.c_str(), "t");
    if (loaded != LUA_OK) {
        auto error = lua_failure(main, thread, ScriptErrorCode::LoadFailed, chunk);
        m_impl->release(reference);
        return Result::failure(std::move(error));
    }

    int returns = 0;
    const int status = lua_resume(thread, main, 0, &returns);
    if (status == LUA_YIELD) {
        m_impl->invocations.emplace(
            invocation.number(),
            Impl::InvocationRecord{owner, reference, chunk, profile, generation});
        return Result::success(ScriptInvocationSuspended{owner, invocation});
    }
    if (status != LUA_OK) {
        auto error = lua_failure(main, thread, ScriptErrorCode::RuntimeFailed, chunk);
        m_impl->release(reference);
        return Result::failure(std::move(error));
    }
    m_impl->release(reference);
    return Result::success(ScriptInvocationCompleted{});
}

core::Result<ScriptInvocationOutcome, ScriptError>
ScriptRuntime::resume_invocation(const core::ScriptInvocationHandle& invocation)
{
    using Result = core::Result<ScriptInvocationOutcome, ScriptError>;
    if (!is_initialized()) {
        return Result::failure(make_error(ScriptErrorCode::NotInitialized,
                                          "ScriptRuntime is not initialized", "resume"));
    }
    const auto found = m_impl->invocations.find(invocation.number());
    if (found == m_impl->invocations.end()) {
        return Result::failure(make_error(ScriptErrorCode::StaleInvocation,
                                          "Lua resume does not match an active invocation",
                                          "resume"));
    }

    lua_State* thread = m_impl->thread(found->second.thread_reference);
    if (thread == nullptr) {
        return Result::failure(make_error(ScriptErrorCode::StaleInvocation,
                                          "Lua invocation no longer owns a coroutine", "resume"));
    }
    int returns = 0;
    const int status = lua_resume(thread, m_impl->lua.lua_state(), 0, &returns);
    if (status == LUA_YIELD)
        return Result::success(ScriptInvocationSuspended{found->second.owner, invocation});

    const int reference = found->second.thread_reference;
    const std::string chunk = found->second.chunk;
    m_impl->invocations.erase(found);
    if (status != LUA_OK) {
        auto error =
            lua_failure(m_impl->lua.lua_state(), thread, ScriptErrorCode::RuntimeFailed, chunk);
        m_impl->release(reference);
        return Result::failure(std::move(error));
    }
    m_impl->release(reference);
    return Result::success(ScriptInvocationCompleted{});
}

void ScriptRuntime::cancel_invocation(const core::ScriptInvocationHandle& invocation) noexcept
{
    if (!is_initialized())
        return;
    const auto found = m_impl->invocations.find(invocation.number());
    if (found == m_impl->invocations.end())
        return;
    const int reference = found->second.thread_reference;
    m_impl->invocations.erase(found);
    m_impl->release(reference);
}

void ScriptRuntime::collect_garbage()
{
    if (is_initialized())
        m_impl->lua.collect_garbage();
}

lua_State* detail::ScriptRuntimeAccess::state(ScriptRuntime& runtime)
{
    return runtime.m_impl ? runtime.m_impl->lua.lua_state() : nullptr;
}

const lua_State* detail::ScriptRuntimeAccess::state(const ScriptRuntime& runtime)
{
    return runtime.m_impl ? runtime.m_impl->lua.lua_state() : nullptr;
}

std::size_t detail::ScriptRuntimeAccess::environment_count(const ScriptRuntime& runtime) noexcept
{
    return runtime.m_impl ? runtime.m_impl->environments.size() : 0;
}

const std::function<void(const ScriptDebugMessage&)>*
detail::ScriptRuntimeAccess::debug_sink(const ScriptRuntime& runtime) noexcept
{
    return &runtime.m_debug_sink;
}

} // namespace noveltea::script
