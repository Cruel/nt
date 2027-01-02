// Live parity between the Stage Controller Lua surface and
// engine/contracts/stage-controller-api.json. Adding, renaming or removing a public handle member,
// lifecycle export, budget or authority rule fails here unless the contract changes with it.
#include "host/stage_controller_host.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/runtime/runtime_capabilities.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/runtime/runtime_world.hpp"
#include "noveltea/runtime_audio_adapter.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "noveltea/script/stage_controller_context.hpp"
#include "script/lua/script_runtime_internal.hpp"

#include <catch2/catch_test_macros.hpp>
#include <lua.hpp>
#include <noveltea/core/json_access.hpp>

#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace noveltea::host {
namespace {

constexpr const char* context_type = "noveltea.stage-controller.context";
constexpr const char* node_type = "noveltea.stage-controller.node";
constexpr const char* model_node_type = "noveltea.stage-controller.model-node";

jsoncons::json load_contract()
{
    const auto path =
        std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/contracts/stage-controller-api.json";
    std::ifstream input(path);
    REQUIRE(input.good());
    auto parsed = core::json_access::parse(input);
    REQUIRE(parsed);
    auto contract = std::move(parsed).value();
    REQUIRE(contract.at("schema").as<std::string>() == "noveltea.contract.stage-controller-api");
    return contract;
}

jsoncons::json minimal_project_document()
{
    const auto path = std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                      "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream input(path);
    REQUIRE(input.good());
    auto parsed = core::json_access::parse(input);
    REQUIRE(parsed);
    auto project = std::move(parsed).value();
    project["resources"]["scripts"][0]["source"] =
        jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}\n"}});
    return project;
}

void add_module(jsoncons::json& project, const std::string& id, const std::string& source)
{
    project["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", id},
         {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", source}})}}));
}

// An inline Layout whose HUD Channel has `label`, `tags` and `big` fields and a `ping` event.
void add_hud_layout(jsoncons::json& project, const std::string& id)
{
    auto layout = core::json_access::parse(R"json({
      "kind":"document","dependencies":{"data":[],"fonts":[],"images":[],"materials":[],
        "scripts":[],"stylesheets":[]},
      "mount":{"defaultParent":"nt-layout-preview-mount","scopedStyles":true},
      "scalePolicy":{"text":"inherit","ui":"inherit"},
      "script":{"enabled":false,"namespace":null},"target":"default-ui",
      "lua":{"kind":"inline","text":""},"rcss":{"kind":"inline","text":""},
      "rml":{"kind":"inline","text":"<rml><body/></rml>"},
      "contract":{"feeds":[],"inputs":[],"signals":[],"state":null,"hud":{
        "fields":[
          {"id":"label","shape":{"type":"string","nullable":false,"hasDefault":true,
                                 "defaultValue":"none"}},
          {"id":"tags","shape":{"type":"array","nullable":false,"hasDefault":true,
             "defaultValue":[],"items":{"type":"string","nullable":false,"hasDefault":false,
                                        "defaultValue":null}}},
          {"id":"big","shape":{"type":"string","nullable":false,"hasDefault":true,
                               "defaultValue":""}}],
        "events":[{"id":"ping","fields":[
          {"id":"value","required":true,"shape":{"type":"any","nullable":true,
             "hasDefault":false,"defaultValue":null}},
          {"id":"tags","required":false,"shape":{"type":"array","nullable":false,
             "hasDefault":false,"defaultValue":null,"items":{"type":"string","nullable":false,
                                        "hasDefault":false,"defaultValue":null}}}]}]}}
    })json")
                      .value();
    layout["id"] = id;
    project["resources"]["layouts"].push_back(std::move(layout));
}

std::set<std::string> method_names(const jsoncons::json& methods)
{
    std::set<std::string> names;
    for (const auto& method : methods.array_range())
        names.insert(method.at("name").as<std::string>());
    return names;
}

std::set<std::string> string_keys(lua_State* state, int index)
{
    index = lua_absindex(state, index);
    std::set<std::string> keys;
    lua_pushnil(state);
    while (lua_next(state, index) != 0) {
        if (lua_type(state, -2) == LUA_TSTRING)
            keys.insert(lua_tostring(state, -2));
        lua_pop(state, 1);
    }
    return keys;
}

// Handle methods live in the metatable's __index: a plain table for nodes, a C closure over the
// method table for the context (which also resolves dynamic members itself).
std::set<std::string> live_handle_methods(lua_State* state, const char* type, int upvalue = 1)
{
    REQUIRE(luaL_getmetatable(state, type) == LUA_TTABLE);
    lua_getfield(state, -1, "__index");
    std::set<std::string> names;
    if (lua_iscfunction(state, -1)) {
        REQUIRE(lua_getupvalue(state, -1, upvalue) != nullptr);
        REQUIRE(lua_istable(state, -1));
        names = string_keys(state, -1);
        lua_pop(state, 1);
    } else {
        REQUIRE(lua_istable(state, -1));
        names = string_keys(state, -1);
    }
    lua_pop(state, 2);
    return names;
}

std::string group_name(runtime::RuntimeCapabilityGroup group)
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

std::set<std::string> groups_from_mask(std::uint64_t mask)
{
    std::set<std::string> names;
    for (std::uint8_t i = 0; i < static_cast<std::uint8_t>(runtime::RuntimeCapabilityGroup::Count);
         ++i) {
        const auto group = static_cast<runtime::RuntimeCapabilityGroup>(i);
        if ((mask & runtime::capability_bit(group)) != 0)
            names.insert(group_name(group));
    }
    return names;
}

std::set<std::string> string_set(const jsoncons::json& array)
{
    std::set<std::string> values;
    for (const auto& value : array.array_range())
        values.insert(value.as<std::string>());
    return values;
}

// Owns one decoded Project plus the capability issuer a controller callback needs.
class Harness final {
public:
    explicit Harness(const jsoncons::json& document)
        : m_decoded(core::decode_compiled_project(document, "stage-controller-contract.json"))
    {
        if (!m_decoded)
            for (const auto& diagnostic : m_decoded.error())
                UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(m_decoded);
        auto state = core::SessionState::create(project());
        REQUIRE(state);
        m_state.emplace(std::move(state).value());
        m_world.emplace(project(), *m_state);
        m_gateway.emplace(project(), *m_state, *m_world,
                          *runtime::CapabilityGeneration::from_number(1));
        m_issuer.emplace(*m_gateway, m_gateway->generation());
    }

    [[nodiscard]] const core::CompiledProject& project() const { return m_decoded.value(); }
    [[nodiscard]] const core::SessionState& state() const { return *m_state; }
    [[nodiscard]] const runtime::RuntimeCapabilityIssuer& issuer() const { return *m_issuer; }

private:
    core::Result<core::CompiledProject, std::vector<core::Diagnostic>> m_decoded;
    std::optional<core::SessionState> m_state;
    std::optional<runtime::RuntimeWorld> m_world;
    std::optional<runtime::RuntimeCommandGateway> m_gateway;
    std::optional<runtime::RuntimeCapabilityIssuer> m_issuer;
};

std::string lua_type_for(const std::string& contract_type)
{
    if (contract_type == "ControllerContext" || contract_type == "ControllerNode")
        return "userdata";
    if (contract_type == "number" || contract_type == "string" || contract_type == "boolean" ||
        contract_type == "table")
        return contract_type;
    if (contract_type == "PointerEvent")
        return "table";
    FAIL("Unmapped contract type " << contract_type);
    return {};
}

} // namespace

TEST_CASE("Stage Controller handle and dynamic members match the contract in the live VM",
          "[stage-controller-contract]")
{
    const auto contract = load_contract();
    Harness harness(minimal_project_document());
    assets::AssetManager sources;
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.prepare_project_modules(harness.project()));
    const auto environment = scripts.create_controller_environment();
    REQUIRE(environment);
    auto context = std::make_shared<script::StageControllerContext>(
        core::StageOccurrenceId::from_number(1), &harness.project());
    core::StageSnapshot snapshot;
    core::StageEvaluationSamples samples;

    const auto& handles = contract.at("handles");
    std::set<std::string> dynamic_names;
    for (const auto& member : handles.at("context").at("dynamicMembers").array_range())
        dynamic_names.insert(member.at("name").as<std::string>());

    const auto cursor_names = method_names(handles.at("cursor").at("methods"));
    std::string cursor_set = "{";
    for (const auto& name : cursor_names)
        cursor_set += name + "=true,";
    cursor_set += "}";
    const std::string probe = "local ctx = __nt_controller_ctx\n"
                              "assert(ctx.input == ctx)\n"
                              "assert(ctx.inputs == nil)\n"
                              "assert(ctx.not_a_documented_member == nil)\n"
                              "assert(type(ctx.cursor) == 'table')\n"
                              "local expected, count = " +
                              cursor_set +
                              ", 0\n"
                              "for name, member in pairs(ctx.cursor) do\n"
                              "    assert(expected[name] and type(member) == 'function', name)\n"
                              "    count = count + 1\n"
                              "end\n"
                              "local wanted = 0\n"
                              "for _ in pairs(expected) do wanted = wanted + 1 end\n"
                              "assert(count == wanted)\n"
                              "return true\n";
    const auto invoked = scripts.invoke_controller_callback(
        environment.value(), {.source = probe, .chunk_name = "controller-contract-probe"},
        harness.issuer(), std::nullopt, context, &snapshot, &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);

    lua_State* state = script::detail::ScriptRuntimeAccess::state(scripts);
    REQUIRE(state != nullptr);
    const auto context_live = live_handle_methods(state, context_type);
    const auto node_live = live_handle_methods(state, node_type);
    const auto model_node_live = live_handle_methods(state, model_node_type);

    CHECK(live_handle_methods(state, context_type, 2) == dynamic_names);
    CHECK(context_live == method_names(handles.at("context").at("methods")));
    CHECK(node_live == method_names(handles.at("node").at("methods")));
    CHECK(model_node_live == method_names(handles.at("model_node").at("methods")));
    CHECK(live_handle_methods(state, "noveltea.stage-controller.collider-identity") ==
          method_names(handles.at("collider_identity").at("methods")));

    // ctx.input aliases the context, so the documented input facet must be a subset of its methods.
    for (const auto& method : handles.at("context").at("methods").array_range())
        if (method.contains("facet"))
            CHECK(method.at("facet").as<std::string>() == "input");

    // Authority is derived from the handle's own naming convention: durable commands are the
    // commit_* family, and modal completion is exclusive to finish/cancel.
    for (const char* handle : {"node", "model_node", "context"}) {
        for (const auto& method : handles.at(handle).at("methods").array_range()) {
            const auto name = method.at("name").as<std::string>();
            const auto authority = method.at("authority").as<std::string>();
            INFO(handle << ":" << name);
            if (name.starts_with("commit_")) {
                CHECK(authority == "ambient-batch");
                REQUIRE(method.contains("counterpart"));
                CHECK(method_names(handles.at(handle).at("methods"))
                          .contains(method.at("counterpart").as<std::string>()));
            } else if (std::string(handle) == "context" && (name == "finish" || name == "cancel")) {
                CHECK(authority == "activity-primary");
            } else {
                CHECK(authority == "any");
            }
        }
    }
}

