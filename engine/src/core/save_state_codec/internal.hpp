#pragma once

#include "../json_decoder.hpp"

#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_codec.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <utility>

namespace noveltea::core {
namespace save_state_codec {

constexpr std::string_view k_schema = "noveltea.save.state";
constexpr std::string_view k_missing = "save_codec.missing_field";
constexpr std::string_view k_type = "save_codec.type";
constexpr std::string_view k_unknown = "save_codec.unknown_field";
constexpr std::string_view k_value = "save_codec.invalid_value";
constexpr std::string_view k_id = "save_codec.invalid_id";
constexpr std::string_view k_variant = "save_codec.invalid_variant";

inline std::string child(std::string_view parent, std::string_view name)
{
    return JsonDecoder::child(parent, name);
}

inline std::string index(std::string_view parent, std::size_t value)
{
    return JsonDecoder::index(parent, value);
}

class Decoder final : public JsonDecoder {
public:
    explicit Decoder(std::string source_path)
        : JsonDecoder(std::move(source_path),
                      JsonDecoderCodes{.missing_field = std::string(k_missing),
                                       .type = std::string(k_type),
                                       .unknown_field = std::string(k_unknown),
                                       .invalid_number = std::string(k_type),
                                       .invalid_id = std::string(k_id),
                                       .unknown_value = std::string(k_value)})
    {
    }
};

jsoncons::json encode_durable_stage_address(const StageNodeAddress& address);
std::optional<StageNodeAddress>
decode_durable_stage_address(Decoder& d, const jsoncons::json& value, std::string_view pointer);

jsoncons::json encode_value(const RuntimeValue& value);
std::optional<RuntimeValue> decode_value(Decoder& d, const jsoncons::json& value,
                                         std::string_view pointer);
jsoncons::json encode_persistable_value(const PersistableValue& value);
std::optional<PersistableValue> decode_persistable_value(Decoder& d, const jsoncons::json& value,
                                                         std::string_view pointer);
// Full intensity stays implicit, so records without a weight keep their shape.
inline jsoncons::json with_expression_weight(jsoncons::json record, double weight)
{
    if (weight != 1.0)
        record["weight"] = weight;
    return record;
}

inline std::optional<double> decode_expression_weight(Decoder& d, const jsoncons::json& record,
                                                      std::string_view pointer)
{
    const auto* value = json_access::member(record, "weight");
    if (value == nullptr)
        return 1.0;
    const auto weight = json_access::get<double>(*value);
    if (weight && compiled::valid_expression_weight(*weight))
        return weight;
    d.error(k_type, "Expected an Expression weight between zero and one.",
            child(pointer, "weight"));
    return std::nullopt;
}

template<class Id> jsoncons::json encode_optional_id(const std::optional<Id>& value)
{
    return value ? jsoncons::json(value->text()) : jsoncons::json::null();
}
jsoncons::json encode_owner(const PropertyOwnerRef& owner);
std::optional<PropertyOwnerRef> decode_owner(Decoder& d, const jsoncons::json& value,
                                             std::string_view pointer);
jsoncons::json encode_property_target(const PropertyTargetRef& target);
std::optional<PropertyTargetRef> decode_property_target(Decoder& d, const jsoncons::json& value,
                                                        std::string_view pointer);
jsoncons::json encode_location(const compiled::InteractableLocation& location);
std::optional<compiled::InteractableLocation>
decode_location(Decoder& d, const jsoncons::json& value, std::string_view pointer);
jsoncons::json encode_destination(const ReturnDestination& destination);
std::optional<ReturnDestination> decode_destination(Decoder& d, const jsoncons::json& value,
                                                    std::string_view pointer);
jsoncons::json encode_scene_position(const SceneFramePosition& position);
std::optional<SceneFramePosition> decode_scene_position(Decoder& d, const jsoncons::json& value,
                                                        std::string_view pointer);
jsoncons::json encode_dialogue_position(const DialogueFramePosition& value);
std::optional<DialogueFramePosition>
decode_dialogue_position(Decoder& d, const jsoncons::json& value, std::string_view pointer);
jsoncons::json encode_interaction_program(const InteractionProgramRef& value);
std::optional<InteractionProgramRef>
decode_interaction_program(Decoder& d, const jsoncons::json& value, std::string_view pointer);
jsoncons::json encode_interaction_position(const InteractionFramePosition& value);
std::optional<InteractionFramePosition>
decode_interaction_position(Decoder& d, const jsoncons::json& value, std::string_view pointer);
jsoncons::json encode_room_position(const RoomTransitionPosition& value);
std::optional<RoomTransitionPosition> decode_room_position(Decoder& d, const jsoncons::json& value,
                                                           std::string_view pointer);
jsoncons::json encode_frame(const SavedFlowFrame& frame);
std::optional<SavedFlowFrame> decode_frame(Decoder& d, const jsoncons::json& value,
                                           std::string_view pointer);
jsoncons::json encode_captured_message(const std::optional<CapturedMessageOccurrence>& value);
std::optional<std::optional<CapturedMessageOccurrence>>
decode_captured_message(Decoder& d, const jsoncons::json& value, std::string_view pointer);
jsoncons::json encode_text_origin(const TextLogOrigin& origin);
std::optional<TextLogOrigin> decode_text_origin(Decoder& d, const jsoncons::json& value,
                                                std::string_view pointer);
jsoncons::json encode_text_log(const CompiledProject& project, const TextLogEntry& entry);
std::optional<TextLogEntry> decode_text_log(Decoder& d, const jsoncons::json& value,
                                            std::string_view pointer);
jsoncons::json encode_mode(const RuntimeMode& mode);
std::optional<RuntimeMode> decode_mode(Decoder& d, const jsoncons::json& value,
                                       std::string_view pointer);
template<class T, class Function>
std::optional<std::vector<T>> decode_array(Decoder& d, const jsoncons::json* value,
                                           std::string_view pointer, Function&& decode);
jsoncons::json encode_blocker(const std::optional<SavedFlowBlocker>& blocker);
std::optional<std::optional<SavedFlowBlocker>>
decode_blocker(Decoder& d, const jsoncons::json& value, std::string_view pointer);

struct SavedPresentationRecords {
    SavedStageDesiredState stage_desired;
    SavedStageFeatureState stage_features;
    SavedStageMotionState stage_motion;
    SavedModelMotionPhases model_motion_phases;
    SavedModelPlaybackState model_playback;
    SavedStageCompositionInputs stage_composition_inputs;
    std::vector<SavedMotionSelection> motion_selections;
    std::vector<SavedMaterialSelection> material_selections;
    std::vector<SavedMaterialParameter> material_parameters;
    std::vector<SavedPostprocessEffect> postprocess_effects;
    std::vector<SavedMountedStage> desired_mounted_stages;
    std::vector<SavedMountedLayout> layouts;
    std::vector<SavedLayoutStateSlot> layout_state_slots;
    std::vector<SavedDesiredAudio> desired_audio;
    std::vector<SavedDesiredAudioFilter> desired_audio_filters;
    std::optional<PresentedTextState> presented_text;
    std::optional<ActiveChoiceState> active_choice;
    SavedStageLightState stage_lights;
    SavedStageParameterState stage_parameters;
    SavedStageAudioState stage_audio;
    SavedStageParticleEmittingState stage_particle_emitting;
    SavedControlledStagePlayback controlled_playback;
    std::vector<SavedCinematic> cinematics;
    SavedInheritedStageCameras inherited_stage_cameras;
    SavedStageCameraSelections stage_cameras;
    SavedStageCameraLensState stage_camera_lenses;
};

jsoncons::json encode_presentation_records(const CompiledProject& project, const SaveState& save);
std::optional<SavedPresentationRecords>
decode_presentation_records(Decoder& d, const jsoncons::json& value, std::string_view pointer);

Result<jsoncons::json, Diagnostics> encode_save_state_impl(const CompiledProject& project,
                                                           const SaveState& save);
Result<SaveState, Diagnostics> decode_save_state_wire_impl(const jsoncons::json& document,
                                                           std::string source_path);
Result<void, Diagnostics> validate_save_state_impl(const CompiledProject& project,
                                                   const SaveState& save, std::string source_path);
Result<SaveState, Diagnostics> decode_save_state_impl(const CompiledProject& project,
                                                      const jsoncons::json& document,
                                                      std::string source_path);

} // namespace save_state_codec
} // namespace noveltea::core
