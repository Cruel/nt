#include "noveltea/runtime_preview_controller.hpp"

#include "host/preview_host.hpp"
#include "noveltea/preview_bridge.hpp"
#include "noveltea/core/compiled_package_codec.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/core/json_access.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <optional>
#include <string>
#include <utility>

namespace noveltea {
namespace {

#if NOVELTEA_ENABLE_DEVTOOLS
jsoncons::json runtime_debug_value(const core::RuntimeValue& value)
{
    return std::visit(
        [](const auto& typed) -> jsoncons::json {
            using T = std::decay_t<decltype(typed)>;
            if constexpr (std::is_same_v<T, std::monostate>)
                return jsoncons::json::null();
            else if constexpr (std::is_same_v<T, core::MessageRef>)
                return jsoncons::json::object({{"messageId", typed.id}});
            else
                return jsoncons::json(typed);
        },
        value);
}

std::string runtime_debug_event_kind(std::string_view kind)
{
    if (kind == "set-variable")
        return "variable-set";
    if (kind == "reset-variable")
        return "variable-reset";
    if (kind == "teleport-room")
        return "room-teleport";
    return std::string{kind};
}

std::string runtime_debug_event_label(std::string_view kind, std::string_view id)
{
    if (kind == "set-variable")
        return "Set variable " + std::string{id};
    if (kind == "reset-variable")
        return "Reset variable " + std::string{id};
    if (kind == "teleport-room")
        return "Teleport to room " + std::string{id};
    if (kind == "instance-create")
        return "Create Gameplay Instance " + std::string{id};
    if (kind == "instance-replace-configuration")
        return "Replace Gameplay Instance configuration " + std::string{id};
    if (kind == "instance-clear-configuration")
        return "Clear Gameplay Instance configuration " + std::string{id};
    if (kind == "instance-destroy")
        return "Destroy Gameplay Instance " + std::string{id};
    if (kind == "room-exit-retarget")
        return "Retarget Room Exit " + std::string{id};
    return std::string{kind} + " " + std::string{id};
}

std::string typed_mutation_result(host::PreviewMutationResult result)
{
    jsoncons::json encoded = jsoncons::json::object(
        {{"accepted", result.accepted},
         {"kind", runtime_debug_event_kind(result.kind)},
         {"id", result.id},
         {"debugOnly", true},
         {"label", runtime_debug_event_label(result.kind, result.id)},
         {"rejected", !result.accepted},
         {"target",
          jsoncons::json::object({{"type", "runtime-debug-target"}, {"id", result.id}})}});
    if (!result.message.empty())
        encoded["message"] = std::move(result.message);
    if (result.old_value)
        encoded["oldValue"] = runtime_debug_value(*result.old_value);
    if (result.new_value)
        encoded["newValue"] = runtime_debug_value(*result.new_value);
    return core::json_access::dump(encoded);
}

jsoncons::json preview_entity_ref(std::string type, std::string id, std::string collection = {})
{
    jsoncons::json result =
        jsoncons::json::object({{"type", std::move(type)}, {"id", std::move(id)}});
    if (!collection.empty())
        result["collection"] = std::move(collection);
    return result;
}

jsoncons::json encode_interaction_subject(const core::compiled::InteractionSubject& subject)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::compiled::CharacterInteractionSubject>)
                return jsoncons::json::object(
                    {{"kind", "character"}, {"id", value.character.text()}});
            else if constexpr (std::is_same_v<T, core::compiled::InteractableInteractionSubject>)
                return jsoncons::json::object(
                    {{"kind", "interactable"}, {"id", value.interactable.text()}});
            else
                return std::visit(
                    [](const auto& reference) -> jsoncons::json {
                        using R = std::decay_t<decltype(reference)>;
                        if constexpr (std::is_same_v<R, core::RoomFeatureRef>)
                            return jsoncons::json::object(
                                {{"kind", "feature"},
                                 {"ownerKind", "room"},
                                 {"ownerId", reference.room.text()},
                                 {"featureId", reference.feature_id.text()}});
                        else
                            return jsoncons::json::object(
                                {{"kind", "feature"},
                                 {"ownerKind", "interactable"},
                                 {"ownerId", reference.interactable.text()},
                                 {"featureId", reference.feature_id.text()}});
                    },
                    value.feature);
        },
        subject);
}

std::string preview_diagnostic_severity(core::ErrorSeverity severity)
{
    switch (severity) {
    case core::ErrorSeverity::Info:
        return "info";
    case core::ErrorSeverity::Warning:
        return "warning";
    case core::ErrorSeverity::Error:
    case core::ErrorSeverity::Fatal:
        return "error";
    }
    return "error";
}