TEST_CASE("Stage Controller raycasts stay on their mount and report stable identities",
          "[stage-controller-contract][collider]")
{
    Harness harness(minimal_project_document());
    assets::AssetManager sources;
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.prepare_project_modules(harness.project()));
    const auto environment = scripts.create_controller_environment();
    REQUIRE(environment);

    const auto stage_id = core::StageId::create("yard").value();
    const auto node = [&](const core::StageMountKey& mount, std::uint64_t occurrence,
                          const char* name, std::optional<std::uint64_t> parent, Vec3 position,
                          std::vector<core::Collider> colliders) {
        const auto id = core::StageNodeId::create(name).value();
        core::MountedStageNode result{
            .key = {mount, {{}, {id}}},
            .authored = {stage_id, {id}},
            .occurrence = core::StageOccurrenceId::from_number(occurrence),
            .parent = parent ? std::optional{core::StageOccurrenceId::from_number(*parent)}
                             : std::nullopt,
            .authored_transform = {.position = position},
            .canvas = {},
            .attachments = {}};
        for (auto& collider : colliders)
            result.attachments.emplace_back(std::move(collider));
        return result;
    };
    const auto sphere = [](const char* id, std::uint32_t layers,
                           core::ColliderRole role = core::ColliderRole::Solid) {
        return core::Collider{core::ColliderId::create(id).value(),
                              {.kind = core::ColliderShapeKind::Sphere, .radius = 1},
                              role,
                              layers};
    };
    const auto first = core::continuous_stage_mount_key(stage_id);
    auto second = first;
    second.slot = core::StageMountSlotId::create("other").value();
    auto wall = sphere("panel", 0x80000000u);
    wall.tag = "door";

    core::StageSnapshot snapshot;
    snapshot.stages.reserve(2); // Keeps `yard` valid.
    auto& yard = snapshot.stages.emplace_back(first, stage_id, core::StageSpace::World3D);
    yard.nodes = {node(first, 1, "rig", std::nullopt, {0, 0, 0}, {sphere("body", 1)}),
                  node(first, 2, "arm", 1, {0, 4, 0}, {sphere("hand", 2)}),
                  node(first, 3, "wall", std::nullopt, {10, 0, 0},
                       {wall, sphere("zone", 4, core::ColliderRole::Trigger)})};
    auto& other = snapshot.stages.emplace_back(second, stage_id, core::StageSpace::World3D);
    other.nodes = {node(second, 11, "wall", std::nullopt, {5, 0, 0}, {wall})};
    core::StageEvaluationSamples samples;
    auto context = std::make_shared<script::StageControllerContext>(
        core::StageOccurrenceId::from_number(1), &harness.project());
    const auto run = [&](const char* source) {
        const auto invoked = scripts.invoke_controller_callback(
            environment.value(), {.source = source, .chunk_name = "controller-raycast"},
            harness.issuer(), std::nullopt, context, &snapshot, &samples);
        if (!invoked)
            UNSCOPED_INFO(invoked.error().message);
        return invoked.has_value();
    };
    REQUIRE(run(R"lua(
local ctx = __nt_controller_ctx
local rig = ctx:root()
local origin, right = {x = 0, y = 0, z = 0}, {x = 2, y = 0, z = 0}

-- The identity is known before any query and keys the same table entry.
body = rig:collider_identity("body")
local seen = {[body] = "me"}
local own = ctx:raycast(origin, right)
assert(own.distance == 0 and own.normal.x == -1 and seen[own.identity] == "me")
assert(own.node:position().x == 0)
assert(rig:collider_identity("body") == body)
assert(rig:node("arm"):collider_identity("hand") ~= body)
local missing, why = rig:collider_identity("nope")
assert(missing == nil and why == "spatial.unknown_collider")

-- A sibling is hit without granting access, and the other mount's nearer wall is not.
local hit = ctx:raycast(origin, right, {exclude = body})
assert(hit.collider_id == "panel" and hit.tag == "door" and hit.role == "solid")
assert(hit.layers == 0x80000000 and hit.distance == 9 and hit.node == nil)
assert(hit.point.x == 9 and hit.normal.x == -1)
panel = hit.identity
local zone = ctx:raycast(origin, right, {exclude = {body}, roles = {"trigger", "solid"}, layers = 4})
assert(zone.collider_id == "zone" and zone.tag == nil and zone.identity ~= panel)
assert(ctx:raycast(origin, right, {exclude = {body, panel}}) == nil)
assert(ctx:raycast(origin, right, {layers = 0}) == nil)
assert(ctx:raycast(origin, right, {roles = {}}) == nil)
assert(ctx:raycast(origin, right, {exclude = body, max_distance = 8.5}) == nil)

-- Writes made earlier in this callback reach the next ray, through the parent as well.
local up = {x = 0, y = 1, z = 0}
assert(ctx:raycast(origin, up, {exclude = body}).distance == 3)
assert(rig:set_position({x = 0, y = 2, z = 0}))
assert(ctx:raycast(origin, up, {exclude = body}).distance == 5)
assert(rig:set_scale({x = 1, y = 2, z = 1}))
local bad, code = ctx:raycast(origin, right, {exclude = body, layers = 2})
assert(bad == nil and code == "spatial.invalid_collider_transform")
assert(ctx:raycast(origin, right, {layers = 0x80000000}).distance == 9)

for _, options in ipairs({{layers = -1}, {layers = 0x100000000}, {layers = 1.5}, {layers = "1"},
                          {roles = "wall"}, {roles = {solid = true}}, {exclude = rig},
                          {max_distance = -1}, {max_distance = 0/0}, {mask = 1}, 7}) do
    local value, reason = ctx:raycast(origin, right, options)
    assert(value == nil and reason == "spatial.invalid_query_options")
end
for _, direction in ipairs({{x = 0, y = 0, z = 0}, {x = 1, y = 0}, {x = 1/0, y = 0, z = 0}, 3}) do
    local value, reason = ctx:raycast(origin, direction)
    assert(value == nil and reason == "spatial.invalid_ray")
end
)lua"));

    REQUIRE(run(R"lua(
local ctx = __nt_controller_ctx
local rig = ctx:root()
local arm = rig:node("arm")
assert(rig:set_position({x = 7, y = 0, z = 0}) and rig:set_scale({x = 1, y = 1, z = 1}))
local function names(hits)
    local ids = {}
    for i, hit in ipairs(hits) do ids[i] = hit.collider_id end
    return table.concat(ids, " ")
end
local at = {x = 7, y = 0, z = 0}

-- Solids and triggers by default, nearest first, then Collider order for the coincident pair.
local hits = ctx:overlap_sphere(at, 2.5)
assert(names(hits) == "body panel zone")
assert(hits[1].distance == 0 and hits[1].identity == body and hits[1].node:position().x == 7)
assert(hits[2].identity == panel and hits[2].node == nil and hits[2].tag == "door")
assert(hits[2].distance == 2 and hits[2].point.x == 9 and hits[2].normal.x == -1)
assert(hits[3].role == "trigger" and hits[3].layers == 4 and hits[3].tag == nil)
assert(names(ctx:overlap_sphere(at, 2.5, {roles = "trigger"})) == "zone")
assert(names(ctx:overlap_sphere(at, 2.5, {exclude = {body, panel}})) == "zone")
assert(#ctx:overlap_sphere(at, 2.5, {layers = 0}) == 0)
assert(names(ctx:overlap_point({x = 10, y = 0, z = 0})) == "panel zone")
assert(names(ctx:overlap_box(at, {x = 4.2, y = 1, z = 1})) == "body panel zone")
assert(names(ctx:overlap_box(at, {x = 3.8, y = 1, z = 1})) == "body")

-- Overrides reach the next query, through any query kind, and never grant access to a sibling.
assert(rig:collider_enabled("body") == true and rig:collider_layers("body") == 1)
assert(rig:set_collider_enabled("body", false) and rig:collider_enabled("body") == false)
assert(names(ctx:overlap_point(at)) == "")
assert(rig:set_visible(false) and rig:collider_enabled("body") == false)
assert(rig:set_collider_enabled("body", true) and rig:set_collider_layers("body", 0xFFFFFFFF))
assert(ctx:overlap_point(at, {layers = 0x40000000})[1].layers == 0xFFFFFFFF)
assert(ctx:raycast(at, {x = 1, y = 0, z = 0}, {layers = 2}).identity == body)
assert(rig:set_collider_layers("body", 1) and arm:set_collider_enabled("hand", false))

-- Filters come before the transform check: an unselected bad transform is harmless.
assert(rig:set_scale({x = 1, y = 2, z = 1}))
assert(names(ctx:overlap_sphere(at, 2.5, {exclude = body})) == "panel zone")
local bad, code = ctx:overlap_sphere(at, 2.5)
assert(bad == nil and code == "spatial.invalid_collider_transform")
assert(rig:set_collider_enabled("body", false) and #ctx:overlap_sphere(at, 2.5) == 2)
assert(rig:set_collider_enabled("body", true) and rig:set_scale({x = 1, y = 1, z = 1}))

local function refused(reason, value, why) assert(value == nil and why == reason, why) end
for _, layers in ipairs({0, -1, 0x100000000, 1.5, "1", true}) do
    refused("spatial.invalid_collider_layers", rig:set_collider_layers("body", layers))
end
refused("spatial.invalid_collider_enabled", rig:set_collider_enabled("body", 1))
refused("spatial.unknown_collider", rig:set_collider_enabled("hand", false))
refused("spatial.unknown_collider", rig:set_collider_layers("panel", 1))
refused("spatial.unknown_collider", rig:collider_layers())
refused("spatial.unknown_collider", rig:collider_enabled("nope"))
refused("spatial.invalid_overlap", ctx:overlap_point({x = 0, y = 0}))
refused("spatial.invalid_overlap", ctx:overlap_sphere(at, 0))
refused("spatial.invalid_overlap", ctx:overlap_sphere(at, 1/0))
refused("spatial.invalid_overlap", ctx:overlap_box(at, {x = 1, y = 1, z = 0}))
refused("spatial.invalid_query_options", ctx:overlap_point(at, {max_distance = 1}))
refused("spatial.invalid_query_options", ctx:overlap_sphere(at, 1, {roles = "wall"}))
held = arm
)lua"));
    // Only a shape with an upright axis can be nonplanar.
    std::get<core::Collider>(yard.nodes[1].attachments[0]).shape = {
        .kind = core::ColliderShapeKind::Box, .size = {1, 1, 1}};
    REQUIRE(run(R"lua(
local ctx = __nt_controller_ctx
local rig = ctx:root()
assert(rig:set_position({x = 0, y = 0, z = 0}))
local origin, right = {x = 0, y = 0, z = 0}, {x = 20, y = 0, z = 1}
local function close(a, b) return math.abs(a - b) < 1e-4 end

-- The mover's own Collider and the sibling panel. The trigger on the same Node never counts.
assert(ctx:move_and_slide(origin, right, 0.5).invalid_start)
local move = ctx:move_and_slide(origin, right, 0.5, {exclude = body, max_slides = 1})
assert(move.blocked and not move.invalid_start and #move.contacts == 1)
local contact = move.contacts[1]
assert(contact.identity == panel and contact.collider_id == "panel" and contact.node == nil)
assert(contact.tag == "door" and contact.role == "solid" and contact.layers == 0x80000000)
assert(contact.point.y == 0 and contact.normal.x < 0 and contact.distance > 8)
assert(move.position.y == 0 and move.travel.x == move.position.x)
assert(close(move.remainder.x, 20 - move.travel.x) and close(move.remainder.z, 1 - move.travel.z))
assert(rig:position().x == 0)
assert(ctx:move_and_slide(origin, right, 0.5, {exclude = {body, panel}}).position.x == 20)
assert(not ctx:move_and_slide(origin, right, 0.5, {layers = 0}).blocked)

-- Heights are offsets, and transforms written in this callback count.
local high = {x = 0, y = 5, z = 0}
assert(not ctx:move_and_slide(high, right, 0.5, {layers = 0x80000000}).blocked)
assert(ctx:move_and_slide(high, right, 0.5, {layers = 0x80000000, y_min = -5, y_max = 0}).blocked)
assert(rig:set_position({x = 5, y = 0, z = 0}))
local own = ctx:move_and_slide(origin, right, 0.5, {layers = 1}).contacts[1]
assert(own.identity == body and own.node:position().x == 5)

local function refused(reason, value, why) assert(value == nil and why == reason, why) end
assert(rig:set_scale({x = 1, y = 2, z = 1}))
refused("spatial.invalid_collider_transform", ctx:move_and_slide(origin, right, 0.5))
assert(rig:set_scale({x = 1, y = 1, z = 1}))
local arm = rig:node("arm")
assert(arm:set_collider_enabled("hand", true))
assert(not ctx:move_and_slide(origin, right, 0.5, {layers = 2}).blocked)
assert(arm:set_rotation({x = 0.5, y = 0, z = 0, w = 0.8660254}))
refused("spatial.nonplanar_collider", ctx:move_and_slide(origin, right, 0.5, {layers = 2}))
assert(arm:set_collider_enabled("hand", false) and arm:set_rotation({x = 0, y = 0, z = 0, w = 1}))

for _, options in ipairs({{y_min = 1}, {y_min = 2, y_max = 1}, {y_max = "1"}, {max_slides = 0},
                          {max_slides = 9}, {max_slides = 1.5}, {roles = "solid"},
                          {max_distance = 1}, 7}) do
    refused("spatial.invalid_query_options", ctx:move_and_slide(origin, right, 0.5, options))
end
refused("spatial.invalid_movement", ctx:move_and_slide(origin, {x = 1, y = 0.1, z = 0}, 0.5))
refused("spatial.invalid_movement", ctx:move_and_slide(origin, {x = 1, y = 0}, 0.5))
refused("spatial.invalid_movement", ctx:move_and_slide(origin, right, 0))
refused("spatial.invalid_movement", ctx:move_and_slide(origin, right, 1/0))
refused("spatial.invalid_movement", ctx:move_and_slide(origin, right))

-- Recovery finds a start for the same mover, or a lone nil, and leaves the Node alone.
local door = {layers = 0x80000000}
local inside = {x = 10, y = 0, z = 0}
assert(ctx:move_and_slide(inside, right, 0.5, door).invalid_start)
local free = ctx:nearest_valid_position(inside, 0.5, 1000, door)
assert(free.y == 0 and (free.x ~= 10 or free.z ~= 0) and rig:position().x == 5)
assert(not ctx:move_and_slide(free, right, 0.5, door).invalid_start)
local same = ctx:nearest_valid_position(free, 0.5, 1, door)
assert(same.x == free.x and same.y == free.y and same.z == free.z)
assert(ctx:nearest_valid_position(inside, 0.5, 1, {exclude = panel}).x == 10)
assert(select("#", ctx:nearest_valid_position(inside, 0.5, 0.01, door)) == 1)
assert(ctx:nearest_valid_position(inside, 0.5, 0.01, door) == nil)
assert(ctx:nearest_valid_position({x = 10, y = 5, z = 0}, 0.5, 1000, door).x == 10)
door.y_min, door.y_max = -5, 0
local raised = ctx:nearest_valid_position({x = 10, y = 5, z = 0}, 0.5, 1000, door)
assert(raised.x == free.x and raised.y == 5 and raised.z == free.z)
for _, distance in ipairs({0, -1, 1000.001, 1/0, 0/0, "1", false}) do
    refused("spatial.invalid_recovery", ctx:nearest_valid_position(inside, 0.5, distance))
end
refused("spatial.invalid_recovery", ctx:nearest_valid_position(inside, 0, 1))
refused("spatial.invalid_recovery", ctx:nearest_valid_position(inside, 0.5))
for _, options in ipairs({{y_min = 1}, {max_slides = 1}, {roles = "solid"}, {max_distance = 1}}) do
    refused("spatial.invalid_query_options", ctx:nearest_valid_position(inside, 0.5, 1, options))
end
)lua"));

    // The override lives in the disposable sample beside the Controller's other writes.
    const auto hand = core::ColliderId::create("hand").value();
    const auto& written = context->samples().at(core::StageOccurrenceId::from_number(2));
    CHECK(written.colliders.at(hand) == core::ColliderOverride{.enabled = false});

    // Another Controller sees it through the merged samples, and its own writes win per field.
    script::ControllerSamples merged = context->samples();
    script::merge_controller_samples(merged, {{core::StageOccurrenceId::from_number(2),
                                               {.colliders = {{hand, {.layers = 64}}}}}});
    CHECK(merged.at(core::StageOccurrenceId::from_number(2)).colliders.at(hand) ==
          core::ColliderOverride{false, 64});
    core::StageEvaluationSamples observed;
    observed.controllers = merged;
    auto watcher = std::make_shared<script::StageControllerContext>(
        core::StageOccurrenceId::from_number(3), &harness.project());
    const auto watched = scripts.invoke_controller_callback(environment.value(),
                                                            {.source = R"lua(
local ctx = __nt_controller_ctx
local at = {x = 7, y = 4, z = 0}
assert(#ctx:overlap_point(at) == 0)
local value, why = held:set_collider_enabled("hand", true)
assert(value == nil and why == "spatial.stale_node")
assert(ctx:root():node("arm") == nil)
)lua",
                                                             .chunk_name = "controller-watcher"},
                                                            harness.issuer(), std::nullopt, watcher,
                                                            &snapshot, &observed);
    if (!watched)
        UNSCOPED_INFO(watched.error().message);
    CHECK(watched);

    // The wall is replaced by a new occurrence of the same authored Node, and the Stage becomes
    // a Canvas, where z is optional.
    yard.space = core::StageSpace::Canvas2D;
    yard.nodes[2].occurrence = core::StageOccurrenceId::from_number(4);
    for (auto& attachment : yard.nodes[2].attachments)
        std::get<core::Collider>(attachment).shape.kind = core::ColliderShapeKind::Circle;
    CHECK(run(R"lua(
local ctx = __nt_controller_ctx
local hit = ctx:raycast({x = 0, y = 0}, {x = 1, y = 0}, {layers = 0x80000000})
assert(hit.collider_id == "panel" and hit.identity ~= panel and panel == panel)
assert(ctx:raycast({x = 0, y = 0}, {x = 1, y = 0}, {exclude = panel, layers = 0x80000000}))
assert(ctx:root():collider_identity("body") == body)
assert(ctx:overlap_point({x = 10, y = 0}, {exclude = panel})[1].identity == hit.identity)
assert(#ctx:overlap_box({x = 10, y = 0}, {x = 1, y = 1}) == 2)
local value, reason = ctx:overlap_box({x = 10, y = 0}, {x = 1, y = 1, z = 1})
assert(value == nil and reason == "spatial.invalid_overlap")
value, reason = ctx:raycast({x = 0, y = 0}, {x = 1, y = 0, z = 1})
assert(value == nil and reason == "spatial.invalid_ray")
local options = {layers = 0x80000000, exclude = panel}
local move = ctx:move_and_slide({x = 0, y = 0}, {x = 20, y = 0}, 0.5, options)
assert(math.abs(move.position.x - 8.48) < 1e-4 and move.contacts[1].identity == hit.identity)
options.y_min = 0
value, reason = ctx:move_and_slide({x = 0, y = 0}, {x = 20, y = 0}, 0.5, options)
assert(value == nil and reason == "spatial.invalid_query_options")
value, reason = ctx:move_and_slide({x = 0, y = 0}, {x = 1, y = 0, z = 1}, 0.5)
assert(value == nil and reason == "spatial.invalid_movement")
)lua"));

    // The wall becomes a room around the rig: x from -2 to 12.
    auto& room = std::get<core::Collider>(yard.nodes[2].attachments[0]);
    room.role = core::ColliderRole::Containment;
    room.shape = {.kind = core::ColliderShapeKind::Polygon,
                  .points = {{-12, -3}, {2, -3}, {2, 3}, {-12, 3}}};
    CHECK(run(R"lua(
local ctx = __nt_controller_ctx
local options = {layers = 0x80000000}
local move = ctx:move_and_slide({x = 0, y = 0}, {x = 20, y = 0}, 0.5, options)
local contact = move.contacts[1]
assert(move.blocked and #move.contacts == 1 and math.abs(move.position.x - 11.48) < 1e-4)
assert(contact.role == "containment" and contact.collider_id == "panel" and contact.tag == "door")
assert(contact.identity and contact.normal.x == -1 and contact.point.x == 12)
move = ctx:move_and_slide({x = 20, y = 0}, {x = -9, y = 0}, 0.5, options)
assert(move.invalid_start and move.position.x == 20 and #move.contacts == 0)
local free = ctx:nearest_valid_position({x = 20, y = 0}, 0.5, 65536, options)
assert(math.abs(free.x - 11.48) < 1e-4 and free.y == 0 and free.z == 0)
assert(ctx:nearest_valid_position({x = 20, y = 0}, 0.5, 8, options) == nil)
local value, reason = ctx:nearest_valid_position({x = 20, y = 0}, 0.5, 65537, options)
assert(value == nil and reason == "spatial.invalid_recovery")
)lua"));
}

TEST_CASE("Stage Controller Nodes read world transforms and aim once",
          "[stage-controller-contract][spatial]")
{
    Harness harness(minimal_project_document());
    assets::AssetManager sources;
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.prepare_project_modules(harness.project()));
    const auto environment = scripts.create_controller_environment();
    REQUIRE(environment);

    const auto stage_id = core::StageId::create("yard").value();
    const auto mount = core::continuous_stage_mount_key(stage_id);
    // Spawned Nodes count up from 1 across the process, so the authored ones stay clear of them.
    constexpr std::uint64_t base = 1'000'000;
    const auto node = [&](std::uint64_t occurrence, const char* name,
                          std::optional<std::uint64_t> parent, core::Transform transform) {
        const auto id = core::StageNodeId::create(name).value();
        return core::MountedStageNode{
            .key = {mount, {{}, {id}}},
            .authored = {stage_id, {id}},
            .occurrence = core::StageOccurrenceId::from_number(base + occurrence),
            .parent = parent ? std::optional{core::StageOccurrenceId::from_number(base + *parent)}
                             : std::nullopt,
            .authored_transform = transform,
            .canvas = {},
            .attachments = {}};
    };
    core::StageSnapshot snapshot;
    auto& yard = snapshot.stages.emplace_back(mount, stage_id, core::StageSpace::World3D);
    // The Controller owns `rig`, below a mirrored and unevenly scaled Node that it cannot reach.
    yard.nodes = {
        node(1, "world", std::nullopt,
             {.position = {4, -2, 7},
              .rotation = core::euler_yxz_degrees({20, 50, -35}),
              .scale = {-3, 0.5f, 2}}),
        node(2, "rig", 1, {.rotation = core::euler_yxz_degrees({0, 30, 0})}),
        node(3, "lens", 2, {.position = {1, 2, 3}, .scale = {1, -1, 2}, .pivot = {0.5f, 0, 1}}),
        node(4, "tip", 3, {.position = {0, 0, -1}}),
        node(5, "mark", 2, {.position = {-6, 5, 2}, .pivot = {0, 1, 0}})};
    core::StageEvaluationSamples samples;
    // Motion and an earlier Controller both place the rig.
    const auto rig = core::StageOccurrenceId::from_number(base + 2);
    samples.motion_additive[rig].position = Vec3{0, 1, 0};
    samples.controllers[rig].transform.scale = Vec3{2, 1, 1};
    yard.nodes[1].attachments.emplace_back(
        core::StageControllerAttachment{core::ScriptId::create("aim").value()});
    core::StageControllerResourceCatalog catalog;
    catalog.definitions = std::make_shared<core::SpatialDefinitions>();
    auto transients = std::make_shared<script::StageControllerTransientForest>(
        [](const auto&) { return core::Result<void, core::Diagnostics>::success(); });
    auto context = std::make_shared<script::StageControllerContext>(
        rig, core::StageControllerResourceView(&catalog),
        std::function<bool(const core::AssetId&)>{}, transients);
    const auto run = [&](const char* source) {
        const auto invoked = scripts.invoke_controller_callback(
            environment.value(), {.source = source, .chunk_name = "controller-world"},
            harness.issuer(), std::nullopt, context, &snapshot, &samples);
        if (!invoked)
            UNSCOPED_INFO(invoked.error().message);
        return invoked.has_value();
    };
    REQUIRE(run(R"lua(
local ctx = __nt_controller_ctx
function near(a, b, slack)
    for _, axis in ipairs({"x", "y", "z"}) do
        assert(math.abs(a[axis] - b[axis]) < (slack or 1e-3), axis .. ": " .. a[axis] .. " ~= " .. b[axis])
    end
end
function fails(code, value, reason)
    assert(value == nil and reason == code, tostring(reason))
end
function unit(v)
    local length = math.sqrt(v.x * v.x + v.y * v.y + v.z * v.z)
    return {x = v.x / length, y = v.y / length, z = v.z / length}
end
-- The forward direction of a unit quaternion.
function forward(q)
    return {x = -2 * (q.x * q.z + q.w * q.y), y = -2 * (q.y * q.z - q.w * q.x),
            z = -(1 - 2 * (q.x * q.x + q.y * q.y))}
end
function aimed_at(node, point)
    local from = node:world_position()
    near(forward(node:world_rotation()),
         unit({x = point.x - from.x, y = point.y - from.y, z = point.z - from.z}))
end
rig = ctx:root()
lens, mark, tip = rig:node("lens"), rig:node("mark"), rig:node("lens/tip")

-- Matrix, pivot and points agree, and the conversions are inverses.
local m = lens:world_matrix()
assert(#m == 16 and m[4] == 0 and m[16] == 1)
near(lens:local_to_world({x = 0, y = 0, z = 0}), {x = m[13], y = m[14], z = m[15]})
near(lens:local_to_world(lens:pivot()), lens:world_position())
near(lens:world_to_local(lens:local_to_world({x = 3, y = -4, z = 5})), {x = 3, y = -4, z = 5})
near(rig:world_position(), rig:local_to_world({x = 0, y = 0, z = 0}))
-- World Z alone gives the view direction, whatever the mirroring.
near(forward(lens:world_rotation()), unit({x = -m[9], y = -m[10], z = -m[11]}))

-- Writes earlier in this callback are seen, through the parent as well.
local before = tip:world_position()
assert(rig:set_position({x = 1, y = 0, z = 0}))
assert(math.abs(tip:world_position().x - before.x) > 1e-2)

-- A point, and the pivot of another Node.
local point = {x = -6, y = 5, z = 11}
local pivot = lens:world_position()
assert(lens:look_at(point))
aimed_at(lens, point)
near(lens:world_position(), pivot)
assert(lens:look_at(mark, {x = 1, y = 0, z = 0}))
aimed_at(lens, mark:world_position())

-- Aims once.
local kept = lens:rotation()
assert(mark:set_position({x = 9, y = 9, z = 9}))
near(lens:rotation(), kept)
assert(lens:rotation().w == kept.w)

-- A failure keeps the rotation.
local at = lens:world_position()
fails("spatial.look_at_coincident", lens:look_at(at))
fails("spatial.look_at_collinear_up", lens:look_at({x = at.x, y = at.y + 5, z = at.z}))
fails("spatial.invalid_look_at_up", lens:look_at(point, {x = 0, y = 0, z = 0}))
fails("spatial.invalid_look_at_up", lens:look_at(point, {x = 0, y = 1}))
for _, target in ipairs({{x = 1, y = 2}, {x = 0/0, y = 0, z = 0}, 3, lens, tip, ctx}) do
    fails("spatial.invalid_look_at_target", lens:look_at(target))
end
fails("spatial.invalid_look_at_target", lens:look_at())
near(lens:rotation(), kept, 1e-9)
fails("spatial.invalid_point", lens:world_to_local({x = 1, y = 2}))

-- Spawned Nodes count as parents and as targets.
local arm = assert(ctx:spawn_node({parent = lens, position = {x = 0, y = 0, z = -4}}))
local hand = assert(ctx:spawn_node({parent = arm, position = {x = 1, y = 0, z = 0}}))
near(hand:world_position(), lens:local_to_world({x = 1, y = 0, z = -4}))
assert(mark:look_at(hand))
aimed_at(mark, hand:world_position())
assert(hand:look_at(mark))
aimed_at(hand, mark:world_position())
assert(arm:destroy())
fails("spatial.stale_node", hand:world_position())
fails("spatial.invalid_look_at_target", mark:look_at(hand))
)lua"));

    // `mark` is replaced, so its old handle no longer names a target.
    yard.nodes[4].occurrence = core::StageOccurrenceId::from_number(base + 6);
    CHECK(run(R"lua(
local kept = lens:rotation()
fails("spatial.invalid_look_at_target", lens:look_at(mark))
fails("spatial.stale_node", mark:look_at({x = 1, y = 2, z = 3}))
fails("spatial.stale_node", mark:world_position())
fails("spatial.stale_node", mark:world_matrix())
near(lens:rotation(), kept, 1e-9)
)lua"));

    yard.nodes[0].authored_transform.scale = {0, 1, 1};
    CHECK(run(R"lua(
fails("spatial.look_at_singular_parent", rig:look_at({x = 1, y = 2, z = 3}))
for _, read in ipairs({"world_position", "world_rotation", "world_matrix"}) do
    fails("spatial.invalid_world_transform", lens[read](lens))
end
fails("spatial.invalid_world_transform", lens:world_to_local({x = 1, y = 2, z = 3}))
)lua"));

    yard.space = core::StageSpace::Canvas2D;
    yard.nodes[0].authored_transform = {.position = {10, 20, 0}};
    CHECK(run(R"lua(
fails("spatial.look_at_requires_world", lens:look_at({x = 1, y = 2, z = 3}))
near(rig:world_to_local(rig:local_to_world({x = 3, y = 4})), {x = 3, y = 4, z = 0})
)lua"));
}

namespace {
// Shows every output except "unplugged" in a 200 by 100 game.
struct FixedOutputs final : script::StageControllerOutputs {
    std::optional<core::StageViewOverride> blended;
    mutable std::optional<core::StageEvaluationSamples> picked_with;
    std::optional<Hit> hit;

    std::optional<Rect> viewport(const core::StageOutputSnapshot& output) const override
    {
        if (output.authored_index == 3)
            return std::nullopt;
        if (std::holds_alternative<core::SurfaceOutput>(output.target))
            return Rect{0, 0, 40, 80};
        return core::viewport_output_rect(std::get<core::ViewportOutput>(output.target),
                                          {0, 0, 200, 100});
    }
    bool animates_view(const core::StageOutputSnapshot&) const override
    {
        return blended.has_value();
    }
    std::optional<core::StageViewOverride>
    displayed_view(const core::StageOutputSnapshot&, const core::StageViewOverride&,
                   const core::StageEvaluationSamples&) const override
    {
        return blended;
    }
    std::optional<Hit> pick(const core::StageSnapshot&, const core::StageEvaluationSamples& samples,
                            const core::StageOutputSnapshot&, Vec2) const override
    {
        picked_with = samples;
        return hit;
    }
};
} // namespace

TEST_CASE("Stage Controllers project, invert and pick through Stage outputs",
          "[stage-controller-contract][spatial]")
{
    Harness harness(minimal_project_document());
    assets::AssetManager sources;
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.prepare_project_modules(harness.project()));
    const auto environment = scripts.create_controller_environment();
    REQUIRE(environment);

    const auto stage_id = core::StageId::create("yard").value();
    const auto mount = core::continuous_stage_mount_key(stage_id);
    const auto rig = core::StageOccurrenceId::from_number(1);
    const auto lens = core::StageOccurrenceId::from_number(2);
    const auto camera_address =
        core::StageNodeAddress{{}, {core::StageNodeId::create("lens").value()}};
    FixedOutputs outputs;
    core::StageEvaluationSamples samples;
    core::StageSnapshot snapshot;
    const auto mount_stage = [&](core::StageSpace space, const core::CameraProjection& projection) {
        snapshot.stages.clear();
        snapshot.outputs.clear();
        auto& yard = snapshot.stages.emplace_back(mount, stage_id, space);
        const auto node = [&](core::StageOccurrenceId occurrence, const char* name) {
            const auto id = core::StageNodeId::create(name).value();
            return core::MountedStageNode{.key = {mount, {{}, {id}}},
                                          .authored = {stage_id, {id}},
                                          .occurrence = occurrence,
                                          .parent = std::nullopt,
                                          .authored_transform = {},
                                          .canvas = {},
                                          .attachments = {}};
        };
        yard.nodes = {node(rig, "rig"), node(lens, "lens")};
        yard.nodes[1].parent = rig;
        yard.nodes[1].attachments.emplace_back(core::Camera{projection});
        const auto named = [](const char* name) {
            return std::optional{core::StageOutputId::create(name).value()};
        };
        yard.outputs = {
            {.camera = camera_address,
             .target = core::SurfaceOutput{core::RenderSurfaceId::create("monitor").value()}},
            {.camera = camera_address, .target = core::ViewportOutput{}, .id = named("main")},
            {.camera = camera_address,
             .target = core::ViewportOutput{.bounds = {0.5f, 0, 0.5f, 0.5f}},
             .id = named("inset")},
            {.camera = camera_address, .target = core::ViewportOutput{}, .id = named("unplugged")}};
        for (std::uint32_t index = 0; index < yard.outputs.size(); ++index) {
            core::StageOutputSnapshot output{mount, lens, yard.outputs[index].target};
            output.authored_index = index;
            snapshot.outputs.push_back(output);
        }
    };
    auto context = std::make_shared<script::StageControllerContext>(rig, &harness.project());
    const auto run = [&](const char* source) {
        const auto invoked = scripts.invoke_controller_callback(
            environment.value(), {.source = source, .chunk_name = "controller-outputs"},
            harness.issuer(), std::nullopt, context, &snapshot, &samples);
        if (!invoked)
            UNSCOPED_INFO(invoked.error().message);
        return invoked.has_value();
    };

    mount_stage(core::StageSpace::World3D, core::Perspective3D{90, 1, 10});
    REQUIRE(run(R"lua(
ctx = __nt_controller_ctx
center = {u = 0.5, v = 0.5}
function near(a, b) assert(math.abs(a - b) < 1e-3, a .. " ~= " .. b) end
function fails(code, ...)
    local value, reason = ...
    assert(value == nil and reason == code, tostring(reason) .. " ~= " .. code)
end
fails("spatial.output_unavailable", ctx:viewport())
)lua"));
    context->set_outputs(&outputs);
    REQUIRE(run(R"lua(
local bounds = ctx:viewport()
assert(bounds.x == 0 and bounds.y == 0 and bounds.width == 200 and bounds.height == 100)
bounds = ctx:viewport({output = "inset"})
assert(bounds.x == 100 and bounds.width == 100 and bounds.height == 50)
assert(ctx:viewport({output = "monitor"}).width == 40)
fails("spatial.output_missing", ctx:viewport({output = "nowhere"}))
fails("spatial.output_unavailable", ctx:viewport({output = "unplugged"}))
fails("spatial.invalid_output_options", ctx:viewport({outputs = "main"}))
fails("spatial.invalid_output_options", ctx:world_to_screen({x = 0, y = 0, z = -2}, {zpos = 1}))
fails("spatial.requires_canvas_stage", ctx:screen_to_world(center))

-- Two units ahead, the 90 degree view is 4 high and 8 wide.
local p = ctx:world_to_screen({x = 1, y = 1, z = -2})
near(p.x, 125) near(p.y, 25) near(p.u, 0.625) near(p.v, 0.25) near(p.depth, 2)
assert(p.in_front and p.inside)
-- Off screen keeps its direction, and the clip planes bound `inside` only.
p = ctx:world_to_screen({x = -6, y = -3, z = -2})
assert(p.x < 0 and p.u < 0 and p.y > 100 and p.v > 1 and p.in_front and not p.inside)
p = ctx:world_to_screen({x = 0, y = 0, z = -0.5})
assert(p.u == 0.5 and p.in_front and not p.inside)
assert(not ctx:world_to_screen({x = 0, y = 0, z = -11}).inside)
p = ctx:world_to_screen({x = 1, y = 0, z = 3})
assert(p.depth == -3 and not p.in_front and not p.inside)
assert(p.x == nil and p.y == nil and p.u == nil and p.v == nil)
fails("spatial.perspective_singularity", ctx:world_to_screen({x = 1, y = 0, z = 0}))
fails("spatial.invalid_point", ctx:world_to_screen({x = 1, y = 0}))
-- Each output keeps its own aspect ratio and pixels.
p = ctx:world_to_screen({x = 1, y = 1, z = -2}, {output = "inset"})
near(p.x, 162.5) near(p.y, 12.5) near(p.u, 0.625)
p = ctx:world_to_screen({x = 1, y = 1, z = -2}, {output = "monitor"})
near(p.x, 40) near(p.y, 20)

-- The ray starts at the eye and meets the planes at its two distances.
local ray = ctx:screen_to_ray({x = 125, y = 25})
near(ray.direction.x / -ray.direction.z, 0.5) near(ray.direction.y / -ray.direction.z, 0.5)
near(ray.min_distance * -ray.direction.z, 1) near(ray.max_distance * -ray.direction.z, 10)
fails("spatial.point_outside_output", ctx:screen_to_ray({x = -1, y = 25}))
fails("spatial.invalid_point", ctx:screen_to_ray({x = 1, v = 0}))

-- Writes take effect at once: the parent's pose, then the lens.
ctx:root():set_position({x = 0, y = 0, z = 3})
near(ctx:world_to_screen({x = 0, y = 0, z = 0}).depth, 3)
near(ctx:screen_to_ray(center).origin.z, 3)
local lens = ctx:node("lens")
near(ctx:world_to_screen({x = 0, y = 3, z = 0}).v, 0)
assert(lens:set_fov(2 * math.deg(math.atan(2))))
near(ctx:world_to_screen({x = 0, y = 3, z = 0}).v, 0.25)
)lua"));

    SECTION("a blend replaces the Camera view")
    {
        outputs.blended = core::StageViewOverride{
            core::Perspective3D{90, 1, 10}, core::local_matrix({.position = {0, 0, 8}}).value()};
        CHECK(run("near(ctx:world_to_screen({x = 0, y = 0, z = 0}).depth, 8)"));
    }
    SECTION("an orthographic Camera has a valid eye plane")
    {
        mount_stage(core::StageSpace::World3D,
                    core::Orthographic3D{.vertical_size = 10, .near_clip = 0.5f, .far_clip = 10});
        CHECK(run(R"lua(
local p = ctx:world_to_screen({x = 0, y = 2.5, z = 3})
assert(p.depth == 0 and p.in_front and not p.inside) near(p.v, 0.25)
assert(ctx:world_to_screen({x = 0, y = 2.5, z = 2}).inside)
p = ctx:world_to_screen({x = 0, y = 2.5, z = 4})
assert(p.depth == -1 and not p.in_front and p.x == nil)
)lua"));
    }
    SECTION("a hidden default is still the default")
    {
        std::get<core::ViewportOutput>(snapshot.outputs[1].target).visible = false;
        CHECK(run(R"lua(
fails("spatial.output_hidden", ctx:viewport())
fails("spatial.output_hidden", ctx:pick_at(center))
assert(ctx:viewport({output = "inset"}))
)lua"));
    }
    SECTION("picks answer for the selected output only")
    {
        outputs.hit = FixedOutputs::Hit{mount,
                                        1,
                                        {.node = lens,
                                         .region = core::InputRegionId::create("dial").value(),
                                         .local_position = {1, 2, 3},
                                         .world_position = {4, 5, 6},
                                         .ray_distance = 7.f,
                                         .uv = Vec2{0.25f, 0.5f},
                                         .surface_normal = Vec3{0, 0, 1}}};
        REQUIRE(run(R"lua(
local hit = ctx:pick_at(center)
assert(hit.region == "dial" and hit.node and hit.uv.x == 0.25 and hit.ray_distance == 7)
assert(hit.local_position.z == 3 and hit.world_position.x == 4 and hit.surface_normal.z == 1)
-- The full viewport took the input, so the inset below it cannot claim a hit.
assert(select("#", ctx:pick_at(center, {output = "inset"})) == 1)
-- A Surface has its own pixels: 40 wide here.
fails("spatial.point_outside_output", ctx:pick_at({x = 41, y = 10}, {output = "monitor"}))
fails("spatial.point_outside_output", ctx:pick_at({x = 10, y = 10}, {output = "inset"}))
)lua"));
        // The pick saw what this Controller wrote.
        REQUIRE(outputs.picked_with);
        CHECK(outputs.picked_with->controllers.at(rig).transform.position == Vec3{0, 0, 3});
        CHECK(outputs.picked_with->controllers.at(lens).camera_fov.has_value());
    }
    SECTION("Canvas depth holds both ways")
    {
        context = std::make_shared<script::StageControllerContext>(rig, &harness.project());
        context->set_outputs(&outputs);
        mount_stage(core::StageSpace::Canvas2D, core::Canvas2D{{200, 100}, 2, 100});
        CHECK(run(R"lua(
ctx = __nt_controller_ctx
ctx:node("lens"):set_position({x = 20, y = 10, z = 0})
local p = ctx:world_to_screen({x = 120, y = 60})
near(p.x, 100) near(p.v, 0.5)
assert(p.depth == nil and p.in_front and p.inside)
for _, options in ipairs({{}, {zpos = 100}, {zpos = 100, zzoom = false}, {zpos = -50, zzoom = false, output = "inset"}}) do
    local at = ctx:screen_to_world({u = 0.2, v = 0.7}, options)
    local back = ctx:world_to_screen(at, options)
    near(back.u, 0.2) near(back.v, 0.7)
end
-- Twice as far, the Camera pans half as much and may zoom half as much.
near(ctx:screen_to_world(center, {zpos = 100}).x, 110)
near(ctx:world_to_screen({x = 120, y = 55}, {zpos = 100}).x, 120)
near(ctx:world_to_screen({x = 120, y = 55}, {zpos = 100, zzoom = false}).x, 110)
fails("spatial.invalid_parallax", ctx:world_to_screen({x = 0, y = 0}, {zpos = -100}))
fails("spatial.requires_world_stage", ctx:screen_to_ray(center))
)lua"));
    }
}

TEST_CASE("Stage Controller engine budgets equal the contract", "[stage-controller-contract]")
{
    const auto contract = load_contract();
    const auto& budgets = contract.at("budgets");
    CHECK(budgets.at("instructionsPerCall").as<std::uint64_t>() ==
          script::stage_controller_instruction_budget);
    CHECK(budgets.at("millisecondsPerCall").as<std::int64_t>() ==
          script::stage_controller_call_time_budget.count());
    CHECK(budgets.at("transientNodesPerController").as<std::uint64_t>() ==
          core::default_stage_controller_transient_nodes);
    CHECK(budgets.at("transientNodesGlobal").as<std::uint64_t>() ==
          core::max_stage_transient_nodes);
    CHECK(budgets.at("liveModelsPerController").as<std::uint64_t>() ==
          core::max_stage_controller_live_models);
    CHECK(budgets.at("sfxVoicesPerController").as<std::uint64_t>() ==
          RuntimeAudioAdapter::max_controller_voices);
    std::set<std::string> described;
    for (const auto& entry : budgets.at("descriptions").object_range())
        described.insert(std::string(entry.key()));
    std::set<std::string> declared;
    for (const auto& entry : budgets.object_range())
        if (entry.key() != "descriptions")
            declared.insert(std::string(entry.key()));
    CHECK(described == declared);
}

TEST_CASE("Stage Controller authority profiles match the contract descriptors",
          "[stage-controller-contract]")
{
    const auto contract = load_contract();
    const std::vector<std::pair<std::string, runtime::RuntimeCapabilityProfile>> profiles{
        {"StageControllerAmbient", runtime::RuntimeCapabilityProfile::StageControllerAmbient},
        {"StageControllerActivity", runtime::RuntimeCapabilityProfile::StageControllerActivity}};
    REQUIRE(contract.at("authority").size() == profiles.size());
    for (const auto& [name, profile] : profiles) {
        INFO(name);
        const auto& entry = contract.at("authority").at(name);
        const auto descriptor = runtime::describe(profile);
        CHECK(entry.at("mayYield").as<bool>() == descriptor.may_yield);
        CHECK(string_set(entry.at("queryGroups")) == groups_from_mask(descriptor.query_groups));
        CHECK(string_set(entry.at("commandGroups")) == groups_from_mask(descriptor.command_groups));
    }
}

namespace {

// A Stage with one input-region child under the camera root and a controller on the child.
struct ControllerStage {
    jsoncons::json document = minimal_project_document();
    std::string stage_id;

    explicit ControllerStage(const std::string& script_id)
    {
        document["inputActions"] = jsoncons::json::object(
            {{"move_right", jsoncons::json::object(
                                {{"keyboard", jsoncons::json::array({"right"})},
                                 {"gamepad", jsoncons::json::array({"gamepad_dpad_right"})}})}});
        document["properties"].push_back(
            jsoncons::json::object({{"id", "count"},
                                    {"label", "Count"},
                                    {"description", ""},
                                    {"scope", "global"},
                                    {"type", "integer"},
                                    {"enumValues", jsoncons::json::array()},
                                    {"nullable", false},
                                    {"defaultValue", 7}}));
        auto& stage = document["stages"][0];
        stage["id"] = "controller-stage";
        document["roomStageMounts"]["start"][0]["stage"]["id"] = "controller-stage";
        stage_id = "controller-stage";
        jsoncons::json child = jsoncons::json::object(
            {{"id", "child"},
             {"controller",
              jsoncons::json::object(
                  {{"script", jsoncons::json::object({{"kind", "script"}, {"id", script_id}})},
                   {"fixedStepMs", 10}})}});
        child["inputRegion"] = jsoncons::json::object(
            {{"shape", "rect"},
             {"rect",
              jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 40}, {"height", 40}})}});
        stage["nodes"][0]["children"] = jsoncons::json::array({child});
    }
};

core::StageMount controller_mount(const core::SessionState& state, const std::string& stage_id)
{
    return core::StageMount{
        {state.shell_presentation_owner(), core::StageMountSlotId::create("controller").value()},
        core::StageId::create(stage_id).value()};
}

const core::MountedStageNode& find_node(const core::StageSnapshot& snapshot, std::string_view name)
{
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (node.authored.path.back().text() == name)
                return node;
    FAIL("Missing Stage node " << name);
    std::abort();
}

} // namespace

TEST_CASE("Stage Controller lifecycle export dispatch matches the contract",
          "[stage-controller-contract]")
{
    const auto contract = load_contract();
    const auto& exports = contract.at("lifecycle").at("exports");

    std::set<std::string_view> registered(std::begin(controller_callback_names),
                                          std::end(controller_callback_names));
    std::set<std::string_view> declared;
    for (const auto& item : exports.array_range())
        declared.insert(item.at("name").as<std::string_view>());
    CHECK(registered == declared);

    // Every contract export records its name and argument types when the host dispatches it.
    std::string module = "local M = {}\n";
    std::map<std::string, std::string> expected_arguments;
    for (const auto& item : exports.array_range()) {
        const auto name = item.at("name").as<std::string>();
        std::string types;
        for (const auto& param : item.at("params").array_range()) {
            if (param.contains("optional") && param.at("optional").as<bool>())
                continue;
            types += (types.empty() ? "" : ",") + lua_type_for(param.at("type").as<std::string>());
        }
        expected_arguments[name] = types;
        module += "M." + name +
                  " = function(...)\n"
                  "    local types = {}\n"
                  "    for i = 1, select('#', ...) do types[i] = type((select(i, ...))) end\n"
                  "    print('CB:" +
                  name +
                  ":' .. table.concat(types, ','))\n"
                  "    local event = select(2, ...)\n"
                  "    if type(event) == 'table' then\n";
        for (const auto& field :
             contract.at("events").at("PointerEvent").at("fields").array_range()) {
            const auto presence = field.at("presence").as<std::string>();
            const auto field_name = field.at("name").as<std::string>();
            // Presence rules that hold under pointer lock, checked as both present and absent.
            if (presence != "always")
                module += "        if event.locked then assert((event." + field_name +
                          " ~= nil) == " +
                          ((presence == "wheel" && name == "on_wheel") ||
                                   (presence == "locked-move" && name == "on_pointer_move")
                               ? "true"
                               : "false") +
                          ", 'locked " + field_name + "') end\n";
            if (presence == "always" || presence == "unlocked" ||
                (presence == "wheel" && name == "on_wheel")) {
                if (presence == "unlocked")
                    module += "        if not event.locked then\n";
                const auto field_type = field.at("type").as<std::string>();
                if (field_type.ends_with("|nil"))
                    module += "        assert(event." + field_name + " == nil or type(event." +
                              field_name + ") == 'userdata', '" + field_name + "')\n";
                else
                    module += "        assert(type(event." + field_name + ") == '" +
                              lua_type_for(field_type) + "', '" + field_name + "')\n";
                if (presence == "unlocked")
                    module += "        end\n";
            }
        }
        module += "    end\n"
                  "    if '" +
                  name + "' == 'on_fixed_update' or '" + name +
                  "' == 'on_update' then assert(select(2, ...) > 0) end\n"
                  "    if '" +
                  name +
                  "' == 'on_action' then assert((...):request_pointer_lock()) end\n"
                  "    return false\n"
                  "end\n";
    }
    module += "return M\n";

    ControllerStage fixture("controller");
    add_module(fixture.document, "controller", module);
    add_hud_layout(fixture.document, "hud");
    fixture.document["stages"][0]["nodes"][0]["children"][0]["controller"]["hudLayout"] =
        jsoncons::json::object({{"kind", "layout"}, {"id", "hud"}});
    Harness harness(fixture.document);
    assets::AssetManager sources;
    std::vector<std::string> callbacks;
    StageControllerHost host;
    REQUIRE(
        host.initialize(harness.project(), sources, [&](const script::ScriptDebugMessage& message) {
            if (message.message.starts_with("CB:"))
                callbacks.push_back(message.message);
        }));

    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(*harness.project().spatial(),
                                  {controller_mount(harness.state(), fixture.stage_id)}));
    const auto& snapshot = occurrences.snapshot();
    const auto& child = find_node(snapshot, "child");
    core::StageEvaluationSamples samples;
    core::RuntimeClock clock;
    auto tick = clock.advance(0.020, false, false);
    REQUIRE(tick);
    auto frame = host.advance(snapshot, tick.value(), harness.issuer(), samples, false);
    for (const auto& diagnostic : frame.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(frame.diagnostics.empty());

    REQUIRE(host.queue_ui_event(child.occurrence, core::LayoutMountOccurrenceId::from_number(1),
                                "ping",
                                core::PersistableValue{core::PersistableValue::Object{
                                    {"value", core::PersistableValue{true}}}}));
    tick = clock.advance(0.020, false, false);
    REQUIRE(tick);
    CHECK(
        host.advance(snapshot, tick.value(), harness.issuer(), samples, false).diagnostics.empty());

    samples.controllers = host.samples();
    const auto key_down = host.route_key(snapshot, core::StageControllerKey::Right, true, false,
                                         harness.issuer(), samples);
    CHECK(key_down.diagnostics.empty());
    samples.controllers = host.samples();
    const auto key_up = host.route_key(snapshot, core::StageControllerKey::Right, false, false,
                                       harness.issuer(), samples);
    CHECK(key_up.diagnostics.empty());
    samples.controllers = host.samples();
    const auto action =
        host.route_action(snapshot, "move_right", true, false, harness.issuer(), samples);
    CHECK(action.diagnostics.empty());

    const core::SpatialHitResult hit{child.occurrence,
                                     core::InputRegionId::create("child").value(),
                                     {},
                                     {},
                                     std::nullopt,
                                     std::nullopt,
                                     std::nullopt};
    for (const auto kind : {WorldPointerEventKind::MouseDown, WorldPointerEventKind::MouseMove,
                            WorldPointerEventKind::MouseUp, WorldPointerEventKind::MouseWheel}) {
        samples.controllers = host.samples();
        WorldPointerEvent event{
            .kind = kind, .reference_position = {10.f, 20.f}, .primary = true, .admitted = true};
        if (kind == WorldPointerEventKind::MouseWheel)
            event.wheel_delta = {0.25f, -2.f};
        const auto routed =
            host.route_pointer(snapshot, event, hit, false, harness.issuer(), samples);
        CHECK(routed.diagnostics.empty());
    }

    host.acquire_pointer_lock(false);
    REQUIRE(host.pointer_lock_state() == core::StagePointerLockState::Acquired);
    for (const auto kind : {WorldPointerEventKind::MouseDown, WorldPointerEventKind::MouseMove,
                            WorldPointerEventKind::MouseUp, WorldPointerEventKind::MouseWheel}) {
        const auto routed = host.route_pointer(
            snapshot, {.kind = kind, .primary = true, .admitted = true, .locked = true},
            std::nullopt, false, harness.issuer(), samples);
        for (const auto& diagnostic : routed.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        CHECK(routed.diagnostics.empty());
        CHECK(routed.consumed);
    }

    std::map<std::string, std::string> observed;
    for (const auto& callback : callbacks) {
        const auto split = callback.find(':', 3);
        REQUIRE(split != std::string::npos);
        observed.emplace(callback.substr(3, split - 3), callback.substr(split + 1));
    }
    CHECK(observed == expected_arguments);
}

TEST_CASE("Stage Controller durable handle methods require Ambient authority",
          "[stage-controller-contract]")
{
    const auto contract = load_contract();
    const auto& authority = contract.at("authority");
    REQUIRE(authority.at("StageControllerAmbient").at("durableHandleMethods").as<bool>());
    REQUIRE_FALSE(authority.at("StageControllerActivity").at("durableHandleMethods").as<bool>());

    // Both authorities run the same host; only the read-only flag changes the issued profile.
    for (const bool ambient : {true, false}) {
        INFO((ambient ? "StageControllerAmbient" : "StageControllerActivity"));
        ControllerStage fixture("controller");
        add_module(fixture.document, "controller",
                   std::string(R"(
            return {
                on_mount = function(ctx)
                    local root = assert(ctx:root())
                    assert(root:set_position(1, 0, 0))
                    assert(not ctx:finish('done'))
                    assert(not ctx:cancel())
                    )") +
                       (ambient ? R"(
                    assert(root:commit_transform())
                    assert(Game.set_prop('count', 8))
                    )"
                                : R"(
                    assert(not root:commit_transform())
                    assert(not Game.set_prop('count', 9))
                    )") +
                       R"(
                end,
            }
        )");
        Harness harness(fixture.document);
        assets::AssetManager sources;
        StageControllerHost host;
        REQUIRE(host.initialize(harness.project(), sources));
        core::StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(*harness.project().spatial(),
                                      {controller_mount(harness.state(), fixture.stage_id)}));
        core::StageEvaluationSamples samples;
        core::RuntimeClock clock;
        auto tick = clock.advance(0.016, false, false);
        REQUIRE(tick);
        auto frame =
            host.advance(occurrences.snapshot(), tick.value(), harness.issuer(), samples, !ambient);
        for (const auto& diagnostic : frame.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        CHECK(frame.diagnostics.empty());
        CHECK(frame.batches.empty() != ambient);
        CHECK_FALSE(frame.activity_completion.has_value());
        const auto& node = find_node(occurrences.snapshot(), "child");
        REQUIRE(host.samples().contains(node.occurrence));
        CHECK(host.samples().at(node.occurrence).transform.position == Vec3{1, 0, 0});
    }
}

TEST_CASE("Stage Controller trigger_blink resolves Character roots and unique cast anchors",
          "[stage-controller-contract]")
{
    ControllerStage fixture("controller");
    auto& stage = fixture.document["stages"][0];
    auto& child = stage["nodes"][0]["children"][0];
    child["children"] = jsoncons::json::array({
        jsoncons::json::object({{"id", "hero-anchor"}}),
        jsoncons::json::object({{"id", "shared-anchor"}}),
        jsoncons::json::object({{"id", "plain"}}),
    });
    // Minimal character cast entries: one unique anchor, two sharing an anchor.
    auto parsed_cast = core::json_access::parse(R"([
        {"id":"hero-cast","node":["camera","child","hero-anchor"],"character":{"kind":"character","id":"hero"},"visible":true,"condition":{"kind":"always"}},
        {"id":"ambig-a","node":["camera","child","shared-anchor"],"character":{"kind":"character","id":"hero"},"visible":true,"condition":{"kind":"always"}},
        {"id":"ambig-b","node":["camera","child","shared-anchor"],"character":{"kind":"character","id":"sidekick"},"visible":true,"condition":{"kind":"always"}}
    ])");
    REQUIRE(parsed_cast);
    stage.insert_or_assign("cast", std::move(parsed_cast).value());
    fixture.document["definitions"]["characters"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "hero"},
         {"displayName",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "message"}, {"id", 1}})}})},
         {"dialogue", jsoncons::json::object({{"name", "Hero"},
                                              {"nameColor", nullptr},
                                              {"textColor", nullptr},
                                              {"styleClass", ""}})},
         {"defaults",
          jsoncons::json::object(
              {{"appearanceId", nullptr}, {"profileId", "stage"}, {"expressionId", "neutral"}})},
         {"profiles",
          jsoncons::json::array({jsoncons::json::object(
              {{"id", "stage"},
               {"defaultPoseId", "idle"},
               {"animationClips", jsoncons::json::array()},
               {"layers", jsoncons::json::array(
                              {jsoncons::json::object({{"id", "body"}, {"role", "body"}})})},
               {"poses",
                jsoncons::json::array({jsoncons::json::object(
                    {{"id", "idle"},
                     {"layers", jsoncons::json::array({jsoncons::json::object(
                                    {{"layerId", "body"},
                                     {"visual", nullptr},
                                     {"material", nullptr},
                                     {"offset", jsoncons::json::object({{"x", 0}, {"y", 0}})},
                                     {"scale", 1},
                                     {"anchor", jsoncons::json::object({{"x", 0.5}, {"y", 1}})},
                                     {"visible", true}})})}})})}})})},
         {"expressions", jsoncons::json::array({jsoncons::json::object(
                             {{"id", "neutral"}, {"profiles", jsoncons::json::array()}})})},
         {"appearances", jsoncons::json::array()},
         {"gestures", jsoncons::json::array()},
         {"initialWorldState",
          jsoncons::json::object({{"location", jsoncons::json::object({{"kind", "unplaced"}})},
                                  {"enabled", true},
                                  {"visible", true}})},
         {"properties", jsoncons::json::array()},
         {"propertyAssignments", jsoncons::json::array()},
         {"traits", jsoncons::json::array()},
         {"inventories", jsoncons::json::array()}})});
    auto sidekick = fixture.document["definitions"]["characters"][0];
    sidekick["id"] = "sidekick";
    fixture.document["definitions"]["characters"].push_back(std::move(sidekick));
    add_module(fixture.document, "controller", R"(
        return {
            on_mount = function(ctx)
                local anchor = assert(ctx:node('hero-anchor'))
                local ok, err = anchor:trigger_blink()
                assert(ok == true and err == nil)
                local shared = assert(ctx:node('shared-anchor'))
                local ok2, err2 = shared:trigger_blink()
                assert(ok2 == nil and err2 == 'character.blink_unavailable')
                local plain = assert(ctx:node('plain'))
                local ok3, err3 = plain:trigger_blink()
                assert(ok3 == nil and err3 == 'character.blink_unavailable')
            end,
        }
    )");
    Harness harness(fixture.document);
    assets::AssetManager sources;
    StageControllerHost host;
    REQUIRE(host.initialize(harness.project(), sources));
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(*harness.project().spatial(),
                                  {controller_mount(harness.state(), fixture.stage_id)}));
    core::StageSnapshot snapshot = occurrences.snapshot();
    // Mount the lowered Character child occurrence that a Room/Stage projection produces.
    const auto& anchor = find_node(snapshot, "hero-anchor");
    const auto mount_key = anchor.key.mount;
    const auto stage_id = core::StageId::create(fixture.stage_id).value();
    const auto cast_id = core::StageCastEntryId::create("hero-cast").value();
    const auto& stage_def = harness.project().spatial()->stages.at(stage_id);
    REQUIRE(stage_def.cast.size() == 3);
    REQUIRE(stage_def.cast.front().id == cast_id);
    const auto cast_address = core::stage_cast_model_address(stage_id, stage_def.cast.front());
    const core::StageNodeKey cast_key{mount_key, cast_address};
    const auto cast_occurrence = core::StageOccurrenceId::from_number(9001);
    core::MountedStageNode lowered{cast_key,
                                   core::AuthoredStageNodeId{stage_id, cast_address.terminal},
                                   cast_occurrence,
                                   anchor.occurrence,
                                   {},
                                   {},
                                   {},
                                   true};
    snapshot.stages.front().nodes.push_back(lowered);
    snapshot.semantic_bindings.emplace(
        cast_key, core::StageCharacterBinding{
                      core::stage_cast_actor_key(stage_id, cast_id),
                      core::CharacterId::create("hero").value(),
                      core::CharacterPresentationProfileId::create("stage").value(), std::nullopt});
    std::vector<core::StageOccurrenceId> triggered;
    host.set_character_blink_trigger([&](core::StageOccurrenceId id) {
        triggered.push_back(id);
        return true;
    });
    core::StageEvaluationSamples samples;
    core::RuntimeClock clock;
    auto tick = clock.advance(0.016, false, false);
    REQUIRE(tick);
    auto frame = host.advance(snapshot, tick.value(), harness.issuer(), samples, false);
    REQUIRE(frame.diagnostics.size() == 2);
    for (const auto& diagnostic : frame.diagnostics)
        CHECK(diagnostic.code == "character.blink_unavailable");
    REQUIRE(triggered.size() == 1);
    CHECK(triggered.front() == cast_occurrence);
    CHECK(frame.batches.empty());
}

TEST_CASE("Stage Controller analog_axis and stick enforce contract, clock domains, and clears",
          "[stage-controller-contract][gamepad-analog]")
{
    ControllerStage fixture("gameplay-ctrl");
    fixture.document["stages"][0]["nodes"][0]["children"].push_back(jsoncons::json::object(
        {{"id", "unscaled-child"},
         {"controller",
          jsoncons::json::object(
              {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "unscaled-ctrl"}})},
               {"clock", "unscaled"},
               {"fixedStepMs", 10}})}}));

    const std::string probe = R"(
        local M = {}
        local function sample(ctx)
            local lx = ctx.input:analog_axis('left_x')
            local ly = ctx.input:analog_axis('left_y', 0.2)
            local lt = ctx.input:analog_axis('left_trigger', 0.2)
            local s = ctx.input:stick('left', 0.2)
            print('ANALOG:' .. TAG .. ':' ..
                  string.format('%.4f,%.4f,%.4f,%.4f,%.4f', lx, ly, lt, s.x, s.y))
        end
        M.on_mount = function(ctx)
            local v, err = ctx.input:analog_axis('bogus')
            assert(v == nil and err == 'spatial.invalid_analog_axis')
            v, err = ctx.input:stick('bogus')
            assert(v == nil and err == 'spatial.invalid_stick')
            for _, bad in ipairs({-0.1, 1.0, 1.5, '0.2', 0/0, math.huge}) do
                v, err = ctx.input:analog_axis('left_x', bad)
                assert(v == nil and err == 'spatial.invalid_deadzone')
                v, err = ctx.input:stick('left', bad)
                assert(v == nil and err == 'spatial.invalid_deadzone')
            end
            sample(ctx)
        end
        M.on_update = function(ctx, _dt)
            sample(ctx)
        end
        return M
    )";
    std::string gameplay_src = probe;
    gameplay_src.replace(gameplay_src.find("TAG"), 3, "'G'");
    std::string unscaled_src = probe;
    unscaled_src.replace(unscaled_src.find("TAG"), 3, "'U'");
    add_module(fixture.document, "gameplay-ctrl", gameplay_src);
    add_module(fixture.document, "unscaled-ctrl", unscaled_src);

    Harness harness(fixture.document);
    assets::AssetManager sources;
    std::map<std::string, std::string> last_sample;
    StageControllerHost host;
    REQUIRE(
        host.initialize(harness.project(), sources, [&](const script::ScriptDebugMessage& message) {
            if (message.message.starts_with("ANALOG:G:"))
                last_sample["G"] = message.message.substr(9);
            else if (message.message.starts_with("ANALOG:U:"))
                last_sample["U"] = message.message.substr(9);
        }));

    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(*harness.project().spatial(),
                                  {controller_mount(harness.state(), fixture.stage_id)}));
    const auto& snapshot = occurrences.snapshot();
    core::StageEvaluationSamples samples;
    core::RuntimeClock clock;

    auto step = [&](bool paused) {
        auto tick = clock.advance(0.016, paused, false);
        REQUIRE(tick);
        auto frame = host.advance(snapshot, tick.value(), harness.issuer(), samples, false);
        REQUIRE(frame.diagnostics.empty());
        CHECK(frame.batches.empty());
    };

    step(false);
    CHECK(last_sample["G"] == "0.0000,0.0000,0.0000,0.0000,0.0000");
    CHECK(last_sample["U"] == "0.0000,0.0000,0.0000,0.0000,0.0000");

    // Feed live normalized sample: left stick (0.36, 0.48) -> radial deadzone 0.2 yields (0.3,
    // 0.4); left_trigger 0.6 -> scalar deadzone 0.2 yields 0.5; left_y 0.48 -> scalar deadzone 0.2
    // yields 0.35.
    core::StageControllerAnalogState state;
    state.set(core::StageControllerAnalogAxis::LeftX, 0.36f);
    state.set(core::StageControllerAnalogAxis::LeftY, 0.48f);
    state.set(core::StageControllerAnalogAxis::LeftTrigger, 0.6f);
    host.update_analog(snapshot, state, false);
    step(false);
    CHECK(last_sample["G"] == "0.3600,0.3500,0.5000,0.3000,0.4000");
    CHECK(last_sample["U"] == "0.3600,0.3500,0.5000,0.3000,0.4000");

    // Gameplay pause zeroes gameplay-clock Controllers while leaving unscaled-clock Controllers
    // active.
    host.update_analog(snapshot, state, true);
    step(true);
    CHECK(last_sample["U"] == "0.3600,0.3500,0.5000,0.3000,0.4000");
    // Unpause without a fresh admitted sample keeps gameplay-clock Controller at zero.
    step(false);
    CHECK(last_sample["G"] == "0.0000,0.0000,0.0000,0.0000,0.0000");
    CHECK(last_sample["U"] == "0.3600,0.3500,0.5000,0.3000,0.4000");

    // Fresh admitted sample restores gameplay-clock Controller.
    host.update_analog(snapshot, state, false);
    step(false);
    CHECK(last_sample["G"] == "0.3600,0.3500,0.5000,0.3000,0.4000");

    // Focus loss / blocking UI / modal entry / device removal clears ALL Controllers including
    // unscaled.
    host.clear_analog(false);
    step(false);
    CHECK(last_sample["G"] == "0.0000,0.0000,0.0000,0.0000,0.0000");
    CHECK(last_sample["U"] == "0.0000,0.0000,0.0000,0.0000,0.0000");
}

