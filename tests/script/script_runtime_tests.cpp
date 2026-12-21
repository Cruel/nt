#include <catch2/catch_test_macros.hpp>

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/room_presentation_contracts.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "script/lua/script_runtime_internal.hpp"
#include "fake_script_source.hpp"
#include "frozen_wall_clock.hpp"

#include <lua.hpp>
#include <noveltea/core/json_access.hpp>
#include <sol/sol.hpp>

#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

using namespace noveltea;

namespace {

std::vector<std::uint8_t> bytes(std::string text)
{
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

template<class Command> bool is_runtime_command(const runtime::DeferredRuntimeCommand& command)
{
    return std::holds_alternative<Command>(command.payload);
}

core::CompiledProject load_compiled_fixture(std::string_view filename,
                                            const std::function<void(jsoncons::json&)>& amend = {})
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/" +
                        std::string(filename));
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
    auto document = noveltea::core::json_access::parse(source).value();

    if (amend)
        amend(document);
    auto decoded = core::decode_compiled_project(document, std::string(filename));
    REQUIRE(decoded);
    return std::move(decoded).value();
}

core::CompiledProject load_script_project() { return load_compiled_fixture("scene-program.json"); }

core::CompiledProject
load_script_project_with_modules(std::initializer_list<std::pair<std::string, std::string>> modules,
                                 std::string bootstrap_module = "bootstrap")
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    auto document = noveltea::core::json_access::parse(input).value();

    document["resources"]["scripts"] = jsoncons::json::array();
    for (auto& room : (document["definitions"]["rooms"]).array_range())
        room["scriptHooks"] = jsoncons::json::array();
    for (const auto& [id, source] : modules) {
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", id},
             {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", source}})}}));
    }
    document["bootstrapModule"] =
        jsoncons::json::object({{"kind", "script"}, {"id", std::move(bootstrap_module)}});
    auto decoded = core::decode_compiled_project(document, "script-module-test");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

core::CompiledProject load_script_project_with_room_hook(
    std::initializer_list<std::pair<std::string, std::string>> modules, std::string_view room_id,
    std::string_view hook, std::string_view handler_module, std::string_view handler_export)
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    auto document = noveltea::core::json_access::parse(input).value();

    document["resources"]["scripts"] = jsoncons::json::array();
    for (const auto& [id, source] : modules) {
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", id},
             {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", source}})}}));
    }
    bool found_room = false;
    for (auto& room : (document["definitions"]["rooms"]).array_range()) {
        if (room["id"] != room_id)
            continue;
        room["scriptHooks"] = jsoncons::json::array();
        room["scriptHooks"].push_back(jsoncons::json::object(
            {{"hook", hook},
             {"handler",
              jsoncons::json::object(
                  {{"module", jsoncons::json::object({{"kind", "script"}, {"id", handler_module}})},
                   {"export", handler_export}})}}));
        found_room = true;
        break;
    }
    REQUIRE(found_room);
    document["bootstrapModule"] = jsoncons::json::object({{"kind", "script"}, {"id", "bootstrap"}});
    auto decoded = core::decode_compiled_project(document, "script-hook-test");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

struct RuntimeFixture {
    test_support::MemoryScriptSource sources;
    script::ScriptRuntime runtime;
};

TEST_CASE("startup context is available before bootstrap and returned as immutable copies",
          "[script][startup-context]")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    fixture.runtime.set_startup_context(core::PersistableValue{core::PersistableValue::Object{
        {"scenario", core::PersistableValue{std::string("rooms")}},
        {"nested", core::PersistableValue{
                       core::PersistableValue::Array{core::PersistableValue{std::int64_t{7}},
                                                     core::PersistableValue{std::monostate{}}}}}}});

    REQUIRE(fixture.runtime.execute(R"(
        local first = Game.startup_context()
        assert(first.scenario == 'rooms')
        assert(first.nested[1] == 7 and first.nested[2] == Data.null)
        first.scenario = 'mutated'
        first.nested[1] = 99
        local second = Game.startup_context()
        assert(second.scenario == 'rooms' and second.nested[1] == 7)
    )"));

    auto project = load_script_project_with_modules({{"bootstrap", R"(
            local context = Game.startup_context()
            assert(context.scenario == 'rooms')
            assert(context.nested[2] == Data.null)
            return {}
        )"}});
    REQUIRE(fixture.runtime.prepare_project_modules(project));
    REQUIRE(fixture.runtime.run_project_bootstrap());
}

TEST_CASE("Lua wall time is injectable and does not grant OS access", "[script][wall-clock]")
{
    test_support::FrozenWallClock clock;
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources, &clock}));
    REQUIRE(fixture.runtime.execute(R"(
        assert(os.time() == 1709164800 and os.time(nil) == 1709164800)
        assert(os.difftime(90000, 3600) == 86400)
        for _, name in ipairs({'execute', 'exit', 'getenv', 'remove', 'rename',
                               'setlocale', 'tmpname', 'clock'}) do
            assert(os[name] == nil)
        end
        assert(io == nil and package == nil)
    )"));
    clock.epoch = -1;
    REQUIRE(fixture.runtime.execute(R"(
        assert(not pcall(os.time))
        assert(not pcall(os.time, {year=1970, month=1, day=1, hour=5, min=29, sec=59}))
    )"));
}

TEST_CASE("Lua calendars normalize dates with a frozen timezone", "[script][wall-clock]")
{
    test_support::FrozenWallClock clock;
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources, &clock}));
    const std::string checks = R"(
        assert(os.date('!%Y-%m-%d %H:%M:%S') == '2024-02-29 00:00:00')
        assert(os.date('%Y-%m-%d %H:%M:%S', os.time()) == '2024-02-29 05:30:00')
        local t = os.date('*t')
        assert(t.year == 2024 and t.month == 2 and t.day == 29)
        assert(t.hour == 5 and t.min == 30 and t.sec == 0)
        assert(t.wday == 5 and t.yday == 60 and t.isdst == false)
        assert(os.time(t) == os.time())
        local utc = os.date('!*t', 0)
        assert(utc.year == 1970 and utc.month == 1 and utc.day == 1 and utc.hour == 0)
        assert(utc.wday == 5 and utc.yday == 1)
        local overflow = {year=2024, month=2, day=30, hour=0, min=-30}
        assert(os.time(overflow) == 1709229600)
        assert(overflow.month == 2 and overflow.day == 29 and overflow.hour == 23)
        assert(overflow.min == 30 and overflow.sec == 0 and overflow.yday == 60)
        local noon = {year=2024, month=2, day=29}
        assert(os.time(noon) == 1709188200 and noon.hour == 12)
        assert(os.date('literal %%') == 'literal %')
        assert(os.date() == os.date('%c', os.time()))
        assert(os.difftime(math.maxinteger, math.maxinteger-1) == 1)
        assert(os.difftime(-1, 0) == -1)
    )";
    auto result = fixture.runtime.execute(checks);
    INFO((result ? "" : result.error().message));
    REQUIRE(result);
    auto environment = fixture.runtime.create_environment();
    REQUIRE(environment);
    REQUIRE(fixture.runtime.execute_in_environment(environment.value(), checks));
    REQUIRE(fixture.runtime.execute_in_environment(environment.value(), "os.time = nil"));
    REQUIRE(fixture.runtime.execute("assert(os.time() == 1709164800)"));
    fixture.runtime.destroy_environment(environment.value());
    clock.offset_seconds = -8 * 3600;
    REQUIRE(fixture.runtime.execute(R"(
        assert(os.date('%Y-%m-%d %H:%M') == '2024-02-28 16:00')
        assert(os.time(os.date('*t')) == 1709164800)
        assert(os.date('!%Y-%m-%d') == '2024-02-29')
    )"));
}

TEST_CASE("Lua wall-clock rejects invalid calendars without weakening the sandbox",
          "[script][wall-clock]")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    const auto before = script::system_wall_clock().now();
    REQUIRE(fixture.runtime.execute(R"(
        sampled_epoch = os.time()
        assert(os.date('!%Y-%m-%d %H:%M:%S', 1709164800) == '2024-02-29 00:00:00')
        assert(os.time(os.date('*t', 1709164800)) == 1709164800)
        for _, bad in ipairs({{}, {year=2024, month=2},
                              {year='oops', month=2, day=1},
                              {year=2024, month=2, day=1.5},
                              {year=math.maxinteger, month=1, day=1},
                              {year=10000, month=1, day=1}}) do
            assert(not pcall(os.time, bad))
        end
        for _, format in ipairs({'%', '%Q', '%Ec', '%z', '%Z'}) do
            assert(not pcall(os.date, format, 1709164800))
        end
        assert(not pcall(os.date, '*t', math.maxinteger))
        assert(not pcall(os.date, '*t', math.mininteger))
        assert(not pcall(os.date, {}, 0))
        assert(not pcall(os.date, '*t', 0.5))
        assert(not pcall(os.time, false))
        assert(not pcall(os.difftime, 1.5, 0))
        assert(not pcall(os.difftime, 1))
        assert(os.date('', 0) == '')
        assert(os.date('a\0b', 0) == 'a\0b')
        assert(os.difftime(math.mininteger, math.mininteger+1) == -1)
        assert(os.difftime(math.maxinteger, math.mininteger) > 1e19)
        assert(os.date('!%Y-%m-%d', 0) == '1970-01-01')
    )"));
    const auto after = script::system_wall_clock().now();
    auto bounded = fixture.runtime.evaluate_bool("sampled_epoch >= " + std::to_string(before) +
                                                 " and sampled_epoch <= " + std::to_string(after));
    REQUIRE(bounded);
    CHECK(bounded.value());
}

TEST_CASE("Data Assets load fresh Lua trees in gameplay and Layout environments", "[script][data]")
{
    RuntimeFixture fixture;
    fixture.sources.add(
        "project:/data/Catalog.JSON",
        R"({"name":"tea","nested":{"count":3},"slots":[null,false,2],"missing":null,"":true})");
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    const auto project = load_compiled_fixture("scene-program.json", [](auto& document) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "catalog"},
                                    {"kind", "data"},
                                    {"path", "data/Catalog.JSON"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["layouts"][0]["dependencies"]["data"] =
            jsoncons::json::array({jsoncons::json::object({{"kind", "asset"}, {"id", "catalog"}})});
    });
    REQUIRE(project.layouts()[0].dependencies.data.size() == 1);
    REQUIRE(fixture.runtime.prepare_project_modules(project));
    const std::string checks = R"(
        local first, err = Data.load('catalog')
        assert(err == nil and first.name == 'tea')
        assert(first.missing == Data.null and first.slots[1] == Data.null)
        assert(#first.slots == 3 and first.slots[2] == false and first[''] == true)
        first.nested.count = 99
        first.slots[1] = 'changed'
        local second = assert(Data.load('catalog'))
        assert(second ~= first and second.nested.count == 3)
        assert(second.slots[1] == Data.null)
        local absent, failure = Data.load('project:/data/catalog.json')
        assert(absent == nil and type(failure) == 'string')
        assert(io == nil and Data.decode == nil and Data.encode == nil)
    )";
    REQUIRE(fixture.runtime.execute(checks));
    auto environment = fixture.runtime.create_environment();
    REQUIRE(environment);
    REQUIRE(fixture.runtime.execute_in_environment(environment.value(), checks));
    fixture.runtime.destroy_environment(environment.value());
    fixture.sources.add("project:/focused/catalog.json", R"({"name":"focused"})");
    const std::vector<script::DataAssetBinding> focused_assets{
        {core::AssetId::create("catalog").value(), "project:/focused/catalog.json"}};
    auto focused = fixture.runtime.create_environment(focused_assets);
    REQUIRE(focused);
    REQUIRE(fixture.runtime.execute_in_environment(
        focused.value(), "assert(Data.load('catalog').name == 'focused')"));
    REQUIRE(fixture.runtime.execute(checks));
    fixture.runtime.destroy_environment(focused.value());

    fixture.sources.add("project:/data/Catalog.JSON", "null");
    REQUIRE(fixture.runtime.execute("assert(Data.load('catalog') == Data.null)"));
    fixture.sources.add("project:/data/Catalog.JSON", "false");
    REQUIRE(
        fixture.runtime.execute("local v,e=Data.load('catalog'); assert(v == false and e == nil)"));
    fixture.sources.add("project:/data/Catalog.JSON", "9223372036854775807");
    REQUIRE(fixture.runtime.execute("assert(Data.load('catalog') == math.maxinteger)"));
    for (const auto& invalid :
         std::vector<std::string>{"{", "null true", "{\"x\":1,\"x\":2}", "9223372036854775808",
                                  "1e999", std::string(65, '[') + "0" + std::string(65, ']'),
                                  std::string(4 * 1024 * 1024 + 1, ' ')}) {
        fixture.sources.add("project:/data/Catalog.JSON", invalid);
        REQUIRE(fixture.runtime.execute(
            "local v,e=Data.load('catalog'); assert(v == nil and type(e) == 'string')"));
    }
    REQUIRE(fixture.runtime.execute(R"(
        for _, id in ipairs({'missing', '../catalog', '', 'catalog\0other'}) do
            local v,e = Data.load(id)
            assert(v == nil and type(e) == 'string')
        end
        local v,e = Data.load({})
        assert(v == nil and type(e) == 'string')
    )"));
}

class FocusedCountQueryProvider final : public runtime::RuntimeQueryProvider {
public:
    explicit FocusedCountQueryProvider(runtime::CapabilityGeneration generation) noexcept
        : m_generation(generation)
    {
    }