jsoncons::json
encode_preview_checkpoint_snapshot(const core::CheckpointRuntimeObservation* checkpoint)
{
    if (checkpoint == nullptr)
        return jsoncons::json::object();
    jsoncons::json issues = jsoncons::json::array();
    for (const auto& issue : checkpoint->readiness.issues) {
        issues.push_back(
            jsoncons::json::object({{"reason", static_cast<std::uint8_t>(issue.reason)},
                                    {"code", issue.diagnostic.code},
                                    {"message", issue.diagnostic.message},
                                    {"hasBarrier", issue.barrier.has_value()}}));
    }
    jsoncons::json retained = jsoncons::json::null();
    if (checkpoint->retained_revision && checkpoint->retained_metadata) {
        retained = jsoncons::json::object(
            {{"revision", checkpoint->retained_revision->number()},
             {"saveFileFormatVersion", core::save_file_format_version},
             {"project", checkpoint->retained_metadata->project.text()},
             {"projectVersion", checkpoint->retained_metadata->project_version},
             {"saveContract", checkpoint->retained_metadata->save_contract},
             {"playTimeMs", checkpoint->retained_metadata->play_time.count()}});
    }
    jsoncons::json reconstructible = jsoncons::json::null();
    if (checkpoint->presentation.reconstructible_activity) {
        const auto& activity = *checkpoint->presentation.reconstructible_activity;
        reconstructible =
            jsoncons::json::object({{"snapshotRevision", activity.snapshot.number()},
                                    {"actorIdleCount", activity.actor_idles.size()},
                                    {"environmentLoopCount", activity.environment_loops.size()},
                                    {"desiredAudioCount", activity.desired_audio.size()}});
    }
    return jsoncons::json::object(
        {{"readinessRevision", checkpoint->readiness.revision.number()},
         {"canCapture", checkpoint->readiness.can_capture()},
         {"issues", std::move(issues)},
         {"presentationStatusRevision", checkpoint->presentation.revision.number()},
         {"activeBarrierCount", checkpoint->presentation.active_barriers.size()},
         {"reconstructibleActivity", std::move(reconstructible)},
         {"retained", std::move(retained)},
         {"replayDistance",
          jsoncons::json::object(
              {{"structuralGenerations", checkpoint->replay_distance.structural_generations},
               {"timeGenerations", checkpoint->replay_distance.time_generations},
               {"playTimeMs", checkpoint->replay_distance.play_time.count()}})},
         {"thumbnailAvailable", checkpoint->thumbnail_available},
         {"thumbnailCapturePending", checkpoint->thumbnail_capture_pending}});
}

const core::CheckpointRuntimeObservation*
published_checkpoint(const runtime::RuntimePublication& publication)
{
    for (auto it = publication.observations.values.rbegin();
         it != publication.observations.values.rend(); ++it) {
        if (const auto* checkpoint = std::get_if<core::CheckpointRuntimeObservation>(&*it))
            return checkpoint;
    }
    return nullptr;
}