TEST_CASE("Stage Controller pointer lock has one eligible owner and never returns by itself",
          "[stage-controller-contract][pointer-lock]")
{
    using State = core::StagePointerLockState;
    using Reason = core::StagePointerLockReason;
    ControllerStage fixture("owner");
    fixture.document["stages"][0]["nodes"][0]["children"].push_back(jsoncons::json::object(
        {{"id", "rival"},
         {"controller",
          jsoncons::json::object(
              {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "rival"}})},
               {"clock", "unscaled"}})}}));
    // Keys drive both Controllers: A asks, B releases, C faults. The owner also asks or captures on
    // a press, and both orders must exclude the other.
    const std::string source = R"(
        local function result(value, code) return value and 'true' or tostring(code) end
        return {
          on_key_down = function(ctx, key)
            if key == ASK then print('L:ask:' .. TAG .. result(ctx:request_pointer_lock())) end
            if key == 'b' then
              print('L:release:' .. TAG .. result(ctx:release_pointer_lock()) ..
                    ':' .. ctx:pointer_lock_state())
            end
            if key == 'c' and TAG == 'owner:' then error('boom') end
          end,
          on_pointer_down = function(ctx, event)
            if event.locked then
              print('L:locked:' .. TAG .. result(ctx:capture_pointer()) .. ':' ..
                    tostring(ctx:pointer_target()) .. ':' .. tostring(ctx.input:pointer()))
            elseif event.secondary then
              assert(ctx:request_pointer_lock())
              print('L:lock-capture:' .. TAG .. result(ctx:capture_pointer()))
              assert(ctx:release_pointer_lock())
            else
              assert(ctx:capture_pointer())
              print('L:capture-lock:' .. TAG .. result(ctx:request_pointer_lock()))
            end
            return true
          end,
          on_pointer_move = function(ctx, event)
            if event.locked then
              print(string.format('L:move:%s%g,%g', TAG, event.dx, event.dy))
            end
          end,
          on_pointer_lock_changed = function(ctx, state, reason)
            print('L:' .. state .. ':' .. TAG .. reason .. ':' .. ctx:pointer_lock_state())
          end,
        }
    )";
    const auto module = [&](const std::string& tag, const std::string& key) {
        return "local TAG, ASK = '" + tag + "', '" + key + "'\n" + source;
    };
    add_module(fixture.document, "owner", module("owner:", "a"));
    add_module(fixture.document, "rival", module("rival:", "d"));
    Harness harness(fixture.document);
    assets::AssetManager sources;
    std::vector<std::string> log;
    StageControllerHost host;
    REQUIRE(
        host.initialize(harness.project(), sources, [&](const script::ScriptDebugMessage& message) {
            if (message.message.starts_with("L:"))
                log.push_back(message.message.substr(2));
        }));
    core::StageOccurrences occurrences;
    const auto mount = controller_mount(harness.state(), fixture.stage_id);
    REQUIRE(occurrences.recompose(*harness.project().spatial(), {mount}));
    const auto snapshot = occurrences.snapshot();
    const auto& owner = find_node(snapshot, "child");
    const core::SpatialHitResult hit{owner.occurrence,
                                     core::InputRegionId::create("child").value(),
                                     {},
                                     {},
                                     std::nullopt,
                                     std::nullopt,
                                     std::nullopt};
    core::StageEvaluationSamples samples;
    core::RuntimeClock clock;
    const auto step = [&](bool paused = false) {
        auto tick = clock.advance(0.016, paused, false);
        REQUIRE(tick);
        return host.advance(snapshot, tick.value(), harness.issuer(), samples).diagnostics.size();
    };
    const auto press = [&](core::StageControllerKey key) {
        auto down = host.route_key(snapshot, key, true, false, harness.issuer(), samples);
        (void)host.route_key(snapshot, key, false, false, harness.issuer(), samples);
        return down.diagnostics.size();
    };
    const auto pointer = [&](WorldPointerEvent event) {
        event.admitted = true;
        const auto routed =
            host.route_pointer(snapshot, event, event.locked ? std::nullopt : std::optional{hit},
                               false, harness.issuer(), samples);
        for (const auto& diagnostic : routed.diagnostics)
            FAIL_CHECK(diagnostic.message);
    };
    using Log = std::vector<std::string>;
    const auto take = [&] { return std::exchange(log, {}); };
    using Key = core::StageControllerKey;
    REQUIRE(step() == 0);

    // Capture and lock exclude each other in either order.
    pointer({.kind = WorldPointerEventKind::MouseDown, .primary = true});
    CHECK(host.capture_active());
    (void)press(Key::D);
    CHECK(host.pointer_lock_state() == State::Released);
    pointer({.kind = WorldPointerEventKind::MouseUp, .primary = true});
    pointer({.kind = WorldPointerEventKind::MouseDown, .secondary = true});
    CHECK_FALSE(host.capture_active());
    CHECK(host.pointer_lock_state() == State::Released);
    CHECK(take() == Log{"capture-lock:owner:stage.pointer_lock_unavailable",
                        "ask:rival:stage.pointer_lock_unavailable",
                        "lock-capture:owner:stage.pointer_capture_unavailable"});

    (void)press(Key::A);
    (void)press(Key::D);
    CHECK(host.pointer_lock_state() == State::Pending);
    host.acquire_pointer_lock(false);
    host.update_pointer(snapshot, Vec2{5, 5}, false);
    pointer({.kind = WorldPointerEventKind::MouseDown, .primary = true, .locked = true});
    pointer({.kind = WorldPointerEventKind::MouseMove,
             .locked = true,
             .relative_motion = {3.5f, -2.f}});
    CHECK(take() == Log{"ask:owner:true", "ask:rival:stage.pointer_lock_unavailable",
                        "pending:owner:requested:acquired", "acquired:owner:granted:acquired",
                        "locked:owner:stage.pointer_capture_unavailable:nil:nil",
                        "move:owner:3.5,-2"});

    // Ordinary input clearing keeps the lock. An interruption ends it until a new request.
    host.clear_input();
    CHECK(host.pointer_lock_state() == State::Acquired);
    host.end_pointer_lock(Reason::Escape);
    REQUIRE(step() == 0);
    REQUIRE(step() == 0);
    CHECK(host.pointer_lock_state() == State::Released);
    CHECK(take() == Log{"released:owner:escape:released"});

    (void)press(Key::A);
    host.end_pointer_lock(Reason::Focus);
    REQUIRE(step() == 0);
    CHECK(take() ==
          Log{"ask:owner:true", "pending:owner:requested:denied", "denied:owner:focus:denied"});

    // Browser answers. Each request has its own identity, so a late answer cannot be reused.
    (void)press(Key::A);
    const auto refused = host.pointer_lock_request();
    CHECK(refused != 0);
    host.end_pointer_lock(Reason::Refused);
    CHECK(host.pointer_lock_request() == 0);
    REQUIRE(step() == 0);
    CHECK(take().back() == "denied:owner:refused:denied");
    (void)press(Key::A);
    CHECK(host.pointer_lock_request() > refused);
    host.acquire_pointer_lock(false);
    host.end_pointer_lock(Reason::Browser);
    REQUIRE(step() == 0);
    CHECK(take().back() == "released:owner:browser:released");
    CHECK(host.pointer_lock_state() == State::Released);

    // A paused gameplay clock denies and releases.
    (void)press(Key::A);
    host.acquire_pointer_lock(true);
    CHECK(host.pointer_lock_state() == State::Released);
    (void)press(Key::A);
    host.acquire_pointer_lock(false);
    REQUIRE(step(true) == 0);
    CHECK(host.pointer_lock_state() == State::Released);
    CHECK(take().back() == "released:owner:paused:released");

    (void)press(Key::A);
    host.acquire_pointer_lock(false);
    (void)press(Key::B);
    CHECK(host.pointer_lock_state() == State::Released);
    REQUIRE(step() == 0);
    CHECK(take().back() == "released:owner:requested:released");

    // A Stage that stops admitting input loses the lock before the next locked event.
    (void)press(Key::A);
    host.acquire_pointer_lock(false);
    auto hidden = snapshot;
    for (auto& output : hidden.outputs)
        if (auto* viewport = std::get_if<core::ViewportOutput>(&output.target))
            viewport->admits_input = false;
    (void)host.route_pointer(
        hidden, {.kind = WorldPointerEventKind::MouseMove, .admitted = true, .locked = true},
        std::nullopt, false, harness.issuer(), samples);
    CHECK(host.pointer_lock_state() == State::Released);
    CHECK(take().back() == "released:owner:blocked:released");

    // A fault releases it, and another Controller can then ask.
    (void)press(Key::A);
    host.acquire_pointer_lock(false);
    CHECK(press(Key::C) == 1);
    CHECK(host.pointer_lock_state() == State::Released);
    (void)press(Key::D);
    host.acquire_pointer_lock(false);
    REQUIRE(host.pointer_lock_state() == State::Acquired);

    // A replacement occurrence does not inherit the lock.
    REQUIRE(occurrences.recompose(*harness.project().spatial(), {}));
    REQUIRE(occurrences.recompose(*harness.project().spatial(), {mount}));
    auto tick = clock.advance(0.016, false, false);
    REQUIRE(tick);
    (void)host.advance(occurrences.snapshot(), tick.value(), harness.issuer(), samples);
    CHECK(host.pointer_lock_state() == State::Released);
}

