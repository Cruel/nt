#pragma once

#include <nlohmann/json.hpp>
#include <noveltea/core/model_binding.hpp>
#include "model_preparation.hpp"
#include <filesystem>
#include <functional>
#include <string>

namespace noveltea::cli {
struct NativeMessageProjection;
using ModelAttachmentLowerer =
    std::function<nlohmann::json(const nlohmann::json&, const std::string&)>;
[[nodiscard]] core::ModelBinding decode_authoring_model_binding(const nlohmann::json& value);
[[nodiscard]] authoring::ModelPreparation
prepare_pinned_model_asset(const nlohmann::json& data, const std::filesystem::path& root,
                           const nlohmann::json& revisions, const std::string& owner_path);
// The returned callable borrows the immutable project and revision map for
// one compiler invocation. It caches physical preparation by Asset ID.
[[nodiscard]] ModelAttachmentLowerer pinned_model_attachment_lowerer(
    const nlohmann::json& project, const std::filesystem::path& root,
    const nlohmann::json& revisions,
    std::optional<std::pair<std::string, std::uint32_t>> preview_scene = std::nullopt);

// Shared-definition draft for the staged native compiler. The returned value
// deliberately has no Compiled Project schema header or runnable programs.
// Only #557 may assemble this with the program lowerers into a runtime wire.
[[nodiscard]] nlohmann::json
lower_shared_authoring_project(const nlohmann::json& admitted_project,
                               const NativeMessageProjection& messages);

// A single effective Character definition, without lowering unrelated gameplay.
[[nodiscard]] nlohmann::json
lower_focused_character_definition(const nlohmann::json& admitted_project,
                                   const NativeMessageProjection& messages, const std::string& id);

// Resolve the same Room Archetype/default overrides as shared-definition lowering.
// Program compilation must not independently interpret inherited Room records.
[[nodiscard]] nlohmann::json effective_room_authoring_data(const nlohmann::json& project,
                                                           const std::string& id, bool archetype);
// Shared native Archetype and Material lowering for interactive focused Room
// preparation. Keep gameplay and preview interpretation of these inputs aligned.
[[nodiscard]] nlohmann::json effective_focused_authoring_record(const nlohmann::json& project,
                                                                const std::string& collection,
                                                                const std::string& id);
[[nodiscard]] nlohmann::json lower_focused_material_interfaces(const nlohmann::json& project);
[[nodiscard]] nlohmann::json lower_focused_material_application(const nlohmann::json& application);
[[nodiscard]] nlohmann::json focused_room_property_value(const nlohmann::json& project,
                                                         const std::string& collection,
                                                         const std::string& id,
                                                         const std::string& property_id);
// Initial scalar gameplay query evidence only. Never lower Flow programs or
// presentation resources belonging to the queried entities.
[[nodiscard]] nlohmann::json lower_focused_controller_queries(const nlohmann::json& project);
[[nodiscard]] nlohmann::json lower_subject_selector(const nlohmann::json& selector);
[[nodiscard]] nlohmann::json lower_spatial_authoring_project(
    const nlohmann::json& project, const NativeMessageProjection& messages,
    bool include_archetype_stacks = true, const ModelAttachmentLowerer& lower_model = {});
[[nodiscard]] nlohmann::json lower_typography(const nlohmann::json& typography);
[[nodiscard]] nlohmann::json lower_spatial_composition_value(nlohmann::json value);
// Layout resource contracts without gameplay/message rewriting, for focused
// presentation. The caller selects the static initialization policy.
[[nodiscard]] nlohmann::json
lower_focused_layout_resources(const nlohmann::json& project,
                               const NativeMessageProjection& messages);
} // namespace noveltea::cli
