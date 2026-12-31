#pragma once

#include <jsoncons/json.hpp>
#include <noveltea/core/diagnostic.hpp>
#include <noveltea/core/model_binding.hpp>
#include "model_preparation.hpp"
#include <filesystem>
#include <functional>
#include <string>

namespace noveltea::cli {
struct NativeMessageProjection;
using ModelAttachmentLowerer =
    std::function<jsoncons::json(const jsoncons::json&, const std::string&)>;
[[nodiscard]] core::ModelBinding decode_authoring_model_binding(const jsoncons::json& value);
[[nodiscard]] authoring::ModelPreparation
prepare_pinned_model_asset(const jsoncons::json& data, const std::filesystem::path& root,
                           const jsoncons::json& revisions, const std::string& owner_path,
                           const std::filesystem::path* cache_dir = nullptr,
                           bool need_image_bytes = true);
// The returned callable borrows the immutable project and revision map for
// one compiler invocation. It caches physical preparation by Asset ID.
[[nodiscard]] ModelAttachmentLowerer pinned_model_attachment_lowerer(
    const jsoncons::json& project, const std::filesystem::path& root,
    const jsoncons::json& revisions,
    std::optional<std::pair<std::string, std::uint32_t>> preview_scene = std::nullopt,
    std::optional<std::filesystem::path> cache_dir = std::nullopt);

// Shared-definition draft for the staged native compiler. The returned value
// deliberately has no Compiled Project schema header or runnable programs.
// Only #557 may assemble this with the program lowerers into a runtime wire.
[[nodiscard]] jsoncons::json
lower_shared_authoring_project(const jsoncons::json& admitted_project,
                               const NativeMessageProjection& messages);

// A single effective Character definition, without lowering unrelated gameplay.
[[nodiscard]] jsoncons::json
lower_focused_character_definition(const jsoncons::json& admitted_project,
                                   const NativeMessageProjection& messages, const std::string& id);

// Resolve the same Room Archetype/default overrides as shared-definition lowering.
// Program compilation must not independently interpret inherited Room records.
[[nodiscard]] jsoncons::json effective_room_authoring_data(const jsoncons::json& project,
                                                           const std::string& id, bool archetype);
// Shared native Archetype and Material lowering for interactive focused Room
// preparation. Keep gameplay and preview interpretation of these inputs aligned.
[[nodiscard]] jsoncons::json effective_focused_authoring_record(const jsoncons::json& project,
                                                                const std::string& collection,
                                                                const std::string& id);
[[nodiscard]] jsoncons::json lower_focused_material_interfaces(const jsoncons::json& project);
[[nodiscard]] jsoncons::json lower_focused_material_application(const jsoncons::json& application);
[[nodiscard]] jsoncons::json focused_room_property_value(const jsoncons::json& project,
                                                         const std::string& collection,
                                                         const std::string& id,
                                                         const std::string& property_id);
// Initial scalar gameplay query evidence only. Never lower Flow programs or
// presentation resources belonging to the queried entities.
[[nodiscard]] jsoncons::json lower_focused_controller_queries(const jsoncons::json& project);
// Compiled form of an authored stage-motion or ambient entry track.
[[nodiscard]] jsoncons::json lower_stage_motion_track(const jsoncons::json& track);
[[nodiscard]] jsoncons::json lower_subject_selector(const jsoncons::json& selector);
[[nodiscard]] jsoncons::json lower_spatial_authoring_project(
    const jsoncons::json& project, const NativeMessageProjection& messages,
    bool include_archetype_stacks = true, const ModelAttachmentLowerer& lower_model = {},
    core::Diagnostics* warnings = nullptr);
[[nodiscard]] jsoncons::json lower_typography(const jsoncons::json& typography);
// Copies the authored Expression intensity. Full intensity is implicit wherever an Expression is
// selected; a weight alone adjusts the current selection and stays explicit.
void lower_expression_weight(const jsoncons::json& source, jsoncons::json& result);
[[nodiscard]] jsoncons::json lower_spatial_composition_value(jsoncons::json value);
// Layout resource contracts without gameplay/message rewriting, for focused
// presentation. The caller selects the static initialization policy.
[[nodiscard]] jsoncons::json
lower_focused_layout_resources(const jsoncons::json& project,
                               const NativeMessageProjection& messages);
} // namespace noveltea::cli