    [[nodiscard]] bool active(runtime::CapabilityGeneration generation) const noexcept override
    {
        return generation == m_generation;
    }
    [[nodiscard]] core::Result<core::ProjectDefinitionSummary, core::Diagnostics>
    definition(core::ProjectDefinitionKind, std::string) const override
    {
        return core::Result<core::ProjectDefinitionSummary, core::Diagnostics>::failure(
            {{.code = "test.unadmitted", .message = "Definition is not admitted"}});
    }
    [[nodiscard]] core::Result<core::RuntimeValue, core::Diagnostics>
    global_property(const core::PropertyId& id) const override
    {
        if (id.text() == "count")
            return core::Result<core::RuntimeValue, core::Diagnostics>::success(std::int64_t{2});
        if (id.text() == "message")
            return core::Result<core::RuntimeValue, core::Diagnostics>::success(
                core::MessageRef{0});
        return core::Result<core::RuntimeValue, core::Diagnostics>::failure(
            {{.code = "test.unadmitted", .message = "Global Property is not admitted"}});
    }
    [[nodiscard]] core::Result<core::PropertyLookupResult, core::Diagnostics>
    property(const core::PropertyOwnerRef&, const core::PropertyId&) const override
    {
        return core::Result<core::PropertyLookupResult, core::Diagnostics>::failure(
            {{.code = "test.unadmitted", .message = "Property is not admitted"}});
    }
    [[nodiscard]] core::Result<core::compiled::InteractableLocation, core::Diagnostics>
    interactable_location(const core::InteractableInstanceId&) const override
    {
        return core::Result<core::compiled::InteractableLocation, core::Diagnostics>::failure(
            {{.code = "test.unadmitted", .message = "Interactable is not admitted"}});
    }
    [[nodiscard]] core::Result<core::CharacterWorldLocation, core::Diagnostics>
    character_location(const core::CharacterId&) const override
    {
        return core::Result<core::CharacterWorldLocation, core::Diagnostics>::failure(
            {{.code = "test.unadmitted", .message = "Character is not admitted"}});
    }

private:
    runtime::CapabilityGeneration m_generation;
};

script::ScriptError blocker_error(const core::Diagnostics& diagnostics, std::string operation)
{
    const std::string message =
        diagnostics.empty() ? "Script invocation blocker is invalid" : diagnostics.front().message;
    return script::ScriptError{script::ScriptErrorCode::StaleInvocation, message,
                               std::move(operation), message};
}

runtime::RuntimeCapabilitySet issue_capabilities(runtime::RuntimeCommandGateway& gateway,
                                                 runtime::RuntimeCapabilityProfile profile)
{
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    auto issued = issuer.issue(profile);
    REQUIRE(issued.has_value());
    return *issued;
}

class ScriptInvocationHarness {
public:
    ScriptInvocationHarness(script::ScriptRuntime& runtime, const core::CompiledProject& project,
                            core::SessionState& state, core::FlowExecutor& flow)
        : m_runtime(runtime), m_flow(flow), m_world(project, state),
          m_gateway(project, state, m_world, *runtime::CapabilityGeneration::from_number(1)),
          m_gameplay(
              issue_capabilities(m_gateway, runtime::RuntimeCapabilityProfile::GameplayScript)),
          m_expression(issue_capabilities(m_gateway,
                                          runtime::RuntimeCapabilityProfile::SynchronousExpression))
    {
    }

    [[nodiscard]] runtime::RuntimeCommandGateway& gateway() noexcept { return m_gateway; }
    [[nodiscard]] const runtime::RuntimeCapabilitySet& gameplay_capabilities() const noexcept
    {
        return m_gameplay;
    }
    [[nodiscard]] const runtime::RuntimeCapabilitySet& expression_capabilities() const noexcept
    {
        return m_expression;
    }

    [[nodiscard]] core::Result<bool, script::ScriptError>
    evaluate(const core::LuaPredicate& predicate)
    {
        auto invoked = invoke_immediate(predicate.source, "lua-condition",
                                        runtime::ScriptInvocationResultKind::Boolean, m_expression);
        const auto* outcome = invoked.value_if();
        const auto* completed =
            outcome == nullptr ? nullptr : std::get_if<runtime::ScriptInvocationCompleted>(outcome);
        const auto* value = completed == nullptr ? nullptr : std::get_if<bool>(&completed->value);
        return value ? core::Result<bool, script::ScriptError>::success(*value)
                     : core::Result<bool, script::ScriptError>::failure(
                           outcome == nullptr
                               ? invoked.error()
                               : script::ScriptError{
                                     .code = script::ScriptErrorCode::InvalidResult,
                                     .message = "Script condition did not return a boolean",
                                     .chunk = "lua-condition",
                                     .traceback = {}});
    }

    [[nodiscard]] core::Result<std::string, script::ScriptError>
    resolve(const core::LuaTextExpression& expression)
    {
        auto invoked = invoke_immediate(expression.source, "lua-text-expression",
                                        runtime::ScriptInvocationResultKind::String, m_expression);
        const auto* outcome = invoked.value_if();
        const auto* completed =
            outcome == nullptr ? nullptr : std::get_if<runtime::ScriptInvocationCompleted>(outcome);
        const auto* value =
            completed == nullptr ? nullptr : std::get_if<std::string>(&completed->value);
        return value ? core::Result<std::string, script::ScriptError>::success(*value)
                     : core::Result<std::string, script::ScriptError>::failure(
                           outcome == nullptr
                               ? invoked.error()
                               : script::ScriptError{
                                     .code = script::ScriptErrorCode::InvalidResult,
                                     .message = "Script text expression did not return a string",
                                     .chunk = "lua-text-expression",
                                     .traceback = {}});
    }

    [[nodiscard]] core::Result<script::ScriptInvocationOutcome, script::ScriptError>
    invoke(const core::RunLuaEffect& effect, std::string_view chunk_name)
    {
        return invoke(effect.source, chunk_name);
    }

    [[nodiscard]] core::Result<script::ScriptInvocationOutcome, script::ScriptError>
    invoke(std::string_view source, std::string_view chunk_name)
    {
        using Result = core::Result<script::ScriptInvocationOutcome, script::ScriptError>;
        auto allocated = m_flow.block_top(core::FlowBlockerKind::Script);
        const auto* blocker = allocated.value_if();
        if (blocker == nullptr)
            return Result::failure(blocker_error(allocated.error(), std::string(chunk_name)));
        const auto* script_blocker = std::get_if<core::ScriptFlowBlocker>(blocker);
        REQUIRE(script_blocker != nullptr);

        runtime::ScriptInvocationRequest request{
            .source = std::string(source),
            .chunk_name = std::string(chunk_name),
            .owner = script_blocker->owner,
            .invocation = script_blocker->handle,
            .source_context = m_gateway.current_source_context(),
            .result_kind = runtime::ScriptInvocationResultKind::None};
        auto invoked = m_runtime.invoke(request, m_gameplay);
        if (!invoked) {
            (void)m_flow.cancel_blocker(script_blocker->owner, script_blocker->handle);
            return Result::failure(invoked.error());
        }
        if (std::holds_alternative<script::ScriptInvocationCompleted>(*invoked.value_if())) {
            auto completed = m_flow.resume_blocker(script_blocker->owner, script_blocker->handle);
            if (!completed)
                return Result::failure(blocker_error(completed.error(), std::string(chunk_name)));
        }
        return invoked;
    }

    [[nodiscard]] core::Result<script::ScriptInvocationOutcome, script::ScriptError>
    resume(const core::FlowFrameId& owner, const core::ScriptInvocationHandle& invocation)
    {
        using Result = core::Result<script::ScriptInvocationOutcome, script::ScriptError>;
        auto valid = m_flow.validate_blocker(owner, invocation);
        if (!valid)
            return Result::failure(blocker_error(valid.error(), "resume"));
        auto resumed = m_runtime.resume(invocation, m_gameplay);
        if (!resumed) {
            (void)m_flow.cancel_blocker(owner, invocation);
            return Result::failure(resumed.error());
        }
        if (std::holds_alternative<script::ScriptInvocationCompleted>(*resumed.value_if())) {
            auto completed = m_flow.resume_blocker(owner, invocation);
            if (!completed)
                return Result::failure(blocker_error(completed.error(), "resume"));
        }
        return resumed;
    }

    [[nodiscard]] core::Result<void, script::ScriptError>
    cancel(const core::FlowFrameId& owner, const core::ScriptInvocationHandle& invocation)
    {
        auto valid = m_flow.validate_blocker(owner, invocation);
        if (!valid)
            return core::Result<void, script::ScriptError>::failure(
                blocker_error(valid.error(), "cancel"));
        m_runtime.cancel(invocation, runtime::ScriptCancellationReason::OwnerEnded);
        auto released = m_flow.cancel_blocker(owner, invocation);
        return released ? core::Result<void, script::ScriptError>::success()
                        : core::Result<void, script::ScriptError>::failure(
                              blocker_error(released.error(), "cancel"));
    }

    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, script::ScriptError>
    execute(std::string_view source, std::string_view chunk_name)
    {
        return invoke_immediate(source, chunk_name, runtime::ScriptInvocationResultKind::None,
                                m_gameplay);
    }

private:
    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, script::ScriptError>
    invoke_immediate(std::string_view source, std::string_view chunk_name,
                     runtime::ScriptInvocationResultKind result_kind,
                     const runtime::RuntimeCapabilitySet& capabilities)
    {
        return m_runtime.invoke(
            runtime::ScriptInvocationRequest{.source = std::string(source),
                                             .chunk_name = std::string(chunk_name),
                                             .owner = std::nullopt,
                                             .invocation = std::nullopt,
                                             .source_context = m_gateway.current_source_context(),
                                             .result_kind = result_kind},
            capabilities);
    }

    script::ScriptRuntime& m_runtime;
    core::FlowExecutor& m_flow;
    runtime::RuntimeWorld m_world;
    runtime::RuntimeCommandGateway m_gateway;
    runtime::RuntimeCapabilitySet m_gameplay;
    runtime::RuntimeCapabilitySet m_expression;
};

} // namespace

TEST_CASE("ScriptRuntime keeps persistent global state across executions")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    REQUIRE(fixture.runtime.execute("count = 1", "first"));
    REQUIRE(fixture.runtime.execute("count = count + 1", "second"));
    auto result = fixture.runtime.evaluate("count", "count");
    REQUIRE(result);
    REQUIRE(std::holds_alternative<std::int64_t>(result.value()));
    CHECK(std::get<std::int64_t>(result.value()) == 2);
}

TEST_CASE("ScriptRuntime focused environments isolate globals tables and load")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto first = fixture.runtime.create_environment();
    auto second = fixture.runtime.create_environment();
    REQUIRE(first);
    REQUIRE(second);

    REQUIRE(fixture.runtime.execute_in_environment(
        first.value(),
        "focused_value = 'first'; math.focused_marker = 'first'; "
        "local f = assert(load('loaded_value = _G.focused_value')); f()",
        "focused-first"));
    REQUIRE(fixture.runtime.execute_in_environment(second.value(), "focused_value = 'second'",
                                                   "focused-second"));

    auto first_value = fixture.runtime.evaluate_string_in_environment(
        first.value(), "focused_value .. ':' .. loaded_value .. ':' .. math.focused_marker",
        "focused-first-value");
    REQUIRE(first_value);
    CHECK(first_value.value() == "first:first:first");
    auto second_value = fixture.runtime.evaluate_string_in_environment(
        second.value(), "focused_value .. ':' .. tostring(math.focused_marker)",
        "focused-second-value");
    REQUIRE(second_value);
    CHECK(second_value.value() == "second:nil");
    auto global = fixture.runtime.evaluate("focused_value", "global-focused-value");
    REQUIRE(global);
    CHECK(std::holds_alternative<std::monostate>(global.value()));

    auto foreign_load = fixture.runtime.execute_in_environment(
        first.value(), "assert(load('return true', 'foreign', 't', {}))", "foreign-load");
    REQUIRE_FALSE(foreign_load);
    CHECK(foreign_load.error().message.find("foreign environment") != std::string::npos);

    fixture.runtime.destroy_environment(first.value());
    CHECK_FALSE(fixture.runtime.execute_in_environment(first.value(), "x = 1", "stale"));
    fixture.runtime.destroy_environment(second.value());
}

TEST_CASE("ScriptRuntime failed focused execution cannot leak globals")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto failed = fixture.runtime.create_environment();
    auto replacement = fixture.runtime.create_environment();
    REQUIRE(failed);
    REQUIRE(replacement);
    auto result = fixture.runtime.execute_in_environment(
        failed.value(), "candidate_global = 'leak'; error('candidate failed')", "failed-candidate");
    REQUIRE_FALSE(result);
    fixture.runtime.destroy_environment(failed.value());
    auto absent = fixture.runtime.evaluate_string_in_environment(
        replacement.value(), "tostring(candidate_global)", "replacement-candidate");
    REQUIRE(absent);
    CHECK(absent.value() == "nil");
    fixture.runtime.destroy_environment(replacement.value());
}

TEST_CASE("ScriptRuntime active focused environment retains RML script and event globals")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto environment = fixture.runtime.create_environment();
    REQUIRE(environment);

    {
        auto activation = fixture.runtime.activate_environment(environment.value());
        REQUIRE(activation);
        REQUIRE(fixture.runtime.execute(
            "inline_value = 'inline'; function focused_handler() event_value = inline_value end",
            "focused-inline-script"));
        REQUIRE(fixture.runtime.execute("external_value = inline_value .. ':external'",
                                        "focused-external-script"));
        REQUIRE(fixture.runtime.execute("template_value = external_value .. ':template'",
                                        "focused-template-script"));
        REQUIRE(fixture.runtime.execute("focused_handler()", "focused-event-handler"));
    }

    auto value = fixture.runtime.evaluate_string_in_environment(
        environment.value(), "event_value .. ':' .. template_value", "focused-event-result");
    REQUIRE(value);
    CHECK(value.value() == "inline:inline:external:template");
    auto global = fixture.runtime.evaluate("event_value", "global-event-result");
    REQUIRE(global);
    CHECK(std::holds_alternative<std::monostate>(global.value()));
    fixture.runtime.destroy_environment(environment.value());
}