jsoncons::json encode_preview_debug_snapshot(
    const runtime::RuntimePublication& publication, const core::Diagnostics& diagnostics,
    bool preview_running,
    const std::optional<devtools::RuntimeDeferredVideoWait>& deferred_video_wait = std::nullopt,
    const std::vector<std::string>& simulated_videos = {})
{
    const auto& view = publication.gameplay_ui;
    const auto& presentation = publication.presentation;
    const auto counts = core::stage_semantic_counts(presentation.stages.get());
    const auto* checkpoint = published_checkpoint(publication);
    jsoncons::json choices = jsoncons::json::array();
    jsoncons::json dialogue_stage_slots = jsoncons::json::array();
    jsoncons::json dialogue_media_slots = jsoncons::json::array();
    if (view.dialogue && view.dialogue->choice) {
        for (const auto& option : view.dialogue->choice->options) {
            choices.push_back(jsoncons::json::object({{"kind", "dialogue"},
                                                      {"id", option.edge.text()},
                                                      {"label", option.label},
                                                      {"enabled", option.enabled}}));
        }
    } else if (view.scene && view.scene->choice) {
        for (const auto& option : view.scene->choice->options) {
            choices.push_back(jsoncons::json::object({{"kind", "scene"},
                                                      {"id", option.option.text()},
                                                      {"label", option.label},
                                                      {"enabled", option.enabled}}));
        }
    }
    if (view.dialogue) {
        for (const auto& slot : view.dialogue->stage_slots) {
            jsoncons::json presentation = jsoncons::json::null();
            if (slot.presentation) {
                presentation = jsoncons::json::object(
                    {{"characterId", slot.presentation->character.text()},
                     {"profileId", slot.presentation->profile_id.text()},
                     {"poseId", slot.presentation->pose_id.text()},
                     {"expressionId", slot.presentation->expression_id.text()},
                     {"appearanceId", slot.presentation->appearance_id
                                          ? jsoncons::json(slot.presentation->appearance_id->text())
                                          : jsoncons::json::null()},
                     {"position", static_cast<int>(slot.presentation->position)},
                     {"offset", jsoncons::json::object({{"x", slot.presentation->offset.x},
                                                        {"y", slot.presentation->offset.y}})},
                     {"scale", slot.presentation->scale},
                     {"visible", slot.presentation->visible},
                     {"weight", slot.presentation->expression_weight}});
            }
            dialogue_stage_slots.push_back(
                jsoncons::json::object({{"id", slot.slot.text()},
                                        {"speakerSync", slot.speaker_sync},
                                        {"speaking", slot.speaking},
                                        {"presentation", std::move(presentation)}}));
        }
        for (const auto& slot : view.dialogue->media_slots) {
            jsoncons::json content = jsoncons::json::null();
            if (slot.content) {
                content = std::visit(
                    [](const auto& value) -> jsoncons::json {
                        using T = std::decay_t<decltype(value)>;
                        if constexpr (std::is_same_v<T, core::compiled::DialogueImageMedia>) {
                            return jsoncons::json::object(
                                {{"kind", "image"}, {"assetId", value.asset.text()}});
                        } else {
                            return jsoncons::json::object(
                                {{"kind", "character"},
                                 {"characterId", value.character.text()},
                                 {"profileId", value.profile_id.text()},
                                 {"poseId", value.pose_id.text()},
                                 {"expressionId", value.expression_id.text()},
                                 {"appearanceId", value.appearance_id
                                                      ? jsoncons::json(value.appearance_id->text())
                                                      : jsoncons::json::null()},
                                 {"weight", value.expression_weight}});
                        }
                    },
                    *slot.content);
            }
            dialogue_media_slots.push_back(
                jsoncons::json::object({{"id", slot.slot.text()},
                                        {"visible", slot.visible},
                                        {"content", std::move(content)}}));
        }
    }

    jsoncons::json navigation = jsoncons::json::array();
    if (view.room) {
        for (const auto& exit : view.room->exits) {
            navigation.push_back(
                jsoncons::json::object({{"exitId", exit.exit.text()},
                                        {"direction", static_cast<int>(exit.direction)},
                                        {"label", exit.label},
                                        {"enabled", exit.enabled}}));
        }
    }

    jsoncons::json actions = jsoncons::json::array();
    jsoncons::json verb_offers = jsoncons::json::array();
    const auto& controls = view.room ? view.room->controls : view.inventory.controls;
    for (const auto& offer : view.verb_offers) {
        jsoncons::json binding_order = jsoncons::json::array();
        for (const auto& slot : offer.binding_order)
            binding_order.push_back(slot.text());
        verb_offers.push_back(jsoncons::json::object({{"verbId", offer.verb.text()},
                                                      {"slotId", offer.slot.text()},
                                                      {"label", offer.label},
                                                      {"bindingOrder", binding_order},
                                                      {"rank", offer.rank},
                                                      {"primary", offer.primary}}));
        if (!view.verb_menu_open)
            continue;
        const auto control = std::find_if(controls.begin(), controls.end(), [&](const auto& value) {
            return value.verb == offer.verb;
        });
        actions.push_back(jsoncons::json::object(
            {{"verbId", offer.verb.text()},
             {"label", offer.label},
             {"bindingOrder", std::move(binding_order)},
             {"selectedCount", static_cast<int>(view.selected_subjects.size())},
             {"rank", offer.rank},
             {"primary", offer.primary},
             {"enabled", control != controls.end() && control->enabled}}));
    }

    jsoncons::json clickable_targets = jsoncons::json::array();
    for (const auto& hotspot : presentation.hotspots) {
        if (!hotspot.condition_eligible || !hotspot.target_available)
            continue;
        clickable_targets.push_back(std::visit(
            [&hotspot](const auto& target) -> jsoncons::json {
                using T = std::decay_t<decltype(target)>;
                if constexpr (std::is_same_v<T, core::compiled::InteractionSubject>)
                    return jsoncons::json::object({{"kind", "subject"},
                                                   {"subject", encode_interaction_subject(target)},
                                                   {"label", hotspot.label}});
                else
                    return jsoncons::json::object({{"kind", "exit"},
                                                   {"exitId", target.exit_id.text()},
                                                   {"label", hotspot.label}});
            },
            hotspot.target));
    }

    jsoncons::json selected_subjects = jsoncons::json::array();
    for (const auto& subject : view.selected_subjects)
        selected_subjects.push_back(encode_interaction_subject(subject));

    jsoncons::json inventory = jsoncons::json::array();
    for (const auto& item : view.inventory.items) {
        inventory.push_back(jsoncons::json::object(
            {{"id", item.interactable.text()},
             {"label", item.display_name},
             {"selected", std::find(view.selected_subjects.begin(), view.selected_subjects.end(),
                                    core::compiled::InteractionSubject{
                                        core::compiled::InteractableInteractionSubject{
                                            item.interactable}}) != view.selected_subjects.end()},
             {"enabled", item.enabled}}));
    }

    jsoncons::json diagnostic_list = jsoncons::json::array();
    for (const auto& diagnostic : diagnostics) {
        jsoncons::json encoded =
            jsoncons::json::object({{"severity", preview_diagnostic_severity(diagnostic.severity)},
                                    {"message", diagnostic.message},
                                    {"category", diagnostic.code}});
        if (!diagnostic.source_path.empty())
            encoded["path"] = diagnostic.source_path;
        diagnostic_list.push_back(std::move(encoded));
    }

    std::string waiting_kind = "none";
    std::string waiting_reason;
    if (!choices.empty()) {
        waiting_kind = "choice";
        waiting_reason = "runtime choices are available";
    } else if (!navigation.empty()) {
        waiting_kind = "navigation";
        waiting_reason = "room navigation is available";
    } else if (!actions.empty()) {
        waiting_kind = "action";
        waiting_reason = "runtime actions are available";
    } else if (view.can_continue) {
        waiting_kind = "continue";
        waiting_reason = "runtime is waiting for continue";
    } else if (view.mode == "title") {
        waiting_kind = "title";
        waiting_reason = "title UI is active";
    } else if (view.mode == "ended") {
        waiting_kind = "paused";
        waiting_reason = "runtime has ended";
    }

    jsoncons::json waiting =
        jsoncons::json::object({{"kind", waiting_kind}, {"canContinue", view.can_continue}});
    if (!waiting_reason.empty())
        waiting["reason"] = std::move(waiting_reason);

    jsoncons::json gameplay_instances = jsoncons::json::array();
    for (const auto& instance : publication.gameplay_instances) {
        std::string kind;
        std::string id;
        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, core::RoomId>)
                    kind = "room";
                else if constexpr (std::is_same_v<T, core::CharacterId>)
                    kind = "character";
                else
                    kind = "interactable";
                id = value.text();
            },
            instance.instance);
        std::string provenance = "declared";
        switch (instance.provenance.kind) {
        case core::RuntimeInstanceProvenanceKind::Declared:
            provenance = "declared";
            break;
        case core::RuntimeInstanceProvenanceKind::Archetype:
            provenance = "archetype";
            break;
        case core::RuntimeInstanceProvenanceKind::CompiledDefinition:
            provenance = "compiled-definition";
            break;
        case core::RuntimeInstanceProvenanceKind::Clone:
            provenance = "clone";
            break;
        }
        jsoncons::json source = jsoncons::json::null();
        if (instance.provenance.source_instance)
            std::visit([&](const auto& value) { source = value.text(); },
                       *instance.provenance.source_instance);
        gameplay_instances.push_back(jsoncons::json::object(
            {{"kind", std::move(kind)},
             {"id", std::move(id)},
             {"declared", instance.declared},
             {"provenance", std::move(provenance)},
             {"archetype", instance.provenance.archetype
                               ? jsoncons::json(instance.provenance.archetype->text())
                               : jsoncons::json::null()},
             {"source", std::move(source)}}));
    }

    jsoncons::json snapshot = jsoncons::json::object(
        {{"loaded", true},
         {"running", preview_running},
         {"shellMode", view.mode},
         {"runtimeMode", view.mode},
         {"gameplayPaused", view.gameplay_paused},
         {"waiting", std::move(waiting)},
         {"availableInputs",
          jsoncons::json::object({{"continue", view.can_continue},
                                  {"choices", std::move(choices)},
                                  {"navigation", std::move(navigation)},
                                  {"actions", std::move(actions)},
                                  {"verbOffers", std::move(verb_offers)},
                                  {"verbMenuOpen", view.verb_menu_open},
                                  {"selectedSubjects", selected_subjects},
                                  {"clickableTargets", std::move(clickable_targets)}})},
         {"variables", jsoncons::json::array()},
         {"inventory", std::move(inventory)},
         {"dialoguePresentation",
          jsoncons::json::object({{"stageSlots", std::move(dialogue_stage_slots)},
                                  {"mediaSlots", std::move(dialogue_media_slots)}})},
         {"selectedSubjects", std::move(selected_subjects)},
         {"diagnostics", std::move(diagnostic_list)},
         {"saveSnapshot", encode_preview_checkpoint_snapshot(checkpoint)},
         {"publication",
          jsoncons::json::object({{"revision", publication.revision.number()},
                                  {"presentationRevision", presentation.revision.number()},
                                  {"observationCount", publication.observations.values.size()},
                                  {"actorCount", counts.characters},
                                  {"interactableCount", counts.interactables},
                                  {"propCount", counts.props},
                                  {"environmentCount", counts.environments},
                                  {"layoutCount", presentation.layouts.size()},
                                  {"desiredAudioCount", presentation.desired_audio.size()},
                                  {"gameplayInstances", std::move(gameplay_instances)}})}});

    if (view.room) {
        snapshot["currentRoomId"] = view.room->room.text();
        snapshot["currentEntity"] = preview_entity_ref("room", view.room->room.text(), "rooms");
    } else if (view.dialogue) {
        snapshot["currentDialogueId"] = view.dialogue->dialogue.text();
        snapshot["currentEntity"] =
            preview_entity_ref("dialogue", view.dialogue->dialogue.text(), "dialogues");
    } else if (view.scene) {
        snapshot["currentEntity"] = preview_entity_ref("scene", view.scene->scene.text(), "scenes");
    }
    if (deferred_video_wait && !deferred_video_wait->asset_ids.empty()) {
        jsoncons::json asset_ids = jsoncons::json::array();
        for (const auto& id : deferred_video_wait->asset_ids)
            asset_ids.push_back(id);
        snapshot["deferredVideoWait"] = jsoncons::json::object(
            {{"sessionGeneration", std::to_string(deferred_video_wait->session_generation)},
             {"waitGeneration", std::to_string(deferred_video_wait->wait_generation)},
             {"assetIds", std::move(asset_ids)}});
    }
    if (!simulated_videos.empty()) {
        jsoncons::json simulated = jsoncons::json::array();
        for (const auto& id : simulated_videos)
            simulated.push_back(id);
        snapshot["simulatedVideos"] = std::move(simulated);
    }

    return snapshot;
}
#endif

} // namespace