TEST_CASE("Stage Controllers receive forwarded camera feed input through one pointer path",
          "[stage-controller-contract][camera_feed]")
{
    using Kind = WorldPointerEventKind;
    ControllerStage fixture("controller");
    add_module(fixture.document, "controller", R"(
        local function note(name, event)
          print(string.format('L:%s %s %g,%g %s %s %s%s', name, tostring(event.output), event.x,
            event.y, tostring(event.inside), tostring(event.region), event.node and 'node' or '-',
            event.local_position and ' detail' or ''))
        end
        return {
          on_pointer_down = function(ctx, event)
            note('down', event)
            if event.primary then return ctx:capture_pointer() end
          end,
          on_pointer_move = function(ctx, event) note('move', event) end,
          on_pointer_up = function(ctx, event) note('up', event) end,
          on_key_down = function(ctx, key)
            local p = ctx:pointer()
            print('L:key ' .. key .. (p and string.format(' %g,%g', p.x, p.y) or ' nil') ..
              (ctx:is_down('w') and ' held' or ''))
          end,
          on_action = function(ctx, name) print('L:action ' .. name) end,
        }
    )");
    Harness harness(fixture.document);
    assets::AssetManager sources;
    std::vector<std::string> log;
    StageControllerHost host;
    REQUIRE(
        host.initialize(harness.project(), sources, [&](const script::ScriptDebugMessage& message) {
            if (message.message.starts_with("L:"))
                log.push_back(message.message.substr(2));
        }));
    core::StageOccurrences occurrences;
    const auto mount = controller_mount(harness.state(), fixture.stage_id);
    REQUIRE(occurrences.recompose(*harness.project().spatial(), {mount}));
    // Two forwarding Surfaces on a Stage whose own viewport takes no input.
    auto snapshot = occurrences.snapshot();
    REQUIRE_FALSE(snapshot.outputs.empty());
    for (auto& output : snapshot.outputs)
        if (auto* viewport = std::get_if<core::ViewportOutput>(&output.target))
            viewport->admits_input = false;
    const auto endpoint = [&](const char* name) {
        return core::StageSurfaceEndpoint{mount.key, core::RenderSurfaceId::create(name).value()};
    };
    for (const char* name : {"closeup", "wide"}) {
        auto output = snapshot.outputs.front();
        core::SurfaceOutput target{.surface = endpoint(name).surface};
        target.forward_input = true;
        output.target = target;
        snapshot.outputs.push_back(std::move(output));
    }
    const core::SpatialHitResult hit{find_node(snapshot, "child").occurrence,
                                     core::InputRegionId::create("child").value(),
                                     {},
                                     {},
                                     std::nullopt,
                                     std::nullopt,
                                     std::nullopt};
    core::StageEvaluationSamples samples;
    core::RuntimeClock clock;
    auto tick = clock.advance(0.016, false, false);
    REQUIRE(tick);
    REQUIRE(host.advance(snapshot, tick.value(), harness.issuer(), samples).diagnostics.empty());
    const auto send = [&](Kind kind, Vec2 at, const char* surface, bool inside, bool on_region,
                          bool paused = false, bool primary = true) {
        WorldPointerEvent event{.kind = kind,
                                .reference_position = at,
                                .primary = primary,
                                .secondary = !primary,
                                .admitted = true};
        if (surface)
            event.display = WorldPointerDisplay{endpoint(surface), inside};
        const auto routed =
            host.route_pointer(snapshot, event, on_region ? std::optional{hit} : std::nullopt,
                               paused, harness.issuer(), samples);
        for (const auto& diagnostic : routed.diagnostics)
            FAIL_CHECK(diagnostic.message);
        return routed.consumed;
    };
    const auto key = [&](core::StageControllerKey code, bool down) {
        (void)host.route_key(snapshot, code, down, false, harness.issuer(), samples);
    };
    using Log = std::vector<std::string>;
    const auto take = [&] { return std::exchange(log, {}); };

    SECTION("a captured press stays with its display, Region and node")
    {
        CHECK(send(Kind::MouseDown, {12, 34}, "closeup", true, true));
        CHECK(host.display_capture_active());
        CHECK(send(Kind::MouseMove, {-20, 90}, "closeup", false, false));
        // A second display cannot take over the gesture.
        (void)send(Kind::MouseUp, {1, 1}, "wide", true, true);
        CHECK(host.display_capture_active());
        CHECK(send(Kind::MouseUp, {-20, 90}, "closeup", false, false));
        CHECK_FALSE(host.capture_active());
        const auto seen = take();
        const auto with = [&](const std::string& text) { return std::ranges::count(seen, text); };
        CHECK(with("down closeup 12,34 true child node detail") == 1);
        CHECK(with("move closeup -20,90 false child node") == 1);
        CHECK(with("up closeup -20,90 false child node") == 1);
        CHECK(std::ranges::none_of(
            seen, [](const auto& line) { return line.find("wide") != line.npos; }));
        CHECK(seen.size() == 3);
    }
    SECTION("misses are consumed, and a blocked viewport stays blocked")
    {
        CHECK(send(Kind::MouseDown, {1, 1}, "closeup", true, false));
        CHECK(send(Kind::MouseUp, {1, 1}, "closeup", true, false));
        (void)send(Kind::MouseDown, {12, 34}, nullptr, true, true);
        CHECK(take().empty());
        // A Surface without consent never receives a forwarded event.
        std::get<core::SurfaceOutput>(snapshot.outputs.back().target).forward_input = false;
        (void)send(Kind::MouseDown, {12, 34}, "wide", true, true);
        CHECK(take().empty());
    }
    SECTION("leaving ends hover and capture without a release or click")
    {
        (void)send(Kind::MouseDown, {12, 34}, "closeup", true, true);
        (void)take();
        host.leave_display();
        CHECK_FALSE(host.capture_active());
        host.focus_display(endpoint("closeup"));
        key(core::StageControllerKey::B, true);
        CHECK(take() == Log{"key b nil"});
    }
    SECTION("a gameplay pause stops forwarded input")
    {
        (void)send(Kind::MouseDown, {12, 34}, "closeup", true, true, true);
        CHECK(take().empty());
        CHECK_FALSE(host.capture_active());
    }
    SECTION("keys need the focused display and do not survive a transfer")
    {
        key(core::StageControllerKey::W, true);
        CHECK(take().empty());
        host.focus_display(endpoint("closeup"));
        key(core::StageControllerKey::W, true);
        host.focus_display(endpoint("wide"));
        key(core::StageControllerKey::B, true);
        CHECK(take() == Log{"key w nil held", "key b nil"});
        host.focus_display(std::nullopt);
        key(core::StageControllerKey::B, true);
        CHECK(take().empty());
    }
}