TEST_CASE("Runtime and focused query providers produce equivalent condition and text results")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor flow(project, state);
    ScriptInvocationHarness runtime_invoker(fixture.runtime, project, state, flow);

    const auto generation = *runtime::CapabilityGeneration::from_number(2);
    FocusedCountQueryProvider focused_provider(generation);
    runtime::RuntimeCapabilityIssuer focused_issuer(focused_provider, generation);
    auto focused_capabilities =
        focused_issuer.issue(runtime::RuntimeCapabilityProfile::SynchronousExpression);
    REQUIRE(focused_capabilities);
    auto environment = fixture.runtime.create_environment();
    REQUIRE(environment);

    const core::LuaPredicate condition{"Game.prop('count') == 0"};
    const core::LuaTextExpression text{
        "local count = Game.prop('count')\nreturn 'count=' .. count"};
    auto runtime_condition = runtime_invoker.evaluate(condition);
    auto runtime_text = runtime_invoker.resolve(text);
    REQUIRE(runtime_condition);
    REQUIRE(runtime_text);

    auto focused_condition = fixture.runtime.invoke_in_environment(
        environment.value(),
        {.source = condition.source,
         .chunk_name = "focused-equivalent-condition",
         .owner = std::nullopt,
         .invocation = std::nullopt,
         .source_context = {},
         .result_kind = runtime::ScriptInvocationResultKind::Boolean,
         .asset_path = std::nullopt},
        *focused_capabilities);
    auto focused_text = fixture.runtime.invoke_in_environment(
        environment.value(),
        {.source = text.source,
         .chunk_name = "focused-equivalent-text",
         .owner = std::nullopt,
         .invocation = std::nullopt,
         .source_context = {},
         .result_kind = runtime::ScriptInvocationResultKind::String,
         .asset_path = std::nullopt},
        *focused_capabilities);
    REQUIRE(focused_condition);
    REQUIRE(focused_text);
    const auto* focused_condition_completed =
        std::get_if<runtime::ScriptInvocationCompleted>(focused_condition.value_if());
    const auto* focused_text_completed =
        std::get_if<runtime::ScriptInvocationCompleted>(focused_text.value_if());
    REQUIRE(focused_condition_completed != nullptr);
    REQUIRE(focused_text_completed != nullptr);
    CHECK(std::get<bool>(focused_condition_completed->value) == runtime_condition.value());
    CHECK(std::get<std::string>(focused_text_completed->value) == runtime_text.value());

    auto unadmitted = fixture.runtime.invoke_in_environment(
        environment.value(),
        {.source = "assert(Game.prop('secret'))",
         .chunk_name = "focused-unadmitted-query",
         .owner = std::nullopt,
         .invocation = std::nullopt,
         .source_context = {},
         .result_kind = runtime::ScriptInvocationResultKind::Boolean,
         .asset_path = std::nullopt},
        *focused_capabilities);
    REQUIRE_FALSE(unadmitted);
    fixture.runtime.destroy_environment(environment.value());
}

TEST_CASE("ScriptRuntime realizes compiler-lowered managed Message references")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    const auto project = load_compiled_fixture("scene-program.json", [](jsoncons::json& document) {
        document["localization"]["catalogs"][1]["entries"].push_back(
            jsoncons::json::object({{"messageId", 0}, {"value", "Moneda"}}));
    });
    REQUIRE(fixture.runtime.prepare_project_modules(project));

    auto value = fixture.runtime.evaluate_string("Text.__message(0)", "managed-message");
    REQUIRE(value);
    CHECK(value.value() == "Coin");

    fixture.runtime.set_runtime_locale("es");
    auto localized = fixture.runtime.evaluate_string("Text.__message(0)", "managed-message-es");
    REQUIRE(localized);
    CHECK(localized.value() == "Moneda");

    auto unexpected_arguments = fixture.runtime.evaluate_string(
        "Text.__message(0, { ignored = true })", "managed-message-unexpected-arguments");
    REQUIRE_FALSE(unexpected_arguments);

    auto public_helper = fixture.runtime.evaluate_bool("Text.tr == nil and Text.msg == nil",
                                                       "managed-message-public-shape");
    REQUIRE(public_helper);
    CHECK(public_helper.value());

    auto arbitrary_key =
        fixture.runtime.evaluate_string("Text.msg_ref('ui.coin')", "message-ref-string");
    REQUIRE_FALSE(arbitrary_key);
}

TEST_CASE("ScriptRuntime retains the returned managed Message occurrence across unrelated calls")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    const auto project = load_compiled_fixture("scene-program.json");
    REQUIRE(fixture.runtime.prepare_project_modules(project));

    const auto generation = *runtime::CapabilityGeneration::from_number(3);
    FocusedCountQueryProvider provider(generation);
    runtime::RuntimeCapabilityIssuer issuer(provider, generation);
    auto capabilities = issuer.issue(runtime::RuntimeCapabilityProfile::SynchronousExpression);
    REQUIRE(capabilities);

    const auto invoke_text = [&](std::string source, std::string chunk_name) {
        auto invoked =
            fixture.runtime.invoke({.source = std::move(source),
                                    .chunk_name = std::move(chunk_name),
                                    .owner = std::nullopt,
                                    .invocation = std::nullopt,
                                    .source_context = {},
                                    .result_kind = runtime::ScriptInvocationResultKind::Text,
                                    .asset_path = std::nullopt},
                                   *capabilities);
        REQUIRE(invoked);
        const auto* completed = std::get_if<runtime::ScriptInvocationCompleted>(invoked.value_if());
        REQUIRE(completed != nullptr);
        const auto* text = std::get_if<runtime::ScriptTextResult>(&completed->value);
        REQUIRE(text != nullptr);
        return *text;
    };

    const auto ignored_first =
        invoke_text("local ignored = Text.__message(0); return Text.__message(1)",
                    "managed-message-ignored-first");
    CHECK(ignored_first.text == "Welcome.");
    REQUIRE(ignored_first.localized_message);
    CHECK(ignored_first.localized_message->message_id == 1);

    const auto returned_first = invoke_text(
        "local used = Text.__message(1); local ignored = Text.__message(0); return used",
        "managed-message-returned-first");
    CHECK(returned_first.text == "Welcome.");
    REQUIRE(returned_first.localized_message);
    CHECK(returned_first.localized_message->message_id == 1);

    const auto repeated_same =
        invoke_text("local used = Text.__message(1); local again = Text.__message(1); return used",
                    "managed-message-repeated-same");
    CHECK(repeated_same.text == "Welcome.");
    REQUIRE(repeated_same.localized_message);
    CHECK(repeated_same.localized_message->message_id == 1);

    const auto ambiguous_equal_text = invoke_text(
        "local first = Text.__message(0); local second = Text.__message(7); return second",
        "managed-message-ambiguous-equal-text");
    CHECK(ambiguous_equal_text.text == "Coin");
    CHECK_FALSE(ambiguous_equal_text.localized_message);
}

TEST_CASE("ScriptRuntime synchronizes detached locale catalogs with runtime residency")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto resident = load_compiled_fixture("scene-program.json", [](jsoncons::json& document) {
        // A resident detached catalog still has its reloadable package path.
        for (auto& locale : (document["localization"]["locales"]).array_range())
            if (locale["locale"] == "es")
                locale["catalogPath"] = "localization/es.json";
        document["localization"]["catalogs"][1]["entries"].push_back(
            jsoncons::json::object({{"messageId", 0}, {"value", "Moneda"}}));
    });
    auto source_only = resident;
    source_only.retain_runtime_localization_catalogs("en");
    REQUIRE(source_only.find_localization_catalog("es") == nullptr);
    REQUIRE(fixture.runtime.prepare_project_modules(source_only));
    fixture.runtime.set_runtime_locale("es");

    auto before_install = fixture.runtime.evaluate_string(
        "Text.__message(0)", "managed-message-before-detached-catalog");
    REQUIRE(before_install);
    CHECK(before_install.value() == "Coin");

    fixture.runtime.synchronize_runtime_localization(resident.localization());
    auto installed = fixture.runtime.evaluate_string("Text.__message(0)",
                                                     "managed-message-after-detached-catalog");
    REQUIRE(installed);
    CHECK(installed.value() == "Moneda");

    fixture.runtime.synchronize_runtime_localization(source_only.localization());
    auto retained_source_only = fixture.runtime.evaluate_string(
        "Text.__message(0)", "managed-message-after-catalog-retention");
    REQUIRE(retained_source_only);
    CHECK(retained_source_only.value() == "Coin");
}

TEST_CASE("Inline locale catalogs remain resident for later profile locale selection")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_compiled_fixture("scene-program.json", [](jsoncons::json& document) {
        document["localization"]["catalogs"][1]["entries"].push_back(
            jsoncons::json::object({{"messageId", 0}, {"value", "Moneda"}}));
    });
    project.retain_runtime_localization_catalogs("en");
    REQUIRE(project.find_localization_catalog("es") != nullptr);
    REQUIRE(fixture.runtime.prepare_project_modules(project));
    fixture.runtime.set_runtime_locale("es");
    auto text = fixture.runtime.evaluate_string("Text.__message(0)", "retained-inline-catalog");
    REQUIRE(text);
    CHECK(text.value() == "Moneda");
}

TEST_CASE("Text.msg_ref realizes only typed Message references returned by admitted runtime APIs")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_compiled_fixture("scene-program.json", [](jsoncons::json& document) {
        document["localization"]["catalogs"][1]["entries"].push_back(
            jsoncons::json::object({{"messageId", 0}, {"value", "Moneda"}}));
    });
    REQUIRE(fixture.runtime.prepare_project_modules(project));
    fixture.runtime.set_runtime_locale("es");

    const auto generation = *runtime::CapabilityGeneration::from_number(3);
    FocusedCountQueryProvider provider(generation);
    runtime::RuntimeCapabilityIssuer issuer(provider, generation);
    auto capabilities = issuer.issue(runtime::RuntimeCapabilityProfile::SynchronousExpression);
    REQUIRE(capabilities);
    auto environment = fixture.runtime.create_environment();
    REQUIRE(environment);

    auto result = fixture.runtime.invoke_in_environment(
        environment.value(),
        {.source = "local ref, present, err = Game.prop('message'); "
                   "assert(err == nil and present); return Text.msg_ref(ref)",
         .chunk_name = "typed-message-ref",
         .owner = std::nullopt,
         .invocation = std::nullopt,
         .source_context = {},
         .result_kind = runtime::ScriptInvocationResultKind::String,
         .asset_path = std::nullopt},
        *capabilities);
    REQUIRE(result);
    const auto* completed = std::get_if<runtime::ScriptInvocationCompleted>(result.value_if());
    REQUIRE(completed != nullptr);
    CHECK(std::get<std::string>(completed->value) == "Moneda");

    auto unexpected_arguments = fixture.runtime.invoke_in_environment(
        environment.value(),
        {.source = "local ref, present, err = Game.prop('message'); "
                   "assert(err == nil and present); return Text.msg_ref(ref, { ignored = true })",
         .chunk_name = "typed-message-ref-unexpected-arguments",
         .owner = std::nullopt,
         .invocation = std::nullopt,
         .source_context = {},
         .result_kind = runtime::ScriptInvocationResultKind::String,
         .asset_path = std::nullopt},
        *capabilities);
    REQUIRE_FALSE(unexpected_arguments);
    fixture.runtime.destroy_environment(environment.value());
}

TEST_CASE("ScriptRuntime evaluates typed basic values")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));

    auto boolean = fixture.runtime.evaluate_bool("3 < 4", "bool");
    REQUIRE(boolean);
    CHECK(boolean.value());

    auto string = fixture.runtime.evaluate_string("'Novel' .. 'Tea'", "string");
    REQUIRE(string);
    CHECK(string.value() == "NovelTea");

    auto integer = fixture.runtime.evaluate("42", "integer");
    REQUIRE(integer);
    CHECK(std::holds_alternative<std::int64_t>(integer.value()));
    CHECK(std::get<std::int64_t>(integer.value()) == 42);

    auto whole_float = fixture.runtime.evaluate("42.0", "whole_float");
    REQUIRE(whole_float);
    CHECK(std::holds_alternative<double>(whole_float.value()));
    CHECK(std::get<double>(whole_float.value()) == 42.0);

    auto floating = fixture.runtime.evaluate("42.5", "float");
    REQUIRE(floating);
    CHECK(std::holds_alternative<double>(floating.value()));
    CHECK(std::get<double>(floating.value()) == 42.5);

    auto nil = fixture.runtime.evaluate("nil", "nil");
    REQUIRE(nil);
    CHECK(std::holds_alternative<std::monostate>(nil.value()));
}