RuntimePreviewController::RuntimePreviewController(host::PreviewHost& preview_host) noexcept
    : m_preview_host(&preview_host)
{
}

bool RuntimePreviewController::load_project(const std::string& logical_path)
{
    return m_preview_host->load_project(logical_path);
}

bool RuntimePreviewController::install_prepared_video(std::string_view payload_json)
{
    const auto parsed = core::json_access::parse(payload_json);
    if (!parsed || !parsed->is_object() || !parsed->contains("sessionGeneration") ||
        !parsed->contains("waitGeneration") || !parsed->contains("preparedVideo") ||
        !parsed->at("sessionGeneration").is_string() || !parsed->at("waitGeneration").is_string() ||
        !parsed->at("preparedVideo").is_object()) {
        m_preview_host->report_diagnostics(
            {{.code = "preview.deferred_video_invalid_payload",
              .message = "Invalid prepared video install payload."}});
        return false;
    }
    const auto parse_u64 = [](std::string_view text) -> std::optional<std::uint64_t> {
        std::uint64_t value = 0;
        const auto res = std::from_chars(text.data(), text.data() + text.size(), value);
        if (res.ec != std::errc{} || res.ptr != text.data() + text.size())
            return std::nullopt;
        return value;
    };
    const auto session_gen = parse_u64(parsed->at("sessionGeneration").as_string_view());
    const auto wait_gen = parse_u64(parsed->at("waitGeneration").as_string_view());
    if (!session_gen || !wait_gen) {
        m_preview_host->report_diagnostics(
            {{.code = "preview.deferred_video_invalid_generation",
              .message = "Invalid prepared video generation token."}});
        return false;
    }
    jsoncons::json catalog_json =
        jsoncons::json::object({{"schema", "noveltea.private.prepared-media"},
                                {"version", 1},
                                {"videos", jsoncons::json::array({parsed->at("preparedVideo")})}});
    auto decoded = core::decode_prepared_media_catalog_json(core::json_access::dump(catalog_json),
                                                            "preview://deferred-video");
    if (!decoded || decoded.value_if()->videos.size() != 1) {
        if (!decoded)
            m_preview_host->report_diagnostics(std::move(decoded).error());
        return false;
    }
    return m_preview_host->install_prepared_video(std::move(decoded.value_if()->videos.front()),
                                                  *session_gen, *wait_gen);
}