TEST_CASE("Stage Controller HUD writes are atomic and UI events keep their order",
          "[stage-controller-contract]")
{
    ControllerStage fixture("controller");
    add_hud_layout(fixture.document, "hud");
    fixture.document["stages"][0]["nodes"][0]["children"][0]["controller"]["hudLayout"] =
        jsoncons::json::object({{"kind", "layout"}, {"id", "hud"}});
    add_module(fixture.document, "controller", R"(
        local function code(ok, err) return ok and 'ok' or err end
        return {
          on_mount = function(ctx)
            print('H:' .. code(ctx:set_hud_value('label', 'one')))
            print('H:' .. code(ctx:patch_hud({label = 'lost', missing = 1})))
            print('H:' .. code(ctx:patch_hud({label = 'lost', tags = {1}})))
            print('H:' .. code(ctx:patch_hud({label = 'lost', big = string.rep('x', 65536)})))
            print('H:' .. code(ctx:patch_hud({tags = {'a'}})))
          end,
          on_update = function(ctx) print('H:update') end,
          on_ui_event = function(ctx, name, payload)
            local value = payload.value
            if value == Data.null then value = 'null' end
            if type(value) == 'number' then value = math.type(value) .. value end
            print('H:' .. name .. ':' .. tostring(value) ..
                  (payload.tags and #payload.tags or ''))
            assert(ctx:set_hud_value('label', 'event'))
            assert(ctx:set_hud_value('tags', {}))
            if value == 'boom' then error('deliberate') end
          end,
        }
    )");
    Harness harness(fixture.document);
    assets::AssetManager sources;
    std::vector<std::string> log;
    StageControllerHost host;
    REQUIRE(
        host.initialize(harness.project(), sources, [&](const script::ScriptDebugMessage& message) {
            if (message.message.starts_with("H:"))
                log.push_back(message.message.substr(2));
        }));
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(*harness.project().spatial(),
                                  {controller_mount(harness.state(), fixture.stage_id)}));
    const auto snapshot = occurrences.snapshot();
    const auto receiver = find_node(snapshot, "child").occurrence;
    const auto sender = core::LayoutMountOccurrenceId::from_number(4);
    const auto stale = core::LayoutMountOccurrenceId::from_number(5);
    host.set_ui_event_admission(
        [&](core::LayoutMountOccurrenceId from, core::StageOccurrenceId to) {
            return from == sender && to == receiver;
        });
    core::RuntimeClock clock;
    const auto step = [&](bool paused = false) {
        auto tick = clock.advance(0.005, paused, false);
        REQUIRE(tick);
        return host.advance(snapshot, tick.value(), harness.issuer(), {}).diagnostics.size();
    };
    const auto send = [&](core::PersistableValue value,
                          std::optional<core::LayoutMountOccurrenceId> from = {}) {
        const auto result = host.queue_ui_event(
            receiver, from.value_or(sender), "ping",
            core::PersistableValue{core::PersistableValue::Object{{"value", std::move(value)}}});
        return result ? std::string("ok") : result.error().front().code;
    };
    const auto field = [&](std::size_t index) {
        const auto* values = host.hud_values(receiver);
        REQUIRE(values);
        return std::get<core::PersistableValue::Object>(values->value).at(index).second;
    };
    using Value = core::PersistableValue;
    using Log = std::vector<std::string>;
    const auto take = [&] { return std::exchange(log, {}); };

    CHECK(host.hud_values(receiver) == nullptr);
    CHECK(send(Value{true}) == "layout.hud_disconnected");
    REQUIRE(step() == 0);
    CHECK(take() == Log{"ok", "layout.hud_unknown_field", "layout.hud_type_mismatch",
                        "layout.hud_snapshot_bytes_exceeded", "ok", "update"});
    CHECK(field(0) == Value{std::string("one")});
    CHECK(field(1) == Value{Value::Array{Value{std::string("a")}}});

    // Invalid events never enter the queue. Payload bytes: 4 + 4 + "value" + 4 + text.
    CHECK(send(Value{std::string(8192 - 17, 'x')}) == "ok");
    CHECK(send(Value{std::string(8192 - 16, 'x')}) == "layout.hud_event_bytes_exceeded");
    CHECK_FALSE(host.queue_ui_event(receiver, sender, "other", Value{Value::Object{}}));
    CHECK_FALSE(host.queue_ui_event(receiver, sender, "ping", Value{Value::Object{}}));
    REQUIRE(step() == 0);
    take();

    // A paused clock holds events and values. A stale sender is dropped, never redirected.
    CHECK(send(Value{std::numeric_limits<std::int64_t>::min()}) == "ok");
    CHECK(send(Value{std::string("dropped")}, stale) == "ok");
    CHECK(send(Value{-0.1}) == "ok");
    CHECK(send(Value{std::monostate{}}) == "ok");
    CHECK(send(Value{std::string("a\"\n\0b", 5)}) == "ok");
    CHECK(host.queue_ui_event(
        receiver, sender, "ping",
        Value{Value::Object{{"tags", Value{Value::Object{}}}, {"value", Value{true}}}}));
    REQUIRE(step(true) == 0);
    CHECK(take().empty());
    CHECK(field(0) == Value{std::string("event")});
    REQUIRE(step() == 0);
    CHECK(take() == Log{"ping:integer-9223372036854775808", "ping:float-0.1", "ping:null",
                        std::string("ping:a\"\n\0b", 10), "ping:true0", "update"});
    CHECK(field(1) == Value{Value::Array{}});

    // The 65th pending event is rejected and the first 64 survive.
    for (int index = 0; index < 64; ++index)
        REQUIRE(send(Value{std::int64_t{index}}) == "ok");
    CHECK(send(Value{true}) == "layout.hud_event_queue_full");
    REQUIRE(step() == 0);
    const auto delivered = take();
    REQUIRE(delivered.size() == 65);
    CHECK(delivered.front() == "ping:integer0");
    CHECK(delivered[63] == "ping:integer63");

    // A fault discards its own writes, its remaining queue and the connection.
    CHECK(send(Value{std::string("boom")}) == "ok");
    CHECK(send(Value{std::string("after")}) == "ok");
    CHECK(step() == 1);
    CHECK(take() == Log{"ping:boom"});
    CHECK(host.hud_values(receiver) == nullptr);
    CHECK(send(Value{true}) == "layout.hud_disconnected");
}

TEST_CASE("Stage Controller updates see sibling Collider and transform changes in both orders",
          "[stage-controller-contract][collider]")
{
    for (const bool player_first : {true, false}) {
        DYNAMIC_SECTION((player_first ? "player before door" : "door before player"))
        {
            auto document = minimal_project_document();
            add_module(document, "player", R"lua(
local M = {}
function M.on_update(ctx)
    local move = assert(ctx:move_and_slide(
        {x = 0, y = 0, z = 0}, {x = 10, y = 0, z = 0}, 0.5, {y_min = -1, y_max = 1}))
    local hit = ctx:raycast({x = 0, y = 0, z = 0}, {x = 1, y = 0, z = 0})
    local overlaps = assert(ctx:overlap_point({x = 4, y = 0, z = 0}))
    print(string.format("Q:%s:%s:%d", move.blocked and "blocked" or "clear",
                        hit and "hit" or "miss", #overlaps))
end
return M
)lua");
            add_module(document, "door", R"lua(
local M = {}
local frame = 0
function M.on_update(ctx)
    frame = frame + 1
    local root = ctx:root()
    if frame == 2 then
        assert(root:set_collider_enabled("panel", false))
    elseif frame == 4 then
        assert(root:set_collider_enabled("panel", true))
        assert(root:set_position({x = 4, y = 10, z = 0}))
    elseif frame == 6 then
        assert(root:set_position({x = 4, y = 0, z = 0}))
    end
end
return M
)lua");

            auto& stage = document["stages"][0];
            stage["id"] = "sibling-order-stage";
            stage["space"] = "world-3d";
            stage["nodes"][0]["camera"] = jsoncons::json::object(
                {{"projection", "perspective-3d"}, {"fovDeg", 60}, {"near", 0.1}, {"far", 100}});
            document["roomStageMounts"]["start"][0]["stage"]["id"] = "sibling-order-stage";

            auto player = jsoncons::json::object(
                {{"id", "player"},
                 {"transform",
                  jsoncons::json::object({{"position", jsoncons::json::array({0, 0, 0})}})},
                 {"controller", jsoncons::json::object(
                                    {{"script", jsoncons::json::object(
                                                    {{"kind", "script"}, {"id", "player"}})}})}});
            auto door = jsoncons::json::object(
                {{"id", "door"},
                 {"transform",
                  jsoncons::json::object({{"position", jsoncons::json::array({4, 0, 0})}})},
                 {"controller",
                  jsoncons::json::object(
                      {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "door"}})}})},
                 {"colliders",
                  jsoncons::json::array({jsoncons::json::object(
                      {{"id", "panel"},
                       {"shape",
                        jsoncons::json::object(
                            {{"kind", "box"}, {"size", jsoncons::json::array({1, 2, 2})}})}})})}});
            if (player_first) {
                stage["nodes"].push_back(std::move(player));
                stage["nodes"].push_back(std::move(door));
            } else {
                stage["nodes"].push_back(std::move(door));
                stage["nodes"].push_back(std::move(player));
            }

            Harness harness(document);
            assets::AssetManager sources;
            std::vector<std::string> log;
            StageControllerHost host;
            REQUIRE(host.initialize(harness.project(), sources,
                                    [&](const script::ScriptDebugMessage& message) {
                                        if (message.message.starts_with("Q:"))
                                            log.push_back(message.message);
                                    }));

            core::StageOccurrences occurrences;
            REQUIRE(
                occurrences.recompose(*harness.project().spatial(),
                                      {controller_mount(harness.state(), "sibling-order-stage")}));
            const auto& snapshot = occurrences.snapshot();
            core::StageEvaluationSamples samples;
            core::RuntimeClock clock;

            for (int frame = 0; frame < 7; ++frame) {
                const auto tick = clock.advance(0.016, false, false);
                REQUIRE(tick);
                const auto result =
                    host.advance(snapshot, tick.value(), harness.issuer(), samples, false);
                for (const auto& diagnostic : result.diagnostics)
                    UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
                REQUIRE(result.diagnostics.empty());
            }

            if (player_first) {
                // Changes from a later sibling take effect on the following frame.
                CHECK(log ==
                      std::vector<std::string>{
                          "Q:blocked:hit:1", // frame 1: door enabled at y=0
                          "Q:blocked:hit:1", // frame 2: player ran before door disabled panel
                          "Q:clear:miss:0",  // frame 3: sees frame 2 disable
                          "Q:clear:miss:0",  // frame 4: player ran before door re-enabled at y=10
                          "Q:clear:miss:0",  // frame 5: sees frame 4 re-enable + move to y=10
                          "Q:clear:miss:0",  // frame 6: player ran before door moved back to y=0
                          "Q:blocked:hit:1", // frame 7: sees frame 6 move back to y=0
                      });
            } else {
                // Changes from an earlier sibling take effect in the same frame.
                CHECK(log == std::vector<std::string>{
                                 "Q:blocked:hit:1", // frame 1: door enabled at y=0
                                 "Q:clear:miss:0",  // frame 2: door disabled panel first
                                 "Q:clear:miss:0",  // frame 3: still disabled
                                 "Q:clear:miss:0", // frame 4: door re-enabled + moved to y=10 first
                                 "Q:clear:miss:0", // frame 5: still at y=10
                                 "Q:blocked:hit:1", // frame 6: door moved back to y=0 first
                                 "Q:blocked:hit:1", // frame 7: still at y=0
                             });
            }
        }
    }
}

} // namespace noveltea::host