TEST_CASE("ScriptRuntime publishes structured Lua debug messages without changing script flow")
{
    RuntimeFixture fixture;
    std::vector<script::ScriptDebugMessage> messages;
    fixture.runtime.set_debug_sink(
        [&](const script::ScriptDebugMessage& message) { messages.push_back(message); });
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));

    auto result = fixture.runtime.execute("Debug.info('hello', 42, { nested = true })\n"
                                          "Debug.warn('careful')\n"
                                          "Debug.error('still-running')\n"
                                          "print('printed', false)\n"
                                          "assert(true)",
                                          "debug_api.lua");
    REQUIRE(result);
    REQUIRE(messages.size() == 4);

    CHECK(messages[0].severity == script::ScriptDebugSeverity::Info);
    CHECK(messages[0].message == "hello\t42\t<table>");
    CHECK(messages[0].source == "debug_api.lua");
    CHECK(messages[0].line == 1);
    CHECK(messages[1].severity == script::ScriptDebugSeverity::Warning);
    CHECK(messages[1].message == "careful");
    CHECK(messages[1].line == 2);
    CHECK(messages[2].severity == script::ScriptDebugSeverity::Error);
    CHECK(messages[2].message == "still-running");
    CHECK(messages[2].line == 3);
    CHECK(messages[3].severity == script::ScriptDebugSeverity::Info);
    CHECK(messages[3].message == "printed\tfalse");
    CHECK(messages[3].line == 4);
}

TEST_CASE("ScriptRuntime keeps Debug as a harmless facade when no debug sink is installed")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));

    auto result = fixture.runtime.execute(
        "Debug.info('ignored')\nDebug.warn({ cycle = nil })\nDebug.error(function() end)",
        "production_debug_facade.lua");
    REQUIRE(result);
}

TEST_CASE("ScriptRuntime has an explicit expression return policy")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));

    auto no_return = fixture.runtime.evaluate("print('no-return')", "no_return");
    REQUIRE(no_return);
    CHECK(std::holds_alternative<std::monostate>(no_return.value()));

    auto multiple = fixture.runtime.evaluate("1, 2", "multiple");
    REQUIRE_FALSE(multiple);
    CHECK(multiple.error().message.find("multiple values") != std::string::npos);

    for (const auto* expression : {"{}", "function() end", "coroutine.create(function() end)"}) {
        auto result = fixture.runtime.evaluate(expression, expression);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("unsupported Lua result type") != std::string::npos);
    }

    lua_State* state = script::detail::ScriptRuntimeAccess::state(fixture.runtime);
    REQUIRE(state != nullptr);
    lua_pushlightuserdata(state, &fixture);
    lua_setglobal(state, "test_userdata");
    auto userdata = fixture.runtime.evaluate("test_userdata", "userdata");
    REQUIRE_FALSE(userdata);
    CHECK(userdata.error().message.find("userdata") != std::string::npos);
}

TEST_CASE("ScriptRuntime reports syntax errors and nested runtime tracebacks")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));

    auto syntax = fixture.runtime.execute("function bad(", "bad_syntax");
    REQUIRE_FALSE(syntax);
    CHECK(syntax.error().code == script::ScriptErrorCode::LoadFailed);
    CHECK(syntax.error().chunk.find("bad_syntax") != std::string::npos);
    CHECK_FALSE(syntax.error().message.empty());
    CHECK_FALSE(syntax.error().traceback.empty());

    auto runtime = fixture.runtime.execute("error('boom')", "bad_runtime");
    REQUIRE_FALSE(runtime);
    CHECK(runtime.error().code == script::ScriptErrorCode::RuntimeFailed);
    CHECK(runtime.error().message.find("boom") != std::string::npos);
    CHECK(runtime.error().traceback.find("boom") != std::string::npos);
    CHECK(runtime.error().traceback.find("stack traceback") != std::string::npos);

    auto nested = fixture.runtime.execute(R"(
        local function deepest()
            error("boom")
        end
        local function middle()
            deepest()
        end
        middle()
    )",
                                          "nested_runtime");
    REQUIRE_FALSE(nested);
    CHECK(nested.error().message.find("boom") != std::string::npos);
    CHECK(nested.error().chunk.find("nested_runtime") != std::string::npos);
    CHECK(nested.error().traceback.find("boom") != std::string::npos);
    CHECK(nested.error().traceback.find("nested_runtime") != std::string::npos);
    CHECK(nested.error().traceback.find("deepest") != std::string::npos);
    CHECK(nested.error().traceback.find("middle") != std::string::npos);
    CHECK(nested.error().traceback != nested.error().message);
}

TEST_CASE("ScriptRuntime handles coroutine yield and resume through Lua status codes")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));

    auto result = fixture.runtime.execute(R"(
        local co = coroutine.create(function()
            local resumed = coroutine.yield("paused")
            return resumed
        end)
        local ok1, first = coroutine.resume(co)
        assert(ok1 and first == "paused")
        local ok2, second = coroutine.resume(co, "finished")
        assert(ok2 and second == "finished")
        assert(coroutine.status(co) == "dead")
    )",
                                          "coroutine_status");
    REQUIRE(result);
}

TEST_CASE("ScriptRuntime rejects yields from immediate expression invocation forms")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor executor(project, state);
    ScriptInvocationHarness invoker(fixture.runtime, project, state, executor);

    auto immediate_condition = invoker.evaluate(core::LuaPredicate{"2 + 2 == 4"});
    REQUIRE(immediate_condition);
    CHECK(immediate_condition.value());
    auto immediate_text = invoker.resolve(core::LuaTextExpression{"return 'typed text'"});
    REQUIRE(immediate_text);
    CHECK(immediate_text.value() == "typed text");

    auto condition = invoker.evaluate(core::LuaPredicate{"coroutine.yield()"});
    REQUIRE_FALSE(condition);
    CHECK(condition.error().code == script::ScriptErrorCode::YieldForbidden);

    auto text = invoker.resolve(core::LuaTextExpression{"return coroutine.yield()"});
    REQUIRE_FALSE(text);
    CHECK(text.error().code == script::ScriptErrorCode::YieldForbidden);
}

TEST_CASE("Project Script Modules cache exports and Bootstrap uses controlled imports")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project_with_modules({
        {"shared", "return { value = 41 }"},
        {"bootstrap",
         "local first = import('shared')\nlocal second = import('shared')\n"
         "assert(first == second)\nassert(import('shared', 'value') == 41)\nreturn {}"},
    });

    REQUIRE(fixture.runtime.prepare_project_modules(project));
    REQUIRE(fixture.runtime.run_project_bootstrap());
}

TEST_CASE("Stage Controller imports isolate entry and helper closures per occurrence")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project_with_modules({
        {"bootstrap", "return {}"},
        {"helper", "local n = 0; return { next = function() n = n + 1; return n end }"},
        {"controller", "local helper = import('helper'); local n = 0; "
                       "return { tick = function() n = n + 1; assert(helper.next() == n); "
                       "return n end }"},
    });
    REQUIRE(fixture.runtime.prepare_project_modules(project));
    auto first = fixture.runtime.create_controller_environment();
    auto second = fixture.runtime.create_controller_environment();
    REQUIRE(first);
    REQUIRE(second);
    CHECK_FALSE(fixture.runtime.activate_environment(first.value()));
    auto tick = [&](script::ScriptEnvironmentHandle occurrence, int count) {
        REQUIRE(fixture.runtime.execute_in_environment(
            occurrence, "assert(import('controller', 'tick')() == " + std::to_string(count) + ")"));
    };
    tick(first.value(), 1);
    tick(first.value(), 2);
    tick(second.value(), 1);
    REQUIRE_FALSE(fixture.runtime.execute_in_environment(first.value(), "error('fault')"));
    auto quarantined =
        fixture.runtime.execute_in_environment(first.value(), "import('controller')");
    REQUIRE_FALSE(quarantined);
    CHECK(quarantined.error().code == script::ScriptErrorCode::StaleInvocation);
    fixture.runtime.destroy_environment(first.value());
    CHECK_FALSE(fixture.runtime.execute_in_environment(first.value(), "import('controller')"));
    tick(second.value(), 2);
    auto remounted = fixture.runtime.create_controller_environment();
    REQUIRE(remounted);
    tick(remounted.value(), 1);
    tick(second.value(), 3);
    REQUIRE(fixture.runtime.prepare_project_modules(project));
    CHECK_FALSE(fixture.runtime.execute_in_environment(second.value(), "import('controller')"));
}

TEST_CASE("Stage Controller execution budget includes helper initialization and resets per call")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project_with_modules({
        {"bootstrap", "return {}"},
        {"helper", "while true do end; return {}"},
        {"controller", "return { tick = function() while true do end end }"},
    });
    REQUIRE(fixture.runtime.prepare_project_modules(project));
    auto first = fixture.runtime.create_controller_environment();
    auto second = fixture.runtime.create_controller_environment();
    auto healthy = fixture.runtime.create_controller_environment();
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(healthy);
    auto failed = fixture.runtime.execute_in_environment(first.value(), "import('helper')");
    REQUIRE_FALSE(failed);
    CHECK(failed.error().message.find("budget exhausted") != std::string::npos);
    auto callback = fixture.runtime.execute_in_environment(second.value(),
                                                           "pcall(import('controller', 'tick'))");
    REQUIRE_FALSE(callback);
    CHECK(callback.error().message.find("budget exhausted") != std::string::npos);
    CHECK_FALSE(fixture.runtime.execute_in_environment(first.value(), "return"));
    CHECK_FALSE(fixture.runtime.execute_in_environment(second.value(), "return"));
    REQUIRE(fixture.runtime.execute_in_environment(healthy.value(), "assert(coroutine == nil)"));
    REQUIRE(fixture.runtime.execute_in_environment(healthy.value(), "assert(2 + 2 == 4)"));
}

TEST_CASE("Project Script Module imports reject cycles missing modules exports and failed retries")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));

    SECTION("cycle")
    {
        auto project = load_script_project_with_modules(
            {
                {"a", "import('b')\nreturn {}"},
                {"b", "import('a')\nreturn {}"},
            },
            "a");
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        auto result = fixture.runtime.run_project_bootstrap();
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("cycle") != std::string::npos);
    }

    SECTION("missing module")
    {
        auto project =
            load_script_project_with_modules({{"bootstrap", "import('missing')\nreturn {}"}});
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        auto result = fixture.runtime.run_project_bootstrap();
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("does not exist") != std::string::npos);
    }

    SECTION("missing export")
    {
        auto project = load_script_project_with_modules({
            {"shared", "return { present = true }"},
            {"bootstrap", "import('shared', 'missing')\nreturn {}"},
        });
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        auto result = fixture.runtime.run_project_bootstrap();
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("has no export") != std::string::npos);
    }

    SECTION("failed module is not retried")
    {
        auto project = load_script_project_with_modules({
            {"broken", "error('initialization failed')"},
            {"bootstrap",
             "local ok = pcall(import, 'broken')\nassert(not ok)\nimport('broken')\nreturn {}"},
        });
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        auto result = fixture.runtime.run_project_bootstrap();
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("previously failed initialization") != std::string::npos);
    }
}

TEST_CASE("Hook Registry freezes validated handlers and resolves exact prefix and catchall")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project_with_room_hook(
        {
            {"direct-hooks", "return { before_enter = function() end }"},
            {"prefix-hooks", "return { before_enter = function() end }"},
            {"specific-hooks", "return { before_enter = function() end }"},
            {"catchall-hooks", "return { before_enter = function() end }"},
            {"bootstrap",
             "hooks.register('room', 'before-enter', 'start.*', 'prefix-hooks', "
             "'before_enter')\n"
             "hooks.register('room', 'before-enter', 'start.chapter.*', 'specific-hooks', "
             "'before_enter')\n"
             "hooks.register('room', 'before-enter', '*', 'catchall-hooks', 'before_enter')\n"
             "return {}"},
        },
        "start", "before-enter", "direct-hooks", "before_enter");

    REQUIRE(fixture.runtime.prepare_project_modules(project));
    REQUIRE(fixture.runtime.run_project_bootstrap());
    REQUIRE(fixture.runtime.freeze_project_hooks());

    auto direct = fixture.runtime.explain_project_hook(
        runtime::ProjectHookSemanticKind::Room, runtime::ProjectHookKind::RoomBeforeEnter, "start");
    REQUIRE(direct);
    REQUIRE(direct.value().winner);
    CHECK(direct.value().winner->handler.module_id == "direct-hooks");
    CHECK(direct.value().winner->source ==
          runtime::ProjectHookRegistrationSource::DirectDefinition);
    CHECK(direct.value().winner->capability_profile ==
          runtime::RuntimeCapabilityProfile::GameplayLayoutEvent);
    REQUIRE(direct.value().fallbacks.size() == 1);
    CHECK(direct.value().fallbacks[0].handler.module_id == "catchall-hooks");

    auto specific = fixture.runtime.explain_project_hook(runtime::ProjectHookSemanticKind::Room,
                                                         runtime::ProjectHookKind::RoomBeforeEnter,
                                                         "start.chapter.scene");
    REQUIRE(specific);
    REQUIRE(specific.value().winner);
    CHECK(specific.value().winner->handler.module_id == "specific-hooks");
    REQUIRE(specific.value().fallbacks.size() == 2);
    CHECK(specific.value().fallbacks[0].handler.module_id == "prefix-hooks");
    CHECK(specific.value().fallbacks[1].handler.module_id == "catchall-hooks");

    auto catchall = fixture.runtime.explain_project_hook(runtime::ProjectHookSemanticKind::Room,
                                                         runtime::ProjectHookKind::RoomBeforeEnter,
                                                         "elsewhere");
    REQUIRE(catchall);
    REQUIRE(catchall.value().winner);
    CHECK(catchall.value().winner->handler.module_id == "catchall-hooks");
}