bool RuntimePreviewController::install_placeholder_video(std::string_view payload_json)
{
    const auto fail = [&](std::string code, std::string message) {
        m_preview_host->report_diagnostics(
            {{.code = std::move(code), .message = std::move(message)}});
        return false;
    };
    const auto parsed = core::json_access::parse(payload_json);
    const auto invalid_payload = [&] {
        return fail("preview.placeholder_video_invalid_payload",
                    "Invalid placeholder video install payload.");
    };
    if (!parsed || !parsed->is_object())
        return invalid_payload();
    const auto* session = core::json_access::member(*parsed, "sessionGeneration");
    const auto* wait = core::json_access::member(*parsed, "waitGeneration");
    const auto* video = core::json_access::member(*parsed, "placeholderVideo");
    if (!session || !wait || !video || !session->is_string() || !wait->is_string() ||
        !video->is_object()) {
        return invalid_payload();
    }
    const auto parse_u64 = [](std::string_view text) -> std::optional<std::uint64_t> {
        std::uint64_t value = 0;
        const auto res = std::from_chars(text.data(), text.data() + text.size(), value);
        if (res.ec != std::errc{} || res.ptr != text.data() + text.size())
            return std::nullopt;
        return value;
    };
    const auto session_gen = parse_u64(session->as_string_view());
    const auto wait_gen = parse_u64(wait->as_string_view());
    if (!session_gen || !wait_gen) {
        return fail("preview.placeholder_video_invalid_generation",
                    "Invalid placeholder video generation token.");
    }
    const auto* asset = core::json_access::member(*video, "assetId");
    const auto* duration = core::json_access::member(*video, "durationMs");
    const auto* width_value = core::json_access::member(*video, "width");
    const auto* height_value = core::json_access::member(*video, "height");
    const auto* sample_values = core::json_access::member(*video, "samples");
    if (!asset || !asset->is_string() || !duration || !duration->is_uint64() || !width_value ||
        !width_value->is_uint64() || !height_value || !height_value->is_uint64() ||
        !sample_values || !sample_values->is_array()) {
        return fail("preview.placeholder_video_invalid_payload",
                    "Placeholder video requires verified assetId, durationMs, dimensions, and "
                    "samples.");
    }
    const auto asset_id = core::AssetId::create(std::string(asset->as_string_view()));
    if (!asset_id) {
        return fail("preview.placeholder_video_invalid_payload",
                    "Placeholder video assetId is invalid.");
    }
    const auto width = width_value->as<std::uint64_t>();
    const auto height = height_value->as<std::uint64_t>();
    if (width == 0 || height == 0 || width > 8192 || height > 8192) {
        return fail("preview.placeholder_video_invalid_payload",
                    "Placeholder video dimensions are out of bounds.");
    }
    std::vector<core::PreparedVideoSample> samples;
    for (const auto& entry : sample_values->array_range()) {
        const auto* sample_duration =
            entry.is_object() ? core::json_access::member(entry, "durationMs") : nullptr;
        if (!sample_duration || !sample_duration->is_uint64()) {
            return fail("preview.placeholder_video_invalid_payload",
                        "Placeholder video sample durations must be positive integers.");
        }
        const auto dur = sample_duration->as<std::uint64_t>();
        if (dur == 0) {
            return fail("preview.placeholder_video_invalid_payload",
                        "Placeholder video sample duration must be positive.");
        }
        samples.push_back({.duration_ms = dur});
    }
    std::optional<std::string> source_revision;
    if (const auto* revision = core::json_access::member(*video, "sourceRevision");
        revision && revision->is_string())
        source_revision = std::string(revision->as_string_view());
    core::PlaceholderVideo placeholder{
        .asset = std::move(*asset_id.value_if()),
        .width = static_cast<std::uint16_t>(width),
        .height = static_cast<std::uint16_t>(height),
        .duration_ms = duration->as<std::uint64_t>(),
        .samples = std::move(samples),
        .source_revision = std::move(source_revision),
    };
    return m_preview_host->install_placeholder_video(std::move(placeholder), *session_gen,
                                                     *wait_gen);
}

