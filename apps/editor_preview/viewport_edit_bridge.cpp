#include "viewport_edit_overlay.hpp"

#include "noveltea/engine_tooling.hpp"
#include "noveltea/stage_presentation.hpp"

#include <algorithm>
#include <emscripten/emscripten.h>
#include <nlohmann/json.hpp>

namespace noveltea::editor_preview {
extern Engine* g_engine;

namespace {
ViewportEditOverlay overlay;
std::optional<std::uint64_t> generation;
bool pending = false;
std::string result_json;

void cancel()
{
    overlay.cancel();
    generation.reset();
    pending = false;
    if (g_engine)
        EngineTooling::clear_focused_stage_samples(*g_engine);
}

const char* position_json(Vec3 position)
{
    result_json = nlohmann::json::array({position.x, position.y, position.z}).dump();
    return result_json.c_str();
}

bool update(float x, float y)
{
    if (!g_engine || !generation || !overlay.dragging())
        return false;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    if (!view || !point || view->generation != *generation ||
        !overlay.update(*point, *generation) ||
        !EngineTooling::set_focused_stage_samples(*g_engine, *generation,
                                                  overlay.samples(*generation))) {
        cancel();
        return false;
    }
    return true;
}
} // namespace
} // namespace noveltea::editor_preview

using namespace noveltea;
using namespace noveltea::editor_preview;

extern "C" {

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_begin(const char* project, const char* record,
                                                      const char* revision, const char* path_json,
                                                      float x, float y)
{
    if (!g_engine || pending || overlay.dragging() || !project || !record || !revision ||
        !path_json)
        return 0;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    if (!view || !point || view->project_instance_id != project || view->record_id != record ||
        view->revision != revision)
        return 0;
    const auto path = nlohmann::json::parse(path_json, nullptr, false);
    if (!path.is_array() || path.empty() || path.size() > core::max_stage_node_depth)
        return 0;
    core::StageNodePath ids;
    for (const auto& segment : path) {
        if (!segment.is_string())
            return 0;
        auto id = core::StageNodeId::create(segment.get<std::string>());
        if (!id)
            return 0;
        ids.push_back(std::move(id).value());
    }
    const auto& snapshot = *view->frame->snapshot;
    // Choose the topmost visible viewport at the pointer, not an occluded one.
    for (auto output = view->frame->outputs.rbegin(); output != view->frame->outputs.rend();
         ++output) {
        if (output->surface || !output->geometry.viewport.contains(*point))
            continue;
        const auto stage = std::ranges::find_if(snapshot.stages, [&](const auto& item) {
            return item.key == output->geometry.stage && item.stage.text() == record;
        });
        if (stage == snapshot.stages.end() || output->world)
            return 0;
        const auto node = std::ranges::find_if(stage->nodes, [&](const auto& item) {
            return item.key.address.composition_instances.empty() && item.authored.path == ids &&
                   std::holds_alternative<core::StageId>(item.authored.record);
        });
        if (node == stage->nodes.end())
            return 0;
        // The first vertical slice grabs a selected visual by its exact
        // projected quad. No browser-side geometry reconstruction is needed.
        const bool hit = std::ranges::any_of(output->geometry.sprites, [&](const auto& draw) {
            if (draw.node != node->occurrence)
                return false;
            const auto inverse = core::inverse_affine(draw.projected);
            if (!inverse)
                return false;
            const auto local = core::transform_point(*inverse, {point->x, point->y, 0});
            return draw.visual.bounds.contains({local.x, local.y});
        });
        if (!hit || !overlay.begin_canvas_move(*stage, output->geometry, node->occurrence, *point,
                                               view->generation))
            return 0;
        generation = view->generation;
        return 1;
    }
    return 0;
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_update(float x, float y)
{
    if (!update(x, y))
        return "";
    const auto samples = overlay.samples(*generation);
    return position_json(*samples.begin()->second.position);
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_release(float x, float y)
{
    if (!update(x, y))
        return "";
    auto move = overlay.release(*generation);
    if (!move) {
        cancel();
        return "";
    }
    // Keep the last disposable sample until acknowledgment or a new focused
    // document invalidates its generation. Reject another gesture meanwhile.
    pending = true;
    return position_json(move->position);
}

EMSCRIPTEN_KEEPALIVE void noveltea_viewport_edit_cancel() { cancel(); }

} // extern "C"