TEST_CASE("Hook Registry rejects conflicts invalid selectors handlers and post-freeze mutation")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));

    SECTION("duplicate direct and Bootstrap selector")
    {
        auto project = load_script_project_with_room_hook(
            {{"room-hooks", "return { guard = function() return true end }"},
             {"bootstrap",
              "hooks.register('room', 'can-enter', 'start', 'room-hooks', 'guard')\nreturn {}"}},
            "start", "can-enter", "room-hooks", "guard");
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        REQUIRE(fixture.runtime.run_project_bootstrap());
        auto frozen = fixture.runtime.freeze_project_hooks();
        REQUIRE_FALSE(frozen);
        CHECK(frozen.error().message.find("Duplicate Hook Registry mapping") != std::string::npos);
    }

    SECTION("invalid selector")
    {
        auto project = load_script_project_with_modules(
            {{"room-hooks", "return { guard = function() return true end }"},
             {"bootstrap",
              "hooks.register('room', 'can-enter', 'bad*selector', 'room-hooks', 'guard')\n"
              "return {}"}});
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        auto bootstrapped = fixture.runtime.run_project_bootstrap();
        REQUIRE_FALSE(bootstrapped);
        CHECK(bootstrapped.error().message.find("Hook Selector") != std::string::npos);
    }

    SECTION("cross-kind semantic selector")
    {
        auto project = load_script_project_with_modules(
            {{"room-hooks", "return { guard = function() return true end }"},
             {"bootstrap",
              "hooks.register('entity', 'can-enter', '*', 'room-hooks', 'guard')\nreturn {}"}});
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        auto bootstrapped = fixture.runtime.run_project_bootstrap();
        REQUIRE_FALSE(bootstrapped);
        CHECK(bootstrapped.error().message.find("semantic kind") != std::string::npos);
    }

    SECTION("referenced modules auto-load and exports must be functions")
    {
        auto project = load_script_project_with_modules(
            {{"room-hooks", "return { guard = true }"},
             {"bootstrap",
              "hooks.register('room', 'can-enter', '*', 'room-hooks', 'guard')\nreturn {}"}});
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        REQUIRE(fixture.runtime.run_project_bootstrap());
        auto frozen = fixture.runtime.freeze_project_hooks();
        REQUIRE_FALSE(frozen);
        CHECK(frozen.error().message.find("must be a function") != std::string::npos);
    }

    SECTION("mutation is unavailable after freeze")
    {
        auto project = load_script_project_with_modules(
            {{"room-hooks", "return { guard = function() return true end }"},
             {"bootstrap",
              "hooks.register('room', 'can-enter', '*', 'room-hooks', 'guard')\nreturn {}"}});
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        REQUIRE(fixture.runtime.run_project_bootstrap());
        REQUIRE(fixture.runtime.freeze_project_hooks());
        auto mutated = fixture.runtime.execute(
            "hooks.register('room', 'can-enter', 'late', 'room-hooks', 'guard')",
            "post-freeze-hook-registration");
        REQUIRE_FALSE(mutated);
        CHECK(mutated.error().message.find("only available during Bootstrap") != std::string::npos);
    }
}

TEST_CASE("On Game Ready runs loaded module handlers dependency-first with read-only live state")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project_with_modules({
        {"order", "return { value = '' }"},
        {"a", "local order = import('order')\n"
              "local retained_room = nil\n"
              "return { on_ready = function()\n"
              "  retained_room = retained_room or select(1, noveltea.project.room('start'))\n"
              "  assert(retained_room.kind == 'room' and retained_room.id == 'start')\n"
              "  local mood, present, err = retained_room:prop('mood')\n"
              "  assert(err == nil and present and mood == 'calm')\n"
              "  local audio_state, audio_err = audio.state('missing-loop')\n"
              "  assert(audio_err == nil and audio_state == nil)\n"
              "  local ok, write_err = retained_room:set_prop('mood', 'tense')\n"
              "  assert(not ok and type(write_err) == 'string')\n"
              "  order.value = order.value .. 'a'\n"
              "end }"},
        {"z", "local order = import('order')\n"
              "return { on_ready = function()\n"
              "  assert(order.value == 'a')\n"
              "  order.value = order.value .. 'z'\n"
              "end }"},
        {"bootstrap", "import('z')\nimport('a')\nreturn {}"},
    });
    REQUIRE(fixture.runtime.prepare_project_modules(project));
    REQUIRE(fixture.runtime.run_project_bootstrap());
    REQUIRE(fixture.runtime.freeze_project_hooks());

    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    runtime::RuntimeWorld world(project, state);
    runtime::RuntimeCommandGateway gateway(project, state, world,
                                           *runtime::CapabilityGeneration::from_number(1));
    auto ready = issue_capabilities(gateway, runtime::RuntimeCapabilityProfile::OnGameReady);

    auto result = fixture.runtime.run_project_on_game_ready(ready);
    INFO((result ? std::string{} : result.error().message + " | " + result.error().traceback));
    REQUIRE(result);
    CHECK(gateway.command_queue().empty());
}

TEST_CASE("On Game Ready rejects yielding handlers invalid exports and late module initialization")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));

    const auto run = [&](std::initializer_list<std::pair<std::string, std::string>> modules) {
        auto project = load_script_project_with_modules(modules);
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        REQUIRE(fixture.runtime.run_project_bootstrap());
        REQUIRE(fixture.runtime.freeze_project_hooks());
        auto state_result = core::SessionState::create(project);
        REQUIRE(state_result);
        auto state = std::move(state_result).value();
        runtime::RuntimeWorld world(project, state);
        runtime::RuntimeCommandGateway gateway(project, state, world,
                                               *runtime::CapabilityGeneration::from_number(1));
        auto ready = issue_capabilities(gateway, runtime::RuntimeCapabilityProfile::OnGameReady);
        return fixture.runtime.run_project_on_game_ready(ready);
    };

    SECTION("yield")
    {
        auto result = run({{"ready", "return { on_ready = function() coroutine.yield() end }"},
                           {"bootstrap", "import('ready')\nreturn {}"}});
        REQUIRE_FALSE(result);
        CHECK((result.error().code == script::ScriptErrorCode::YieldForbidden ||
               result.error().message.find("yield") != std::string::npos));
    }

    SECTION("invalid export")
    {
        auto result = run(
            {{"ready", "return { on_ready = true }"}, {"bootstrap", "import('ready')\nreturn {}"}});
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("must be a function") != std::string::npos);
    }

    SECTION("late import")
    {
        auto result = run({{"late", "return {}"},
                           {"ready", "return { on_ready = function() import('late') end }"},
                           {"bootstrap", "import('ready')\nreturn {}"}});
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("during Bootstrap") != std::string::npos);
    }

    SECTION("Hook Registry mutation")
    {
        auto result = run({
            {"room-hooks", "return { guard = function() return true end }"},
            {"ready", "return { on_ready = function() hooks.register('room', 'can-enter', '*', "
                      "'room-hooks', 'guard') end }"},
            {"bootstrap", "import('ready')\nreturn {}"},
        });
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("only available during Bootstrap") != std::string::npos);
    }
}

TEST_CASE("Project Bootstrap and module initialization cannot yield or use gameplay capabilities")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));

    SECTION("yield")
    {
        auto project =
            load_script_project_with_modules({{"bootstrap", "coroutine.yield()\nreturn {}"}});
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        auto result = fixture.runtime.run_project_bootstrap();
        REQUIRE_FALSE(result);
        CHECK((result.error().code == script::ScriptErrorCode::YieldForbidden ||
               result.error().message.find("yield") != std::string::npos));
    }

    SECTION("gameplay state")
    {
        auto project = load_script_project_with_modules(
            {{"bootstrap", "local value, present, err = Game.prop('count')\n"
                           "assert(value == nil and not present and err)\nreturn {}"}});
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        REQUIRE(fixture.runtime.run_project_bootstrap());
    }

    SECTION("unrestricted loaders remain unavailable")
    {
        auto project = load_script_project_with_modules({
            {"bootstrap", "assert(package == nil and require == nil and io == nil and os.execute "
                          "== nil)\nreturn {}"},
        });
        REQUIRE(fixture.runtime.prepare_project_modules(project));
        REQUIRE(fixture.runtime.run_project_bootstrap());
    }
}

TEST_CASE("script invocation port suspends and resumes only its exact flow frame and invocation")
{
    static_assert(
        !std::is_convertible_v<core::PresentationFlowBlockerHandle, core::ScriptInvocationHandle>);

    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor executor(project, state);
    ScriptInvocationHarness invoker(fixture.runtime, project, state, executor);

    auto started = invoker.invoke(
        core::RunLuaEffect{"coroutine.yield(); invocation_completed = true"}, "effect-suspension");
    REQUIRE(started);
    const auto* suspended = std::get_if<script::ScriptInvocationSuspended>(&started.value());
    REQUIRE(suspended != nullptr);
    REQUIRE(state.blocker());
    CHECK(std::holds_alternative<core::ScriptFlowBlocker>(*state.blocker()));
    CHECK(core::flow_blocker_owner(*state.blocker()) == suspended->owner);
    CHECK(core::flow_blocker_handle(*state.blocker()) ==
          core::AnyFlowBlockerHandle{suspended->invocation});

    auto resumed = invoker.resume(suspended->owner, suspended->invocation);
    REQUIRE(resumed);
    CHECK(std::holds_alternative<script::ScriptInvocationCompleted>(resumed.value()));
    CHECK_FALSE(state.blocker());
    auto completed = fixture.runtime.evaluate_bool("invocation_completed", "completed");
    REQUIRE(completed);
    CHECK(completed.value());

    auto duplicate = invoker.resume(suspended->owner, suspended->invocation);
    REQUIRE_FALSE(duplicate);
    CHECK(duplicate.error().code == script::ScriptErrorCode::StaleInvocation);
}

TEST_CASE("script invocation port validates frame ownership and supports exact cancellation")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor executor(project, state);
    ScriptInvocationHarness invoker(fixture.runtime, project, state, executor);

    auto first =
        invoker.invoke("coroutine.yield(); cancelled_continued = true", "cancelled-effect");
    REQUIRE(first);
    const auto cancelled = std::get<script::ScriptInvocationSuspended>(first.value());
    REQUIRE(invoker.cancel(cancelled.owner, cancelled.invocation));
    CHECK_FALSE(state.blocker());
    auto did_not_continue =
        fixture.runtime.evaluate_bool("cancelled_continued == nil", "cancel-check");
    REQUIRE(did_not_continue);
    CHECK(did_not_continue.value());
    auto duplicate_cancel = invoker.cancel(cancelled.owner, cancelled.invocation);
    REQUIRE_FALSE(duplicate_cancel);
    CHECK(duplicate_cancel.error().code == script::ScriptErrorCode::StaleInvocation);

    auto target = core::SceneId::create("opening");
    REQUIRE(target);
    REQUIRE(executor.apply_target(target.value()));
    auto second = invoker.invoke("coroutine.yield(); owner_checked = true", "owned-effect");
    REQUIRE(second);
    const auto active = std::get<script::ScriptInvocationSuspended>(second.value());
    CHECK(active.owner != cancelled.owner);

    auto wrong_owner = invoker.resume(cancelled.owner, active.invocation);
    REQUIRE_FALSE(wrong_owner);
    CHECK(wrong_owner.error().code == script::ScriptErrorCode::StaleInvocation);
    REQUIRE(state.blocker());

    auto exact = invoker.resume(active.owner, active.invocation);
    REQUIRE(exact);
    CHECK(std::holds_alternative<script::ScriptInvocationCompleted>(exact.value()));
    CHECK_FALSE(state.blocker());
}

TEST_CASE("script invocation port preserves the exact capability profile across suspension")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor executor(project, state);
    ScriptInvocationHarness invoker(fixture.runtime, project, state, executor);

    auto started =
        invoker.invoke("coroutine.yield(); exact_profile_resumed = true", "exact-profile-effect");
    REQUIRE(started);
    const auto suspended = std::get<script::ScriptInvocationSuspended>(started.value());

    auto wrong_profile =
        fixture.runtime.resume(suspended.invocation, invoker.expression_capabilities());
    REQUIRE_FALSE(wrong_profile);
    CHECK(wrong_profile.error().code == script::ScriptErrorCode::StaleInvocation);
    REQUIRE(state.blocker());
    auto not_resumed =
        fixture.runtime.evaluate_bool("exact_profile_resumed == nil", "exact-profile-not-resumed");
    REQUIRE(not_resumed);
    CHECK(not_resumed.value());

    runtime::RuntimeCapabilityIssuer next_generation_issuer(
        invoker.gateway(),
        *runtime::CapabilityGeneration::from_number(invoker.gateway().generation().number() + 1));
    auto wrong_generation =
        next_generation_issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript);
    REQUIRE(wrong_generation.has_value());
    auto stale_generation = fixture.runtime.resume(suspended.invocation, *wrong_generation);
    REQUIRE_FALSE(stale_generation);
    CHECK(stale_generation.error().code == script::ScriptErrorCode::StaleInvocation);
    REQUIRE(state.blocker());

    auto resumed = invoker.resume(suspended.owner, suspended.invocation);
    REQUIRE(resumed);
    CHECK(std::holds_alternative<script::ScriptInvocationCompleted>(resumed.value()));
    CHECK_FALSE(state.blocker());
}

TEST_CASE("non-yielding capability profiles reject yield-capable invocation")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor executor(project, state);
    ScriptInvocationHarness invoker(fixture.runtime, project, state, executor);

    auto allocated = executor.block_top(core::FlowBlockerKind::Script);
    REQUIRE(allocated);
    const auto* blocker = std::get_if<core::ScriptFlowBlocker>(allocated.value_if());
    REQUIRE(blocker != nullptr);
    auto rejected = fixture.runtime.invoke(
        runtime::ScriptInvocationRequest{.source = "coroutine.yield()",
                                         .chunk_name = "expression-yield",
                                         .owner = blocker->owner,
                                         .invocation = blocker->handle,
                                         .source_context =
                                             invoker.gateway().current_source_context(),
                                         .result_kind = runtime::ScriptInvocationResultKind::None},
        invoker.expression_capabilities());
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().code == script::ScriptErrorCode::YieldForbidden);

    REQUIRE(executor.cancel_blocker(blocker->owner, blocker->handle));
    auto stale = fixture.runtime.resume(blocker->handle, invoker.expression_capabilities());
    REQUIRE_FALSE(stale);
    CHECK(stale.error().code == script::ScriptErrorCode::StaleInvocation);
}