bool RuntimePreviewController::reset() { return m_preview_host->reset(); }

bool RuntimePreviewController::reload() { return m_preview_host->reload(); }

bool RuntimePreviewController::start() { return m_preview_host->start(); }

bool RuntimePreviewController::stop() { return m_preview_host->stop(); }

bool RuntimePreviewController::step(double delta_seconds)
{
    return m_preview_host->step(delta_seconds);
}

RuntimePreviewHandle RuntimePreviewController::runtime_handle() const noexcept
{
    const auto handle = m_preview_host->runtime_handle();
    return {.session_generation = handle.session_generation.number(),
            .backend_generation = handle.backend_generation.number()};
}

bool RuntimePreviewController::dispatch(RuntimePreviewHandle handle,
                                        core::RuntimeInputMessage input)
{
    const auto session = host::GameSessionGeneration::from_number(handle.session_generation);
    const auto backend = host::BackendGeneration::from_number(handle.backend_generation);
    if (!session || !backend)
        return false;
    return m_preview_host->dispatch(
        {.session_generation = *session, .backend_generation = *backend}, std::move(input));
}

std::string RuntimePreviewController::player_request(std::string_view request_text)
{
    auto decoded = core::editor::decode_preview_player_request_text(request_text);
    auto result = decoded ? m_preview_host->player_request(*decoded.value_if())
                          : core::Result<host::PreviewPlayerReply, core::Diagnostics>::failure(
                                std::move(decoded).error());
    const auto handle = runtime_handle();
    jsoncons::json response =
        jsoncons::json::object({{"schema", core::editor::preview_player_response_schema},
                                {"version", core::editor::editor_runtime_protocol_version},
                                {"sessionGeneration", handle.session_generation},
                                {"backendGeneration", handle.backend_generation},
                                {"ok", static_cast<bool>(result)},
                                {"diagnostics", jsoncons::json::array()}});
    if (result) {
        response["result"] = jsoncons::json::object();
        if (const auto& rollback = result.value().rollback)
            response["result"] =
                jsoncons::json::object({{"enabled", rollback->enabled},
                                        {"canRollback", rollback->rollback_depth > 0},
                                        {"canRollforward", rollback->rollforward_depth > 0},
                                        {"rollbackDepth", rollback->rollback_depth},
                                        {"rollforwardDepth", rollback->rollforward_depth},
                                        {"retainedBytes", rollback->retained_bytes},
                                        {"memoryBudgetBytes", rollback->memory_budget_bytes}});
    } else
        for (const auto& diagnostic : result.error())
            response["diagnostics"].push_back(
                jsoncons::json::object({{"code", diagnostic.code},
                                        {"message", diagnostic.message},
                                        {"path", diagnostic.source_path}}));
    return core::json_access::dump(response);
}

bool RuntimePreviewController::continue_dialogue() { return m_preview_host->continue_dialogue(); }

bool RuntimePreviewController::select_dialogue_choice(std::string edge_id)
{
    auto edge = core::DialogueEdgeId::create(std::move(edge_id));
    return edge && m_preview_host->select_dialogue_choice(*edge.value_if());
}

bool RuntimePreviewController::select_scene_choice(std::string option_id)
{
    auto option = core::SceneChoiceOptionId::create(std::move(option_id));
    return option && m_preview_host->select_scene_choice(*option.value_if());
}

bool RuntimePreviewController::navigate(std::string exit_id)
{
    auto exit = core::RoomExitId::create(std::move(exit_id));
    return exit && m_preview_host->navigate(*exit.value_if());
}

bool RuntimePreviewController::select_subjects(
    std::vector<core::compiled::InteractionSubject> subjects)
{
    return m_preview_host->select_subjects(std::move(subjects));
}

bool RuntimePreviewController::primary_activate(core::compiled::InteractionSubject subject)
{
    return m_preview_host->primary_activate(std::move(subject));
}

bool RuntimePreviewController::open_verb_menu(core::compiled::InteractionSubject subject)
{
    return m_preview_host->open_verb_menu(std::move(subject));
}

bool RuntimePreviewController::clear_subject_selection()
{
    return m_preview_host->clear_subject_selection();
}

