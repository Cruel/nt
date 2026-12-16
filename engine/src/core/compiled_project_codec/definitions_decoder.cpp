#include "internal.hpp"
#include "noveltea/core/character_automatic_motion.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/spatial_stage.hpp"

namespace noveltea::core::compiled::wire::detail {

namespace {
std::optional<std::int32_t> decode_order(Decoder& decoder, const jsoncons::json& value,
                                         std::string_view pointer)
{
    auto number = decoder.finite_number(value, pointer);
    if (!number || std::trunc(*number) != *number ||
        *number < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
        *number > static_cast<double>(std::numeric_limits<std::int32_t>::max())) {
        decoder.error(k_code_number, "Expected a 32-bit integer.", std::string(pointer));
        return std::nullopt;
    }
    return static_cast<std::int32_t>(*number);
}

std::optional<LayoutClockDomain>
decode_presentation_clock(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    return decoder.enumeration<LayoutClockDomain>(
        value, pointer,
        {{"gameplay", LayoutClockDomain::Gameplay},
         {"unscaled-presentation", LayoutClockDomain::UnscaledPresentation}});
}

std::optional<HotspotHighlight>
decode_hotspot_highlight(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected hotspot highlight object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "default" && decoder.object(value, pointer, {"kind"}))
        return DefaultHotspotHighlight{};
    if (*kind == "none" && decoder.object(value, pointer, {"kind"}))
        return NoHotspotHighlight{};
    if (*kind == "material" &&
        decoder.object(value, pointer,
                       {"kind", "material", "materialParameters", "materialTextures"})) {
        const auto* material_value = decoder.member(value, "material", pointer);
        const auto* parameters_value = json_access::member(value, "materialParameters");
        const auto* textures_value = json_access::member(value, "materialTextures");
        if (material_value) {
            auto application = jsoncons::json::object({
                {"material", *material_value},
                {"parameters", parameters_value ? *parameters_value : jsoncons::json::array()},
                {"textures", textures_value ? *textures_value : jsoncons::json::array()},
            });
            if (auto decoded = decode_material_application(decoder, application, pointer))
                return MaterialHotspotHighlight{std::move(decoded->material),
                                                std::move(decoded->parameters),
                                                std::move(decoded->textures)};
        }
    }
    decoder.error(k_code_variant, "Unknown hotspot highlight kind.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<CursorTarget> decode_hotspot_cursor_target(Decoder& decoder,
                                                         const jsoncons::json& target,
                                                         std::string_view pointer)
{
    if (!target.is_object()) {
        decoder.error(k_code_type, "Hotspot cursor target must be an object.",
                      std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(target, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "system") {
        if (!decoder.object(target, pointer, {"cursor", "kind"}))
            return std::nullopt;
        const auto* cursor_value = decoder.member(target, "cursor", pointer);
        auto cursor = cursor_value ? decoder.enumeration<CursorSystemName>(
                                         *cursor_value, pointer_child(pointer, "cursor"),
                                         {{"default", CursorSystemName::Default},
                                          {"pointer", CursorSystemName::Pointer},
                                          {"text", CursorSystemName::Text},
                                          {"wait", CursorSystemName::Wait},
                                          {"progress", CursorSystemName::Progress},
                                          {"crosshair", CursorSystemName::Crosshair},
                                          {"move", CursorSystemName::Move},
                                          {"not-allowed", CursorSystemName::NotAllowed},
                                          {"ns-resize", CursorSystemName::NsResize},
                                          {"ew-resize", CursorSystemName::EwResize},
                                          {"nesw-resize", CursorSystemName::NeswResize},
                                          {"nwse-resize", CursorSystemName::NwseResize}})
                                   : std::nullopt;
        return cursor ? std::optional<CursorTarget>(
                            CursorTarget{CursorTargetKind::System, *cursor, {}})
                      : std::nullopt;
    }
    if (*kind == "named") {
        if (!decoder.object(target, pointer, {"id", "kind"}))
            return std::nullopt;
        const auto* id_value = decoder.member(target, "id", pointer);
        auto id = id_value ? decoder.string(*id_value, pointer_child(pointer, "id")) : std::nullopt;
        return id ? std::optional<CursorTarget>(CursorTarget{
                        CursorTargetKind::Named, CursorSystemName::Default, std::move(*id)})
                  : std::nullopt;
    }
    if (*kind == "none" && decoder.object(target, pointer, {"kind"}))
        return CursorTarget{CursorTargetKind::None, CursorSystemName::None, {}};
    decoder.error(k_code_enum, "Unknown hotspot cursor target kind.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

struct DecodedHotspotCommon {
    HotspotId id;
    std::string label;
    Condition condition;
    std::int32_t input_order;
    HotspotHighlight highlight;
    std::optional<CursorTarget> cursor;
};

std::optional<std::vector<InventoryDefinition>>
decode_inventories(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    auto inventories = decoder.array<InventoryDefinition>(
        value, pointer,
        [&](const jsoncons::json& inventory,
            const std::string& item_pointer) -> std::optional<InventoryDefinition> {
            if (!decoder.object(inventory, item_pointer, {"id", "label"}))
                return std::nullopt;
            const auto* id_value = decoder.member(inventory, "id", item_pointer);
            const auto* label_value = decoder.member(inventory, "label", item_pointer);
            auto id = id_value
                          ? decoder.id<InventoryId>(*id_value, pointer_child(item_pointer, "id"))
                          : std::nullopt;
            auto label = label_value
                             ? decoder.string(*label_value, pointer_child(item_pointer, "label"))
                             : std::nullopt;
            return id && label ? std::optional<InventoryDefinition>(
                                     InventoryDefinition{std::move(*id), std::move(*label)})
                               : std::nullopt;
        });
    if (inventories)
        decoder.duplicate_ids(*inventories, pointer,
                              [](const InventoryDefinition& inventory) -> const InventoryId& {
                                  return inventory.id;
                              });
    return inventories;
}

std::optional<std::vector<TraitProperty>>
decode_owner_contracts(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    return decoder.array<TraitProperty>(
        value, pointer,
        [&](const jsoncons::json& property,
            const std::string& item_pointer) -> std::optional<TraitProperty> {
            return decode_owner_property_contract(decoder, property, item_pointer);
        });
}

std::optional<FeatureDefinition> decode_feature(Decoder& decoder, const jsoncons::json& value,
                                                std::string_view pointer)
{
    if (!decoder.object(
            value, pointer,
            {"id", "inventories", "label", "properties", "propertyAssignments", "traits"}))
        return std::nullopt;
    auto identity = decode_identity<FeatureId>(decoder, value, pointer);
    const auto* label_value = decoder.member(value, "label", pointer);
    const auto* properties_value = decoder.member(value, "properties", pointer);
    const auto* inventories_value = decoder.member(value, "inventories", pointer);
    auto label =
        label_value ? decoder.string(*label_value, pointer_child(pointer, "label")) : std::nullopt;
    auto properties = properties_value
                          ? decode_owner_contracts(decoder, *properties_value,
                                                   pointer_child(pointer, "properties"))
                          : std::nullopt;
    auto inventories = inventories_value ? decode_inventories(decoder, *inventories_value,
                                                              pointer_child(pointer, "inventories"))
                                         : std::nullopt;
    if (!identity || !label || !properties || !inventories)
        return std::nullopt;
    return FeatureDefinition{std::move(*identity), std::move(*label), std::move(*properties),
                             std::move(*inventories)};
}

std::optional<RoomHotspotTarget>
decode_room_hotspot_target(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected Room hotspot target object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "none" && decoder.object(value, pointer, {"kind"}))
        return NoHotspotTarget{};
    if (*kind == "owner-feature" && decoder.object(value, pointer, {"featureId", "kind"})) {
        const auto* feature_value = decoder.member(value, "featureId", pointer);
        auto feature = feature_value ? decoder.id<FeatureId>(*feature_value,
                                                             pointer_child(pointer, "featureId"))
                                     : std::nullopt;
        if (feature)
            return HotspotOwnerFeatureTarget{std::move(*feature)};
    }
    if (*kind == "subject" && decoder.object(value, pointer, {"kind", "subject"})) {
        const auto* subject_value = decoder.member(value, "subject", pointer);
        auto subject = subject_value ? decode_interaction_subject(decoder, *subject_value,
                                                                  pointer_child(pointer, "subject"))
                                     : std::nullopt;
        if (subject)
            return HotspotSubjectTarget{std::move(*subject)};
    }
    if (*kind == "exit" && decoder.object(value, pointer, {"exitId", "kind"})) {
        const auto* exit_value = decoder.member(value, "exitId", pointer);
        auto exit = exit_value
                        ? decoder.id<RoomExitId>(*exit_value, pointer_child(pointer, "exitId"))
                        : std::nullopt;
        if (exit)
            return RoomExitHotspotTarget{std::move(*exit)};
    }
    decoder.error(k_code_variant, "Unknown Room hotspot target kind.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<InteractableHotspotTarget>
decode_interactable_hotspot_target(Decoder& decoder, const jsoncons::json& value,
                                   std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected Interactable hotspot target object.",
                      std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "none" && decoder.object(value, pointer, {"kind"}))
        return NoHotspotTarget{};
    if (*kind == "owner" && decoder.object(value, pointer, {"kind"}))
        return HotspotOwnerTarget{};
    if (*kind == "owner-feature" && decoder.object(value, pointer, {"featureId", "kind"})) {
        const auto* feature_value = decoder.member(value, "featureId", pointer);
        auto feature = feature_value ? decoder.id<FeatureId>(*feature_value,
                                                             pointer_child(pointer, "featureId"))
                                     : std::nullopt;
        if (feature)
            return HotspotOwnerFeatureTarget{std::move(*feature)};
    }
    if (*kind == "subject" && decoder.object(value, pointer, {"kind", "subject"})) {
        const auto* subject_value = decoder.member(value, "subject", pointer);
        auto subject = subject_value ? decode_interaction_subject(decoder, *subject_value,
                                                                  pointer_child(pointer, "subject"))
                                     : std::nullopt;
        if (subject)
            return HotspotSubjectTarget{std::move(*subject)};
    }
    decoder.error(k_code_variant, "Unknown Interactable hotspot target kind.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<DecodedHotspotCommon>
decode_hotspot_common(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* label_value = decoder.member(value, "label", pointer);
    const auto* condition_value = decoder.member(value, "condition", pointer);
    const auto* order_value = decoder.member(value, "inputOrder", pointer);
    const auto* highlight_value = decoder.member(value, "highlight", pointer);
    const auto* cursor_value = json_access::member(value, "cursor");
    auto id =
        id_value ? decoder.id<HotspotId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    auto label =
        label_value ? decoder.string(*label_value, pointer_child(pointer, "label")) : std::nullopt;
    auto condition = condition_value ? decode_condition_impl(decoder, *condition_value,
                                                             pointer_child(pointer, "condition"))
                                     : std::nullopt;
    auto order = order_value
                     ? decode_order(decoder, *order_value, pointer_child(pointer, "inputOrder"))
                     : std::nullopt;
    auto highlight = highlight_value ? decode_hotspot_highlight(decoder, *highlight_value,
                                                                pointer_child(pointer, "highlight"))
                                     : std::nullopt;
    std::optional<CursorTarget> cursor;
    bool cursor_ok = true;
    if (cursor_value && !cursor_value->is_null()) {
        cursor =
            decode_hotspot_cursor_target(decoder, *cursor_value, pointer_child(pointer, "cursor"));
        cursor_ok = cursor.has_value();
    }
    if (!id || !label || !condition || !order || !highlight || !cursor_ok)
        return std::nullopt;
    return DecodedHotspotCommon{std::move(*id), std::move(*label),     std::move(*condition),
                                *order,         std::move(*highlight), std::move(cursor)};
}

std::optional<RectHotspotShape> decode_rect_hotspot_shape(Decoder& decoder,
                                                          const jsoncons::json& value,
                                                          std::string_view pointer,
                                                          bool motion_tracks_required = false)
{
    if (motion_tracks_required) {
        if (!decoder.object(value, pointer, {"bounds", "kind", "motionTracks"}))
            return std::nullopt;
    } else if (!decoder.object(value, pointer, {"bounds", "kind"})) {
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    const auto* bounds_value = decoder.member(value, "bounds", pointer);
    const auto* tracks_value =
        motion_tracks_required ? decoder.member(value, "motionTracks", pointer) : nullptr;
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    auto bounds = bounds_value
                      ? decode_rect(decoder, *bounds_value, pointer_child(pointer, "bounds"))
                      : std::nullopt;
    if (!kind || *kind != "rect") {
        decoder.error(k_code_variant, "Expected rectangular hotspot shape.",
                      pointer_child(pointer, "kind"));
        return std::nullopt;
    }
    auto tracks =
        tracks_value
            ? decoder.array<RectHotspotShape::MotionTrack>(
                  *tracks_value, pointer_child(pointer, "motionTracks"),
                  [&](const jsoncons::json& track, const std::string& track_pointer)
                      -> std::optional<RectHotspotShape::MotionTrack> {
                      if (!decoder.object(track, track_pointer, {"keyframes", "motionId"}))
                          return std::nullopt;
                      const auto* motion_value = decoder.member(track, "motionId", track_pointer);
                      const auto* keyframes_value =
                          decoder.member(track, "keyframes", track_pointer);
                      auto motion = motion_value ? decoder.id<AnimationMotionId>(
                                                       *motion_value,
                                                       pointer_child(track_pointer, "motionId"))
                                                 : std::nullopt;
                      auto keyframes =
                          keyframes_value
                              ? decoder.array<RectHotspotShape::Keyframe>(
                                    *keyframes_value, pointer_child(track_pointer, "keyframes"),
                                    [&](const jsoncons::json& keyframe,
                                        const std::string& keyframe_pointer)
                                        -> std::optional<RectHotspotShape::Keyframe> {
                                        if (!decoder.object(
                                                keyframe, keyframe_pointer,
                                                {"active", "bounds", "interpolation", "timeMs"}))
                                            return std::nullopt;
                                        const auto* time_value =
                                            decoder.member(keyframe, "timeMs", keyframe_pointer);
                                        const auto* interpolation_value = decoder.member(
                                            keyframe, "interpolation", keyframe_pointer);
                                        const auto* active_value =
                                            decoder.member(keyframe, "active", keyframe_pointer);
                                        const auto* key_bounds_value =
                                            decoder.member(keyframe, "bounds", keyframe_pointer);
                                        auto time =
                                            time_value
                                                ? decoder.unsigned_integer<std::uint64_t>(
                                                      *time_value,
                                                      pointer_child(keyframe_pointer, "timeMs"))
                                                : std::nullopt;
                                        auto interpolation =
                                            interpolation_value
                                                ? decoder.enumeration<
                                                      RectHotspotShape::Interpolation>(
                                                      *interpolation_value,
                                                      pointer_child(keyframe_pointer,
                                                                    "interpolation"),
                                                      {{"hold",
                                                        RectHotspotShape::Interpolation::Hold},
                                                       {"linear",
                                                        RectHotspotShape::Interpolation::Linear}})
                                                : std::nullopt;
                                        auto active =
                                            active_value
                                                ? decoder.boolean(
                                                      *active_value,
                                                      pointer_child(keyframe_pointer, "active"))
                                                : std::nullopt;
                                        auto key_bounds =
                                            key_bounds_value
                                                ? decode_rect(
                                                      decoder, *key_bounds_value,
                                                      pointer_child(keyframe_pointer, "bounds"))
                                                : std::nullopt;
                                        if (!time || !interpolation || !active || !key_bounds)
                                            return std::nullopt;
                                        return RectHotspotShape::Keyframe{
                                            *time, *interpolation, *active, std::move(*key_bounds)};
                                    })
                              : std::nullopt;
                      if (keyframes && keyframes->empty())
                          decoder.error(k_code_variant, "Hotspot motion track must have keyframes.",
                                        pointer_child(track_pointer, "keyframes"));
                      if (!motion || !keyframes || keyframes->empty())
                          return std::nullopt;
                      for (std::size_t index = 1; index < keyframes->size(); ++index)
                          if ((*keyframes)[index].time_ms <= (*keyframes)[index - 1].time_ms) {
                              decoder.error(k_code_variant,
                                            "Hotspot motion keyframes must be strictly increasing.",
                                            pointer_child(track_pointer, "keyframes"));
                              return std::nullopt;
                          }
                      return RectHotspotShape::MotionTrack{std::move(*motion),
                                                           std::move(*keyframes)};
                  })
        : motion_tracks_required ? std::nullopt
                                 : std::optional<std::vector<RectHotspotShape::MotionTrack>>(
                                       std::vector<RectHotspotShape::MotionTrack>{});
    if (!bounds || !tracks)
        return std::nullopt;
    return RectHotspotShape{std::move(*bounds), std::move(*tracks)};
}
} // namespace

std::optional<CursorTarget> decode_region_cursor(Decoder& decoder, const jsoncons::json& value,
                                                 std::string_view pointer)
{
    return decode_hotspot_cursor_target(decoder, value, pointer);
}

std::optional<RoomHotspotTarget>
decode_room_region_target(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    return decode_room_hotspot_target(decoder, value, pointer);
}

std::optional<RoomNavigationTransition> decode_navigation_transition(Decoder& decoder,
                                                                     const jsoncons::json& value,
                                                                     std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"color", "durationMs", "kind", "skippable", "resetContinuous", "material",
                         "stage", "track", "easing"}))
        return std::nullopt;
    const auto* kind_value = decoder.member(value, "kind", pointer);
    const auto* duration_value = decoder.member(value, "durationMs", pointer);
    const auto* color_value = decoder.member(value, "color", pointer);
    const auto* skippable_value = decoder.member(value, "skippable", pointer);
    auto kind =
        kind_value
            ? decoder.enumeration<TransitionKind>(*kind_value, pointer_child(pointer, "kind"),
                                                  {{"fade", TransitionKind::Fade},
                                                   {"cut", TransitionKind::Cut},
                                                   {"dissolve", TransitionKind::Dissolve},
                                                   {"material", TransitionKind::Material},
                                                   {"camera-blend", TransitionKind::CameraBlend},
                                                   {"camera-track", TransitionKind::CameraTrack}})
            : std::nullopt;
    auto duration = duration_value ? decoder.unsigned_integer<std::uint64_t>(
                                         *duration_value, pointer_child(pointer, "durationMs"))
                                   : std::nullopt;
    std::optional<std::string> color;
    bool color_ok = color_value != nullptr;
    if (color_value && !color_value->is_null()) {
        color = decoder.string(*color_value, pointer_child(pointer, "color"));
        color_ok = color.has_value();
    }
    auto skippable = skippable_value
                         ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                         : std::nullopt;
    if (!kind || !duration || !color_ok || !skippable)
        return std::nullopt;
    if ((*kind == TransitionKind::Cut) != (*duration == 0) ||
        (*kind != TransitionKind::Fade && color)) {
        decoder.error(k_code_variant, "Invalid Room navigation transition fields.",
                      std::string(pointer));
        return std::nullopt;
    }
    bool reset = false;
    if (const auto* it = json_access::member(value, "resetContinuous")) {
        const auto parsed = decoder.boolean(*it, pointer_child(pointer, "resetContinuous"));
        if (!parsed)
            return std::nullopt;
        reset = *parsed;
    }
    std::optional<MaterialId> material;
    if (const auto* it = json_access::member(value, "material"); it && !it->is_null()) {
        material = decode_reference<MaterialId>(decoder, *it, pointer_child(pointer, "material"),
                                                "material");
        if (!material)
            return std::nullopt;
    }
    if ((*kind == TransitionKind::Material) != material.has_value()) {
        decoder.error(k_code_variant, "Only Material transitions require a Material reference.",
                      std::string(pointer));
        return std::nullopt;
    }
    std::optional<StageId> stage;
    if (const auto* it = json_access::member(value, "stage"); it && !it->is_null()) {
        stage = decode_reference<StageId>(decoder, *it, pointer_child(pointer, "stage"), "stage");
        if (!stage)
            return std::nullopt;
    }
    std::optional<MotionTrackId> track;
    if (const auto* it = json_access::member(value, "track"); it && !it->is_null()) {
        track = decode_reference<MotionTrackId>(decoder, *it, pointer_child(pointer, "track"),
                                                "motion-track");
        if (!track)
            return std::nullopt;
    }
    if ((stage && !is_room_camera_transition(*kind)) ||
        ((*kind == TransitionKind::CameraTrack) != track.has_value()) ||
        (is_room_camera_transition(*kind) && reset)) {
        decoder.error(k_code_variant, "Invalid retained Camera transition fields.",
                      std::string(pointer));
        return std::nullopt;
    }
    auto easing = std::optional{TransitionEasing::Linear};
    if (const auto* it = json_access::member(value, "easing"))
        easing =
            decoder.enumeration<TransitionEasing>(*it, pointer_child(pointer, "easing"),
                                                  {{"linear", TransitionEasing::Linear},
                                                   {"ease-in", TransitionEasing::EaseIn},
                                                   {"ease-out", TransitionEasing::EaseOut},
                                                   {"ease-in-out", TransitionEasing::EaseInOut}});
    if (!easing)
        return std::nullopt;
    return RoomNavigationTransition{*kind,  *duration,           std::move(color), *skippable,
                                    reset,  std::move(material), std::move(stage), std::move(track),
                                    *easing};
}

std::optional<RectHotspotShape>
decode_region_envelope(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    return decode_rect_hotspot_shape(decoder, value, pointer, true);
}

std::optional<HotspotHighlight>
decode_region_highlight(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    return decode_hotspot_highlight(decoder, value, pointer);
}

namespace {
// Character model selectors remain logical names until the selected Model Asset
// and scene are resolved. The compiled decoder still enforces the strict wire shape.
struct CharacterModelWireReader {
    Decoder& decoder;
    const jsoncons::json& value;
    std::string path;

    [[nodiscard]] const jsoncons::json* field(const char* name) const
    {
        return json_access::member(value, name);
    }
    [[nodiscard]] std::optional<std::string> selector(const char* name, bool required = false)
    {
        const auto* raw = required ? decoder.member(value, name, path) : field(name);
        if (!raw)
            return std::nullopt;
        const auto result = decoder.string(*raw, pointer_child(path, name));
        if (result && result->empty()) {
            decoder.error(k_code_type, "Model selector must not be empty.",
                          pointer_child(path, name));
            return std::nullopt;
        }
        return result;
    }
    [[nodiscard]] double number(const char* name, double fallback, double min, double max,
                                bool exclusive_min = false)
    {
        if (const auto* raw = field(name)) {
            const auto result = decoder.finite_number(*raw, pointer_child(path, name));
            if (result && *result >= min && *result <= max && (!exclusive_min || *result > min))
                return *result;
            if (result)
                decoder.error(k_code_number, "Character model number is outside its bounds.",
                              pointer_child(path, name));
        }
        return fallback;
    }
    [[nodiscard]] std::uint64_t milliseconds(const char* name, std::uint64_t fallback,
                                             std::uint64_t min = 0, std::uint64_t max = 10000,
                                             bool required = false)
    {
        const auto* raw = required ? decoder.member(value, name, path) : field(name);
        if (raw) {
            const auto result =
                decoder.unsigned_integer<std::uint64_t>(*raw, pointer_child(path, name));
            if (result && *result >= min && *result <= max)
                return *result;
            if (result)
                decoder.error(k_code_number, "Character model timing is outside its bounds.",
                              pointer_child(path, name));
        }
        return fallback;
    }
    [[nodiscard]] bool boolean(const char* name, bool fallback)
    {
        const auto* raw = field(name);
        return raw ? decoder.boolean(*raw, pointer_child(path, name)).value_or(fallback) : fallback;
    }
    [[nodiscard]] bool mode(const char* name, std::string_view first, std::string_view second)
    {
        const auto result = selector(name);
        if (!result || *result == first)
            return false;
        if (*result == second)
            return true;
        decoder.error(k_code_enum, "Invalid Character model mode.", pointer_child(path, name));
        return false;
    }
    template<class T, class Decode>
    [[nodiscard]] std::map<std::string, T> map(const char* name, Decode decode)
    {
        std::map<std::string, T> result;
        const auto* raw = field(name);
        if (!raw)
            return result;
        const auto map_path = pointer_child(path, name);
        if (!raw->is_object()) {
            decoder.error(k_code_type, "Expected a string-keyed object.", map_path);
            return result;
        }
        for (const auto& entry : raw->object_range()) {
            const auto key = std::string(entry.key());
            const auto item_path = pointer_child(map_path, key);
            if (key.empty()) {
                decoder.error(k_code_type, "Model selector must not be empty.", item_path);
                continue;
            }
            if (auto decoded = decode(entry.value(), item_path))
                result.emplace(key, std::move(*decoded));
        }
        return result;
    }
    [[nodiscard]] std::optional<std::vector<std::string>> strings(const jsoncons::json& raw,
                                                                  const std::string& where)
    {
        auto result = decoder.array<std::string>(
            raw, where, [&](const auto& item, const auto& p) -> std::optional<std::string> {
                auto decoded = decoder.string(item, p);
                if (decoded && decoded->empty()) {
                    decoder.error(k_code_type, "Model selector must not be empty.", p);
                    return std::nullopt;
                }
                return decoded;
            });
        if (result && (result->empty() || result->size() > 512)) {
            decoder.error(k_code_number, "Model selector list requires 1 to 512 entries.", where);
            return std::nullopt;
        }
        return result;
    }
    [[nodiscard]] CharacterModelMorphWeights morphs(double min = -4, double max = 4)
    {
        return map<double>("morphWeights", [&](const auto& raw, const auto& p) {
            auto result = decoder.finite_number(raw, p);
            if (result && (*result < min || *result > max)) {
                decoder.error(k_code_number, "Character model morph weight is outside its bounds.",
                              p);
                result.reset();
            }
            return result;
        });
    }
    [[nodiscard]] CharacterModelMaterials materials()
    {
        return map<MaterialApplication>("materialOverrides", [&](const auto& raw, const auto& p) {
            return decode_material_application(decoder, raw, p);
        });
    }
    [[nodiscard]] CharacterBlinkTiming blink_timing()
    {
        CharacterBlinkTiming timing;
        timing.mode = mode("mode", "interval", "random-range") ? CharacterBlinkMode::RandomRange
                                                               : CharacterBlinkMode::Interval;
        constexpr auto max_ms = std::numeric_limits<std::uint64_t>::max();
        if (timing.mode == CharacterBlinkMode::Interval) {
            timing.interval_ms = milliseconds("intervalMs", 0, 1, max_ms, true);
            if (field("minIntervalMs") || field("maxIntervalMs") || field("doubleBlinkChance"))
                decoder.error(k_code_variant, "Interval blink cannot use random-range fields.",
                              path);
        } else {
            timing.min_interval_ms = milliseconds("minIntervalMs", 0, 100, 60000, true);
            timing.max_interval_ms = milliseconds("maxIntervalMs", 0, 100, 60000, true);
            timing.double_blink_chance = number("doubleBlinkChance", 0, 0, 1);
            if (field("intervalMs"))
                decoder.error(k_code_variant, "Random-range blink cannot use intervalMs.", path);
        }
        if (!valid_character_blink_timing(timing))
            decoder.error(k_code_number, "Invalid automatic blink timing.", path);
        return timing;
    }
    [[nodiscard]] SpeechSyncMode speech_mode()
    {
        if (const auto* raw = field("syncMode"))
            return decoder
                .enumeration<SpeechSyncMode>(*raw, pointer_child(path, "syncMode"),
                                             {{"auto", SpeechSyncMode::Auto},
                                              {"voice", SpeechSyncMode::Voice},
                                              {"text", SpeechSyncMode::Text},
                                              {"always", SpeechSyncMode::Always}})
                .value_or(SpeechSyncMode::Auto);
        return SpeechSyncMode::Auto;
    }
};

std::optional<CharacterModelBlink> decode_character_model_blink(CharacterModelWireReader r)
{
    if (!r.decoder.object(r.value, r.path,
                          {"mode", "intervalMs", "minIntervalMs", "maxIntervalMs",
                           "doubleBlinkChance", "closeMs", "holdMs", "openMs", "clip",
                           "morphWeights"}))
        return std::nullopt;
    CharacterModelBlink result;
    result.timing = r.blink_timing();
    constexpr auto max_ms = std::numeric_limits<std::uint64_t>::max();
    result.close_ms = r.milliseconds("closeMs", 70, 1, max_ms);
    result.hold_ms = r.milliseconds("holdMs", 50, 0, max_ms);
    result.open_ms = r.milliseconds("openMs", 90, 1, max_ms);
    if (bool(r.field("clip")) == bool(r.field("morphWeights"))) {
        r.decoder.error(k_code_variant, "Blink requires exactly one morph or clip target.", r.path);
        return std::nullopt;
    }
    if (r.field("clip")) {
        const auto clip = r.selector("clip", true);
        if (!clip)
            return std::nullopt;
        result.target = *clip;
    } else
        result.target = r.morphs(0, 1);
    return result;
}

std::optional<CharacterModelSpeaking> decode_character_model_speaking(CharacterModelWireReader r)
{
    const bool clip_target = r.field("clip") != nullptr;
    if (clip_target) {
        if (!r.decoder.object(r.value, r.path, {"clip", "layerMask", "syncMode", "voiceThreshold"}))
            return std::nullopt;
    } else if (!r.decoder.object(
                   r.value, r.path,
                   {"morphWeights", "syncMode", "voiceThreshold", "attackMs", "releaseMs", "gain"}))
        return std::nullopt;
    CharacterModelSpeaking result;
    result.sync_mode = r.speech_mode();
    result.voice_threshold = r.number("voiceThreshold", .04, .005, .5);
    if (clip_target) {
        const auto clip = r.selector("clip", true);
        if (!clip)
            return std::nullopt;
        result.target = CharacterModelClip{*clip, r.selector("layerMask")};
    } else {
        if (!r.decoder.member(r.value, "morphWeights", r.path))
            return std::nullopt;
        result.target = CharacterModelSpeechMorphs{
            r.morphs(0, 1), r.number("attackMs", 35, 0, 1000), r.number("releaseMs", 120, 0, 2000),
            r.number("gain", 1, 0, 16, true)};
    }
    return result;
}

std::optional<CharacterPose>
decode_character_model_pose(Decoder& decoder, const jsoncons::json& value, const std::string& path)
{
    if (!decoder.object(
            value, path,
            {"id", "clip", "loopMode", "rate", "nodeOverrides", "morphWeights", "fadeMs"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", path);
    auto id =
        id_value ? decoder.id<CharacterPoseId>(*id_value, pointer_child(path, "id")) : std::nullopt;
    if (!id)
        return std::nullopt;
    CharacterModelWireReader r{decoder, value, path};
    CharacterModelPose pose;
    pose.clip = r.selector("clip");
    if (const auto* loop = r.field("loopMode"))
        pose.loop_mode =
            decoder
                .enumeration<MotionTrackLoop>(*loop, pointer_child(path, "loopMode"),
                                              {{"loop", MotionTrackLoop::Loop},
                                               {"once", MotionTrackLoop::Once},
                                               {"ping-pong", MotionTrackLoop::PingPong}})
                .value_or(MotionTrackLoop::Loop);
    pose.rate = r.number("rate", 1, 0, 64, true);
    pose.fade_ms = r.milliseconds("fadeMs", 0);
    pose.morph_weights = r.morphs();
    pose.node_overrides = r.map<CharacterModelNodeOverride>(
        "nodeOverrides",
        [&](const auto& raw, const auto& p) -> std::optional<CharacterModelNodeOverride> {
            if (!decoder.object(raw, p, {"position", "rotationDeg", "scale", "mode"}))
                return std::nullopt;
            auto spatial = raw;
            spatial.erase("mode");
            const auto decoded = decode_spatial_transform(decoder, spatial, p);
            CharacterModelNodeOverride result;
            if (json_access::member(raw, "position"))
                result.transform.position = decoded.position;
            if (json_access::member(raw, "rotationDeg"))
                result.transform.rotation = decoded.rotation;
            if (json_access::member(raw, "scale"))
                result.transform.scale = decoded.scale;
            result.additive =
                CharacterModelWireReader{decoder, raw, p}.mode("mode", "replace", "additive");
            return result;
        });
    return CharacterPose{*id, {}, std::move(pose)};
}

std::optional<CharacterPresentationProfile>
decode_character_model_profile(Decoder& decoder, const jsoncons::json& value,
                               const std::string& path)
{
    if (!decoder.object(value, path,
                        {"kind", "id", "asset", "scene", "roots", "transform", "materialOverrides",
                         "layerMasks", "castShadows", "receiveShadows", "defaultPoseId", "poses",
                         "automaticAnimations"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", path);
    const auto* asset_value = decoder.member(value, "asset", path);
    const auto* default_value = decoder.member(value, "defaultPoseId", path);
    const auto* poses_value = decoder.member(value, "poses", path);
    auto id = id_value
                  ? decoder.id<CharacterPresentationProfileId>(*id_value, pointer_child(path, "id"))
                  : std::nullopt;
    auto asset = asset_value ? decode_reference<AssetId>(decoder, *asset_value,
                                                         pointer_child(path, "asset"), "asset")
                             : std::nullopt;
    auto default_pose =
        default_value
            ? decoder.id<CharacterPoseId>(*default_value, pointer_child(path, "defaultPoseId"))
            : std::nullopt;
    auto poses =
        poses_value
            ? decoder.array<CharacterPose>(*poses_value, pointer_child(path, "poses"),
                                           [&](const auto& raw, const auto& p) {
                                               return decode_character_model_pose(decoder, raw, p);
                                           })
            : std::nullopt;
    if (!id || !asset || !default_pose || !poses)
        return std::nullopt;
    decoder.duplicate_ids(
        *poses, pointer_child(path, "poses"),
        [](const CharacterPose& pose) -> const CharacterPoseId& { return pose.id; });
    CharacterModelWireReader r{decoder, value, path};
    CharacterModelProfile model{.asset = *asset};
    model.scene = r.selector("scene");
    if (const auto* roots = r.field("roots"))
        model.roots = r.strings(*roots, pointer_child(path, "roots"));
    if (const auto* transform = r.field("transform")) {
        const auto p = pointer_child(path, "transform");
        if (decoder.object(*transform, p, {"position", "rotationDeg", "scale"}))
            model.transform = decode_spatial_transform(decoder, *transform, p);
    }
    model.material_overrides = r.materials();
    model.layer_masks = r.map<std::vector<std::string>>(
        "layerMasks", [&](const auto& raw, const auto& p) { return r.strings(raw, p); });
    model.cast_shadows = r.boolean("castShadows", true);
    model.receive_shadows = r.boolean("receiveShadows", true);
    if (const auto* automatic = r.field("automaticAnimations")) {
        const auto p = pointer_child(path, "automaticAnimations");
        if (decoder.object(*automatic, p, {"blink", "speaking"})) {
            if (const auto* blink = decoder.member(*automatic, "blink", p);
                blink && !blink->is_null())
                model.blink =
                    decode_character_model_blink({decoder, *blink, pointer_child(p, "blink")});
            if (const auto* speech = decoder.member(*automatic, "speaking", p);
                speech && !speech->is_null())
                model.speaking = decode_character_model_speaking(
                    {decoder, *speech, pointer_child(p, "speaking")});
        }
    }
    return CharacterPresentationProfile{*id, {}, *default_pose,   std::move(*poses),
                                        {},  {}, std::move(model)};
}
} // namespace

std::optional<CharacterDefinition> decode_character(Decoder& decoder, const jsoncons::json& value,
                                                    std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"appearances", "defaults", "dialogue", "displayName", "expressions",
                         "gestures", "id", "idles", "initialWorldState", "inventories", "profiles",
                         "properties", "propertyAssignments", "traits"}))
        return std::nullopt;
    auto identity = decode_identity<CharacterId>(decoder, value, pointer);
    const auto* display_value = decoder.member(value, "displayName", pointer);
    const auto* properties_value = decoder.member(value, "properties", pointer);
    const auto* dialogue_value = decoder.member(value, "dialogue", pointer);
    const auto* defaults_value = decoder.member(value, "defaults", pointer);
    const auto* profiles_value = decoder.member(value, "profiles", pointer);
    const auto* expressions_value = decoder.member(value, "expressions", pointer);
    const auto* appearances_value = decoder.member(value, "appearances", pointer);
    const auto* gestures_value = json_access::member(value, "gestures");
    const auto* idles_value = json_access::member(value, "idles");
    const auto* inventories_value = decoder.member(value, "inventories", pointer);
    const auto* initial_world_value = decoder.member(value, "initialWorldState", pointer);
    auto display = display_value
                       ? decode_text(decoder, *display_value, pointer_child(pointer, "displayName"))
                       : std::nullopt;
    auto properties = properties_value
                          ? decode_owner_contracts(decoder, *properties_value,
                                                   pointer_child(pointer, "properties"))
                          : std::nullopt;
    std::optional<CharacterDialoguePresentation> dialogue;
    if (dialogue_value && decoder.object(*dialogue_value, pointer_child(pointer, "dialogue"),
                                         {"name", "nameColor", "styleClass", "textColor"})) {
        const auto dialogue_pointer = pointer_child(pointer, "dialogue");
        const auto* name_value = decoder.member(*dialogue_value, "name", dialogue_pointer);
        const auto* name_color_value =
            decoder.member(*dialogue_value, "nameColor", dialogue_pointer);
        const auto* style_value = decoder.member(*dialogue_value, "styleClass", dialogue_pointer);
        const auto* text_color_value =
            decoder.member(*dialogue_value, "textColor", dialogue_pointer);
        auto name = name_value
                        ? decoder.string(*name_value, pointer_child(dialogue_pointer, "name"))
                        : std::nullopt;
        auto style = style_value ? decoder.string(*style_value,
                                                  pointer_child(dialogue_pointer, "styleClass"))
                                 : std::nullopt;
        std::optional<std::string> name_color;
        bool name_color_ok = name_color_value != nullptr;
        if (name_color_value && !name_color_value->is_null()) {
            name_color =
                decoder.string(*name_color_value, pointer_child(dialogue_pointer, "nameColor"));
            name_color_ok = name_color.has_value();
        }
        std::optional<std::string> text_color;
        bool text_color_ok = text_color_value != nullptr;
        if (text_color_value && !text_color_value->is_null()) {
            text_color =
                decoder.string(*text_color_value, pointer_child(dialogue_pointer, "textColor"));
            text_color_ok = text_color.has_value();
        }
        if (name && style && name_color_ok && text_color_ok)
            dialogue = CharacterDialoguePresentation{std::move(*name), std::move(name_color),
                                                     std::move(*style), std::move(text_color)};
    }
    std::optional<CharacterDefaults> defaults;
    if (defaults_value && decoder.object(*defaults_value, pointer_child(pointer, "defaults"),
                                         {"appearanceId", "expressionId", "idleId", "profileId"})) {
        const auto defaults_pointer = pointer_child(pointer, "defaults");
        const auto* profile_value = decoder.member(*defaults_value, "profileId", defaults_pointer);
        const auto* expression_value =
            decoder.member(*defaults_value, "expressionId", defaults_pointer);
        const auto* appearance_value =
            decoder.member(*defaults_value, "appearanceId", defaults_pointer);
        const auto* idle_value = json_access::member(*defaults_value, "idleId");
        auto profile = profile_value
                           ? decoder.id<CharacterPresentationProfileId>(
                                 *profile_value, pointer_child(defaults_pointer, "profileId"))
                           : std::nullopt;
        auto expression =
            expression_value
                ? decoder.id<CharacterExpressionId>(*expression_value,
                                                    pointer_child(defaults_pointer, "expressionId"))
                : std::nullopt;
        std::optional<CharacterAppearanceId> appearance;
        bool appearance_ok = appearance_value != nullptr;
        if (appearance_value && !appearance_value->is_null()) {
            appearance = decoder.id<CharacterAppearanceId>(
                *appearance_value, pointer_child(defaults_pointer, "appearanceId"));
            appearance_ok = appearance.has_value();
        }
        std::optional<CharacterIdleId> idle;
        bool idle_ok = true;
        if (idle_value && !idle_value->is_null()) {
            idle =
                decoder.id<CharacterIdleId>(*idle_value, pointer_child(defaults_pointer, "idleId"));
            idle_ok = idle.has_value();
        }
        if (profile && expression && appearance_ok && idle_ok)
            defaults = CharacterDefaults{std::move(*profile), std::move(*expression),
                                         std::move(appearance), std::move(idle)};
    }
    const auto decode_layer_material_application =
        [&](const jsoncons::json& layer, const std::string& layer_pointer,
            const jsoncons::json& material_value) -> std::optional<MaterialApplication> {
        const auto* parameters_value = json_access::member(layer, "materialParameters");
        const auto* textures_value = json_access::member(layer, "materialTextures");
        auto application = jsoncons::json::object({
            {"material", material_value},
            {"parameters", parameters_value ? *parameters_value : jsoncons::json::array()},
            {"textures", textures_value ? *textures_value : jsoncons::json::array()},
        });
        return decode_material_application(decoder, application, layer_pointer);
    };
    const auto decode_layer_composition =
        [&](const jsoncons::json& layer,
            const std::string& layer_pointer) -> std::optional<CharacterLayerComposition> {
        if (!decoder.object(layer, layer_pointer,
                            {"anchor", "layerId", "material", "materialParameters",
                             "materialTextures", "offset", "scale", "visual", "visible"}))
            return std::nullopt;
        const auto* layer_id_value = decoder.member(layer, "layerId", layer_pointer);
        const auto* visual_value = decoder.member(layer, "visual", layer_pointer);
        const auto* material_value = decoder.member(layer, "material", layer_pointer);
        const auto* offset_value = decoder.member(layer, "offset", layer_pointer);
        const auto* scale_value = decoder.member(layer, "scale", layer_pointer);
        const auto* anchor_value = decoder.member(layer, "anchor", layer_pointer);
        const auto* visible_value = decoder.member(layer, "visible", layer_pointer);
        auto layer_id = layer_id_value
                            ? decoder.id<CharacterPresentationLayerId>(
                                  *layer_id_value, pointer_child(layer_pointer, "layerId"))
                            : std::nullopt;
        std::optional<Visual> visual;
        bool visual_ok = visual_value != nullptr;
        if (visual_value && !visual_value->is_null()) {
            visual = decode_visual(decoder, *visual_value, pointer_child(layer_pointer, "visual"));
            visual_ok = visual.has_value();
        }
        std::optional<MaterialId> material;
        std::vector<MaterialApplicationParameterOverride> material_parameters;
        std::vector<MaterialApplicationTextureOverride> material_textures;
        bool material_ok = material_value != nullptr;
        if (material_value && !material_value->is_null()) {
            auto application =
                decode_layer_material_application(layer, layer_pointer, *material_value);
            material_ok = application.has_value();
            if (application) {
                material = std::move(application->material);
                material_parameters = std::move(application->parameters);
                material_textures = std::move(application->textures);
            }
        } else if ((json_access::member(layer, "materialParameters") &&
                    !json_access::member(layer, "materialParameters")->empty()) ||
                   (json_access::member(layer, "materialTextures") &&
                    !json_access::member(layer, "materialTextures")->empty())) {
            decoder.error(k_code_variant,
                          "Material Application overrides require a selected Material.",
                          layer_pointer);
            material_ok = false;
        }
        auto offset = offset_value ? decode_vector2(decoder, *offset_value,
                                                    pointer_child(layer_pointer, "offset"))
                                   : std::nullopt;
        auto scale =
            scale_value ? decoder.finite_number(*scale_value, pointer_child(layer_pointer, "scale"))
                        : std::nullopt;
        if (scale && *scale <= 0.0) {
            decoder.error(k_code_number, "Scale must be positive.",
                          pointer_child(layer_pointer, "scale"));
            scale.reset();
        }
        auto anchor = anchor_value ? decode_vector2(decoder, *anchor_value,
                                                    pointer_child(layer_pointer, "anchor"))
                                   : std::nullopt;
        auto visible =
            visible_value ? decoder.boolean(*visible_value, pointer_child(layer_pointer, "visible"))
                          : std::nullopt;
        if (!layer_id || !visual_ok || !material_ok || !offset || !scale || !anchor || !visible)
            return std::nullopt;
        return CharacterLayerComposition{std::move(*layer_id),
                                         std::move(visual),
                                         std::move(material),
                                         std::move(material_parameters),
                                         std::move(material_textures),
                                         std::move(*offset),
                                         *scale,
                                         std::move(*anchor),
                                         *visible};
    };
    const auto decode_animation_layer =
        [&](const jsoncons::json& layer,
            const std::string& layer_pointer) -> std::optional<CharacterAnimationLayerFrame> {
        if (!decoder.object(layer, layer_pointer,
                            {"anchor", "layerId", "material", "materialParameters",
                             "materialTextures", "offset", "scale", "visual", "visible"}))
            return std::nullopt;
        const auto* layer_id_value = decoder.member(layer, "layerId", layer_pointer);
        auto layer_id = layer_id_value
                            ? decoder.id<CharacterPresentationLayerId>(
                                  *layer_id_value, pointer_child(layer_pointer, "layerId"))
                            : std::nullopt;
        CharacterOptionalOverride<Visual> visual;
        if (const auto* visual_value = json_access::member(layer, "visual")) {
            visual.specified = true;
            if (!visual_value->is_null()) {
                visual.value =
                    decode_visual(decoder, *visual_value, pointer_child(layer_pointer, "visual"));
                if (!visual.value)
                    return std::nullopt;
            }
        }
        CharacterOptionalOverride<MaterialId> material;
        std::vector<MaterialApplicationParameterOverride> material_parameters;
        std::vector<MaterialApplicationTextureOverride> material_textures;
        if (const auto* material_value = json_access::member(layer, "material")) {
            material.specified = true;
            if (!material_value->is_null()) {
                auto application =
                    decode_layer_material_application(layer, layer_pointer, *material_value);
                if (!application)
                    return std::nullopt;
                material.value = std::move(application->material);
                material_parameters = std::move(application->parameters);
                material_textures = std::move(application->textures);
            }
        } else if (json_access::member(layer, "materialParameters") ||
                   json_access::member(layer, "materialTextures")) {
            decoder.error(k_code_variant,
                          "Material Application overrides require an explicit Material override.",
                          layer_pointer);
            return std::nullopt;
        }
        std::optional<Vector2> offset;
        if (const auto* offset_value = json_access::member(layer, "offset")) {
            offset = decode_vector2(decoder, *offset_value, pointer_child(layer_pointer, "offset"));
            if (!offset)
                return std::nullopt;
        }
        std::optional<double> scale;
        if (const auto* scale_value = json_access::member(layer, "scale")) {
            scale = decoder.finite_number(*scale_value, pointer_child(layer_pointer, "scale"));
            if (!scale || *scale <= 0.0) {
                if (scale)
                    decoder.error(k_code_number, "Scale must be positive.",
                                  pointer_child(layer_pointer, "scale"));
                return std::nullopt;
            }
        }
        std::optional<Vector2> anchor;
        if (const auto* anchor_value = json_access::member(layer, "anchor")) {
            anchor = decode_vector2(decoder, *anchor_value, pointer_child(layer_pointer, "anchor"));
            if (!anchor)
                return std::nullopt;
        }
        std::optional<bool> visible;
        if (const auto* visible_value = json_access::member(layer, "visible")) {
            visible = decoder.boolean(*visible_value, pointer_child(layer_pointer, "visible"));
            if (!visible)
                return std::nullopt;
        }
        if (!layer_id)
            return std::nullopt;
        return CharacterAnimationLayerFrame{std::move(*layer_id),
                                            std::move(visual),
                                            std::move(material),
                                            std::move(material_parameters),
                                            std::move(material_textures),
                                            std::move(offset),
                                            scale,
                                            std::move(anchor),
                                            visible};
    };
    auto profiles =
        profiles_value
            ? decoder.array<CharacterPresentationProfile>(
                  *profiles_value, pointer_child(pointer, "profiles"),
                  [&](const jsoncons::json& profile, const std::string& profile_pointer)
                      -> std::optional<CharacterPresentationProfile> {
                      if (const auto* kind = json_access::member(profile, "kind");
                          kind && *kind == "model-3d")
                          return decode_character_model_profile(decoder, profile, profile_pointer);
                      if (!decoder.object(profile, profile_pointer,
                                          {"animationClips", "automaticAnimations", "defaultPoseId",
                                           "id", "kind", "layers", "poses"}))
                          return std::nullopt;
                      if (const auto* kind = json_access::member(profile, "kind")) {
                          const auto decoded =
                              decoder.string(*kind, pointer_child(profile_pointer, "kind"));
                          if (!decoded || *decoded != "layered-2d") {
                              decoder.error(k_code_type, "Expected layered-2d Character Profile.",
                                            pointer_child(profile_pointer, "kind"));
                              return std::nullopt;
                          }
                      }
                      const auto* id_value = decoder.member(profile, "id", profile_pointer);
                      const auto* layers_value = decoder.member(profile, "layers", profile_pointer);
                      const auto* default_pose_value =
                          decoder.member(profile, "defaultPoseId", profile_pointer);
                      const auto* poses_value = decoder.member(profile, "poses", profile_pointer);
                      const auto* clips_value = json_access::member(profile, "animationClips");
                      const auto* automatic_value =
                          json_access::member(profile, "automaticAnimations");
                      auto id = id_value ? decoder.id<CharacterPresentationProfileId>(
                                               *id_value, pointer_child(profile_pointer, "id"))
                                         : std::nullopt;
                      auto layers =
                          layers_value
                              ? decoder.array<CharacterPresentationLayer>(
                                    *layers_value, pointer_child(profile_pointer, "layers"),
                                    [&](const jsoncons::json& layer,
                                        const std::string& layer_pointer)
                                        -> std::optional<CharacterPresentationLayer> {
                                        if (!decoder.object(layer, layer_pointer, {"id", "role"}))
                                            return std::nullopt;
                                        const auto* layer_id_value =
                                            decoder.member(layer, "id", layer_pointer);
                                        const auto* role_value =
                                            decoder.member(layer, "role", layer_pointer);
                                        auto layer_id =
                                            layer_id_value
                                                ? decoder.id<CharacterPresentationLayerId>(
                                                      *layer_id_value,
                                                      pointer_child(layer_pointer, "id"))
                                                : std::nullopt;
                                        std::optional<std::string> role;
                                        bool role_ok = role_value != nullptr;
                                        if (role_value && !role_value->is_null()) {
                                            role = decoder.string(
                                                *role_value, pointer_child(layer_pointer, "role"));
                                            role_ok = role.has_value();
                                        }
                                        if (!layer_id || !role_ok)
                                            return std::nullopt;
                                        return CharacterPresentationLayer{std::move(*layer_id),
                                                                          std::move(role)};
                                    })
                              : std::nullopt;
                      auto default_pose = default_pose_value
                                              ? decoder.id<CharacterPoseId>(
                                                    *default_pose_value,
                                                    pointer_child(profile_pointer, "defaultPoseId"))
                                              : std::nullopt;
                      auto poses =
                          poses_value
                              ? decoder.array<CharacterPose>(
                                    *poses_value, pointer_child(profile_pointer, "poses"),
                                    [&](const jsoncons::json& pose, const std::string& pose_pointer)
                                        -> std::optional<CharacterPose> {
                                        if (!decoder.object(pose, pose_pointer, {"id", "layers"}))
                                            return std::nullopt;
                                        const auto* pose_id_value =
                                            decoder.member(pose, "id", pose_pointer);
                                        const auto* pose_layers_value =
                                            decoder.member(pose, "layers", pose_pointer);
                                        auto pose_id = pose_id_value
                                                           ? decoder.id<CharacterPoseId>(
                                                                 *pose_id_value,
                                                                 pointer_child(pose_pointer, "id"))
                                                           : std::nullopt;
                                        auto pose_layers =
                                            pose_layers_value
                                                ? decoder.array<CharacterLayerComposition>(
                                                      *pose_layers_value,
                                                      pointer_child(pose_pointer, "layers"),
                                                      decode_layer_composition)
                                                : std::nullopt;
                                        if (!pose_id || !pose_layers)
                                            return std::nullopt;
                                        decoder.duplicate_ids(
                                            *pose_layers, pointer_child(pose_pointer, "layers"),
                                            [](const CharacterLayerComposition& item)
                                                -> const CharacterPresentationLayerId& {
                                                return item.layer_id;
                                            });
                                        return CharacterPose{std::move(*pose_id),
                                                             std::move(*pose_layers)};
                                    })
                              : std::nullopt;
                      auto clips = clips_value ? decoder.array<CharacterAnimationClip>(
                                                     *clips_value,
                                                     pointer_child(profile_pointer,
                                                                   "animationClips"),
                                                     [&](const jsoncons::json& clip,
                                                         const std::string& clip_pointer)
                                                         -> std::optional<CharacterAnimationClip> {
                                                         if (!decoder.object(
                                                                 clip, clip_pointer,
                                                                 {"clock", "frames", "id"}))
                                                             return std::nullopt;
                                                         const auto* clip_id_value = decoder.member(
                                                             clip, "id", clip_pointer);
                                                         const auto* clock_value = decoder.member(
                                                             clip, "clock", clip_pointer);
                                                         const auto* frames_value = decoder.member(
                                                             clip, "frames", clip_pointer);
                                                         auto clip_id =
                                                             clip_id_value
                                                                 ? decoder.id<
                                                                       CharacterAnimationClipId>(
                                                                       *clip_id_value,
                                                                       pointer_child(clip_pointer,
                                                                                     "id"))
                                                                 : std::nullopt;
                                                         auto clock =
                                                             clock_value
                                                                 ? decode_presentation_clock(
                                                                       decoder, *clock_value,
                                                                       pointer_child(clip_pointer,
                                                                                     "clock"))
                                                                 : std::nullopt;
                                                         auto
                                                             frames =
                                                                 frames_value ? decoder
                                                                                    .array<
                                                                                        CharacterAnimationFrame>(
                                                                                        *frames_value,
                                                                                        pointer_child(
                                                                                            clip_pointer,
                                                                                            "frame"
                                                                                            "s"),
                                                                                        [&](const jsoncons::
                                                                                                json&
                                                                                                    frame,
                                                                                            const std::
                                                                                                string&
                                                                                                    frame_pointer)
                                                                                            -> std::
                                                                                                optional<CharacterAnimationFrame> {
                                                                                                    if (!decoder
                                                                                                             .object(
                                                                                                                 frame,
                                                                                                                 frame_pointer,
                                                                                                                 {"durationMs",
                                                                                                                  "layers"}))
                                                                                                        return std::
                                                                                                            nullopt;
                                                                                                    const auto* duration_value =
                                                                                                        decoder
                                                                                                            .member(
                                                                                                                frame,
                                                                                                                "durationMs",
                                                                                                                frame_pointer);
                                                                                                    const auto* frame_layers_value =
                                                                                                        decoder
                                                                                                            .member(
                                                                                                                frame,
                                                                                                                "layers",
                                                                                                                frame_pointer);
                                                                                                    auto duration =
                                                                                                        duration_value
                                                                                                            ? decoder
                                                                                                                  .unsigned_integer<
                                                                                                                      std::
                                                                                                                          uint64_t>(
                                                                                                                      *duration_value,
                                                                                                                      pointer_child(
                                                                                                                          frame_pointer,
                                                                                                                          "durationMs"))
                                                                                                            : std::
                                                                                                                  nullopt;
                                                                                                    if (duration &&
                                                                                                        *duration ==
                                                                                                            0) {
                                                                                                        decoder
                                                                                                            .error(
                                                                                                                k_code_number,
                                                                                                                "Animation frame duration must be "
                                                                                                                "positive.",
                                                                                                                pointer_child(
                                                                                                                    frame_pointer,
                                                                                                                    "durationMs"));
                                                                                                        duration
                                                                                                            .reset();
                                                                                                    }
                                                                                                    auto frame_layers =
                                                                                                        frame_layers_value
                                                                                                            ? decoder
                                                                                                                  .array<
                                                                                                                      CharacterAnimationLayerFrame>(
                                                                                                                      *frame_layers_value,
                                                                                                                      pointer_child(
                                                                                                                          frame_pointer,
                                                                                                                          "layers"),
                                                                                                                      decode_animation_layer)
                                                                                                            : std::
                                                                                                                  nullopt;
                                                                                                    if (!duration ||
                                                                                                        !frame_layers)
                                                                                                        return std::
                                                                                                            nullopt;
                                                                                                    decoder
                                                                                                        .duplicate_ids(
                                                                                                            *frame_layers,
                                                                                                            pointer_child(
                                                                                                                frame_pointer,
                                                                                                                "layers"),
                                                                                                            [](const CharacterAnimationLayerFrame&
                                                                                                                   item)
                                                                                                                -> const CharacterPresentationLayerId& {
                                                                                                                return item
                                                                                                                    .layer_id;
                                                                                                            });
                                                                                                    return CharacterAnimationFrame{
                                                                                                        *duration,
                                                                                                        std::move(
                                                                                                            *frame_layers)};
                                                                                                })
                                                                              : std::nullopt;
                                                         if (!clip_id || !clock || !frames ||
                                                             frames->empty())
                                                             return std::nullopt;
                                                         return CharacterAnimationClip{
                                                             std::move(*clip_id), *clock,
                                                             std::move(*frames)};
                                                     })
                                               : std::optional<std::vector<CharacterAnimationClip>>{
                                                     std::in_place};
                      std::optional<CharacterAutomaticAnimations> automatic{
                          CharacterAutomaticAnimations{}};
                      if (automatic_value &&
                          decoder.object(*automatic_value,
                                         pointer_child(profile_pointer, "automaticAnimations"),
                                         {"blink", "speaking"})) {
                          automatic.reset();
                          const auto automatic_pointer =
                              pointer_child(profile_pointer, "automaticAnimations");
                          const auto* blink_value =
                              decoder.member(*automatic_value, "blink", automatic_pointer);
                          const auto* speaking_value =
                              decoder.member(*automatic_value, "speaking", automatic_pointer);
                          std::optional<CharacterAutomaticBlink> blink;
                          bool blink_ok = blink_value != nullptr;
                          if (blink_value && !blink_value->is_null()) {
                              if (!decoder.object(
                                      *blink_value, pointer_child(automatic_pointer, "blink"),
                                      {"clipId", "intervalMs", "role", "mode", "minIntervalMs",
                                       "maxIntervalMs", "doubleBlinkChance"})) {
                                  blink_ok = false;
                              } else {
                                  const auto blink_pointer =
                                      pointer_child(automatic_pointer, "blink");
                                  const auto* clip_value =
                                      decoder.member(*blink_value, "clipId", blink_pointer);
                                  const auto* role_value =
                                      decoder.member(*blink_value, "role", blink_pointer);
                                  auto clip_id =
                                      clip_value
                                          ? decoder.id<CharacterAnimationClipId>(
                                                *clip_value, pointer_child(blink_pointer, "clipId"))
                                          : std::nullopt;
                                  auto role =
                                      role_value
                                          ? decoder.string(*role_value,
                                                           pointer_child(blink_pointer, "role"))
                                          : std::nullopt;
                                  auto mode = std::optional{CharacterBlinkMode::Interval};
                                  if (const auto* field = json_access::member(*blink_value, "mode"))
                                      mode = decoder.enumeration<CharacterBlinkMode>(
                                          *field, pointer_child(blink_pointer, "mode"),
                                          {{"interval", CharacterBlinkMode::Interval},
                                           {"random-range", CharacterBlinkMode::RandomRange}});
                                  CharacterBlinkTiming timing;
                                  if (mode) {
                                      timing.mode = *mode;
                                      const auto read_ms = [&](const char* name,
                                                               std::uint64_t& destination) {
                                          const auto* field =
                                              decoder.member(*blink_value, name, blink_pointer);
                                          if (!field)
                                              return false;
                                          const auto parsed =
                                              decoder.unsigned_integer<std::uint64_t>(
                                                  *field, pointer_child(blink_pointer, name));
                                          if (!parsed)
                                              return false;
                                          destination = *parsed;
                                          return true;
                                      };
                                      if (*mode == CharacterBlinkMode::Interval) {
                                          blink_ok = read_ms("intervalMs", timing.interval_ms) &&
                                                     !blink_value->contains("minIntervalMs") &&
                                                     !blink_value->contains("maxIntervalMs") &&
                                                     !blink_value->contains("doubleBlinkChance");
                                      } else {
                                          blink_ok =
                                              read_ms("minIntervalMs", timing.min_interval_ms) &&
                                              read_ms("maxIntervalMs", timing.max_interval_ms) &&
                                              !blink_value->contains("intervalMs");
                                          if (const auto* field = json_access::member(
                                                  *blink_value, "doubleBlinkChance")) {
                                              const auto chance = decoder.finite_number(
                                                  *field, pointer_child(blink_pointer,
                                                                        "doubleBlinkChance"));
                                              if (chance)
                                                  timing.double_blink_chance = *chance;
                                              else
                                                  blink_ok = false;
                                          }
                                      }
                                  } else
                                      blink_ok = false;
                                  if (!blink_ok || !valid_character_blink_timing(timing)) {
                                      decoder.error(k_code_number,
                                                    "Invalid automatic blink timing.",
                                                    blink_pointer);
                                      blink_ok = false;
                                  }
                                  if (clip_id && role && !role->empty() && blink_ok)
                                      blink = CharacterAutomaticBlink{
                                          std::move(*clip_id),       std::move(*role),
                                          timing.interval_ms,        timing.mode,
                                          timing.min_interval_ms,    timing.max_interval_ms,
                                          timing.double_blink_chance};
                                  else
                                      blink_ok = false;
                              }
                          }
                          std::optional<CharacterAutomaticSpeaking> speaking;
                          bool speaking_ok = speaking_value != nullptr;
                          if (speaking_value && !speaking_value->is_null()) {
                              if (!decoder.object(
                                      *speaking_value, pointer_child(automatic_pointer, "speaking"),
                                      {"clipId", "role", "syncMode", "voiceThreshold"})) {
                                  speaking_ok = false;
                              } else {
                                  const auto speaking_pointer =
                                      pointer_child(automatic_pointer, "speaking");
                                  const auto* clip_value =
                                      decoder.member(*speaking_value, "clipId", speaking_pointer);
                                  const auto* role_value =
                                      decoder.member(*speaking_value, "role", speaking_pointer);
                                  auto clip_id =
                                      clip_value ? decoder.id<CharacterAnimationClipId>(
                                                       *clip_value,
                                                       pointer_child(speaking_pointer, "clipId"))
                                                 : std::nullopt;
                                  auto role =
                                      role_value
                                          ? decoder.string(*role_value,
                                                           pointer_child(speaking_pointer, "role"))
                                          : std::nullopt;
                                  auto sync_mode = std::optional{SpeechSyncMode::Auto};
                                  if (const auto* field =
                                          json_access::member(*speaking_value, "syncMode"))
                                      sync_mode = decoder.enumeration<SpeechSyncMode>(
                                          *field, pointer_child(speaking_pointer, "syncMode"),
                                          {{"auto", SpeechSyncMode::Auto},
                                           {"voice", SpeechSyncMode::Voice},
                                           {"text", SpeechSyncMode::Text},
                                           {"always", SpeechSyncMode::Always}});
                                  auto threshold = std::optional{.04};
                                  if (const auto* field =
                                          json_access::member(*speaking_value, "voiceThreshold"))
                                      threshold = decoder.finite_number(
                                          *field,
                                          pointer_child(speaking_pointer, "voiceThreshold"));
                                  if (threshold && (*threshold < .005 || *threshold > .5)) {
                                      decoder.error(
                                          k_code_number,
                                          "Voice threshold must be between 0.005 and 0.5.",
                                          pointer_child(speaking_pointer, "voiceThreshold"));
                                      threshold.reset();
                                  }
                                  if (clip_id && role && !role->empty() && sync_mode && threshold)
                                      speaking = CharacterAutomaticSpeaking{std::move(*clip_id),
                                                                            std::move(*role),
                                                                            *sync_mode, *threshold};
                                  else
                                      speaking_ok = false;
                              }
                          }
                          if (blink_ok && speaking_ok)
                              automatic = CharacterAutomaticAnimations{std::move(blink),
                                                                       std::move(speaking)};
                      }
                      if (!id || !layers || !default_pose || !poses || !clips || !automatic)
                          return std::nullopt;
                      decoder.duplicate_ids(
                          *layers, pointer_child(profile_pointer, "layers"),
                          [](const CharacterPresentationLayer& item)
                              -> const CharacterPresentationLayerId& { return item.id; });
                      decoder.duplicate_ids(
                          *poses, pointer_child(profile_pointer, "poses"),
                          [](const CharacterPose& item) -> const CharacterPoseId& {
                              return item.id;
                          });
                      decoder.duplicate_ids(
                          *clips, pointer_child(profile_pointer, "animationClips"),
                          [](const CharacterAnimationClip& item)
                              -> const CharacterAnimationClipId& { return item.id; });
                      return CharacterPresentationProfile{
                          std::move(*id),    std::move(*layers), std::move(*default_pose),
                          std::move(*poses), std::move(*clips),  std::move(*automatic)};
                  })
            : std::nullopt;
    const auto decode_profile_overrides =
        [&](const jsoncons::json& profile, const std::string& profile_pointer,
            bool appearance) -> std::optional<CharacterProfileLayerOverrides> {
        if (!json_access::member(profile, "layers")) {
            const bool valid =
                appearance ? decoder.object(profile, profile_pointer,
                                            {"profileId", "morphWeights", "materialOverrides",
                                             "nodeVisibility"})
                           : decoder.object(profile, profile_pointer,
                                            {"profileId", "morphWeights", "materialOverrides",
                                             "clip", "layerMask", "fadeMs"});
            if (!valid)
                return std::nullopt;
            const auto* id_value = decoder.member(profile, "profileId", profile_pointer);
            auto id = id_value ? decoder.id<CharacterPresentationProfileId>(
                                     *id_value, pointer_child(profile_pointer, "profileId"))
                               : std::nullopt;
            if (!id)
                return std::nullopt;
            CharacterModelWireReader r{decoder, profile, profile_pointer};
            CharacterProfileLayerOverrides::ModelOverrides model;
            model.morph_weights = r.morphs();
            model.material_overrides = r.materials();
            if (appearance) {
                model.node_visibility =
                    r.map<bool>("nodeVisibility", [&](const auto& raw, const auto& p) {
                        return decoder.boolean(raw, p);
                    });
                if (model.node_visibility.size() > 512)
                    decoder.error(k_code_number,
                                  "Model node visibility supports at most 512 nodes.",
                                  pointer_child(profile_pointer, "nodeVisibility"));
            } else {
                model.clip = r.selector("clip");
                model.layer_mask = r.selector("layerMask");
                model.fade_ms = r.milliseconds("fadeMs", 0);
            }
            return CharacterProfileLayerOverrides{*id, {}, std::move(model)};
        }
        if (!decoder.object(profile, profile_pointer, {"layers", "profileId"}))
            return std::nullopt;
        const auto* profile_id_value = decoder.member(profile, "profileId", profile_pointer);
        const auto* layers_value = decoder.member(profile, "layers", profile_pointer);
        auto profile_id = profile_id_value
                              ? decoder.id<CharacterPresentationProfileId>(
                                    *profile_id_value, pointer_child(profile_pointer, "profileId"))
                              : std::nullopt;
        auto layers =
            layers_value
                ? decoder.array<CharacterLayerOverride>(
                      *layers_value, pointer_child(profile_pointer, "layers"),
                      [&](const jsoncons::json& layer, const std::string& layer_pointer)
                          -> std::optional<CharacterLayerOverride> {
                          if (!decoder.object(layer, layer_pointer,
                                              {"layerId", "material", "materialParameters",
                                               "materialTextures", "visual", "visible"}))
                              return std::nullopt;
                          const auto* layer_id_value =
                              decoder.member(layer, "layerId", layer_pointer);
                          auto layer_id =
                              layer_id_value
                                  ? decoder.id<CharacterPresentationLayerId>(
                                        *layer_id_value, pointer_child(layer_pointer, "layerId"))
                                  : std::nullopt;
                          CharacterOptionalOverride<Visual> visual;
                          if (const auto* visual_value = json_access::member(layer, "visual")) {
                              visual.specified = true;
                              if (!visual_value->is_null()) {
                                  visual.value =
                                      decode_visual(decoder, *visual_value,
                                                    pointer_child(layer_pointer, "visual"));
                                  if (!visual.value)
                                      return std::nullopt;
                              }
                          }
                          CharacterOptionalOverride<MaterialId> material;
                          std::vector<MaterialApplicationParameterOverride> material_parameters;
                          std::vector<MaterialApplicationTextureOverride> material_textures;
                          if (const auto* material_value = json_access::member(layer, "material")) {
                              material.specified = true;
                              if (!material_value->is_null()) {
                                  auto application = decode_layer_material_application(
                                      layer, layer_pointer, *material_value);
                                  if (!application)
                                      return std::nullopt;
                                  material.value = std::move(application->material);
                                  material_parameters = std::move(application->parameters);
                                  material_textures = std::move(application->textures);
                              }
                          } else if (json_access::member(layer, "materialParameters") ||
                                     json_access::member(layer, "materialTextures")) {
                              decoder.error(k_code_variant,
                                            "Material Application overrides require an explicit "
                                            "Material override.",
                                            layer_pointer);
                              return std::nullopt;
                          }
                          std::optional<bool> visible;
                          if (const auto* visible_value = json_access::member(layer, "visible")) {
                              visible = decoder.boolean(*visible_value,
                                                        pointer_child(layer_pointer, "visible"));
                              if (!visible)
                                  return std::nullopt;
                          }
                          if (!layer_id)
                              return std::nullopt;
                          return CharacterLayerOverride{
                              std::move(*layer_id),         std::move(visual),
                              std::move(material),          std::move(material_parameters),
                              std::move(material_textures), visible};
                      })
                : std::nullopt;
        if (!profile_id || !layers)
            return std::nullopt;
        decoder.duplicate_ids(
            *layers, pointer_child(profile_pointer, "layers"),
            [](const CharacterLayerOverride& item) -> const CharacterPresentationLayerId& {
                return item.layer_id;
            });
        return CharacterProfileLayerOverrides{std::move(*profile_id), std::move(*layers)};
    };
    auto expressions =
        expressions_value
            ? decoder.array<CharacterExpression>(
                  *expressions_value, pointer_child(pointer, "expressions"),
                  [&](const jsoncons::json& expression,
                      const std::string& expression_pointer) -> std::optional<CharacterExpression> {
                      if (!decoder.object(expression, expression_pointer, {"id", "profiles"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(expression, "id", expression_pointer);
                      const auto* profiles_value =
                          decoder.member(expression, "profiles", expression_pointer);
                      auto id = id_value ? decoder.id<CharacterExpressionId>(
                                               *id_value, pointer_child(expression_pointer, "id"))
                                         : std::nullopt;
                      auto profile_overrides =
                          profiles_value
                              ? decoder.array<CharacterProfileLayerOverrides>(
                                    *profiles_value, pointer_child(expression_pointer, "profiles"),
                                    [&](const auto& raw, const auto& p) {
                                        return decode_profile_overrides(raw, p, false);
                                    })
                              : std::nullopt;
                      if (!id || !profile_overrides)
                          return std::nullopt;
                      decoder.duplicate_ids(
                          *profile_overrides, pointer_child(expression_pointer, "profiles"),
                          [](const CharacterProfileLayerOverrides& item)
                              -> const CharacterPresentationProfileId& { return item.profile_id; });
                      return CharacterExpression{std::move(*id), std::move(*profile_overrides)};
                  })
            : std::nullopt;
    auto appearances =
        appearances_value
            ? decoder.array<CharacterAppearance>(
                  *appearances_value, pointer_child(pointer, "appearances"),
                  [&](const jsoncons::json& appearance,
                      const std::string& appearance_pointer) -> std::optional<CharacterAppearance> {
                      if (!decoder.object(appearance, appearance_pointer, {"id", "profiles"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(appearance, "id", appearance_pointer);
                      const auto* profiles_value =
                          decoder.member(appearance, "profiles", appearance_pointer);
                      auto id = id_value ? decoder.id<CharacterAppearanceId>(
                                               *id_value, pointer_child(appearance_pointer, "id"))
                                         : std::nullopt;
                      auto profile_overrides =
                          profiles_value
                              ? decoder.array<CharacterProfileLayerOverrides>(
                                    *profiles_value, pointer_child(appearance_pointer, "profiles"),
                                    [&](const auto& raw, const auto& p) {
                                        return decode_profile_overrides(raw, p, true);
                                    })
                              : std::nullopt;
                      if (!id || !profile_overrides)
                          return std::nullopt;
                      decoder.duplicate_ids(
                          *profile_overrides, pointer_child(appearance_pointer, "profiles"),
                          [](const CharacterProfileLayerOverrides& item)
                              -> const CharacterPresentationProfileId& { return item.profile_id; });
                      return CharacterAppearance{std::move(*id), std::move(*profile_overrides)};
                  })
            : std::nullopt;
    auto
        gestures =
            gestures_value
                ? decoder
                      .array<CharacterGesture>(
                          *gestures_value, pointer_child(pointer, "gestures"),
                          [&](const jsoncons::json& gesture, const std::string& gesture_pointer)
                              -> std::optional<CharacterGesture> {
                              if (!decoder.object(gesture, gesture_pointer, {"id", "profiles"}))
                                  return std::nullopt;
                              const auto* id_value = decoder.member(gesture, "id", gesture_pointer);
                              const auto* profiles_value =
                                  decoder.member(gesture, "profiles", gesture_pointer);
                              auto id = id_value
                                            ? decoder.id<CharacterGestureId>(
                                                  *id_value, pointer_child(gesture_pointer, "id"))
                                            : std::nullopt;
                              auto gesture_profiles =
                                  profiles_value
                                      ? decoder.array<CharacterGestureProfile>(
                                            *profiles_value,
                                            pointer_child(gesture_pointer, "profiles"),
                                            [&](const jsoncons::json& profile,
                                                const std::string& profile_pointer) -> std::
                                                                                        optional<
                                                                                            CharacterGestureProfile> {
                                                                                            const bool model =
                                                                                                json_access::member(
                                                                                                    profile,
                                                                                                    "clip") !=
                                                                                                nullptr;
                                                                                            const bool valid =
                                                                                                model
                                                                                                    ? decoder
                                                                                                          .object(
                                                                                                              profile,
                                                                                                              profile_pointer,
                                                                                                              {"clip",
                                                                                                               "layerMask",
                                                                                                               "fadeInMs",
                                                                                                               "fadeOutMs",
                                                                                                               "cues",
                                                                                                               "profileId"})
                                                                                                    : decoder
                                                                                                          .object(
                                                                                                              profile,
                                                                                                              profile_pointer,
                                                                                                              {"clipId",
                                                                                                               "cues",
                                                                                                               "profileId"});
                                                                                            if (!valid)
                                                                                                return std::
                                                                                                    nullopt;
                                                                                            const auto* profile_id_value =
                                                                                                decoder
                                                                                                    .member(
                                                                                                        profile,
                                                                                                        "profileId",
                                                                                                        profile_pointer);
                                                                                            const auto* clip_id_value =
                                                                                                model
                                                                                                    ? nullptr
                                                                                                    : decoder
                                                                                                          .member(
                                                                                                              profile,
                                                                                                              "clipId",
                                                                                                              profile_pointer);
                                                                                            const auto* cues_value =
                                                                                                decoder
                                                                                                    .member(
                                                                                                        profile,
                                                                                                        "cues",
                                                                                                        profile_pointer);
                                                                                            auto profile_id =
                                                                                                profile_id_value
                                                                                                    ? decoder
                                                                                                          .id<CharacterPresentationProfileId>(
                                                                                                              *profile_id_value,
                                                                                                              pointer_child(
                                                                                                                  profile_pointer,
                                                                                                                  "profileId"))
                                                                                                    : std::
                                                                                                          nullopt;
                                                                                            auto clip_id =
                                                                                                clip_id_value
                                                                                                    ? decoder
                                                                                                          .id<CharacterAnimationClipId>(
                                                                                                              *clip_id_value,
                                                                                                              pointer_child(
                                                                                                                  profile_pointer,
                                                                                                                  "clipId"))
                                                                                                    : std::
                                                                                                          nullopt;
                                                                                            auto cues =
                                                                                                cues_value
                                                                                                    ? decoder
                                                                                                          .array<
                                                                                                              CharacterGestureCue>(
                                                                                                              *cues_value,
                                                                                                              pointer_child(
                                                                                                                  profile_pointer,
                                                                                                                  "cues"),
                                                                                                              [&](const jsoncons::
                                                                                                                      json&
                                                                                                                          cue,
                                                                                                                  const std::
                                                                                                                      string&
                                                                                                                          cue_pointer) -> std::
                                                                                                                                           optional<
                                                                                                                                               CharacterGestureCue> {
                                                                                                                                               if (!cue.is_object()) {
                                                                                                                                                   decoder
                                                                                                                                                       .error(
                                                                                                                                                           k_code_type,
                                                                                                                                                           "Expected a gesture cue object.",
                                                                                                                                                           cue_pointer);
                                                                                                                                                   return std::
                                                                                                                                                       nullopt;
                                                                                                                                               }
                                                                                                                                               const auto* kind_value =
                                                                                                                                                   decoder
                                                                                                                                                       .member(
                                                                                                                                                           cue,
                                                                                                                                                           "kind",
                                                                                                                                                           cue_pointer);
                                                                                                                                               auto kind =
                                                                                                                                                   kind_value
                                                                                                                                                       ? decoder
                                                                                                                                                             .string(
                                                                                                                                                                 *kind_value,
                                                                                                                                                                 pointer_child(
                                                                                                                                                                     cue_pointer,
                                                                                                                                                                     "kind"))
                                                                                                                                                       : std::
                                                                                                                                                             nullopt;
                                                                                                                                               if (!kind)
                                                                                                                                                   return std::
                                                                                                                                                       nullopt;
                                                                                                                                               if (*kind ==
                                                                                                                                                   "presentation") {
                                                                                                                                                   if (!decoder
                                                                                                                                                            .object(
                                                                                                                                                                cue,
                                                                                                                                                                cue_pointer,
                                                                                                                                                                {"atMs",
                                                                                                                                                                 "event",
                                                                                                                                                                 "id",
                                                                                                                                                                 "kind"}))
                                                                                                                                                       return std::
                                                                                                                                                           nullopt;
                                                                                                                                                   const auto* cue_id_value =
                                                                                                                                                       decoder
                                                                                                                                                           .member(
                                                                                                                                                               cue,
                                                                                                                                                               "id",
                                                                                                                                                               cue_pointer);
                                                                                                                                                   const auto* at_value =
                                                                                                                                                       decoder
                                                                                                                                                           .member(
                                                                                                                                                               cue,
                                                                                                                                                               "atMs",
                                                                                                                                                               cue_pointer);
                                                                                                                                                   const auto* event_value =
                                                                                                                                                       decoder
                                                                                                                                                           .member(
                                                                                                                                                               cue,
                                                                                                                                                               "event",
                                                                                                                                                               cue_pointer);
                                                                                                                                                   auto cue_id =
                                                                                                                                                       cue_id_value
                                                                                                                                                           ? decoder
                                                                                                                                                                 .id<CharacterGestureCueId>(
                                                                                                                                                                     *cue_id_value,
                                                                                                                                                                     pointer_child(
                                                                                                                                                                         cue_pointer,
                                                                                                                                                                         "id"))
                                                                                                                                                           : std::
                                                                                                                                                                 nullopt;
                                                                                                                                                   auto at =
                                                                                                                                                       at_value
                                                                                                                                                           ? decoder
                                                                                                                                                                 .unsigned_integer<
                                                                                                                                                                     std::
                                                                                                                                                                         uint64_t>(
                                                                                                                                                                     *at_value,
                                                                                                                                                                     pointer_child(
                                                                                                                                                                         cue_pointer,
                                                                                                                                                                         "atMs"))
                                                                                                                                                           : std::
                                                                                                                                                                 nullopt;
                                                                                                                                                   auto event =
                                                                                                                                                       event_value
                                                                                                                                                           ? decoder
                                                                                                                                                                 .id<CharacterGestureEventId>(
                                                                                                                                                                     *event_value,
                                                                                                                                                                     pointer_child(
                                                                                                                                                                         cue_pointer,
                                                                                                                                                                         "event"))
                                                                                                                                                           : std::
                                                                                                                                                                 nullopt;
                                                                                                                                                   if (!cue_id ||
                                                                                                                                                       !at ||
                                                                                                                                                       !event)
                                                                                                                                                       return std::
                                                                                                                                                           nullopt;
                                                                                                                                                   return CharacterPresentationGestureCue{
                                                                                                                                                       std::move(
                                                                                                                                                           *cue_id),
                                                                                                                                                       *at,
                                                                                                                                                       std::move(
                                                                                                                                                           *event)};
                                                                                                                                               }
                                                                                                                                               if (*kind ==
                                                                                                                                                   "audio") {
                                                                                                                                                   if (!decoder
                                                                                                                                                            .object(
                                                                                                                                                                cue,
                                                                                                                                                                cue_pointer,
                                                                                                                                                                {"asset",
                                                                                                                                                                 "atMs",
                                                                                                                                                                 "gain",
                                                                                                                                                                 "id",
                                                                                                                                                                 "kind",
                                                                                                                                                                 "pan"}))
                                                                                                                                                       return std::
                                                                                                                                                           nullopt;
                                                                                                                                                   const auto* cue_id_value =
                                                                                                                                                       decoder
                                                                                                                                                           .member(
                                                                                                                                                               cue,
                                                                                                                                                               "id",
                                                                                                                                                               cue_pointer);
                                                                                                                                                   const auto* at_value =
                                                                                                                                                       decoder
                                                                                                                                                           .member(
                                                                                                                                                               cue,
                                                                                                                                                               "atMs",
                                                                                                                                                               cue_pointer);
                                                                                                                                                   const auto* asset_value =
                                                                                                                                                       decoder
                                                                                                                                                           .member(
                                                                                                                                                               cue,
                                                                                                                                                               "asset",
                                                                                                                                                               cue_pointer);
                                                                                                                                                   const auto* gain_value =
                                                                                                                                                       decoder
                                                                                                                                                           .member(
                                                                                                                                                               cue,
                                                                                                                                                               "gain",
                                                                                                                                                               cue_pointer);
                                                                                                                                                   const auto* pan_value =
                                                                                                                                                       decoder
                                                                                                                                                           .member(
                                                                                                                                                               cue,
                                                                                                                                                               "pan",
                                                                                                                                                               cue_pointer);
                                                                                                                                                   auto cue_id =
                                                                                                                                                       cue_id_value
                                                                                                                                                           ? decoder
                                                                                                                                                                 .id<CharacterGestureCueId>(
                                                                                                                                                                     *cue_id_value,
                                                                                                                                                                     pointer_child(
                                                                                                                                                                         cue_pointer,
                                                                                                                                                                         "id"))
                                                                                                                                                           : std::
                                                                                                                                                                 nullopt;
                                                                                                                                                   auto at =
                                                                                                                                                       at_value
                                                                                                                                                           ? decoder
                                                                                                                                                                 .unsigned_integer<
                                                                                                                                                                     std::
                                                                                                                                                                         uint64_t>(
                                                                                                                                                                     *at_value,
                                                                                                                                                                     pointer_child(
                                                                                                                                                                         cue_pointer,
                                                                                                                                                                         "atMs"))
                                                                                                                                                           : std::
                                                                                                                                                                 nullopt;
                                                                                                                                                   auto asset =
                                                                                                                                                       asset_value
                                                                                                                                                           ? decode_reference<
                                                                                                                                                                 AssetId>(
                                                                                                                                                                 decoder,
                                                                                                                                                                 *asset_value,
                                                                                                                                                                 pointer_child(
                                                                                                                                                                     cue_pointer,
                                                                                                                                                                     "asset"),
                                                                                                                                                                 "asset")
                                                                                                                                                           : std::
                                                                                                                                                                 nullopt;
                                                                                                                                                   auto gain =
                                                                                                                                                       gain_value
                                                                                                                                                           ? decoder
                                                                                                                                                                 .finite_number(
                                                                                                                                                                     *gain_value,
                                                                                                                                                                     pointer_child(
                                                                                                                                                                         cue_pointer,
                                                                                                                                                                         "gain"))
                                                                                                                                                           : std::
                                                                                                                                                                 nullopt;
                                                                                                                                                   auto pan =
                                                                                                                                                       pan_value
                                                                                                                                                           ? decoder
                                                                                                                                                                 .finite_number(
                                                                                                                                                                     *pan_value,
                                                                                                                                                                     pointer_child(
                                                                                                                                                                         cue_pointer,
                                                                                                                                                                         "pan"))
                                                                                                                                                           : std::
                                                                                                                                                                 nullopt;
                                                                                                                                                   if (gain &&
                                                                                                                                                       (*gain <
                                                                                                                                                            0.0 ||
                                                                                                                                                        *gain >
                                                                                                                                                            1.0)) {
                                                                                                                                                       decoder
                                                                                                                                                           .error(
                                                                                                                                                               k_code_number,
                                                                                                                                                               "Gesture audio gain must be "
                                                                                                                                                               "in "
                                                                                                                                                               "[0, 1].",
                                                                                                                                                               pointer_child(
                                                                                                                                                                   cue_pointer,
                                                                                                                                                                   "gain"));
                                                                                                                                                       gain.reset();
                                                                                                                                                   }
                                                                                                                                                   if (pan &&
                                                                                                                                                       (*pan <
                                                                                                                                                            -1.0 ||
                                                                                                                                                        *pan >
                                                                                                                                                            1.0)) {
                                                                                                                                                       decoder
                                                                                                                                                           .error(
                                                                                                                                                               k_code_number,
                                                                                                                                                               "Gesture audio pan must be "
                                                                                                                                                               "in "
                                                                                                                                                               "[-1, 1].",
                                                                                                                                                               pointer_child(
                                                                                                                                                                   cue_pointer,
                                                                                                                                                                   "pan"));
                                                                                                                                                       pan.reset();
                                                                                                                                                   }
                                                                                                                                                   if (!cue_id ||
                                                                                                                                                       !at ||
                                                                                                                                                       !asset ||
                                                                                                                                                       !gain ||
                                                                                                                                                       !pan)
                                                                                                                                                       return std::
                                                                                                                                                           nullopt;
                                                                                                                                                   return CharacterAudioGestureCue{
                                                                                                                                                       std::move(
                                                                                                                                                           *cue_id),
                                                                                                                                                       *at,
                                                                                                                                                       std::move(
                                                                                                                                                           *asset),
                                                                                                                                                       *gain,
                                                                                                                                                       *pan};
                                                                                                                                               }
                                                                                                                                               decoder
                                                                                                                                                   .error(
                                                                                                                                                       k_code_variant,
                                                                                                                                                       "Unknown gesture cue variant '" +
                                                                                                                                                           *kind +
                                                                                                                                                           "'.",
                                                                                                                                                       pointer_child(
                                                                                                                                                           cue_pointer,
                                                                                                                                                           "kind"));
                                                                                                                                               return std::
                                                                                                                                                   nullopt;
                                                                                                                                           })
                                                                                                    : std::
                                                                                                          nullopt;
                                                                                            if (!profile_id ||
                                                                                                (!model &&
                                                                                                 !clip_id) ||
                                                                                                !cues)
                                                                                                return std::
                                                                                                    nullopt;
                                                                                            decoder.duplicate_ids(
                                                                                                *cues,
                                                                                                pointer_child(
                                                                                                    profile_pointer,
                                                                                                    "cues"),
                                                                                                [](const CharacterGestureCue&
                                                                                                       cue)
                                                                                                    -> const CharacterGestureCueId& {
                                                                                                    return std::visit(
                                                                                                        [](const auto&
                                                                                                               value)
                                                                                                            -> const CharacterGestureCueId& {
                                                                                                            return value
                                                                                                                .id;
                                                                                                        },
                                                                                                        cue);
                                                                                                });
                                                                                            CharacterGestureProfile result{
                                                                                                std::move(
                                                                                                    *profile_id),
                                                                                                std::move(
                                                                                                    clip_id),
                                                                                                std::move(
                                                                                                    *cues)};
                                                                                            if (model) {
                                                                                                CharacterModelWireReader
                                                                                                    r{decoder,
                                                                                                      profile,
                                                                                                      profile_pointer};
                                                                                                auto clip =
                                                                                                    r.selector(
                                                                                                        "clip",
                                                                                                        true);
                                                                                                if (!clip)
                                                                                                    return std::
                                                                                                        nullopt;
                                                                                                result
                                                                                                    .model_clip = CharacterModelClip{
                                                                                                    *clip,
                                                                                                    r.selector(
                                                                                                        "layerMask")};
                                                                                                result
                                                                                                    .fade_in_ms =
                                                                                                    r.milliseconds(
                                                                                                        "fadeInMs",
                                                                                                        0);
                                                                                                result
                                                                                                    .fade_out_ms =
                                                                                                    r.milliseconds(
                                                                                                        "fadeOutMs",
                                                                                                        0);
                                                                                            }
                                                                                            return result;
                                                                                        })
                                      : std::nullopt;
                              if (!id || !gesture_profiles)
                                  return std::nullopt;
                              decoder.duplicate_ids(*gesture_profiles,
                                                    pointer_child(gesture_pointer, "profiles"),
                                                    [](const CharacterGestureProfile& item)
                                                        -> const CharacterPresentationProfileId& {
                                                        return item.profile_id;
                                                    });
                              return CharacterGesture{std::move(*id), std::move(*gesture_profiles)};
                          })
                : std::optional<std::vector<CharacterGesture>>{std::in_place};
    auto idles =
        idles_value
            ? decoder.array<CharacterIdle>(
                  *idles_value, pointer_child(pointer, "idles"),
                  [&](const jsoncons::json& idle,
                      const std::string& idle_pointer) -> std::optional<CharacterIdle> {
                      if (!decoder.object(
                              idle, idle_pointer,
                              {"amplitude", "clock", "id", "kind", "periodMs", "profiles"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(idle, "id", idle_pointer);
                      const auto* kind_value = decoder.member(idle, "kind", idle_pointer);
                      const auto* amplitude_value = decoder.member(idle, "amplitude", idle_pointer);
                      const auto* period_value = decoder.member(idle, "periodMs", idle_pointer);
                      const auto* clock_value = decoder.member(idle, "clock", idle_pointer);
                      auto id = id_value ? decoder.id<CharacterIdleId>(
                                               *id_value, pointer_child(idle_pointer, "id"))
                                         : std::nullopt;
                      auto kind = kind_value ? decoder.enumeration<CharacterIdleKind>(
                                                   *kind_value, pointer_child(idle_pointer, "kind"),
                                                   {{"bob", CharacterIdleKind::Bob},
                                                    {"sway", CharacterIdleKind::Sway},
                                                    {"pulse", CharacterIdleKind::Pulse}})
                                             : std::nullopt;
                      auto amplitude =
                          amplitude_value
                              ? decoder.finite_number(*amplitude_value,
                                                      pointer_child(idle_pointer, "amplitude"))
                              : std::nullopt;
                      if (amplitude && *amplitude < 0.0) {
                          decoder.error(k_code_number, "Idle amplitude must be non-negative.",
                                        pointer_child(idle_pointer, "amplitude"));
                          amplitude.reset();
                      }
                      auto period =
                          period_value ? decoder.unsigned_integer<std::uint64_t>(
                                             *period_value, pointer_child(idle_pointer, "periodMs"))
                                       : std::nullopt;
                      if (period && *period == 0) {
                          decoder.error(k_code_number, "Idle period must be positive.",
                                        pointer_child(idle_pointer, "periodMs"));
                          period.reset();
                      }
                      auto clock =
                          clock_value
                              ? decode_presentation_clock(decoder, *clock_value,
                                                          pointer_child(idle_pointer, "clock"))
                              : std::nullopt;
                      if (id && kind && amplitude && period && clock) {
                          CharacterIdle result{std::move(*id), *kind, *amplitude, *period, *clock};
                          if (const auto* profiles = json_access::member(idle, "profiles")) {
                              auto decoded = decoder.array<CharacterIdleProfile>(
                                  *profiles, pointer_child(idle_pointer, "profiles"),
                                  [&](const auto& raw,
                                      const auto& p) -> std::optional<CharacterIdleProfile> {
                                      if (!decoder.object(
                                              raw, p,
                                              {"profileId", "clip", "mode", "layerMask", "weight"}))
                                          return std::nullopt;
                                      const auto* profile_value =
                                          decoder.member(raw, "profileId", p);
                                      auto profile =
                                          profile_value
                                              ? decoder.id<CharacterPresentationProfileId>(
                                                    *profile_value, pointer_child(p, "profileId"))
                                              : std::nullopt;
                                      CharacterModelWireReader r{decoder, raw, p};
                                      auto clip = r.selector("clip", true);
                                      if (!profile || !clip)
                                          return std::nullopt;
                                      return CharacterIdleProfile{
                                          *profile,
                                          {*clip, r.selector("layerMask")},
                                          r.mode("mode", "override", "additive"),
                                          r.number("weight", 1, 0, 1)};
                                  });
                              if (!decoded)
                                  return std::nullopt;
                              decoder.duplicate_ids(*decoded,
                                                    pointer_child(idle_pointer, "profiles"),
                                                    [](const CharacterIdleProfile& p)
                                                        -> const CharacterPresentationProfileId& {
                                                        return p.profile_id;
                                                    });
                              result.profiles = std::move(*decoded);
                          }
                          return result;
                      }
                      return std::nullopt;
                  })
            : std::optional<std::vector<CharacterIdle>>{std::in_place};
    if (profiles)
        decoder.duplicate_ids(*profiles, pointer_child(pointer, "profiles"),
                              [](const CharacterPresentationProfile& profile)
                                  -> const CharacterPresentationProfileId& { return profile.id; });
    if (expressions)
        decoder.duplicate_ids(
            *expressions, pointer_child(pointer, "expressions"),
            [](const CharacterExpression& expression) -> const CharacterExpressionId& {
                return expression.id;
            });
    if (appearances)
        decoder.duplicate_ids(
            *appearances, pointer_child(pointer, "appearances"),
            [](const CharacterAppearance& appearance) -> const CharacterAppearanceId& {
                return appearance.id;
            });
    if (gestures)
        decoder.duplicate_ids(*gestures, pointer_child(pointer, "gestures"),
                              [](const CharacterGesture& gesture) -> const CharacterGestureId& {
                                  return gesture.id;
                              });
    if (idles)
        decoder.duplicate_ids(
            *idles, pointer_child(pointer, "idles"),
            [](const CharacterIdle& idle) -> const CharacterIdleId& { return idle.id; });
    auto inventories = inventories_value ? decode_inventories(decoder, *inventories_value,
                                                              pointer_child(pointer, "inventories"))
                                         : std::nullopt;
    std::optional<CharacterInitialWorldState> initial_world;
    if (initial_world_value &&
        decoder.object(*initial_world_value, pointer_child(pointer, "initialWorldState"),
                       {"enabled", "location", "visible"})) {
        const auto world_pointer = pointer_child(pointer, "initialWorldState");
        const auto* enabled_value = decoder.member(*initial_world_value, "enabled", world_pointer);
        const auto* location_value =
            decoder.member(*initial_world_value, "location", world_pointer);
        const auto* visible_value = decoder.member(*initial_world_value, "visible", world_pointer);
        auto enabled =
            enabled_value ? decoder.boolean(*enabled_value, pointer_child(world_pointer, "enabled"))
                          : std::nullopt;
        auto visible =
            visible_value ? decoder.boolean(*visible_value, pointer_child(world_pointer, "visible"))
                          : std::nullopt;
        std::optional<CharacterInitialWorldLocation> location;
        if (location_value) {
            const auto location_pointer = pointer_child(world_pointer, "location");
            if (!location_value->is_object()) {
                decoder.error(k_code_type, "Expected a character location object.",
                              location_pointer);
            } else {
                const auto* kind_value = decoder.member(*location_value, "kind", location_pointer);
                auto kind = kind_value ? decoder.string(*kind_value,
                                                        pointer_child(location_pointer, "kind"))
                                       : std::nullopt;
                if (kind && *kind == "unplaced" &&
                    decoder.object(*location_value, location_pointer, {"kind"})) {
                    location = UnplacedLocation{};
                } else if (kind && *kind == "room" &&
                           decoder.object(*location_value, location_pointer, {"kind", "room"})) {
                    const auto* room_value =
                        decoder.member(*location_value, "room", location_pointer);
                    auto room = room_value ? decode_reference<RoomId>(
                                                 decoder, *room_value,
                                                 pointer_child(location_pointer, "room"), "room")
                                           : std::nullopt;
                    if (room)
                        location = RoomLocation{std::move(*room)};
                } else if (kind) {
                    decoder.object(*location_value, location_pointer, {"kind"});
                    decoder.error(k_code_variant,
                                  "Unknown character location variant '" + *kind + "'.",
                                  pointer_child(location_pointer, "kind"));
                }
            }
        }
        if (enabled && visible && location)
            initial_world = CharacterInitialWorldState{std::move(*location), *enabled, *visible};
    }
    if (!identity || !display || !properties || !dialogue || !defaults || !profiles ||
        !expressions || !appearances || !gestures || !idles || !inventories || !initial_world)
        return std::nullopt;
    return CharacterDefinition{
        std::move(*identity),    std::move(*display),     std::move(*properties),
        std::move(*dialogue),    std::move(*defaults),    std::move(*profiles),
        std::move(*expressions), std::move(*appearances), std::move(*gestures),
        std::move(*idles),       std::move(*inventories), std::move(*initial_world)};
}

static std::optional<ReachabilityRule>
decode_reachability_rule(Decoder& decoder, const jsoncons::json& value, const std::string& pointer)
{
    if (!decoder.object(value, pointer, {"match", "mode", "verbs", "approachExit"}))
        return std::nullopt;
    const auto* match_value = decoder.member(value, "match", pointer);
    const auto* mode_value = decoder.member(value, "mode", pointer);
    const auto match_path = pointer_child(pointer, "match");
    if (!match_value || !mode_value ||
        !decoder.object(*match_value, match_path, {"subject", "slotGroup", "room"}))
        return std::nullopt;
    std::optional<ReachabilityMatch> match;
    if (match_value->size() == 1) {
        if (const auto* subject = json_access::member(*match_value, "subject")) {
            if (auto decoded = decode_interaction_subject(decoder, *subject,
                                                          pointer_child(match_path, "subject")))
                match = std::move(*decoded);
        } else if (const auto* group = json_access::member(*match_value, "slotGroup")) {
            if (auto decoded = decoder.string(*group, pointer_child(match_path, "slotGroup"));
                decoded && !decoded->empty())
                match = SlotGroupReachabilityMatch{std::move(*decoded)};
        } else if (const auto* room = json_access::member(*match_value, "room")) {
            if (auto decoded = decode_reference<RoomId>(decoder, *room,
                                                        pointer_child(match_path, "room"), "room"))
                match = std::move(*decoded);
        }
    }
    if (!match) {
        decoder.error(k_code_variant, "Reachability requires exactly one valid match.", match_path);
        return std::nullopt;
    }
    auto mode = decoder.string(*mode_value, pointer_child(pointer, "mode"));
    const auto* verbs = json_access::member(value, "verbs");
    const auto* exit = json_access::member(value, "approachExit");
    if (mode && *mode == "full" && !verbs && !exit)
        return ReachabilityRule{std::move(*match), FullReachability{}};
    if (mode && *mode == "visual-only" && !verbs && !exit)
        return ReachabilityRule{std::move(*match), VisualOnlyReachability{}};
    if (mode && *mode == "distant") {
        if (verbs && !exit) {
            auto decoded = decoder.array<VerbId>(
                *verbs, pointer_child(pointer, "verbs"),
                [&](const jsoncons::json& verb, const std::string& path) {
                    return decode_reference<VerbId>(decoder, verb, path, "verb");
                });
            if (decoded && !decoded->empty()) {
                decoder.duplicate_ids(*decoded, pointer_child(pointer, "verbs"),
                                      [](const VerbId& verb) -> const VerbId& { return verb; });
                return ReachabilityRule{std::move(*match),
                                        DistantVerbReachability{std::move(*decoded)}};
            }
        } else if (exit && !verbs) {
            if (auto decoded =
                    decoder.id<RoomExitId>(*exit, pointer_child(pointer, "approachExit")))
                return ReachabilityRule{std::move(*match), ApproachExitReachability{*decoded}};
        }
    }
    decoder.error(k_code_variant, "Invalid Reachability mode or distant policy.", pointer);
    return std::nullopt;
}

std::optional<RoomDefinition> decode_room(Decoder& decoder, const jsoncons::json& value,
                                          std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"description", "displayName", "exits", "features", "id", "lifecycle",
                         "properties", "propertyAssignments", "reachability", "scriptHooks",
                         "traits"}))
        return std::nullopt;
    auto identity = decode_identity<RoomId>(decoder, value, pointer);
    const auto* display_value = decoder.member(value, "displayName", pointer);
    const auto* properties_value = decoder.member(value, "properties", pointer);
    const auto* description_value = decoder.member(value, "description", pointer);
    const auto* lifecycle_value = decoder.member(value, "lifecycle", pointer);
    const auto* exits_value = decoder.member(value, "exits", pointer);
    const auto* features_value = decoder.member(value, "features", pointer);
    const auto* script_hooks_value = decoder.member(value, "scriptHooks", pointer);
    auto display = display_value
                       ? decode_text(decoder, *display_value, pointer_child(pointer, "displayName"))
                       : std::nullopt;
    auto properties = properties_value
                          ? decode_owner_contracts(decoder, *properties_value,
                                                   pointer_child(pointer, "properties"))
                          : std::nullopt;
    auto description = description_value ? decode_text(decoder, *description_value,
                                                       pointer_child(pointer, "description"))
                                         : std::nullopt;
    std::optional<RoomLifecycle> lifecycle;
    if (lifecycle_value &&
        decoder.object(*lifecycle_value, pointer_child(pointer, "lifecycle"),
                       {"afterEnter", "afterLeave", "beforeEnter", "beforeLeave", "canEnter",
                        "canLeave", "onEnterRejected", "onLeaveRejected"})) {
        const auto lifecycle_pointer = pointer_child(pointer, "lifecycle");
        const auto* enter_value = decoder.member(*lifecycle_value, "canEnter", lifecycle_pointer);
        const auto* leave_value = decoder.member(*lifecycle_value, "canLeave", lifecycle_pointer);
        const auto* before_enter_value =
            decoder.member(*lifecycle_value, "beforeEnter", lifecycle_pointer);
        const auto* after_enter_value =
            decoder.member(*lifecycle_value, "afterEnter", lifecycle_pointer);
        const auto* before_leave_value =
            decoder.member(*lifecycle_value, "beforeLeave", lifecycle_pointer);
        const auto* after_leave_value =
            decoder.member(*lifecycle_value, "afterLeave", lifecycle_pointer);
        const auto* on_enter_rejected_value =
            decoder.member(*lifecycle_value, "onEnterRejected", lifecycle_pointer);
        const auto* on_leave_rejected_value =
            decoder.member(*lifecycle_value, "onLeaveRejected", lifecycle_pointer);
        auto enter = enter_value
                         ? decode_condition_impl(decoder, *enter_value,
                                                 pointer_child(lifecycle_pointer, "canEnter"))
                         : std::nullopt;
        auto leave = leave_value
                         ? decode_condition_impl(decoder, *leave_value,
                                                 pointer_child(lifecycle_pointer, "canLeave"))
                         : std::nullopt;
        auto before_enter =
            before_enter_value
                ? decode_gameplay_commands(decoder, *before_enter_value,
                                           pointer_child(lifecycle_pointer, "beforeEnter"))
                : std::nullopt;
        auto after_enter =
            after_enter_value
                ? decode_gameplay_commands(decoder, *after_enter_value,
                                           pointer_child(lifecycle_pointer, "afterEnter"))
                : std::nullopt;
        auto before_leave =
            before_leave_value
                ? decode_gameplay_commands(decoder, *before_leave_value,
                                           pointer_child(lifecycle_pointer, "beforeLeave"))
                : std::nullopt;
        auto after_leave =
            after_leave_value
                ? decode_gameplay_commands(decoder, *after_leave_value,
                                           pointer_child(lifecycle_pointer, "afterLeave"))
                : std::nullopt;
        auto on_enter_rejected =
            on_enter_rejected_value
                ? decode_gameplay_commands(decoder, *on_enter_rejected_value,
                                           pointer_child(lifecycle_pointer, "onEnterRejected"))
                : std::nullopt;
        auto on_leave_rejected =
            on_leave_rejected_value
                ? decode_gameplay_commands(decoder, *on_leave_rejected_value,
                                           pointer_child(lifecycle_pointer, "onLeaveRejected"))
                : std::nullopt;
        if (enter && leave && before_enter && after_enter && before_leave && after_leave &&
            on_enter_rejected && on_leave_rejected)
            lifecycle = RoomLifecycle{std::move(*enter),
                                      std::move(*leave),
                                      std::move(*before_enter),
                                      std::move(*after_enter),
                                      std::move(*before_leave),
                                      std::move(*after_leave),
                                      std::move(*on_enter_rejected),
                                      std::move(*on_leave_rejected)};
    }
    auto exits =
        exits_value
            ? decoder.array<RoomExit>(
                  *exits_value, pointer_child(pointer, "exits"),
                  [&](const jsoncons::json& exit,
                      const std::string& item_pointer) -> std::optional<RoomExit> {
                      if (!decoder.object(exit, item_pointer,
                                          {"condition", "direction", "id", "label", "onRejected",
                                           "target", "transition"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(exit, "id", item_pointer);
                      const auto* condition_value = decoder.member(exit, "condition", item_pointer);
                      const auto* direction_value = decoder.member(exit, "direction", item_pointer);
                      const auto* label_value = decoder.member(exit, "label", item_pointer);
                      const auto* target_value = decoder.member(exit, "target", item_pointer);
                      const auto* transition_value =
                          decoder.member(exit, "transition", item_pointer);
                      const auto* on_rejected_value =
                          decoder.member(exit, "onRejected", item_pointer);
                      auto id = id_value ? decoder.id<RoomExitId>(*id_value,
                                                                  pointer_child(item_pointer, "id"))
                                         : std::nullopt;
                      auto condition =
                          condition_value
                              ? decode_condition_impl(decoder, *condition_value,
                                                      pointer_child(item_pointer, "condition"))
                              : std::nullopt;
                      auto direction =
                          direction_value
                              ? decoder.enumeration<RoomExitDirection>(
                                    *direction_value, pointer_child(item_pointer, "direction"),
                                    {{"northwest", RoomExitDirection::Northwest},
                                     {"north", RoomExitDirection::North},
                                     {"northeast", RoomExitDirection::Northeast},
                                     {"west", RoomExitDirection::West},
                                     {"east", RoomExitDirection::East},
                                     {"southwest", RoomExitDirection::Southwest},
                                     {"south", RoomExitDirection::South},
                                     {"southeast", RoomExitDirection::Southeast},
                                     {"custom", RoomExitDirection::Custom}})
                              : std::nullopt;
                      auto label = label_value ? decode_text(decoder, *label_value,
                                                             pointer_child(item_pointer, "label"))
                                               : std::nullopt;
                      auto target = target_value
                                        ? decode_reference<RoomId>(
                                              decoder, *target_value,
                                              pointer_child(item_pointer, "target"), "room")
                                        : std::nullopt;
                      std::optional<RoomNavigationTransition> transition;
                      bool transition_ok = transition_value != nullptr;
                      if (transition_value && !transition_value->is_null()) {
                          transition = decode_navigation_transition(
                              decoder, *transition_value,
                              pointer_child(item_pointer, "transition"));
                          transition_ok = transition.has_value();
                      }
                      auto on_rejected =
                          on_rejected_value
                              ? decode_gameplay_commands(decoder, *on_rejected_value,
                                                         pointer_child(item_pointer, "onRejected"))
                              : std::nullopt;
                      if (id && condition && direction && label && target && transition_ok &&
                          on_rejected)
                          return RoomExit{
                              std::move(*id),         std::move(*condition), *direction,
                              std::move(*label),      std::move(*target),    std::move(transition),
                              std::move(*on_rejected)};
                      return std::nullopt;
                  })
            : std::nullopt;
    auto features =
        features_value
            ? decoder.array<FeatureDefinition>(
                  *features_value, pointer_child(pointer, "features"),
                  [&](const jsoncons::json& feature,
                      const std::string& item_pointer) -> std::optional<FeatureDefinition> {
                      return decode_feature(decoder, feature, item_pointer);
                  })
            : std::nullopt;
    auto script_hooks =
        script_hooks_value
            ? decoder.array<RoomScriptHookMapping>(
                  *script_hooks_value, pointer_child(pointer, "scriptHooks"),
                  [&](const jsoncons::json& mapping,
                      const std::string& mapping_pointer) -> std::optional<RoomScriptHookMapping> {
                      if (!decoder.object(mapping, mapping_pointer, {"handler", "hook"}))
                          return std::nullopt;
                      const auto* hook_value = decoder.member(mapping, "hook", mapping_pointer);
                      const auto* handler_value =
                          decoder.member(mapping, "handler", mapping_pointer);
                      auto hook = hook_value
                                      ? decoder.enumeration<RoomScriptHookKind>(
                                            *hook_value, pointer_child(mapping_pointer, "hook"),
                                            {{"can-enter", RoomScriptHookKind::CanEnter},
                                             {"can-leave", RoomScriptHookKind::CanLeave},
                                             {"reject-enter", RoomScriptHookKind::RejectEnter},
                                             {"reject-leave", RoomScriptHookKind::RejectLeave},
                                             {"before-enter", RoomScriptHookKind::BeforeEnter},
                                             {"after-enter", RoomScriptHookKind::AfterEnter},
                                             {"before-leave", RoomScriptHookKind::BeforeLeave},
                                             {"after-leave", RoomScriptHookKind::AfterLeave},
                                             {"resolve", RoomScriptHookKind::Resolve}})
                                      : std::nullopt;
                      if (!handler_value ||
                          !decoder.object(*handler_value, pointer_child(mapping_pointer, "handler"),
                                          {"export", "module"}))
                          return std::nullopt;
                      const auto handler_pointer = pointer_child(mapping_pointer, "handler");
                      const auto* module_value =
                          decoder.member(*handler_value, "module", handler_pointer);
                      const auto* export_value =
                          decoder.member(*handler_value, "export", handler_pointer);
                      auto module = module_value
                                        ? decode_reference<ScriptId>(
                                              decoder, *module_value,
                                              pointer_child(handler_pointer, "module"), "script")
                                        : std::nullopt;
                      auto export_name =
                          export_value ? decoder.string(*export_value,
                                                        pointer_child(handler_pointer, "export"),
                                                        false, true)
                                       : std::nullopt;
                      if (!hook || !module || !export_name)
                          return std::nullopt;
                      return RoomScriptHookMapping{
                          *hook,
                          ScriptHookHandlerReference{std::move(*module), std::move(*export_name)}};
                  })
            : std::nullopt;
    if (exits)
        decoder.duplicate_ids(*exits, pointer_child(pointer, "exits"),
                              [](const RoomExit& exit) -> const RoomExitId& { return exit.id; });
    if (features)
        decoder.duplicate_ids(*features, pointer_child(pointer, "features"),
                              [](const FeatureDefinition& feature) -> const FeatureId& {
                                  return feature.identity.id;
                              });
    if (!identity || !display || !properties || !description || !lifecycle || !exits || !features ||
        !script_hooks)
        return std::nullopt;
    std::vector<ReachabilityRule> reachability;
    if (const auto* rules = json_access::member(value, "reachability")) {
        auto decoded = decoder.array<ReachabilityRule>(
            *rules, pointer_child(pointer, "reachability"),
            [&](const jsoncons::json& rule, const std::string& path) {
                return decode_reachability_rule(decoder, rule, path);
            });
        if (!decoded)
            return std::nullopt;
        reachability = std::move(*decoded);
    }
    return RoomDefinition{std::move(*identity),    std::move(*display),   std::move(*properties),
                          std::move(*description), std::move(*lifecycle), std::move(*script_hooks),
                          std::move(*exits),       std::move(*features),  std::move(reachability)};
}

std::optional<MaterialParameterType>
decode_material_application_parameter_type(Decoder& decoder, const jsoncons::json& value,
                                           std::string_view pointer)
{
    return decoder.enumeration<MaterialParameterType>(value, pointer,
                                                      {{"float", MaterialParameterType::Float},
                                                       {"vec2", MaterialParameterType::Vec2},
                                                       {"vec3", MaterialParameterType::Vec3},
                                                       {"vec4", MaterialParameterType::Vec4},
                                                       {"color", MaterialParameterType::Color},
                                                       {"int", MaterialParameterType::Int},
                                                       {"bool", MaterialParameterType::Bool}});
}

std::optional<MaterialParameterValue>
decode_material_application_literal(Decoder& decoder, const jsoncons::json& value,
                                    std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"type", "value"}))
        return std::nullopt;
    const auto* type_value = decoder.member(value, "type", pointer);
    const auto* payload = decoder.member(value, "value", pointer);
    auto type =
        type_value ? decoder.string(*type_value, pointer_child(pointer, "type")) : std::nullopt;
    if (!type || payload == nullptr)
        return std::nullopt;
    const auto payload_pointer = pointer_child(pointer, "value");
    if (*type == "float") {
        auto number = decoder.finite_number(*payload, payload_pointer);
        return number ? std::optional<MaterialParameterValue>(*number) : std::nullopt;
    }
    const auto vector = [&](std::size_t size) -> std::optional<std::vector<double>> {
        if (!payload->is_array() || payload->size() != size) {
            decoder.error(k_code_type, "Material vector value has the wrong component count.",
                          payload_pointer);
            return std::nullopt;
        }
        std::vector<double> result;
        result.reserve(size);
        for (std::size_t index = 0; index < size; ++index) {
            const auto* elem = json_access::element(*payload, index);
            auto component =
                elem ? decoder.finite_number(*elem, payload_pointer + "/" + std::to_string(index))
                     : std::nullopt;
            if (!component)
                return std::nullopt;
            result.push_back(*component);
        }
        return result;
    };
    if (*type == "vec2") {
        auto values = vector(2);
        return values ? std::optional<MaterialParameterValue>(
                            std::array<double, 2>{(*values)[0], (*values)[1]})
                      : std::nullopt;
    }
    if (*type == "vec3") {
        auto values = vector(3);
        return values ? std::optional<MaterialParameterValue>(
                            std::array<double, 3>{(*values)[0], (*values)[1], (*values)[2]})
                      : std::nullopt;
    }
    if (*type == "vec4") {
        auto values = vector(4);
        return values ? std::optional<MaterialParameterValue>(std::array<double, 4>{
                            (*values)[0], (*values)[1], (*values)[2], (*values)[3]})
                      : std::nullopt;
    }
    if (*type == "color") {
        if (!decoder.object(*payload, payload_pointer, {"a", "b", "g", "r"}))
            return std::nullopt;
        const auto component = [&](std::string_view name) -> std::optional<double> {
            const auto* item = decoder.member(*payload, name, payload_pointer);
            return item ? decoder.finite_number(*item, pointer_child(payload_pointer, name))
                        : std::nullopt;
        };
        auto r = component("r");
        auto g = component("g");
        auto b = component("b");
        auto a = component("a");
        return r && g && b && a
                   ? std::optional<MaterialParameterValue>(MaterialColorValue{*r, *g, *b, *a})
                   : std::nullopt;
    }
    if (*type == "int") {
        const auto integer = json_access::get<std::int64_t>(*payload);
        if (!integer) {
            decoder.error(k_code_number, "Material integer value must be an integer.",
                          payload_pointer);
            return std::nullopt;
        }
        return MaterialParameterValue{*integer};
    }
    if (*type == "bool") {
        auto flag = decoder.boolean(*payload, payload_pointer);
        return flag ? std::optional<MaterialParameterValue>(*flag) : std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Material Parameter value type.",
                  pointer_child(pointer, "type"));
    return std::nullopt;
}

std::optional<MaterialApplication>
decode_material_application(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"material", "parameters", "textures"}))
        return std::nullopt;
    const auto* material_value = decoder.member(value, "material", pointer);
    const auto* parameters_value = decoder.member(value, "parameters", pointer);
    const auto* textures_value = decoder.member(value, "textures", pointer);
    auto material =
        material_value
            ? decode_reference<MaterialId>(decoder, *material_value,
                                           pointer_child(pointer, "material"), "material")
            : std::nullopt;
    auto parameters =
        parameters_value
            ? decoder.array<MaterialApplicationParameterOverride>(
                  *parameters_value, pointer_child(pointer, "parameters"),
                  [&](const jsoncons::json& item, const std::string& item_pointer)
                      -> std::optional<MaterialApplicationParameterOverride> {
                      if (!decoder.object(item, item_pointer, {"name", "source", "type"}))
                          return std::nullopt;
                      const auto* name_value = decoder.member(item, "name", item_pointer);
                      const auto* type_value = decoder.member(item, "type", item_pointer);
                      const auto* source_value = decoder.member(item, "source", item_pointer);
                      auto name = name_value ? decoder.string(*name_value,
                                                              pointer_child(item_pointer, "name"))
                                             : std::nullopt;
                      auto type = type_value ? decode_material_application_parameter_type(
                                                   decoder, *type_value,
                                                   pointer_child(item_pointer, "type"))
                                             : std::nullopt;
                      if (!name || !type || source_value == nullptr || !source_value->is_object())
                          return std::nullopt;
                      const auto source_pointer = pointer_child(item_pointer, "source");
                      const auto* kind_value =
                          decoder.member(*source_value, "kind", source_pointer);
                      auto kind = kind_value ? decoder.string(*kind_value,
                                                              pointer_child(source_pointer, "kind"))
                                             : std::nullopt;
                      if (!kind)
                          return std::nullopt;
                      MaterialApplicationParameterSource source;
                      if (*kind == "literal" &&
                          decoder.object(*source_value, source_pointer, {"kind", "value"})) {
                          const auto* payload =
                              decoder.member(*source_value, "value", source_pointer);
                          auto decoded = payload ? decode_material_application_literal(
                                                       decoder, *payload,
                                                       pointer_child(source_pointer, "value"))
                                                 : std::nullopt;
                          if (!decoded)
                              return std::nullopt;
                          source = MaterialApplicationLiteralSource{std::move(*decoded)};
                      } else if (*kind == "property" &&
                                 decoder.object(*source_value, source_pointer,
                                                {"kind", "property"})) {
                          const auto* property_value =
                              decoder.member(*source_value, "property", source_pointer);
                          auto property =
                              property_value
                                  ? decoder.id<PropertyId>(
                                        *property_value, pointer_child(source_pointer, "property"))
                                  : std::nullopt;
                          if (!property)
                              return std::nullopt;
                          source = MaterialApplicationPropertySource{std::move(*property)};
                      } else if (*kind == "standard-facet" &&
                                 decoder.object(*source_value, source_pointer, {"facet", "kind"})) {
                          const auto* facet_value =
                              decoder.member(*source_value, "facet", source_pointer);
                          auto facet =
                              facet_value
                                  ? decoder.enumeration<MaterialApplicationStandardFacet>(
                                        *facet_value, pointer_child(source_pointer, "facet"),
                                        {{"occurrence-time",
                                          MaterialApplicationStandardFacet::OccurrenceTime},
                                         {"paint-width",
                                          MaterialApplicationStandardFacet::PaintWidth},
                                         {"paint-height",
                                          MaterialApplicationStandardFacet::PaintHeight},
                                         {"viewport-width",
                                          MaterialApplicationStandardFacet::ViewportWidth},
                                         {"viewport-height",
                                          MaterialApplicationStandardFacet::ViewportHeight},
                                         {"camera-zoom",
                                          MaterialApplicationStandardFacet::CameraZoom}})
                                  : std::nullopt;
                          if (!facet)
                              return std::nullopt;
                          source = MaterialApplicationStandardFacetSource{*facet};
                      } else {
                          decoder.error(k_code_variant,
                                        "Unknown Material Application parameter source.",
                                        source_pointer);
                          return std::nullopt;
                      }
                      return MaterialApplicationParameterOverride{std::move(*name), *type,
                                                                  std::move(source)};
                  })
            : std::nullopt;
    auto textures =
        textures_value
            ? decoder.array<MaterialApplicationTextureOverride>(
                  *textures_value, pointer_child(pointer, "textures"),
                  [&](const jsoncons::json& item, const std::string& item_pointer)
                      -> std::optional<MaterialApplicationTextureOverride> {
                      if (!decoder.object(item, item_pointer, {"name", "source"}))
                          return std::nullopt;
                      const auto* name_value = decoder.member(item, "name", item_pointer);
                      const auto* source_value = decoder.member(item, "source", item_pointer);
                      auto name = name_value ? decoder.string(*name_value,
                                                              pointer_child(item_pointer, "name"))
                                             : std::nullopt;
                      auto source = source_value
                                        ? decode_reference<AssetId>(
                                              decoder, *source_value,
                                              pointer_child(item_pointer, "source"), "asset")
                                        : std::nullopt;
                      if (!name || !source)
                          return std::nullopt;
                      return MaterialApplicationTextureOverride{std::move(*name),
                                                                std::move(*source)};
                  })
            : std::nullopt;
    if (!material || !parameters || !textures)
        return std::nullopt;
    return MaterialApplication{std::move(*material), std::move(*parameters), std::move(*textures)};
}

std::optional<InteractableDefinition>
decode_interactable(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"displayName", "features", "id", "inventories", "presentation",
                         "properties", "propertyAssignments", "stackLimit", "stackable", "traits"}))
        return std::nullopt;
    auto identity = decode_identity<InteractableDefinitionId>(decoder, value, pointer);
    const auto* display_value = decoder.member(value, "displayName", pointer);
    const auto* properties_value = decoder.member(value, "properties", pointer);
    const auto* features_value = decoder.member(value, "features", pointer);
    const auto* inventories_value = decoder.member(value, "inventories", pointer);
    const auto* presentation_value = decoder.member(value, "presentation", pointer);
    const auto* stackable_value = decoder.member(value, "stackable", pointer);
    const auto* stack_limit_value = decoder.member(value, "stackLimit", pointer);
    auto display = display_value
                       ? decode_text(decoder, *display_value, pointer_child(pointer, "displayName"))
                       : std::nullopt;
    auto stackable = stackable_value
                         ? decoder.boolean(*stackable_value, pointer_child(pointer, "stackable"))
                         : std::nullopt;
    std::optional<std::uint64_t> stack_limit;
    bool stack_limit_ok = stack_limit_value != nullptr;
    if (stack_limit_value && !stack_limit_value->is_null()) {
        stack_limit = decoder.unsigned_integer<std::uint64_t>(
            *stack_limit_value, pointer_child(pointer, "stackLimit"), true);
        stack_limit_ok = stack_limit.has_value() && *stack_limit <= max_interactable_quantity;
        if (stack_limit && *stack_limit > max_interactable_quantity)
            decoder.error(k_code_number,
                          "Interactable quantity exceeds the portable numeric range.",
                          pointer_child(pointer, "stackLimit"));
    }
    auto properties =
        properties_value
            ? decoder.array<TraitProperty>(
                  *properties_value, pointer_child(pointer, "properties"),
                  [&](const jsoncons::json& property,
                      const std::string& item_pointer) -> std::optional<TraitProperty> {
                      return decode_owner_property_contract(decoder, property, item_pointer);
                  })
            : std::nullopt;
    auto features =
        features_value
            ? decoder.array<FeatureDefinition>(
                  *features_value, pointer_child(pointer, "features"),
                  [&](const jsoncons::json& feature,
                      const std::string& item_pointer) -> std::optional<FeatureDefinition> {
                      return decode_feature(decoder, feature, item_pointer);
                  })
            : std::nullopt;
    auto inventories = inventories_value ? decode_inventories(decoder, *inventories_value,
                                                              pointer_child(pointer, "inventories"))
                                         : std::nullopt;
    std::optional<InteractablePresentation> presentation;
    if (presentation_value &&
        decoder.object(*presentation_value, pointer_child(pointer, "presentation"),
                       {"cursor", "material", "materialParameters", "materialTextures", "visual",
                        "inputRegions", "mesh"})) {
        const auto presentation_pointer = pointer_child(pointer, "presentation");
        const auto* material_value =
            decoder.member(*presentation_value, "material", presentation_pointer);
        const auto* material_parameters_value =
            json_access::member(*presentation_value, "materialParameters");
        const auto* material_textures_value =
            json_access::member(*presentation_value, "materialTextures");
        const auto* visual_value =
            decoder.member(*presentation_value, "visual", presentation_pointer);
        const auto* cursor_value = json_access::member(*presentation_value, "cursor");
        std::optional<MaterialId> material;
        std::vector<MaterialApplicationParameterOverride> material_parameters;
        std::vector<MaterialApplicationTextureOverride> material_textures;
        bool material_application_ok = material_value != nullptr;
        if (material_value && !material_value->is_null()) {
            auto application = jsoncons::json::object(
                {{"material", *material_value},
                 {"parameters",
                  material_parameters_value ? *material_parameters_value : jsoncons::json::array()},
                 {"textures",
                  material_textures_value ? *material_textures_value : jsoncons::json::array()}});
            auto decoded_application =
                decode_material_application(decoder, application, presentation_pointer);
            material_application_ok = decoded_application.has_value();
            if (decoded_application) {
                material = std::move(decoded_application->material);
                material_parameters = std::move(decoded_application->parameters);
                material_textures = std::move(decoded_application->textures);
            }
        } else if ((material_parameters_value && !material_parameters_value->empty()) ||
                   (material_textures_value && !material_textures_value->empty())) {
            decoder.error(k_code_variant,
                          "Interactable Material overrides require a selected Material.",
                          presentation_pointer);
            material_application_ok = false;
        }
        std::optional<Visual> visual;
        bool visual_ok = visual_value != nullptr;
        if (visual_value && !visual_value->is_null()) {
            visual = decode_visual(decoder, *visual_value,
                                   pointer_child(presentation_pointer, "visual"));
            visual_ok = visual.has_value();
        }
        std::optional<CursorTarget> cursor;
        bool cursor_ok = true;
        if (cursor_value && !cursor_value->is_null()) {
            cursor = decode_hotspot_cursor_target(decoder, *cursor_value,
                                                  pointer_child(presentation_pointer, "cursor"));
            cursor_ok = cursor.has_value();
        }
        const auto decode_vec3 = [&](const jsoncons::json& raw,
                                     const std::string& path) -> std::optional<Vec3> {
            if (!raw.is_array() || raw.size() != 3) {
                decoder.error(k_code_type, "Expected three finite coordinates.", path);
                return std::nullopt;
            }
            const auto* x_val = json_access::element(raw, 0);
            const auto* y_val = json_access::element(raw, 1);
            const auto* z_val = json_access::element(raw, 2);
            const auto x =
                x_val ? decoder.finite_number(*x_val, pointer_index(path, 0)) : std::nullopt;
            const auto y =
                y_val ? decoder.finite_number(*y_val, pointer_index(path, 1)) : std::nullopt;
            const auto z =
                z_val ? decoder.finite_number(*z_val, pointer_index(path, 2)) : std::nullopt;
            if (!x || !y || !z)
                return std::nullopt;
            const Vec3 result{static_cast<float>(*x), static_cast<float>(*y),
                              static_cast<float>(*z)};
            if (!std::isfinite(result.x) || !std::isfinite(result.y) || !std::isfinite(result.z)) {
                decoder.error(k_code_variant, "Spatial coordinates exceed finite float range.",
                              path);
                return std::nullopt;
            }
            return result;
        };
        std::optional<InteractableMesh> mesh;
        if (const auto* mesh_value = json_access::member(*presentation_value, "mesh")) {
            const auto p = pointer_child(presentation_pointer, "mesh");
            if (decoder.object(*mesh_value, p, {"primitive", "size", "texture", "transparent"})) {
                const auto* primitive = decoder.member(*mesh_value, "primitive", p);
                const auto kind =
                    primitive ? decoder.enumeration<MeshPrimitive>(
                                    *primitive, pointer_child(p, "primitive"),
                                    {{"box", MeshPrimitive::Box}, {"plane", MeshPrimitive::Plane}})
                              : std::nullopt;
                if (kind) {
                    mesh = InteractableMesh{*kind};
                    if (const auto* size = json_access::member(*mesh_value, "size"))
                        if (const auto decoded = decode_vec3(*size, pointer_child(p, "size")))
                            mesh->size = *decoded;
                    if (const auto* texture = json_access::member(*mesh_value, "texture"))
                        mesh->texture = decode_reference<AssetId>(
                            decoder, *texture, pointer_child(p, "texture"), "asset");
                    if (const auto* transparent = json_access::member(*mesh_value, "transparent"))
                        mesh->transparent =
                            decoder.boolean(*transparent, pointer_child(p, "transparent"))
                                .value_or(false);
                }
            }
        }
        std::vector<InteractableInputRegion> input_regions;
        const auto* regions =
            decoder.member(*presentation_value, "inputRegions", presentation_pointer);
        if (regions) {
            const auto regions_path = pointer_child(presentation_pointer, "inputRegions");
            auto decoded = decoder.array<InteractableInputRegion>(
                *regions, regions_path,
                [&](const jsoncons::json& item,
                    const std::string& p) -> std::optional<InteractableInputRegion> {
                    if (!decoder.object(item, p,
                                        {"condition", "cursor", "highlight", "id", "inputOrder",
                                         "label", "target", "shape", "polygon", "alphaMask",
                                         "alphaThreshold", "sampleVisualAlpha", "hitTolerance",
                                         "maskMode", "maskIndex"}))
                        return std::nullopt;
                    auto common = decode_hotspot_common(decoder, item, p);
                    const auto* target_value = decoder.member(item, "target", p);
                    const auto* shape_value = decoder.member(item, "shape", p);
                    auto target = target_value
                                      ? decode_interactable_hotspot_target(
                                            decoder, *target_value, pointer_child(p, "target"))
                                      : std::nullopt;
                    std::optional<std::variant<RectHotspotShape, InputBox>> shape;
                    if (shape_value) {
                        const auto path = pointer_child(p, "shape");
                        const auto* shape_kind_value = json_access::member(*shape_value, "kind");
                        const auto shape_kind =
                            shape_kind_value ? json_access::get<std::string_view>(*shape_kind_value)
                                             : std::nullopt;
                        if (shape_kind && *shape_kind == "box") {
                            if (decoder.object(*shape_value, path,
                                               {"kind", "minimum", "maximum"})) {
                                const auto* minimum = decoder.member(*shape_value, "minimum", path);
                                const auto* maximum = decoder.member(*shape_value, "maximum", path);
                                const auto lo =
                                    minimum ? decode_vec3(*minimum, pointer_child(path, "minimum"))
                                            : std::nullopt;
                                const auto hi =
                                    maximum ? decode_vec3(*maximum, pointer_child(path, "maximum"))
                                            : std::nullopt;
                                if (lo && hi)
                                    shape = InputBox{*lo, *hi};
                            }
                        } else if (auto rect =
                                       decode_rect_hotspot_shape(decoder, *shape_value, path, true))
                            shape = std::move(*rect);
                    }
                    if (!common || !target || !shape)
                        return std::nullopt;
                    InteractableInputRegion region{{std::move(common->id), std::move(common->label),
                                                    std::move(common->condition),
                                                    common->input_order,
                                                    std::move(common->highlight),
                                                    std::move(*target), std::move(common->cursor)},
                                                   std::move(*shape)};
                    if (const auto* points = json_access::member(item, "polygon")) {
                        if (!points->is_array() || points->size() < 3 ||
                            points->size() > max_input_region_polygon_vertices) {
                            decoder.error(k_code_variant, "Invalid Input Region polygon size.",
                                          pointer_child(p, "polygon"));
                            return std::nullopt;
                        }
                        auto vertices = decoder.array<Vector2>(
                            *points, pointer_child(p, "polygon"),
                            [&](const jsoncons::json& point, const std::string& path) {
                                return decode_vector2(decoder, point, path);
                            });
                        if (!vertices)
                            return std::nullopt;
                        region.polygon = std::move(*vertices);
                    }
                    if (const auto* mask = json_access::member(item, "alphaMask"))
                        region.alpha_mask = decode_reference<AssetId>(
                            decoder, *mask, pointer_child(p, "alphaMask"), "asset");
                    if (const auto* threshold = json_access::member(item, "alphaThreshold"))
                        region.alpha_threshold =
                            decoder.finite_number(*threshold, pointer_child(p, "alphaThreshold"))
                                .value_or(-1);
                    if (const auto* tolerance = json_access::member(item, "hitTolerance"))
                        region.hit_tolerance_px =
                            decoder.finite_number(*tolerance, pointer_child(p, "hitTolerance"))
                                .value_or(-1);
                    if (const auto* sample = json_access::member(item, "sampleVisualAlpha"))
                        region.sample_visual_alpha =
                            decoder.boolean(*sample, pointer_child(p, "sampleVisualAlpha"))
                                .value_or(false);
                    if (const auto* mode = json_access::member(item, "maskMode"))
                        region.mask_mode =
                            decoder
                                .enumeration<InputMaskMode>(
                                    *mode, pointer_child(p, "maskMode"),
                                    {{"alpha", InputMaskMode::Alpha},
                                     {"alpha-or-luminance", InputMaskMode::AlphaOrLuminance},
                                     {"indexed", InputMaskMode::Indexed}})
                                .value_or(InputMaskMode::Alpha);
                    if (const auto* index = json_access::member(item, "maskIndex"))
                        region.mask_index = decoder.unsigned_integer<std::uint8_t>(
                            *index, pointer_child(p, "maskIndex"), true);
                    return region;
                });
            if (decoded) {
                decoder.duplicate_ids(
                    *decoded, regions_path,
                    [](const InteractableInputRegion& region) -> const HotspotId& {
                        return region.id;
                    });
                input_regions = std::move(*decoded);
            }
        }
        if (material_application_ok && visual_ok && cursor_ok && regions)
            presentation = InteractablePresentation{std::move(material),
                                                    std::move(material_parameters),
                                                    std::move(material_textures),
                                                    std::move(visual),
                                                    std::move(cursor),
                                                    std::move(input_regions),
                                                    std::move(mesh)};
    }
    if (features)
        decoder.duplicate_ids(*features, pointer_child(pointer, "features"),
                              [](const FeatureDefinition& feature) -> const FeatureId& {
                                  return feature.identity.id;
                              });
    if (properties)
        decoder.duplicate_ids(*properties, pointer_child(pointer, "properties"),
                              [](const TraitProperty& property) -> const PropertyId& {
                                  return property.property_id;
                              });
    if (!identity || !display || !stackable || !stack_limit_ok || !properties || !features ||
        !inventories || !presentation)
        return std::nullopt;
    if (!*stackable && stack_limit)
        decoder.error(k_code_variant, "Non-stackable Interactable cannot declare a Stack limit.",
                      pointer_child(pointer, "stackLimit"));
    return InteractableDefinition{
        std::move(*identity),    std::move(*display),     *stackable,
        std::move(stack_limit),  std::move(*properties),  std::move(*features),
        std::move(*inventories), std::move(*presentation)};
}

std::optional<ArchetypeDefinition> decode_archetype(Decoder& decoder, const jsoncons::json& value,
                                                    std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"configuration", "id", "instanceKind"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* kind_value = decoder.member(value, "instanceKind", pointer);
    const auto* configuration_value = decoder.member(value, "configuration", pointer);
    auto id =
        id_value ? decoder.id<ArchetypeId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    auto kind = kind_value ? decoder.string(*kind_value, pointer_child(pointer, "instanceKind"))
                           : std::nullopt;
    if (!id || !kind || !configuration_value || !configuration_value->is_object()) {
        if (configuration_value && !configuration_value->is_object())
            decoder.error(k_code_type, "Expected Archetype configuration object.",
                          pointer_child(pointer, "configuration"));
        return std::nullopt;
    }

    auto configuration = *configuration_value;
    configuration["id"] = id->text();
    const auto configuration_pointer = pointer_child(pointer, "configuration");
    if (*kind == "room") {
        auto decoded = decode_room(decoder, configuration, configuration_pointer);
        if (decoded)
            return ArchetypeDefinition{std::move(*id), GameplayInstanceKind::Room,
                                       std::move(*decoded)};
        return std::nullopt;
    }
    if (*kind == "character") {
        configuration["initialWorldState"] =
            jsoncons::json::object({{"enabled", true},
                                    {"location", jsoncons::json::object({{"kind", "unplaced"}})},
                                    {"visible", true}});
        auto decoded = decode_character(decoder, configuration, configuration_pointer);
        if (decoded)
            return ArchetypeDefinition{std::move(*id), GameplayInstanceKind::Character,
                                       std::move(*decoded)};
        return std::nullopt;
    }
    if (*kind == "interactable") {
        auto decoded = decode_interactable(decoder, configuration, configuration_pointer);
        if (decoded)
            return ArchetypeDefinition{std::move(*id), GameplayInstanceKind::Interactable,
                                       std::move(*decoded)};
        return std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Gameplay Instance Archetype kind.",
                  pointer_child(pointer, "instanceKind"));
    return std::nullopt;
}

std::optional<MapDefinition> decode_map(Decoder& decoder, const jsoncons::json& value,
                                        std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"connections", "id", "locations", "presentation"}))
        return std::nullopt;
    auto identity = decode_definition_identity<MapId>(decoder, value, pointer);
    const auto* connections_value = decoder.member(value, "connections", pointer);
    const auto* locations_value = decoder.member(value, "locations", pointer);
    const auto* presentation_value = decoder.member(value, "presentation", pointer);
    auto decode_map_point = [&](const jsoncons::json& point,
                                const std::string& point_pointer) -> std::optional<Vector2> {
        auto decoded = decode_vector2(decoder, point, point_pointer);
        if (decoded &&
            (decoded->x < 0.0 || decoded->x > 1.0 || decoded->y < 0.0 || decoded->y > 1.0)) {
            decoder.error(k_code_number, "Map coordinates must be normalized to [0, 1].",
                          point_pointer);
            return std::nullopt;
        }
        return decoded;
    };
    auto decode_polygon = [&](const jsoncons::json& polygon,
                              const std::string& polygon_pointer) -> std::optional<MapPolygon> {
        if (!decoder.object(polygon, polygon_pointer, {"points"}))
            return std::nullopt;
        const auto* points_value = decoder.member(polygon, "points", polygon_pointer);
        auto points = points_value
                          ? decoder.array<Vector2>(
                                *points_value, pointer_child(polygon_pointer, "points"),
                                [&](const jsoncons::json& point, const std::string& point_pointer) {
                                    return decode_map_point(point, point_pointer);
                                })
                          : std::nullopt;
        if (points && points->size() < 3) {
            decoder.error(k_code_number, "Map polygons require at least three points.",
                          pointer_child(polygon_pointer, "points"));
            points.reset();
        }
        return points ? std::optional<MapPolygon>{MapPolygon{std::move(*points)}} : std::nullopt;
    };
    auto decode_optional_point = [&](const jsoncons::json* point, const std::string& point_pointer,
                                     bool& ok) -> std::optional<Vector2> {
        ok = point != nullptr;
        if (point == nullptr || point->is_null())
            return std::nullopt;
        auto decoded = decode_map_point(*point, point_pointer);
        ok = decoded.has_value();
        return decoded;
    };
    auto decode_optional_asset = [&](const jsoncons::json* asset, const std::string& asset_pointer,
                                     bool& ok) -> std::optional<AssetId> {
        ok = asset != nullptr;
        if (asset == nullptr || asset->is_null())
            return std::nullopt;
        auto decoded = decode_reference<AssetId>(decoder, *asset, asset_pointer, "asset");
        ok = decoded.has_value();
        return decoded;
    };
    auto decode_optional_style = [&](const jsoncons::json* style, const std::string& style_pointer,
                                     bool& ok) -> std::optional<std::string> {
        ok = style != nullptr;
        if (style == nullptr || style->is_null())
            return std::nullopt;
        auto decoded = decoder.string(*style, style_pointer, true, true);
        ok = decoded.has_value();
        return decoded;
    };
    auto decode_order = [&](const jsoncons::json* order,
                            const std::string& order_pointer) -> std::optional<std::int64_t> {
        if (order == nullptr)
            return std::nullopt;
        auto decoded = json_access::get<std::int64_t>(*order);
        if (!decoded)
            decoder.error(k_code_type, "Expected an integer.", order_pointer);
        return decoded;
    };
    auto locations =
        locations_value
            ? decoder.array<MapLocation>(
                  *locations_value, pointer_child(pointer, "locations"),
                  [&](const jsoncons::json& location,
                      const std::string& item_pointer) -> std::optional<MapLocation> {
                      if (!decoder.object(location, item_pointer,
                                          {"connectionAnchor", "icon", "id", "label", "labelAnchor",
                                           "logicalOrder", "pickOrder", "regions", "room", "style",
                                           "visibility"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(location, "id", item_pointer);
                      const auto* room_value = decoder.member(location, "room", item_pointer);
                      const auto* regions_value = decoder.member(location, "regions", item_pointer);
                      const auto* label_value = decoder.member(location, "label", item_pointer);
                      const auto* icon_value = decoder.member(location, "icon", item_pointer);
                      const auto* style_value = decoder.member(location, "style", item_pointer);
                      const auto* label_anchor_value =
                          decoder.member(location, "labelAnchor", item_pointer);
                      const auto* connection_anchor_value =
                          decoder.member(location, "connectionAnchor", item_pointer);
                      const auto* visibility_value =
                          decoder.member(location, "visibility", item_pointer);
                      const auto* pick_order_value =
                          decoder.member(location, "pickOrder", item_pointer);
                      const auto* logical_order_value =
                          decoder.member(location, "logicalOrder", item_pointer);
                      auto id = id_value ? decoder.id<MapLocationId>(
                                               *id_value, pointer_child(item_pointer, "id"))
                                         : std::nullopt;
                      auto room = room_value ? decode_reference<RoomId>(
                                                   decoder, *room_value,
                                                   pointer_child(item_pointer, "room"), "room")
                                             : std::nullopt;
                      auto regions =
                          regions_value
                              ? decoder.array<MapPolygon>(*regions_value,
                                                          pointer_child(item_pointer, "regions"),
                                                          decode_polygon)
                              : std::nullopt;
                      std::optional<TextContent> label;
                      bool label_ok = label_value != nullptr;
                      if (label_value && !label_value->is_null()) {
                          label = decode_text(decoder, *label_value,
                                              pointer_child(item_pointer, "label"));
                          label_ok = label.has_value();
                      }
                      bool icon_ok = false;
                      auto icon = decode_optional_asset(
                          icon_value, pointer_child(item_pointer, "icon"), icon_ok);
                      bool style_ok = false;
                      auto style = decode_optional_style(
                          style_value, pointer_child(item_pointer, "style"), style_ok);
                      bool label_anchor_ok = false;
                      auto label_anchor = decode_optional_point(
                          label_anchor_value, pointer_child(item_pointer, "labelAnchor"),
                          label_anchor_ok);
                      bool connection_anchor_ok = false;
                      auto connection_anchor = decode_optional_point(
                          connection_anchor_value, pointer_child(item_pointer, "connectionAnchor"),
                          connection_anchor_ok);
                      auto visibility =
                          visibility_value
                              ? decode_condition_impl(decoder, *visibility_value,
                                                      pointer_child(item_pointer, "visibility"))
                              : std::nullopt;
                      auto pick_order =
                          decode_order(pick_order_value, pointer_child(item_pointer, "pickOrder"));
                      auto logical_order = decode_order(
                          logical_order_value, pointer_child(item_pointer, "logicalOrder"));
                      if (id && room && regions && label_ok && icon_ok && style_ok &&
                          label_anchor_ok && connection_anchor_ok && visibility && pick_order &&
                          logical_order)
                          return MapLocation{std::move(*id),          std::move(*room),
                                             std::move(*regions),     std::move(label),
                                             std::move(icon),         std::move(style),
                                             std::move(label_anchor), std::move(connection_anchor),
                                             std::move(*visibility),  *pick_order,
                                             *logical_order};
                      return std::nullopt;
                  })
            : std::nullopt;
    auto decode_exit_reference =
        [&](const jsoncons::json& value,
            const std::string& item_pointer) -> std::optional<RoomExitRef> {
        if (!decoder.object(value, item_pointer, {"exitId", "room"}))
            return std::nullopt;
        const auto* exit_id_value = decoder.member(value, "exitId", item_pointer);
        const auto* room_value = decoder.member(value, "room", item_pointer);
        auto exit_id = exit_id_value ? decoder.id<RoomExitId>(*exit_id_value,
                                                              pointer_child(item_pointer, "exitId"))
                                     : std::nullopt;
        auto room = room_value
                        ? decode_reference<RoomId>(decoder, *room_value,
                                                   pointer_child(item_pointer, "room"), "room")
                        : std::nullopt;
        return exit_id && room
                   ? std::optional<RoomExitRef>{RoomExitRef{std::move(*room), std::move(*exit_id)}}
                   : std::nullopt;
    };
    auto connections =
        connections_value
            ? decoder.array<MapConnection>(
                  *connections_value, pointer_child(pointer, "connections"),
                  [&](const jsoncons::json& connection,
                      const std::string& item_pointer) -> std::optional<MapConnection> {
                      if (!decoder.object(connection, item_pointer,
                                          {"exits", "hitRegions", "icon", "id", "label",
                                           "logicalOrder", "path", "sourceLocationId", "style",
                                           "targetLocationId", "visibility"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(connection, "id", item_pointer);
                      const auto* exits_value = decoder.member(connection, "exits", item_pointer);
                      const auto* source_value =
                          decoder.member(connection, "sourceLocationId", item_pointer);
                      const auto* target_value =
                          decoder.member(connection, "targetLocationId", item_pointer);
                      const auto* label_value = decoder.member(connection, "label", item_pointer);
                      const auto* icon_value = decoder.member(connection, "icon", item_pointer);
                      const auto* style_value = decoder.member(connection, "style", item_pointer);
                      const auto* visibility_value =
                          decoder.member(connection, "visibility", item_pointer);
                      const auto* logical_order_value =
                          decoder.member(connection, "logicalOrder", item_pointer);
                      const auto* path_value = decoder.member(connection, "path", item_pointer);
                      const auto* hit_regions_value =
                          decoder.member(connection, "hitRegions", item_pointer);
                      auto id = id_value ? decoder.id<MapConnectionId>(
                                               *id_value, pointer_child(item_pointer, "id"))
                                         : std::nullopt;
                      auto exits = exits_value
                                       ? decoder.array<RoomExitRef>(
                                             *exits_value, pointer_child(item_pointer, "exits"),
                                             decode_exit_reference)
                                       : std::nullopt;
                      if (exits && (exits->empty() || exits->size() > 2)) {
                          decoder.error(k_code_number,
                                        "Map Connections require one Exit or one reciprocal pair.",
                                        pointer_child(item_pointer, "exits"));
                          exits.reset();
                      }
                      auto source =
                          source_value
                              ? decoder.id<MapLocationId>(
                                    *source_value, pointer_child(item_pointer, "sourceLocationId"))
                              : std::nullopt;
                      auto target =
                          target_value
                              ? decoder.id<MapLocationId>(
                                    *target_value, pointer_child(item_pointer, "targetLocationId"))
                              : std::nullopt;
                      std::optional<TextContent> label;
                      bool label_ok = label_value != nullptr;
                      if (label_value && !label_value->is_null()) {
                          label = decode_text(decoder, *label_value,
                                              pointer_child(item_pointer, "label"));
                          label_ok = label.has_value();
                      }
                      bool icon_ok = false;
                      auto icon = decode_optional_asset(
                          icon_value, pointer_child(item_pointer, "icon"), icon_ok);
                      bool style_ok = false;
                      auto style = decode_optional_style(
                          style_value, pointer_child(item_pointer, "style"), style_ok);
                      auto visibility =
                          visibility_value
                              ? decode_condition_impl(decoder, *visibility_value,
                                                      pointer_child(item_pointer, "visibility"))
                              : std::nullopt;
                      auto logical_order = decode_order(
                          logical_order_value, pointer_child(item_pointer, "logicalOrder"));
                      auto path_points =
                          path_value ? decoder.array<Vector2>(*path_value,
                                                              pointer_child(item_pointer, "path"),
                                                              decode_map_point)
                                     : std::nullopt;
                      auto hit_regions =
                          hit_regions_value
                              ? decoder.array<MapPolygon>(*hit_regions_value,
                                                          pointer_child(item_pointer, "hitRegions"),
                                                          decode_polygon)
                              : std::nullopt;
                      if (id && exits && source && target && label_ok && icon_ok && style_ok &&
                          visibility && logical_order && path_points && hit_regions)
                          return MapConnection{
                              std::move(*id),          std::move(*exits),      std::move(*source),
                              std::move(*target),      std::move(label),       std::move(icon),
                              std::move(style),        std::move(*visibility), *logical_order,
                              std::move(*path_points), std::move(*hit_regions)};
                      return std::nullopt;
                  })
            : std::nullopt;
    std::optional<MapPresentation> presentation;
    if (presentation_value &&
        decoder.object(*presentation_value, pointer_child(pointer, "presentation"),
                       {"background", "initialMode", "layout", "title"})) {
        const auto presentation_pointer = pointer_child(pointer, "presentation");
        const auto* background_value =
            decoder.member(*presentation_value, "background", presentation_pointer);
        const auto* mode_value =
            decoder.member(*presentation_value, "initialMode", presentation_pointer);
        const auto* layout_value =
            decoder.member(*presentation_value, "layout", presentation_pointer);
        const auto* title_value =
            decoder.member(*presentation_value, "title", presentation_pointer);
        std::optional<AssetId> background;
        bool background_ok = background_value != nullptr;
        if (background_value && !background_value->is_null()) {
            background = decode_reference<AssetId>(
                decoder, *background_value, pointer_child(presentation_pointer, "background"),
                "asset");
            background_ok = background.has_value();
        }
        auto mode =
            mode_value
                ? decoder.enumeration<InitialMapMode>(
                      *mode_value, pointer_child(presentation_pointer, "initialMode"),
                      {{"minimap", InitialMapMode::Minimap}, {"full-map", InitialMapMode::FullMap}})
                : std::nullopt;
        std::optional<LayoutId> layout;
        bool layout_ok = layout_value != nullptr;
        if (layout_value && !layout_value->is_null()) {
            layout = decode_reference<LayoutId>(
                decoder, *layout_value, pointer_child(presentation_pointer, "layout"), "layout");
            layout_ok = layout.has_value();
        }
        std::optional<TextContent> title;
        bool title_ok = title_value != nullptr;
        if (title_value && !title_value->is_null()) {
            title =
                decode_text(decoder, *title_value, pointer_child(presentation_pointer, "title"));
            title_ok = title.has_value();
        }
        if (background_ok && mode && layout_ok && title_ok)
            presentation =
                MapPresentation{std::move(background), *mode, std::move(layout), std::move(title)};
    }
    if (locations)
        decoder.duplicate_ids(
            *locations, pointer_child(pointer, "locations"),
            [](const MapLocation& location) -> const MapLocationId& { return location.id; });
    if (connections)
        decoder.duplicate_ids(*connections, pointer_child(pointer, "connections"),
                              [](const MapConnection& connection) -> const MapConnectionId& {
                                  return connection.id;
                              });
    if (!identity || !connections || !locations || !presentation)
        return std::nullopt;
    return MapDefinition{std::move(*identity), std::move(*connections), std::move(*locations),
                         std::move(*presentation)};
}

} // namespace noveltea::core::compiled::wire::detail