TEST_CASE("script invocation port propagates nested failures after suspension")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor executor(project, state);
    ScriptInvocationHarness invoker(fixture.runtime, project, state, executor);

    auto started = invoker.invoke(R"(
        local function nested_failure()
            error("nested resume boom")
        end
        coroutine.yield()
        nested_failure()
    )",
                                  "nested-effect");
    REQUIRE(started);
    const auto suspended = std::get<script::ScriptInvocationSuspended>(started.value());
    auto resumed = invoker.resume(suspended.owner, suspended.invocation);
    REQUIRE_FALSE(resumed);
    CHECK(resumed.error().code == script::ScriptErrorCode::RuntimeFailed);
    CHECK(resumed.error().message.find("nested resume boom") != std::string::npos);
    CHECK(resumed.error().traceback.find("nested_failure") != std::string::npos);
    CHECK_FALSE(state.blocker());
}

TEST_CASE("typed Lua host services expose validated state and closed requests only")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor executor(project, state);
    ScriptInvocationHarness invoker(fixture.runtime, project, state, executor);

    auto executed = invoker.execute(R"(
        assert(type(Game) == "table" and Save == nil and Script == nil)
        assert(type(Game.continue) == "function" and type(Game.save) == "function")
        assert(type(Game.restart) == "function" and type(Game.startup_context) == "function")
        local cyclic = {}; cyclic.self = cyclic
        local restart_ok, restart_error = Game.restart(cyclic)
        assert(not restart_ok and type(restart_error) == "string")
        assert(prop == nil and set_prop == nil and thisEntity == nil)

        local scene, scene_error = noveltea.project.scene("opening")
        assert(scene_error == nil and scene.id == "opening" and scene.display_name == "Opening")
        local room, room_error = noveltea.project.room("hall")
        assert(room_error == nil and room.kind == "room" and room.id == "hall")
        local identity_mood, identity_present, identity_error = room:prop("mood")
        assert(identity_error == nil and identity_present and identity_mood == "tense")
        local character, character_error = noveltea.project.character("hero")
        assert(character_error == nil and character.kind == "character" and character.id == "hero")
        local character_location, character_location_error = character:location()
        assert(character_location_error == nil and character_location.kind == "room")
        local interactable, interactable_error = noveltea.project.interactable("key")
        assert(interactable_error == nil and interactable.kind == "interactable" and interactable.id == "key")
        local interactable_location, interactable_location_error = interactable:location()
        assert(interactable_location_error == nil and interactable_location.kind == "room")
        local missing, missing_error = noveltea.project.room("missing")
        assert(missing == nil and type(missing_error) == "string")

        local count, count_present, count_error = Game.prop("count")
        assert(count_error == nil and count_present and count == 2)
        local ok, error_message = Game.set_prop("count", 7)
        assert(ok and error_message == nil)
        ok, error_message = Game.set_prop("count", "seven")
        assert(not ok and type(error_message) == "string")
        ok, error_message = Game.set_prop("missing", 1)
        assert(ok and error_message == nil)
        local dynamic, dynamic_present, dynamic_error = Game.prop("missing")
        assert(dynamic_error == nil and dynamic_present and dynamic == 1)
        ok, error_message = Game.set_prop("missing", nil)
        assert(ok and error_message == nil)
        dynamic, dynamic_present, dynamic_error = Game.prop("missing")
        assert(dynamic_error == nil and dynamic_present and dynamic == nil)
        ok, error_message = Game.unset_prop("missing")
        assert(ok and error_message == nil)
        dynamic, dynamic_present, dynamic_error = Game.prop("missing")
        assert(dynamic_error == nil and not dynamic_present and dynamic == nil)
        ok, error_message = Game.set_prop("count", {})
        assert(not ok and type(error_message) == "string")
        ok, error_message = Game.set_prop("ratio", math.huge)
        assert(not ok and type(error_message) == "string")

        ok, error_message = room:set_prop("runtime-note", "hello")
        assert(ok and error_message == nil)
        local runtime_note, runtime_note_present, runtime_note_error = room:prop("runtime-note")
        assert(runtime_note_error == nil and runtime_note_present and runtime_note == "hello")
        ok, error_message = room:set_prop("runtime-note", nil)
        assert(ok and error_message == nil)
        runtime_note, runtime_note_present, runtime_note_error = room:prop("runtime-note")
        assert(runtime_note_error == nil and runtime_note_present and runtime_note == nil)
        ok, error_message = room:unset_prop("runtime-note")
        assert(ok and error_message == nil)
        runtime_note, runtime_note_present, runtime_note_error = room:prop("runtime-note")
        assert(runtime_note_error == nil and not runtime_note_present and runtime_note == nil)

        local mood, present, property_error = noveltea.properties.get("room", "hall", "mood")
        assert(property_error == nil and present and mood == "tense")
        ok, error_message = noveltea.properties.set("room", "hall", "mood", "calm")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.properties.set("room", "hall", "mood", "invalid")
        assert(not ok and type(error_message) == "string")
        ok, error_message = noveltea.properties.set("scene", "opening", "mood", "calm")
        assert(not ok and type(error_message) == "string")
        ok, error_message = noveltea.properties.set("room", "hall", "mood", nil)
        assert(not ok and type(error_message) == "string")
        ok, error_message = noveltea.properties.unset("room", "hall", "mood")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.properties.set("dialogue", "intro", "note", nil)
        assert(not ok and type(error_message) == "string")
        mood, present, property_error = noveltea.properties.get("unknown", "hall", "mood")
        assert(not present and type(property_error) == "string")

        local location, location_error = noveltea.interactables.location("coin")
        assert(location_error == nil and location.kind == "unplaced")
        local quantity, quantity_error = noveltea.interactables.quantity("coin")
        assert(quantity_error == nil and quantity == 1)
        local quantity_created, quantity_create_error =
            noveltea.interactables.create_quantity("dust", 2, { kind = "unplaced" })
        assert(quantity_create_error == nil and quantity_created.quantity == 2)
        assert(#quantity_created.created == 2 and #quantity_created.surviving == 2)
        quantity, quantity_error = noveltea.interactables.quantity(quantity_created.created[1])
        assert(quantity_error == nil and quantity == 1)
        local aggregate, aggregate_error =
            noveltea.interactables.aggregate_definition("dust", { kind = "unplaced" })
        assert(aggregate_error == nil and aggregate >= 2)
        local transferred, transfer_error = noveltea.interactables.transfer_definition(
            "dust", 1, { kind = "unplaced" }, { kind = "room", room = "hall" })
        assert(transfer_error == nil and transferred.quantity == 1)
        location, location_error = noveltea.interactables.location("key")
        assert(location_error == nil and location.kind == "room" and location.room == "start")
        ok, error_message = noveltea.interactables.set_location("key", {
            kind = "inventory",
            inventory = { owner = { kind = "project" }, id = "player" }
        })
        assert(ok and error_message == nil)
        ok, error_message = noveltea.interactables.set_location("dust", { kind = "unplaced" })
        assert(ok and error_message == nil)
        ok, error_message = noveltea.interactables.set_location(
            "key", { kind = "room", room = "start" })
        assert(ok and error_message == nil)
        ok, error_message = noveltea.interactables.set_location(
            "key", { kind = "room", room = "hall" })
        assert(ok and error_message == nil)

        ok, error_message = noveltea.flow.call_scene("closing")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.flow.call_dialogue("intro")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.flow.replace_scene("closing")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.flow.replace_dialogue("intro")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.flow.replace_room("hall")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.flow.return_to_caller()
        assert(ok and error_message == nil)
        ok, error_message = noveltea.flow.end_flow()
        assert(ok and error_message == nil)
        ok, error_message = noveltea.flow.start_transient_scene("closing")
        assert(not ok and type(error_message) == "string")
        ok, error_message = noveltea.navigation.via_exit("start", "north-exit")
        assert(not ok and type(error_message) == "string")
        ok, error_message = noveltea.notify("Found the key")
        assert(ok and error_message == nil)
        -- Admission here queues a request; RuntimeWorld validates actual
        -- surface coverage at execution, against its admitted Stage frame.
        ok, error_message = noveltea.interactables.drop("key", "hall")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.interactables.drop("key", "hall", {
            claimIndex = 0, target = { kind = "uv", u = 0.75, v = 0.5 }
        })
        assert(ok and error_message == nil)
        ok, error_message = noveltea.interactables.drop("key", "hall", {
            claimIndex = 2, target = { kind = "slot", index = 1, offsetX = 0.25, offsetY = 0 }
        })
        assert(ok and error_message == nil)
        ok, error_message = noveltea.interactables.drop("key", "hall", {
            claimIndex = -1
        })
        assert(not ok and type(error_message) == "string")
        ok, error_message = noveltea.interactables.drop("key", "hall", 1)
        assert(not ok and type(error_message) == "string")
        ok, error_message = noveltea.interactables.drop("key", "hall", {
            claimIndex = 0, target = { kind = "uv", u = 1.5, v = 0.5 }
        })
        assert(not ok and type(error_message) == "string")
    )",
                                    "typed-host");
    const std::string execution_error =
        executed ? std::string{} : executed.error().message + " | " + executed.error().traceback;
    INFO(execution_error);
    REQUIRE(executed);

    REQUIRE(invoker.gateway().global_property(core::PropertyId::create("count").value()).value() ==
            core::RuntimeValue{std::int64_t{7}});
    std::vector<runtime::DeferredRuntimeCommand> commands;
    while (auto command = invoker.gateway().command_queue().pop_front())
        commands.push_back(std::move(*command));
    REQUIRE(commands.size() == 14);
    CHECK(is_runtime_command<runtime::SetInteractableWorldStateCommand>(commands[0]));
    CHECK(is_runtime_command<runtime::SetInteractableWorldStateCommand>(commands[1]));
    CHECK(is_runtime_command<runtime::SetInteractableWorldStateCommand>(commands[2]));
    CHECK(is_runtime_command<runtime::SetInteractableWorldStateCommand>(commands[3]));
    CHECK(is_runtime_command<runtime::CallChildSceneCommand>(commands[4]));
    CHECK(is_runtime_command<runtime::CallChildDialogueCommand>(commands[5]));
    CHECK(is_runtime_command<runtime::TailReplaceFlowCommand>(commands[6]));
    CHECK(is_runtime_command<runtime::TailReplaceFlowCommand>(commands[7]));
    CHECK(is_runtime_command<runtime::TailReplaceFlowCommand>(commands[8]));
    CHECK(is_runtime_command<runtime::TailReplaceFlowCommand>(commands[9]));
    CHECK(is_runtime_command<runtime::TailReplaceFlowCommand>(commands[10]));
    const auto* random_drop = std::get_if<runtime::MoveInteractableCommand>(&commands[11].payload);
    REQUIRE(random_drop);
    CHECK(random_drop->require_drop);
    CHECK_FALSE(random_drop->drop);
    const auto* uv_drop = std::get_if<runtime::MoveInteractableCommand>(&commands[12].payload);
    REQUIRE(uv_drop);
    CHECK(uv_drop->require_drop);
    REQUIRE(uv_drop->drop);
    CHECK(uv_drop->drop->claim_index == 0);
    CHECK(uv_drop->drop->target == core::DropTarget{noveltea::Vec2{.75f, .5f}});
    const auto* slot_drop = std::get_if<runtime::MoveInteractableCommand>(&commands[13].payload);
    REQUIRE(slot_drop);
    CHECK(slot_drop->require_drop);
    REQUIRE(slot_drop->drop);
    CHECK(slot_drop->drop->claim_index == 2);
    CHECK(slot_drop->drop->target == core::DropTarget{core::DropSlotTarget{1, {.25f, 0}}});
    auto events = invoker.gateway().take_events();
    REQUIRE(events.size() == 1);
    CHECK(std::holds_alternative<runtime::NotificationEvent>(events.front()));
    CHECK(invoker.gateway().command_queue().empty());
    CHECK(invoker.gateway().events().empty());
}

TEST_CASE("typed Lua host services distinguish Room transient and navigation requests")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_compiled_fixture("comprehensive.json");
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor executor(project, state);

    REQUIRE(executor.advance_room_transition(core::RoomTransitionStage::BeforeEnter));
    REQUIRE(executor.advance_room_transition(core::RoomTransitionStage::CommitRoomSwitch));
    REQUIRE(executor.advance_room_transition(core::RoomTransitionStage::AfterEnter));
    REQUIRE(executor.advance_room_transition(core::RoomTransitionStage::Complete));
    REQUIRE(executor.complete_room_transition());

    ScriptInvocationHarness invoker(fixture.runtime, project, state, executor);
    REQUIRE(invoker.execute(R"(
        local ok, error_message = noveltea.flow.start_transient_scene("opening")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.flow.start_transient_dialogue("intro")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.navigation.via_exit("start", "north-exit")
        assert(ok and error_message == nil)
        ok, error_message = noveltea.flow.call_scene("opening")
        assert(not ok and type(error_message) == "string")
        ok, error_message = noveltea.flow.replace_scene("opening")
        assert(not ok and type(error_message) == "string")
    )",
                            "typed-room-host"));

    REQUIRE(invoker.gateway().command_queue().size() == 3);
    auto scene = invoker.gateway().command_queue().pop_front();
    auto dialogue = invoker.gateway().command_queue().pop_front();
    auto navigation = invoker.gateway().command_queue().pop_front();
    REQUIRE(scene.has_value());
    REQUIRE(dialogue.has_value());
    REQUIRE(navigation.has_value());
    CHECK(std::holds_alternative<runtime::StartTransientSceneCommand>(scene->payload));
    CHECK(std::holds_alternative<runtime::StartTransientDialogueCommand>(dialogue->payload));
    const auto* command = std::get_if<runtime::NavigateRoomCommand>(&navigation->payload);
    REQUIRE(command != nullptr);
    CHECK(command->target == core::RoomId::create("hall").value());
}