bool RuntimePreviewController::run_interaction(
    const std::string& verb_id, std::vector<core::InteractionSubjectBinding> bindings)
{
    return m_preview_host->run_interaction(verb_id, std::move(bindings));
}

#if NOVELTEA_ENABLE_DEVTOOLS
std::string RuntimePreviewController::set_variable(const std::string& variable_id,
                                                   core::RuntimeValue value)
{
    return typed_mutation_result(m_preview_host->set_variable(variable_id, std::move(value)));
}

std::string RuntimePreviewController::reset_variable(const std::string& variable_id)
{
    return typed_mutation_result(m_preview_host->reset_variable(variable_id));
}

std::string RuntimePreviewController::teleport_room(const std::string& room_id)
{
    return typed_mutation_result(m_preview_host->teleport_room(room_id));
}

std::string RuntimePreviewController::create_runtime_instance(const std::string& kind,
                                                              const std::string& source_kind,
                                                              const std::string& source_id)
{
    return typed_mutation_result(
        m_preview_host->create_runtime_instance(kind, source_kind, source_id));
}

std::string RuntimePreviewController::replace_runtime_instance_configuration(
    const std::string& kind, const std::string& instance_id, const std::string& source_kind,
    const std::string& source_id)
{
    return typed_mutation_result(m_preview_host->replace_runtime_instance_configuration(
        kind, instance_id, source_kind, source_id));
}

std::string
RuntimePreviewController::clear_runtime_instance_configuration(const std::string& kind,
                                                               const std::string& instance_id)
{
    return typed_mutation_result(
        m_preview_host->clear_runtime_instance_configuration(kind, instance_id));
}

std::string RuntimePreviewController::destroy_runtime_instance(const std::string& kind,
                                                               const std::string& instance_id)
{
    return typed_mutation_result(m_preview_host->destroy_runtime_instance(kind, instance_id));
}

std::string RuntimePreviewController::retarget_runtime_room_exit(const std::string& room_id,
                                                                 const std::string& exit_id,
                                                                 const std::string& target_room_id)
{
    return typed_mutation_result(
        m_preview_host->retarget_runtime_room_exit(room_id, exit_id, target_room_id));
}
#endif

bool RuntimePreviewController::begin_recording() { return m_preview_host->begin_recording(); }

bool RuntimePreviewController::end_recording() { return m_preview_host->end_recording(); }

bool RuntimePreviewController::clear_recording() { return m_preview_host->clear_recording(); }

bool RuntimePreviewController::undo_recording_step()
{
    return m_preview_host->undo_recording_step();
}

bool RuntimePreviewController::replay_recording() { return m_preview_host->replay_recording(); }

bool RuntimePreviewController::load_document(std::string rml, std::string source_url)
{
    return m_preview_host->load_document(
        {.rml = std::move(rml), .source_url = std::move(source_url)});
}

bool RuntimePreviewController::execute_lua(std::string source, std::string chunk_name)
{
    return m_preview_host->execute_lua(
        {.source = std::move(source), .chunk_name = std::move(chunk_name)});
}

bool RuntimePreviewController::apply_editor_document(
    core::editor::TypedEditorPreviewDocument document)
{
    return m_preview_host->apply_editor_document(std::move(document));
}

bool RuntimePreviewController::apply_focused_editor_document(
    core::editor::FocusedEditorDocumentRequest request)
{
    return m_preview_host->apply_focused_editor_document(std::move(request));
}

bool RuntimePreviewController::begin_tracked_focused_apply(
    core::editor::FocusedEditorDocumentRequest request)
{
    return m_preview_host->begin_tracked_focused_apply(std::move(request));
}

std::optional<core::editor::FocusedApplyResult>
RuntimePreviewController::poll_focused_apply(std::string_view request_id,
                                             std::uint64_t apply_sequence)
{
    return m_preview_host->poll_focused_apply(request_id, apply_sequence);
}

bool RuntimePreviewController::request_screenshot(std::string path)
{
    return m_preview_host->request_screenshot(std::move(path));
}

AudioVoiceHandle RuntimePreviewController::play_audio_sfx(const std::string& path, float volume,
                                                          float pitch)
{
    return m_preview_host->play_audio_sfx(path, volume, pitch);
}

AudioTrackHandle RuntimePreviewController::play_audio_track(const AudioTrackId& track_id,
                                                            const std::string& path, float volume,
                                                            bool loop)
{
    return m_preview_host->play_audio_track(track_id, path, volume, loop);
}

void RuntimePreviewController::stop_audio_track(const AudioTrackId& track_id, float fade_seconds)
{
    m_preview_host->stop_audio_track(track_id, fade_seconds);
}

void RuntimePreviewController::stop_all_preview_audio(float fade_seconds)
{
    m_preview_host->stop_all_preview_audio(fade_seconds);
}