TEST_CASE("Lua runtime Interactable APIs create by Definition and reserve cloning for structural "
          "replacement")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor flow(project, state);
    ScriptInvocationHarness invoker(fixture.runtime, project, state, flow);

    auto create =
        invoker.execute("runtime_first, runtime_err = noveltea.instances.create('interactable', "
                        "'definition', 'dust'); "
                        "assert(runtime_first == 'runtime-interactable-1' and runtime_err == nil)",
                        "runtime-instance-create");
    if (!create)
        INFO(create.error().message);
    REQUIRE(create);
    REQUIRE(invoker.execute(
        "local provenance = assert(noveltea.instances.provenance('interactable', runtime_first)); "
        "assert(provenance.kind == 'compiled-definition'); "
        "local rejected, rejected_err = noveltea.instances.create('interactable', 'effective', "
        "runtime_first); assert(rejected == nil and type(rejected_err) == 'string'); "
        "runtime_second = assert(noveltea.instances.create('interactable', 'definition', 'dust')); "
        "assert(runtime_second == 'runtime-interactable-2'); "
        "local ok, replace_err = noveltea.instances.replace_configuration('interactable', "
        "runtime_second, 'effective', runtime_first); assert(ok and replace_err == nil)",
        "runtime-instance-structural-replacement"));
    REQUIRE(invoker.execute(
        "local ok, runtime_err = noveltea.instances.destroy('interactable', runtime_first); "
        "assert(ok and runtime_err == nil); "
        "ok, runtime_err = noveltea.instances.destroy('interactable', runtime_second); "
        "assert(ok and runtime_err == nil); "
        "ok, runtime_err = noveltea.instances.destroy('interactable', 'dust'); "
        "assert(ok and runtime_err == nil)",
        "runtime-instance-destroy"));
}

TEST_CASE("runtime capability set enforces capability profiles and stale generations")
{
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    runtime::RuntimeWorld world(project, state);
    runtime::RuntimeCommandGateway gateway(project, state, world,
                                           *runtime::CapabilityGeneration::from_number(1));
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    auto expression = issuer.issue(runtime::RuntimeCapabilityProfile::SynchronousExpression);
    REQUIRE(expression.has_value());

    const auto count = core::PropertyId::create("count").value();
    REQUIRE(expression->global_property(count));

    auto denied = expression->set_global_property(count, std::int64_t{9});
    REQUIRE_FALSE(denied);
    REQUIRE_FALSE(denied.error().empty());
    CHECK(denied.error().front().code == "runtime.capability_denied");

    gateway.invalidate();
    auto stale = expression->global_property(count);
    REQUIRE_FALSE(stale);
    REQUIRE_FALSE(stale.error().empty());
    CHECK(stale.error().front().code == "runtime.capability_stale");
}

TEST_CASE("script invocation capabilities are scoped to the active frontend call")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto project = load_script_project();
    auto state_result = core::SessionState::create(project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    core::FlowExecutor flow(project, state);
    ScriptInvocationHarness invoker(fixture.runtime, project, state, flow);

    auto evaluated = invoker.evaluate(core::LuaPredicate{"Game.prop('count') == 0"});
    REQUIRE(evaluated);

    REQUIRE(invoker.execute(
        "retained_room = select(1, noveltea.project.room('hall')); "
        "assert(retained_room.kind == 'room' and retained_room.id == 'hall'); "
        "local ok, err = retained_room:set_prop('mood', 'calm'); assert(ok and err == nil)",
        "retain-gameplay-identity"));
    auto denied = invoker.evaluate(
        core::LuaPredicate{"(function() local ok, err = retained_room:set_prop('mood', 'tense'); "
                           "return not ok and type(err) == 'string' end)()"});
    REQUIRE(denied);
    CHECK(denied.value());

    auto escaped = fixture.runtime.execute(
        "local value, present, err = Game.prop('count'); "
        "assert(value == nil and not present and type(err) == 'string'); "
        "local prop, present, prop_err = retained_room:prop('mood'); "
        "assert(prop == nil and not present and type(prop_err) == 'string')",
        "capability-after-return");
    REQUIRE(escaped);
}

TEST_CASE("ScriptRuntime does not expose unsafe standard libraries by default")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    for (const auto* name :
         {"os.execute", "io", "debug", "package", "require", "dofile", "loadfile"}) {
        auto result = fixture.runtime.evaluate_bool(std::string(name) + " == nil", name);
        REQUIRE(result);
        CHECK(result.value());
    }
    auto load_available = fixture.runtime.evaluate_bool("load ~= nil", "load");
    REQUIRE(load_available);
    CHECK(load_available.value());
}

TEST_CASE("ScriptRuntime initialization failure leaves runtime clean")
{
    script::ScriptRuntime runtime;
    auto initialized = runtime.initialize({});
    REQUIRE_FALSE(initialized);
    CHECK_FALSE(runtime.is_initialized());
    runtime.shutdown();
    CHECK_FALSE(runtime.is_initialized());
}

TEST_CASE(
    "ScriptRuntime converts bound callback argument failures into diagnostics and stays usable")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    sol::state_view lua(script::detail::ScriptRuntimeAccess::state(fixture.runtime));
    lua.set_function("expects_string", [](std::string) {});
    auto failed = fixture.runtime.execute("expects_string({})", "callback_argument_error");
    REQUIRE_FALSE(failed);
    CHECK(failed.error().message.find("string") != std::string::npos);
    CHECK(failed.error().traceback.find("stack traceback") != std::string::npos);

    auto still_usable = fixture.runtime.evaluate_string("'still' .. '-ok'", "after_failure");
    REQUIRE(still_usable);
    CHECK(still_usable.value() == "still-ok");
}

TEST_CASE("ScriptRuntime exposes inert audio bindings without backend capture")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    REQUIRE(fixture.runtime.execute(
        "local ok, err = audio.play('missing', 'voice'); "
        "audio_inert = type(audio) == 'table' and not ok and type(err) == 'string'",
        "audio_backend_boundary"));
    auto inert = fixture.runtime.evaluate_bool("audio_inert", "audio_backend_boundary");
    REQUIRE(inert);
    CHECK(inert.value());
}

TEST_CASE("ScriptRuntime executes scripts through ScriptSourcePort logical paths")
{
    RuntimeFixture fixture;
    fixture.sources.add("project:/scripts/example.lua",
                        bytes("asset_value = noveltea.echo('asset-ok')"));
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    auto executed = fixture.runtime.execute_asset("project:/scripts/example.lua");
    REQUIRE(executed);
    auto value = fixture.runtime.evaluate_string("asset_value", "asset_value");
    REQUIRE(value);
    CHECK(value.value() == "asset-ok");
}

TEST_CASE("ScriptRuntime shutdown is idempotent and supports reinitialization")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    fixture.runtime.shutdown();
    fixture.runtime.shutdown();
    CHECK_FALSE(fixture.runtime.is_initialized());
    REQUIRE(fixture.runtime.initialize({&fixture.sources}));
    CHECK(fixture.runtime.is_initialized());
}

namespace {

jsoncons::json load_lua_api_contract()
{
    const auto path = std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/contracts/lua-api.json";
    std::ifstream input(path);
    REQUIRE(input.good());
    auto parsed = core::json_access::parse(input);
    REQUIRE(parsed);
    return std::move(parsed).value();
}

std::string capability_group_name(runtime::RuntimeCapabilityGroup group)
{
    using G = runtime::RuntimeCapabilityGroup;
    switch (group) {
    case G::Definitions:
        return "Definitions";
    case G::Properties:
        return "Properties";
    case G::Flow:
        return "Flow";
    case G::Room:
        return "Room";
    case G::Character:
        return "Character";
    case G::Interactable:
        return "Interactable";
    case G::Presentation:
        return "Presentation";
    case G::Audio:
        return "Audio";
    case G::Map:
        return "Map";
    case G::Save:
        return "Save";
    case G::Game:
        return "Game";
    case G::Random:
        return "Random";
    case G::TextLog:
        return "TextLog";
    case G::Tooling:
        return "Tooling";
    case G::Cursor:
        return "Cursor";
    case G::Profile:
        return "Profile";
    case G::Count:
        break;
    }
    return "Unknown";
}

std::set<std::string> group_names_from_mask(std::uint64_t mask)
{
    std::set<std::string> names;
    for (std::uint8_t i = 0; i < static_cast<std::uint8_t>(runtime::RuntimeCapabilityGroup::Count);
         ++i) {
        const auto group = static_cast<runtime::RuntimeCapabilityGroup>(i);
        if ((mask & runtime::capability_bit(group)) != 0)
            names.insert(capability_group_name(group));
    }
    return names;
}

std::set<std::string> collect_runtime_vm_symbols(lua_State* state)
{
    sol::state_view lua(state);
    std::set<std::string> symbols;
    std::function<void(const std::string&, const sol::table&)> walk = [&](const std::string& prefix,
                                                                          const sol::table& table) {
        for (const auto& [key, value] : table) {
            if (key.get_type() != sol::type::string)
                continue;
            const auto name = prefix + "." + key.as<std::string>();
            if (value.get_type() == sol::type::table) {
                walk(name, value.as<sol::table>());
            } else {
                symbols.insert(name);
            }
        }
    };

    for (const char* top : {"noveltea", "Game", "audio", "Text", "Data", "Debug", "os", "hooks"}) {
        const sol::object obj = lua[top];
        if (obj.valid() && obj.get_type() == sol::type::table)
            walk(top, obj.as<sol::table>());
    }
    for (const char* global : {"print", "__noveltea_traceback"}) {
        const sol::object obj = lua[global];
        if (obj.valid() && obj != sol::lua_nil)
            symbols.insert(global);
    }
    const sol::object math_obj = lua["math"];
    if (math_obj.valid() && math_obj.get_type() == sol::type::table) {
        const sol::table math = math_obj.as<sol::table>();
        for (const char* name : {"random", "randomseed"}) {
            const sol::object fn = math[name];
            if (fn.valid() && fn != sol::lua_nil)
                symbols.insert(std::string("math.") + name);
        }
    }
    return symbols;
}

struct ContractSymbolSets {
    std::set<std::string> live_runtime;
    std::set<std::string> internal_runtime;
};

ContractSymbolSets expected_runtime_symbols(const jsoncons::json& contract)
{
    ContractSymbolSets out;
    for (const auto& ns_entry : contract.at("namespaces").object_range()) {
        for (const auto& sym : ns_entry.value().at("symbols").array_range()) {
            const auto vm = sym.at("vm").as<std::string>();
            const auto binding = sym.at("binding").as<std::string>();
            if (binding != "live")
                continue;
            if (vm != "runtime" && vm != "all")
                continue;
            out.live_runtime.insert(sym.at("name").as<std::string>());
            if (sym.contains("aliases")) {
                for (const auto& alias : sym.at("aliases").array_range())
                    out.live_runtime.insert(alias.as<std::string>());
            }
        }
    }
    for (const auto& helper : contract.at("internalHelpers").array_range()) {
        const auto vm = helper.at("vm").as<std::string>();
        if (vm != "runtime" && vm != "all")
            continue;
        out.internal_runtime.insert(helper.at("name").as<std::string>());
        if (helper.contains("aliases")) {
            for (const auto& alias : helper.at("aliases").array_range())
                out.internal_runtime.insert(alias.as<std::string>());
        }
    }
    return out;
}

} // namespace