#if NOVELTEA_ENABLE_DEVTOOLS
std::string RuntimePreviewController::fast_forward_to_input()
{
    constexpr int max_steps = 800;
    int applied = 0;
    std::string reason = "stabilization-limit";
    for (; applied < max_steps; ++applied) {
        auto presentation = m_preview_host->fast_forward_presentation_once();
        if (!presentation.diagnostics.empty()) {
            reason = "error";
            break;
        }
        if (presentation.disposition ==
            core::PresentationFastForwardDisposition::StoppedAtNonSkippableOperation) {
            reason = "non-skippable-presentation";
            break;
        }
        if (presentation.disposition ==
            core::PresentationFastForwardDisposition::CompletedSkippableOperation) {
            bool dispatched = true;
            for (auto& input : presentation.inputs)
                dispatched = m_preview_host->dispatch(std::move(input)) && dispatched;
            if (!dispatched) {
                reason = "error";
                break;
            }
            continue;
        }
        const auto& publication = m_preview_host->publication();
        const auto* view = publication ? &publication->gameplay_ui : nullptr;
        if (!view) {
            reason = "unloaded";
            break;
        }
        if ((view->dialogue && view->dialogue->choice &&
             !view->dialogue->choice->options.empty()) ||
            (view->scene && view->scene->choice && !view->scene->choice->options.empty())) {
            reason = "choice-available";
            break;
        }
        if (view->room && std::any_of(view->room->exits.begin(), view->room->exits.end(),
                                      [](const auto& exit) { return exit.enabled; })) {
            reason = "navigation-available";
            break;
        }
        const auto& controls = view->room ? view->room->controls : view->inventory.controls;
        if (std::any_of(controls.begin(), controls.end(),
                        [](const auto& control) { return control.enabled; })) {
            reason = "action-available";
            break;
        }
        if (!m_preview_host->dispatch(core::RuntimeInputMessage{core::FastForwardInput{}})) {
            reason = view->mode == "ended" ? "game-end" : "explicit-input";
            break;
        }
    }
    auto final_snapshot = core::json_access::parse(debug_snapshot());
    return core::json_access::dump(jsoncons::json::object(
        {{"reason", reason},
         {"stepsApplied", applied},
         {"ticksApplied", applied},
         {"finalSnapshot", final_snapshot ? std::move(*final_snapshot) : jsoncons::json::null()}}));
}

std::optional<devtools::RuntimeDebugSnapshot> RuntimePreviewController::debug_snapshot_value() const
{
    const auto& publication = m_preview_host->publication();
    if (!publication)
        return std::nullopt;
    core::Diagnostics diagnostics = m_preview_host->runtime_diagnostics();
    core::append_diagnostics(diagnostics, m_preview_host->preview_diagnostics());
    std::optional<devtools::RuntimeDeferredVideoWait> deferred_wait;
    const auto pending_videos = m_preview_host->deferred_videos();
    if (!pending_videos.empty()) {
        devtools::RuntimeDeferredVideoWait wait{
            .session_generation = m_preview_host->runtime_handle().session_generation.number(),
            .wait_generation = m_preview_host->deferred_video_wait_generation(),
            .asset_ids = {}};
        wait.asset_ids.reserve(pending_videos.size());
        for (const auto& id : pending_videos)
            wait.asset_ids.push_back(id.text());
        deferred_wait = std::move(wait);
    }
    std::vector<std::string> simulated_ids;
    const auto simulated = m_preview_host->simulated_videos();
    simulated_ids.reserve(simulated.size());
    for (const auto& id : simulated)
        simulated_ids.push_back(id.text());
    return devtools::RuntimeDebugSnapshot{.publication = *publication,
                                          .diagnostics = std::move(diagnostics),
                                          .preview_running = m_preview_host->preview_running(),
                                          .deferred_video_wait = std::move(deferred_wait),
                                          .simulated_videos = std::move(simulated_ids)};
}

std::string
RuntimePreviewController::encode_debug_snapshot(const devtools::RuntimeDebugSnapshot& snapshot)
{
    return core::json_access::dump(encode_preview_debug_snapshot(
        snapshot.publication, snapshot.diagnostics, snapshot.preview_running,
        snapshot.deferred_video_wait, snapshot.simulated_videos));
}

std::string RuntimePreviewController::debug_snapshot() const
{
    auto snapshot = debug_snapshot_value();
    if (!snapshot)
        return {};
    return encode_debug_snapshot(*snapshot);
}
#endif

const std::optional<runtime::RuntimePublication>&
RuntimePreviewController::publication() const noexcept
{
    return m_preview_host->publication();
}

const runtime::RuntimeObservationSnapshot& RuntimePreviewController::observations() const noexcept
{
    return m_preview_host->observations();
}

const std::vector<runtime::RuntimeEvent>& RuntimePreviewController::events() const noexcept
{
    return m_preview_host->events();
}

const core::Diagnostics& RuntimePreviewController::preview_diagnostics() const noexcept
{
    return m_preview_host->preview_diagnostics();
}

core::Diagnostics RuntimePreviewController::take_preview_diagnostics()
{
    return m_preview_host->take_preview_diagnostics();
}

void RuntimePreviewController::report_diagnostics(core::Diagnostics diagnostics)
{
    m_preview_host->report_diagnostics(std::move(diagnostics));
}

std::uint64_t RuntimePreviewController::host_generation() const noexcept
{
    return m_preview_host ? m_preview_host->host_generation() : 0;
}

const char* RuntimePreviewController::active_shader_variant() const noexcept
{
    return m_preview_host ? m_preview_host->active_shader_variant() : "";
}

} // namespace noveltea