TEST_CASE("Lua API contract matches RuntimeCapabilityProfile descriptors and symbol matrices",
          "[script][contract]")
{
    const auto contract = load_lua_api_contract();
    REQUIRE(contract.at("schema").as<std::string>() == "noveltea.contract.lua-api");

    const std::vector<std::pair<std::string, runtime::RuntimeCapabilityProfile>> profiles = {
        {"GameplayScript", runtime::RuntimeCapabilityProfile::GameplayScript},
        {"OnGameReady", runtime::RuntimeCapabilityProfile::OnGameReady},
        {"SynchronousExpression", runtime::RuntimeCapabilityProfile::SynchronousExpression},
        {"RoomComposition", runtime::RuntimeCapabilityProfile::RoomComposition},
        {"GameplayLayoutEvent", runtime::RuntimeCapabilityProfile::GameplayLayoutEvent},
        {"ShellLayoutEvent", runtime::RuntimeCapabilityProfile::ShellLayoutEvent},
        {"StaticLayoutInitialization",
         runtime::RuntimeCapabilityProfile::StaticLayoutInitialization},
        {"Tooling", runtime::RuntimeCapabilityProfile::Tooling},
    };

    const auto& contract_profiles = contract.at("profiles");
    REQUIRE(contract_profiles.size() == profiles.size());

    for (const auto& [name, profile] : profiles) {
        INFO("profile=" << name);
        REQUIRE(contract_profiles.contains(name));
        const auto& entry = contract_profiles.at(name);
        const auto descriptor = runtime::describe(profile);
        CHECK(entry.at("mayYield").as<bool>() == descriptor.may_yield);
        CHECK(entry.at("admitsRoomCompositionDraft").as<bool>() ==
              descriptor.admits_room_composition_draft);

        std::set<std::string> contract_queries;
        for (const auto& g : entry.at("queryGroups").array_range())
            contract_queries.insert(g.as<std::string>());
        CHECK(contract_queries == group_names_from_mask(descriptor.query_groups));

        std::set<std::string> contract_commands;
        for (const auto& g : entry.at("commandGroups").array_range())
            contract_commands.insert(g.as<std::string>());
        CHECK(contract_commands == group_names_from_mask(descriptor.command_groups));
    }

    // Verify every symbol's declared profile matrix matches its access/group/yield rule.
    for (const auto& ns_entry : contract.at("namespaces").object_range()) {
        for (const auto& sym : ns_entry.value().at("symbols").array_range()) {
            const auto sym_name = sym.at("name").as<std::string>();
            const auto access = sym.at("access").as<std::string>();
            const bool yields = sym.at("yields").as<bool>();
            std::set<std::string> actual;
            for (const auto& p : sym.at("profiles").array_range())
                actual.insert(p.as<std::string>());

            if (access == "query" || access == "command") {
                const auto group = sym.at("capabilityGroup").as<std::string>();
                std::set<std::string> expected;
                for (const auto& [name, profile] : profiles) {
                    const auto& p_entry = contract_profiles.at(name);
                    if (yields && !p_entry.at("mayYield").as<bool>())
                        continue;
                    const auto& groups =
                        access == "query" ? p_entry.at("queryGroups") : p_entry.at("commandGroups");
                    bool allowed = false;
                    for (const auto& g : groups.array_range())
                        if (g.as<std::string>() == group)
                            allowed = true;
                    if (access == "command" && group == "Profile" &&
                        p_entry.contains("profileCommandLease") &&
                        p_entry.at("profileCommandLease").as<bool>())
                        allowed = true;
                    if (allowed)
                        expected.insert(name);
                }
                if (sym_name == "noveltea.rollback.block")
                    expected = {"GameplayScript"};
                INFO("symbol=" << sym_name);
                CHECK(actual == expected);
            } else if (access == "draft") {
                INFO("symbol=" << sym_name);
                CHECK(actual == std::set<std::string>{"RoomComposition"});
            }
        }
    }
}

TEST_CASE("Live ScriptRuntime VM visibility matches engine/contracts/lua-api.json across all "
          "non-controller profiles",
          "[script][contract]")
{
    const auto contract = load_lua_api_contract();
    const auto expected = expected_runtime_symbols(contract);
    std::set<std::string> expected_all = expected.live_runtime;
    expected_all.insert(expected.internal_runtime.begin(), expected.internal_runtime.end());

    const auto project = load_script_project();
    auto state = core::SessionState::create(project).value();
    runtime::RuntimeWorld world(project, state);
    runtime::RuntimeCommandGateway gateway(project, state, world,
                                           *runtime::CapabilityGeneration::from_number(1));
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    core::RoomPresentationDraft draft;
    runtime::RoomCompositionDraftAccess draft_access(draft);

    const std::vector<std::pair<std::string, runtime::RuntimeCapabilitySet>> profile_sets = {
        {"GameplayScript", issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript).value()},
        {"OnGameReady", issuer.issue(runtime::RuntimeCapabilityProfile::OnGameReady).value()},
        {"SynchronousExpression",
         issuer.issue(runtime::RuntimeCapabilityProfile::SynchronousExpression).value()},
        {"RoomComposition", issuer.issue_room_composition(draft_access)},
        {"GameplayLayoutEvent",
         issuer.issue(runtime::RuntimeCapabilityProfile::GameplayLayoutEvent).value()},
        {"ShellLayoutEvent",
         issuer.issue(runtime::RuntimeCapabilityProfile::ShellLayoutEvent).value()},
        {"StaticLayoutInitialization",
         issuer.issue(runtime::RuntimeCapabilityProfile::StaticLayoutInitialization).value()},
        {"Tooling", issuer.issue(runtime::RuntimeCapabilityProfile::Tooling).value()},
    };

    for (const auto& [name, caps] : profile_sets) {
        INFO("profile=" << name);
        RuntimeFixture fixture;
        REQUIRE(fixture.runtime.initialize({&fixture.sources}));
        fixture.runtime.replace_runtime_capabilities(caps);
        const auto live =
            collect_runtime_vm_symbols(script::detail::ScriptRuntimeAccess::state(fixture.runtime));
        std::vector<std::string> undocumented;
        std::vector<std::string> stale;
        for (const auto& s : live)
            if (!expected_all.contains(s))
                undocumented.push_back(s);
        for (const auto& s : expected_all)
            if (!live.contains(s))
                stale.push_back(s);
        CHECK(undocumented.empty());
        CHECK(stale.empty());
    }

    // Confirm GameplayIdentityReference exposes the contracted fields and methods.
    RuntimeFixture id_fixture;
    REQUIRE(id_fixture.runtime.initialize({&id_fixture.sources}));
    id_fixture.runtime.replace_runtime_capabilities(
        issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript).value());
    REQUIRE(id_fixture.runtime.execute(R"(
        local ref, err = noveltea.project.feature('room', 'foyer', 'door')
        assert(ref ~= nil and err == nil, err)
        assert(type(ref.kind) == 'string' and type(ref.id) == 'string')
        assert(type(ref.prop) == 'function')
        assert(type(ref.set_prop) == 'function')
        assert(type(ref.unset_prop) == 'function')
        assert(type(ref.location) == 'function')
        assert(type(ref.set_location) == 'function')
    )"));

    // Confirm StaticLayoutInitialization removes os, hooks, and coroutine from the live VM.
    RuntimeFixture static_fixture;
    REQUIRE(static_fixture.runtime.initialize({&static_fixture.sources}));
    REQUIRE(static_fixture.runtime.begin_static_initialization());
    static_fixture.runtime.replace_runtime_capabilities(
        issuer.issue(runtime::RuntimeCapabilityProfile::StaticLayoutInitialization).value());
    REQUIRE(static_fixture.runtime.execute(R"(
        assert(coroutine == nil)
        assert(os == nil)
        assert(hooks == nil)
        assert(type(noveltea.project.room) == 'function')
    )"));
}

TEST_CASE("Live ScriptRuntime execution authority enforces profile permissions, yield rules, and "
          "return conventions",
          "[script][contract]")
{
    const auto project = load_script_project();
    auto state = core::SessionState::create(project).value();
    runtime::RuntimeWorld world(project, state);
    runtime::RuntimeCommandGateway gateway(project, state, world,
                                           *runtime::CapabilityGeneration::from_number(1));
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    core::RoomPresentationDraft draft;
    runtime::RoomCompositionDraftAccess draft_access(draft);

    const auto run_with = [&](const runtime::RuntimeCapabilitySet& caps, const char* script) {
        RuntimeFixture fixture;
        REQUIRE(fixture.runtime.initialize({&fixture.sources}));
        fixture.runtime.replace_runtime_capabilities(caps);
        auto result = fixture.runtime.execute(script, "authority_test");
        INFO((result ? "" : result.error().message));
        CHECK(result.has_value());
    };

    // OnGameReady is strictly read-only across every command group, including video & rollback.
    run_with(issuer.issue(runtime::RuntimeCapabilityProfile::OnGameReady).value(), R"(
        local ok, err, outcome
        ok, err = Game.set_prop('flag', true)
        assert(ok == false and type(err) == 'string')
        ok, err = audio.play('snd', 'sound-effect')
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.rollback.block()
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.presentation.set_video_volume(0.5)
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.presentation.set_video_muted(true)
        assert(ok == false and type(err) == 'string')
        ok, err, outcome = noveltea.presentation.play_video('intro', { wait = false })
        assert(ok == false and type(err) == 'string' and outcome == 'failed')
        ok, err = noveltea.room_presentation.set_character_visible('hero', true)
        assert(ok == false and type(err) == 'string')
        local id
        id, err = noveltea.instances.create('room', 'compiled', 'foyer')
        assert(id == nil and type(err) == 'string')
        local paused, perr = Game.paused()
        assert(type(paused) == 'boolean' and perr == nil)
    )");

    // SynchronousExpression rejects mutations even though tables are visible.
    run_with(issuer.issue(runtime::RuntimeCapabilityProfile::SynchronousExpression).value(), R"(
        local ok, err
        ok, err = Game.set_prop('flag', true)
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.random.seed(1)
        assert(ok == false and type(err) == 'string')
        ok, err = audio.play('snd', 'sound-effect')
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.layouts.set('hud', 'alt')
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.stages.mount('main', 'stage-a')
        assert(ok == false and type(err) == 'string')
        local v, present, gerr = Game.prop('nonexistent')
        assert(v == nil and present == false and gerr == nil)
    )");

    // ShellLayoutEvent allows Game/Save/Profile queries and Game/Save/Cursor commands only.
    run_with(issuer.issue(runtime::RuntimeCapabilityProfile::ShellLayoutEvent).value(), R"(
        local ok, err
        ok, err = Game.set_prop('flag', true)
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.flow.end_flow()
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.layouts.set('hud', 'alt')
        assert(ok == false and type(err) == 'string')
        ok, err = audio.play('snd', 'sound-effect')
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.stages.mount('main', 'stage-a')
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.rollback.block()
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.presentation.set_video_volume(0.5)
        assert(ok == false and type(err) == 'string')
        local paused, perr = Game.paused()
        assert(type(paused) == 'boolean' and perr == nil)
    )");

    // GameplayLayoutEvent rejects Profile writes without a LayoutProfileWriteScope lease and
    // rejects rollback.block because it is restricted strictly to GameplayScript.
    run_with(issuer.issue(runtime::RuntimeCapabilityProfile::GameplayLayoutEvent).value(), R"(
        local ok, err = noveltea.profile.unlock('ending-a')
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.profile.clear('score')
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.rollback.block()
        assert(ok == false and type(err) == 'string')
    )");
    run_with(issuer.issue_layout_profile_event(nullptr), R"(
        local ok, err = noveltea.profile.unlock('ending-a')
        assert(ok == false and type(err) == 'string')
    )");
    run_with(issuer.issue(runtime::RuntimeCapabilityProfile::Tooling).value(), R"(
        local ok, err = noveltea.rollback.block()
        assert(ok == false and type(err) == 'string')
    )");

    // RoomComposition rejects gameplay commands while granting draft mutations.
    run_with(issuer.issue_room_composition(draft_access), R"(
        local ok, err = Game.set_prop('flag', true)
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.flow.end_flow()
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.room_presentation.set_character_visible('hero', true)
        assert(ok == false and err:find('draft', 1, true) ~= nil, err)
        ok, err = noveltea.stage_presentation.set_node_visible('default', 'door', false)
        assert(ok == false and err:find('Stage', 1, true) ~= nil, err)
    )");

    // Return-convention and video argument validation under GameplayScript.
    run_with(issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript).value(), R"(
        local ok, err, outcome
        local v, present, perr = noveltea.properties.get('room', 'nonexistent', 'p')
        assert(v == nil and present == false and type(perr) == 'string', tostring(perr))
        ok, err = noveltea.presentation.set_video_volume(1.5)
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.presentation.set_video_volume(-0.1)
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.presentation.set_video_volume(0/0)
        assert(ok == false and type(err) == 'string')
        ok, err = noveltea.presentation.set_video_muted(true, 'invalid id!')
        assert(ok == false and type(err) == 'string')
        ok, err, outcome = noveltea.presentation.play_video_and_wait('invalid id!')
        assert(ok == false and type(err) == 'string' and outcome == 'failed')
        local handle, herr = noveltea.presentation.stage_playback('invalid slot!', {})
        assert(handle == nil and type(herr) == 'string')
    )");
    CHECK(gateway.command_queue().empty());

    // Valid GameplayScript calls pass capability authority (cinematic controls require a live
    // session service; rollback.block records a rollback barrier impact).
    run_with(issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript).value(), R"(
        local ok, err = noveltea.presentation.set_video_volume(0.5)
        assert(ok == false and err:find('session service', 1, true) ~= nil, tostring(err))
        ok, err = noveltea.presentation.set_video_muted(true)
        assert(ok == false and err:find('session service', 1, true) ~= nil, tostring(err))
        ok, err = noveltea.rollback.block()
        assert(ok == true and err == nil, tostring(err))
        ok, err = noveltea.text_log.clear()
        assert(ok == true and err == nil, tostring(err))
    )");
    CHECK(gateway.take_mutation_impacts().contains(runtime::MutationImpact::RollbackBarrier));

    // Yield-disallowed profiles cannot start yielding script invocations.
    core::FlowExecutor flow(project, state);
    auto allocated = flow.block_top(core::FlowBlockerKind::Script);
    REQUIRE(allocated);
    const auto* script_blocker = std::get_if<core::ScriptFlowBlocker>(allocated.value_if());
    REQUIRE(script_blocker != nullptr);
    for (const auto profile : {runtime::RuntimeCapabilityProfile::OnGameReady,
                               runtime::RuntimeCapabilityProfile::SynchronousExpression,
                               runtime::RuntimeCapabilityProfile::GameplayLayoutEvent,
                               runtime::RuntimeCapabilityProfile::ShellLayoutEvent}) {
        RuntimeFixture fixture;
        REQUIRE(fixture.runtime.initialize({&fixture.sources}));
        runtime::ScriptInvocationRequest request{
            .source = "return true",
            .chunk_name = "yield_gate_test",
            .owner = script_blocker->owner,
            .invocation = script_blocker->handle,
            .source_context = gateway.current_source_context(),
            .result_kind = runtime::ScriptInvocationResultKind::None,
        };
        auto started = fixture.runtime.invoke(request, issuer.issue(profile).value());
        CHECK_FALSE(started.has_value());
    }
    (void)flow.cancel_blocker(script_blocker->owner, script_blocker->handle);
}
