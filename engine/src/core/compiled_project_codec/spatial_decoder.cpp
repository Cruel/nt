#include "../audio_loop_codec.hpp"
#include "../material_parameter_lut_json.hpp"
#include "internal.hpp"

#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>
#include <limits>
#include <charconv>
#include <cmath>
#include <memory>
#include <set>
#include <string_view>

namespace noveltea::core::compiled::wire::detail {
namespace {
using Json = jsoncons::json;

const Json* field(const Json& value, std::string_view key)
{
    return json_access::member(value, key);
}

float number(Decoder& decoder, const Json& value, const std::string& path)
{
    const auto parsed = decoder.finite_number(value, path);
    if (!parsed)
        return 0;
    if (std::abs(*parsed) > std::numeric_limits<float>::max()) {
        decoder.error(k_code_number, "Number is outside the spatial float range.", path);
        return 0;
    }
    return static_cast<float>(*parsed);
}

float number_field(Decoder& decoder, const Json& value, const std::string& path,
                   std::string_view key, float fallback)
{
    const auto* item = field(value, key);
    return item ? number(decoder, *item, pointer_child(path, key)) : fallback;
}

bool boolean_field(Decoder& decoder, const Json& value, const std::string& path,
                   std::string_view key, bool fallback)
{
    const auto* item = field(value, key);
    return item ? decoder.boolean(*item, pointer_child(path, key)).value_or(fallback) : fallback;
}

Vec2 vector2(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!value.is_array() || value.size() != 2) {
        decoder.error(k_code_type, "Expected two spatial coordinates.", path);
        return {};
    }
    const auto* x_val = json_access::element(value, 0);
    const auto* y_val = json_access::element(value, 1);
    return {x_val ? number(decoder, *x_val, pointer_index(path, 0)) : 0.0f,
            y_val ? number(decoder, *y_val, pointer_index(path, 1)) : 0.0f};
}

Vec3 vector3(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!value.is_array() || value.size() != 3) {
        decoder.error(k_code_type, "Expected three spatial coordinates.", path);
        return {};
    }
    const auto* x_val = json_access::element(value, 0);
    const auto* y_val = json_access::element(value, 1);
    const auto* z_val = json_access::element(value, 2);
    return {x_val ? number(decoder, *x_val, pointer_index(path, 0)) : 0.0f,
            y_val ? number(decoder, *y_val, pointer_index(path, 1)) : 0.0f,
            z_val ? number(decoder, *z_val, pointer_index(path, 2)) : 0.0f};
}

Rect rectangle(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!decoder.object(value, path, {"x", "y", "width", "height"}))
        return {};
    auto component = [&](std::string_view key) {
        const auto* item = decoder.member(value, key, path);
        return item ? number(decoder, *item, pointer_child(path, key)) : 0.0f;
    };
    return {component("x"), component("y"), component("width"), component("height")};
}

std::optional<Color> visual_color(Decoder& decoder, const Json& value, const std::string& path)
{
    const auto text = decoder.string(value, path);
    if (!text)
        return std::nullopt;
    auto result = parse_light_color(*text);
    if (!result)
        decoder.error(k_code_type, "Expected a hexadecimal RGB or RGBA color.", path);
    return result;
}

std::optional<Light> decode_light(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a Light object.", path);
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", path);
    if (!kind_value)
        return std::nullopt;
    const auto kind = decoder.enumeration<LightKind>(*kind_value, pointer_child(path, "kind"),
                                                     {{"hemisphere", LightKind::Hemisphere},
                                                      {"directional", LightKind::Directional},
                                                      {"point", LightKind::Point},
                                                      {"spot", LightKind::Spot}});
    if (!kind)
        return std::nullopt;
    bool shape = false;
    switch (*kind) {
    case LightKind::Hemisphere:
        shape = decoder.object(value, path,
                               {"kind", "enabled", "intensity", "skyColor", "groundColor"});
        break;
    case LightKind::Directional:
        shape = decoder.object(value, path,
                               {"kind", "enabled", "intensity", "color", "castShadows",
                                "shadowExtent", "shadowNear", "shadowFar", "shadowResolution",
                                "shadowBias", "shadowNormalBias"});
        break;
    case LightKind::Point:
        shape = decoder.object(value, path, {"kind", "enabled", "intensity", "color", "range"});
        break;
    case LightKind::Spot:
        shape =
            decoder.object(value, path,
                           {"kind", "enabled", "intensity", "color", "range", "innerConeAngleDeg",
                            "outerConeAngleDeg", "castShadows", "shadowNear", "shadowResolution",
                            "shadowBias", "shadowNormalBias"});
        break;
    }
    if (!shape)
        return std::nullopt;
    Light light{*kind};
    light.enabled = boolean_field(decoder, value, path, "enabled", true);
    const auto color_key = *kind == LightKind::Hemisphere ? "skyColor" : "color";
    if (const auto* color = field(value, color_key))
        light.color =
            visual_color(decoder, *color, pointer_child(path, color_key)).value_or(Color{});
    if (const auto* ground = field(value, "groundColor"))
        light.ground_color = visual_color(decoder, *ground, pointer_child(path, "groundColor"));
    light.intensity = number_field(decoder, value, path, "intensity", 1);
    light.range = number_field(decoder, value, path, "range", 10);
    light.inner_cone_angle_deg = number_field(decoder, value, path, "innerConeAngleDeg", 0);
    light.outer_cone_angle_deg = number_field(decoder, value, path, "outerConeAngleDeg", 45);
    light.cast_shadows = boolean_field(decoder, value, path, "castShadows", false);
    light.shadow_extent = number_field(decoder, value, path, "shadowExtent", 10);
    light.shadow_near = number_field(decoder, value, path, "shadowNear", .1f);
    light.shadow_far = number_field(decoder, value, path, "shadowFar", 40);
    light.shadow_bias = number_field(decoder, value, path, "shadowBias", .001f);
    light.shadow_normal_bias = number_field(decoder, value, path, "shadowNormalBias", .02f);
    if (const auto* resolution = field(value, "shadowResolution"))
        light.shadow_resolution = decoder
                                      .unsigned_integer<std::uint32_t>(
                                          *resolution, pointer_child(path, "shadowResolution"))
                                      .value_or(0);
    if (!valid_light(light)) {
        decoder.error(k_code_variant, "Invalid Light bounds or shadow parameters.", path);
        return std::nullopt;
    }
    return light;
}

template<class Id>
std::optional<Id> reference_field(Decoder& decoder, const Json& value, const std::string& path,
                                  std::string_view key, std::string_view kind,
                                  bool required = false)
{
    const auto* item = required ? decoder.member(value, key, path) : field(value, key);
    return item ? decode_reference<Id>(decoder, *item, pointer_child(path, key), kind)
                : std::nullopt;
}
std::optional<PointerBrush> decode_pointer_brush(Decoder& decoder, const Json& value,
                                                 const std::string& path)
{
    if (!decoder.object(value, path, {"interactionBounds", "radius", "strength"}))
        return std::nullopt;
    PointerBrush brush;
    if (const auto* bounds = field(value, "interactionBounds"))
        brush.interaction_bounds =
            rectangle(decoder, *bounds, pointer_child(path, "interactionBounds"));
    brush.radius = number_field(decoder, value, path, "radius", brush.radius);
    brush.strength = number_field(decoder, value, path, "strength", brush.strength);
    if (!valid_pointer_brush(brush)) {
        decoder.error(k_code_variant, "Invalid pointer brush bounds, radius or strength.", path);
        return std::nullopt;
    }
    return brush;
}

std::optional<SimulationAttachment> decode_simulation(Decoder& decoder, const Json& value,
                                                      const std::string& path)
{
    if (!decoder.object(value, path,
                        {"material", "resolution", "attachmentCount", "fixedFps", "maxSubsteps",
                         "seed", "prewarmSteps", "pausePolicy", "timeScale", "pointerBrush"}))
        return std::nullopt;
    const auto* material_value = decoder.member(value, "material", path);
    const auto* resolution = decoder.member(value, "resolution", path);
    const auto resolution_path = pointer_child(path, "resolution");
    auto material = material_value
                        ? decode_material_application(decoder, *material_value,
                                                      pointer_child(path, "material"), true)
                        : std::nullopt;
    if (!material || !resolution ||
        !decoder.object(*resolution, resolution_path, {"width", "height"}))
        return std::nullopt;
    SimulationAttachment result{std::move(*material)};
    bool valid = decoder.member(*resolution, "width", resolution_path) &&
                 decoder.member(*resolution, "height", resolution_path);
    const auto integer = [&]<class T>(const Json& owner, const std::string& owner_path,
                                      const char* key, T& target) {
        if (const auto* item = field(owner, key)) {
            const auto number = decoder.unsigned_integer<T>(*item, pointer_child(owner_path, key));
            valid = valid && number;
            target = number.value_or(target);
        }
    };
    integer(*resolution, resolution_path, "width", result.width);
    integer(*resolution, resolution_path, "height", result.height);
    integer(value, path, "attachmentCount", result.attachment_count);
    integer(value, path, "fixedFps", result.fixed_fps);
    integer(value, path, "maxSubsteps", result.max_substeps);
    integer(value, path, "seed", result.seed);
    integer(value, path, "prewarmSteps", result.prewarm_steps);
    if (const auto* item = field(value, "pausePolicy")) {
        const auto policy = decoder.enumeration<LayoutClockDomain>(
            *item, pointer_child(path, "pausePolicy"),
            {{"gameplay", LayoutClockDomain::Gameplay},
             {"unscaled", LayoutClockDomain::UnscaledPresentation}});
        if (!policy)
            return std::nullopt;
        result.pause_policy = *policy;
    }
    result.time_scale = number_field(decoder, value, path, "timeScale", 1);
    if (const auto* brush = field(value, "pointerBrush"))
        if (!(result.pointer_brush =
                  decode_pointer_brush(decoder, *brush, pointer_child(path, "pointerBrush"))))
            return std::nullopt;
    if (!valid)
        return std::nullopt;
    if (!valid_simulation(result)) {
        decoder.error(k_code_variant, "Simulation Surface has a value outside its range.", path);
        return std::nullopt;
    }
    return result;
}

std::optional<ParticleEmitter> decode_particle_emitter(Decoder& decoder, const Json& value,
                                                       const std::string& path)
{
    if (!decoder.object(value, path,
                        {"processMaterial", "drawMaterial", "maxParticles", "emitting", "oneShot",
                         "burstCount", "rate", "rateScale", "speedScale", "localSpace", "fixedFps",
                         "maxSubsteps", "seed", "prewarmSteps", "pausePolicy", "pointerBrush"}))
        return std::nullopt;
    const auto material = [&](std::string_view key) -> std::optional<MaterialApplication> {
        const auto* item = decoder.member(value, key, path);
        return item ? decode_material_application(decoder, *item, pointer_child(path, key), true)
                    : std::nullopt;
    };
    auto process = material("processMaterial");
    auto draw = material("drawMaterial");
    if (!process || !draw)
        return std::nullopt;
    ParticleEmitter result{std::move(*process), std::move(*draw)};
    bool valid = true;
    const auto integer = [&]<class T>(const char* key, T& target) {
        if (const auto* item = field(value, key)) {
            const auto number = decoder.unsigned_integer<T>(*item, pointer_child(path, key));
            valid = valid && number;
            target = number.value_or(target);
        }
    };
    const auto boolean = [&](const char* key, bool& target) {
        if (const auto* item = field(value, key)) {
            const auto flag = decoder.boolean(*item, pointer_child(path, key));
            valid = valid && flag;
            target = flag.value_or(target);
        }
    };
    integer("maxParticles", result.max_particles);
    if (field(value, "burstCount"))
        integer("burstCount", result.burst_count.emplace());
    integer("fixedFps", result.fixed_fps);
    integer("maxSubsteps", result.max_substeps);
    integer("seed", result.seed);
    integer("prewarmSteps", result.prewarm_steps);
    boolean("emitting", result.emitting);
    boolean("oneShot", result.one_shot);
    boolean("localSpace", result.local_space);
    result.rate = number_field(decoder, value, path, "rate", result.rate);
    result.rate_scale = number_field(decoder, value, path, "rateScale", result.rate_scale);
    result.speed_scale = number_field(decoder, value, path, "speedScale", result.speed_scale);
    if (const auto* item = field(value, "pausePolicy")) {
        const auto policy = decoder.enumeration<LayoutClockDomain>(
            *item, pointer_child(path, "pausePolicy"),
            {{"gameplay", LayoutClockDomain::Gameplay},
             {"unscaled", LayoutClockDomain::UnscaledPresentation}});
        if (!policy)
            return std::nullopt;
        result.pause_policy = *policy;
    }
    if (const auto* brush = field(value, "pointerBrush"))
        if (!(result.pointer_brush =
                  decode_pointer_brush(decoder, *brush, pointer_child(path, "pointerBrush"))))
            return std::nullopt;
    if (!valid)
        return std::nullopt;
    if (!valid_particle_emitter(result)) {
        decoder.error(k_code_variant, "Particle Emitter has a value outside its range.", path);
        return std::nullopt;
    }
    return result;
}

std::optional<Collider> decode_collider(Decoder& decoder, const Json& value,
                                        const std::string& path)
{
    if (!decoder.object(value, path, {"id", "shape", "role", "layers", "enabled", "tag"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", path);
    const auto id =
        id_value ? decoder.id<ColliderId>(*id_value, pointer_child(path, "id")) : std::nullopt;
    const auto* shape_value = decoder.member(value, "shape", path);
    if (!id || !shape_value)
        return std::nullopt;
    const auto sp = pointer_child(path, "shape");
    if (!shape_value->is_object()) {
        decoder.error(k_code_type, "Expected a Collider shape object.", sp);
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(*shape_value, "kind", sp);
    const auto kind =
        kind_value
            ? decoder.enumeration<ColliderShapeKind>(*kind_value, pointer_child(sp, "kind"),
                                                     {{"rectangle", ColliderShapeKind::Rectangle},
                                                      {"circle", ColliderShapeKind::Circle},
                                                      {"capsule", ColliderShapeKind::Capsule},
                                                      {"polygon", ColliderShapeKind::Polygon},
                                                      {"box", ColliderShapeKind::Box},
                                                      {"sphere", ColliderShapeKind::Sphere},
                                                      {"cylinder", ColliderShapeKind::Cylinder}})
            : std::nullopt;
    if (!kind)
        return std::nullopt;
    Collider result{*id, {}};
    auto& shape = result.shape;
    shape.kind = *kind;
    const auto required = [&](std::string_view key) {
        const auto* item = decoder.member(*shape_value, key, sp);
        return item ? number(decoder, *item, pointer_child(sp, key)) : 0.f;
    };
    bool known = false;
    switch (*kind) {
    case ColliderShapeKind::Rectangle:
    case ColliderShapeKind::Box:
        known = decoder.object(*shape_value, sp, {"kind", "center", "size"});
        if (const auto* size = decoder.member(*shape_value, "size", sp)) {
            if (*kind == ColliderShapeKind::Box)
                shape.size = vector3(decoder, *size, pointer_child(sp, "size"));
            else {
                const auto planar = vector2(decoder, *size, pointer_child(sp, "size"));
                shape.size = {planar.x, planar.y, 0};
            }
        }
        break;
    case ColliderShapeKind::Circle:
    case ColliderShapeKind::Sphere:
        known = decoder.object(*shape_value, sp, {"kind", "center", "radius"});
        shape.radius = required("radius");
        break;
    case ColliderShapeKind::Capsule:
    case ColliderShapeKind::Cylinder:
        known = decoder.object(*shape_value, sp, {"kind", "center", "radius", "height"});
        shape.radius = required("radius");
        shape.height = required("height");
        break;
    case ColliderShapeKind::Polygon: {
        known = decoder.object(*shape_value, sp, {"kind", "points", "yMin", "yMax"});
        const auto pp = pointer_child(sp, "points");
        const auto* points = decoder.member(*shape_value, "points", sp);
        if (!points)
            return std::nullopt;
        if (!points->is_array() || points->size() > max_collider_polygon_vertices) {
            decoder.error(k_code_type, "Expected 3 to 128 Collider polygon points.", pp);
            return std::nullopt;
        }
        for (std::size_t i = 0; i < points->size(); ++i)
            if (const auto* point = json_access::element(*points, i))
                shape.points.push_back(vector2(decoder, *point, pointer_index(pp, i)));
        if (const auto* item = field(*shape_value, "yMin"))
            shape.y_min = number(decoder, *item, pointer_child(sp, "yMin"));
        if (const auto* item = field(*shape_value, "yMax"))
            shape.y_max = number(decoder, *item, pointer_child(sp, "yMax"));
        break;
    }
    }
    if (!known)
        return std::nullopt;
    if (const auto* item = field(*shape_value, "center")) {
        const auto cp = pointer_child(sp, "center");
        if (*kind == ColliderShapeKind::Rectangle || *kind == ColliderShapeKind::Circle) {
            const auto center = vector2(decoder, *item, cp);
            shape.center = {center.x, center.y, 0};
        } else
            shape.center = vector3(decoder, *item, cp);
    }
    if (const auto* item = field(value, "role")) {
        const auto role =
            decoder.enumeration<ColliderRole>(*item, pointer_child(path, "role"),
                                              {{"solid", ColliderRole::Solid},
                                               {"trigger", ColliderRole::Trigger},
                                               {"containment", ColliderRole::Containment}});
        if (!role)
            return std::nullopt;
        result.role = *role;
    }
    if (const auto* item = field(value, "layers")) {
        const auto layers =
            decoder.unsigned_integer<std::uint32_t>(*item, pointer_child(path, "layers"));
        if (!layers)
            return std::nullopt;
        result.layers = *layers;
    }
    result.enabled = boolean_field(decoder, value, path, "enabled", true);
    if (const auto* item = field(value, "tag"))
        result.tag = decoder.string(*item, pointer_child(path, "tag"), true);
    return result;
}

std::optional<AudioSource> decode_audio_source(Decoder& decoder, const Json& value,
                                               const std::string& path)
{
    if (!decoder.object(value, path,
                        {"asset", "playback", "purpose", "playing", "gain", "pitch", "pitchJitter",
                         "minIntervalMs", "maxIntervalMs", "loopRange", "pausePolicy", "mode",
                         "attenuation", "cone"}))
        return std::nullopt;
    auto asset = reference_field<AssetId>(decoder, value, path, "asset", "asset", true);
    const auto* playback_value = decoder.member(value, "playback", path);
    const auto playback = playback_value ? decoder.enumeration<AudioSourcePlayback>(
                                               *playback_value, pointer_child(path, "playback"),
                                               {{"loop", AudioSourcePlayback::Loop},
                                                {"one-shot", AudioSourcePlayback::OneShot},
                                                {"interval", AudioSourcePlayback::Interval}})
                                         : std::nullopt;
    if (!asset || !playback)
        return std::nullopt;
    const bool loop = *playback == AudioSourcePlayback::Loop;
    const bool interval = *playback == AudioSourcePlayback::Interval;
    for (const auto& [key, allowed] : {std::pair{"playing", loop || interval},
                                       {"loopRange", loop},
                                       {"pitchJitter", !loop},
                                       {"minIntervalMs", interval},
                                       {"maxIntervalMs", interval}})
        if (!allowed && field(value, key)) {
            decoder.error(k_code_variant, "The playback mode does not take this field.",
                          pointer_child(path, key));
            return std::nullopt;
        }
    AudioSource source{std::move(*asset), *playback, default_audio_source_purpose(*playback)};
    source.pitch_jitter = number_field(decoder, value, path, "pitchJitter", 0);
    if (interval)
        for (const auto& [key, target] : {std::pair{"minIntervalMs", &source.min_interval_ms},
                                          {"maxIntervalMs", &source.max_interval_ms}}) {
            const auto* item = decoder.member(value, key, path);
            const auto delay =
                item ? decoder.unsigned_integer<std::uint32_t>(*item, pointer_child(path, key))
                     : std::nullopt;
            if (!delay || *delay > max_audio_interval_ms)
                // Zero is outside the valid range, so the check below rejects it.
                continue;
            *target = *delay;
        }
    if (const auto* item = field(value, "purpose")) {
        const auto purpose = decoder.enumeration<compiled::AudioPurpose>(
            *item, pointer_child(path, "purpose"),
            {{"ambience", compiled::AudioPurpose::Ambience},
             {"sound-effect", compiled::AudioPurpose::SoundEffect}});
        if (!purpose)
            return std::nullopt;
        source.purpose = *purpose;
    }
    if (const auto* item = field(value, "pausePolicy")) {
        const auto policy = decoder.enumeration<compiled::AudioPausePolicy>(
            *item, pointer_child(path, "pausePolicy"),
            {{"gameplay", compiled::AudioPausePolicy::Gameplay},
             {"unscaled", compiled::AudioPausePolicy::Unscaled}});
        if (!policy)
            return std::nullopt;
        source.pause_policy = *policy;
    }
    source.playing = boolean_field(decoder, value, path, "playing", true);
    source.gain = number_field(decoder, value, path, "gain", 1);
    source.pitch = number_field(decoder, value, path, "pitch", 1);
    if (const auto* item = field(value, "loopRange")) {
        const auto range = decode_audio_loop_override(
            decoder, *item, pointer_child(path, "loopRange"), k_code_variant, false);
        if (!range)
            return std::nullopt;
        source.loop_range = *range;
    }
    std::optional<AcousticMode> mode;
    if (!decode_acoustic_settings(decoder, value, path, mode, source.attenuation, source.cone))
        return std::nullopt;
    source.mode = mode.value_or(AcousticMode::Spatial);
    if (!valid_audio_source(source)) {
        decoder.error(k_code_variant, "Invalid Audio Source playback or acoustic settings.", path);
        return std::nullopt;
    }
    return source;
}
std::optional<StageSurfaceSource> surface_source(Decoder& decoder, const Json& value,
                                                 const std::string& path);

template<class Target>
void enum_field(Decoder& decoder, const Json& value, const std::string& path, const char* key,
                const auto& names, Target& target)
{
    const auto* item = field(value, key);
    if (!item)
        return;
    const auto name = decoder.string(*item, pointer_child(path, key), true);
    const auto found = name ? std::ranges::find(names, *name) : names.end();
    if (found != names.end())
        target = static_cast<Target>(found - names.begin());
    else if (name)
        decoder.error(k_code_enum, "Unknown option.", pointer_child(path, key));
}
void pair_field(Decoder& decoder, const Json& value, const std::string& path, const char* key,
                Vec2& target)
{
    const auto* item = field(value, key);
    if (!item)
        return;
    const auto p = pointer_child(path, key);
    if (!item->is_array() || item->size() != 2)
        decoder.error(k_code_type, "Expected two numbers.", p);
    else
        target = {number(decoder, item->at(0), pointer_index(p, 0)),
                  number(decoder, item->at(1), pointer_index(p, 1))};
}
void optional_number(Decoder& decoder, const Json& value, const std::string& path, const char* key,
                     float& target)
{
    if (const auto* item = field(value, key))
        target = number(decoder, *item, pointer_child(path, key));
}
std::optional<Deformation> decode_weighted_transform(Decoder& decoder, const Json& value,
                                                     const std::string& path)
{
    if (!decoder.object(value, path, {"kind", "influence", "r", "g", "b", "a"}))
        return std::nullopt;
    const auto* influence = field(value, "influence");
    const auto p = pointer_child(path, "influence");
    if (!influence) {
        decoder.error(k_code_missing, "A weighted transform requires an influence image.", p);
        return std::nullopt;
    }
    // The four slots own the channels, so none is selected here.
    if (!decoder.object(*influence, p, {"image"}))
        return std::nullopt;
    auto image = reference_field<AssetId>(decoder, *influence, p, "image", "asset", true);
    if (!image)
        return std::nullopt;
    WeightedTransformDeformation behavior;
    for (std::size_t i = 0; i < behavior.slots.size(); ++i) {
        const std::string key(stage_node_registry::parameter_influences[i]);
        const auto* item = field(value, key.c_str());
        if (!item)
            continue;
        const auto slot_path = pointer_child(path, key);
        if (!decoder.object(*item, slot_path, {"pivot", "translation", "scale", "rotation"}))
            return std::nullopt;
        auto& slot = behavior.slots[i].emplace();
        pair_field(decoder, *item, slot_path, "pivot", slot.pivot);
        pair_field(decoder, *item, slot_path, "translation", slot.translation);
        pair_field(decoder, *item, slot_path, "scale", slot.scale);
        optional_number(decoder, *item, slot_path, "rotation", slot.rotation);
    }
    return Deformation{.behavior = std::move(behavior),
                       .influence = DeformationInfluence{.image = std::move(*image)}};
}
std::optional<Deformation> decode_displacement_map(Decoder& decoder, const Json& value,
                                                   const std::string& path)
{
    if (!decoder.object(value, path,
                        {"kind", "influence", "channels", "alphaInfluence", "amplitude", "depth",
                         "uvOffset", "uvScale", "uvRotation"}))
        return std::nullopt;
    const auto* influence = field(value, "influence");
    const auto p = pointer_child(path, "influence");
    if (!influence) {
        decoder.error(k_code_missing, "A displacement map requires an influence image.", p);
        return std::nullopt;
    }
    if (!decoder.object(*influence, p, {"image"}))
        return std::nullopt;
    auto image = reference_field<AssetId>(decoder, *influence, p, "image", "asset", true);
    if (!image)
        return std::nullopt;
    DisplacementMapDeformation map;
    if (const auto* channels = field(value, "channels")) {
        const auto channels_path = pointer_child(path, "channels");
        if (!channels->is_array() || channels->size() != map.channels.size()) {
            decoder.error(k_code_type, "Expected one color channel each for x, y and z.",
                          channels_path);
            return std::nullopt;
        }
        for (std::size_t i = 0; i < map.channels.size(); ++i) {
            const auto channel_path = pointer_index(channels_path, i);
            const auto name = decoder.string(channels->at(i), channel_path, true);
            if (!name)
                return std::nullopt;
            const auto& names = stage_node_registry::displacement_channel;
            const auto found = std::ranges::find(names, *name);
            if (found == names.end()) {
                decoder.error(k_code_enum, "Unknown option.", channel_path);
                return std::nullopt;
            }
            map.channels[i] = static_cast<std::uint8_t>(found - names.begin());
        }
    }
    if (const auto* alpha = field(value, "alphaInfluence"))
        map.alpha_influence =
            decoder.boolean(*alpha, pointer_child(path, "alphaInfluence")).value_or(false);
    pair_field(decoder, value, path, "amplitude", map.amplitude);
    optional_number(decoder, value, path, "depth", map.depth);
    pair_field(decoder, value, path, "uvOffset", map.uv_offset);
    pair_field(decoder, value, path, "uvScale", map.uv_scale);
    optional_number(decoder, value, path, "uvRotation", map.uv_rotation);
    return Deformation{.behavior = map,
                       .influence = DeformationInfluence{.image = std::move(*image)}};
}
std::optional<Deformation> decode_deformation(Decoder& decoder, const Json& value,
                                              const std::string& path)
{
    if (value.is_object() && !field(value, "kind")) {
        decoder.error(k_code_missing, "Deformation requires a kind.", pointer_child(path, "kind"));
        return std::nullopt;
    }
    auto kind = stage_node_registry::default_deformation_behavior;
    enum_field(decoder, value, path, "kind", stage_node_registry::deformation_behavior, kind);
    if (kind == stage_node_registry::DeformationBehavior::weightedTransform)
        return decode_weighted_transform(decoder, value, path);
    if (kind == stage_node_registry::DeformationBehavior::displacementMap)
        return decode_displacement_map(decoder, value, path);
    Deformation result;
    switch (kind) {
    case stage_node_registry::DeformationBehavior::bend: {
        if (!decoder.object(value, path,
                            {"kind", "axis", "pivot", "angle", "falloff", "tilt", "influence"}))
            return std::nullopt;
        auto& bend = result.behavior.emplace<BendDeformation>();
        pair_field(decoder, value, path, "axis", bend.axis);
        pair_field(decoder, value, path, "pivot", bend.pivot);
        optional_number(decoder, value, path, "angle", bend.angle);
        optional_number(decoder, value, path, "falloff", bend.falloff);
        optional_number(decoder, value, path, "tilt", bend.tilt);
        break;
    }
    case stage_node_registry::DeformationBehavior::wave: {
        if (!decoder.object(value, path,
                            {"kind", "direction", "amplitude", "wavelength", "speed", "phase",
                             "tilt", "clock", "influence"}))
            return std::nullopt;
        auto& wave = result.behavior.emplace<WaveDeformation>();
        pair_field(decoder, value, path, "direction", wave.direction);
        optional_number(decoder, value, path, "amplitude", wave.amplitude);
        optional_number(decoder, value, path, "wavelength", wave.wavelength);
        optional_number(decoder, value, path, "speed", wave.speed);
        optional_number(decoder, value, path, "phase", wave.phase);
        optional_number(decoder, value, path, "tilt", wave.tilt);
        break;
    }
    case stage_node_registry::DeformationBehavior::expand: {
        if (!decoder.object(value, path, {"kind", "pivot", "scale", "strength", "influence"}))
            return std::nullopt;
        auto& expand = result.behavior.emplace<ExpandDeformation>();
        pair_field(decoder, value, path, "pivot", expand.pivot);
        pair_field(decoder, value, path, "scale", expand.scale);
        optional_number(decoder, value, path, "strength", expand.strength);
        break;
    }
    case stage_node_registry::DeformationBehavior::interactiveRipple: {
        if (!decoder.object(value, path,
                            {"kind", "centerMode", "center", "radius", "amplitude", "wavelength",
                             "speed", "phase", "clock", "influence"}))
            return std::nullopt;
        auto& ripple = result.behavior.emplace<InteractiveRippleDeformation>();
        enum_field(decoder, value, path, "centerMode", stage_node_registry::ripple_center_mode,
                   ripple.center_mode);
        pair_field(decoder, value, path, "center", ripple.center);
        optional_number(decoder, value, path, "radius", ripple.radius);
        optional_number(decoder, value, path, "amplitude", ripple.amplitude);
        optional_number(decoder, value, path, "wavelength", ripple.wavelength);
        optional_number(decoder, value, path, "speed", ripple.speed);
        optional_number(decoder, value, path, "phase", ripple.phase);
        break;
    }
    default: {
        if (!decoder.object(value, path,
                            {"kind", "direction", "amplitude", "frequency", "phase", "anchor",
                             "tilt", "clock", "influence"}))
            return std::nullopt;
        auto& sway = result.behavior.emplace<SwayDeformation>();
        pair_field(decoder, value, path, "direction", sway.direction);
        optional_number(decoder, value, path, "amplitude", sway.amplitude);
        optional_number(decoder, value, path, "frequency", sway.frequency);
        optional_number(decoder, value, path, "phase", sway.phase);
        optional_number(decoder, value, path, "tilt", sway.tilt);
        pair_field(decoder, value, path, "anchor", sway.anchor);
        break;
    }
    }
    if (const auto* clock = field(value, "clock"))
        if (const auto decoded = decoder.enumeration<LayoutClockDomain>(
                *clock, pointer_child(path, "clock"),
                {{"gameplay", LayoutClockDomain::Gameplay},
                 {"unscaled", LayoutClockDomain::UnscaledPresentation}}))
            result.clock = *decoded;
    if (const auto* influence = field(value, "influence")) {
        const auto p = pointer_child(path, "influence");
        if (!decoder.object(*influence, p, {"image", "channel"}))
            return std::nullopt;
        auto image = reference_field<AssetId>(decoder, *influence, p, "image", "asset", true);
        if (!image)
            return std::nullopt;
        DeformationInfluence weights{.image = std::move(*image)};
        enum_field(decoder, *influence, p, "channel", stage_node_registry::influence_channel,
                   weights.channel);
        result.influence = std::move(weights);
    }
    return result;
}
std::optional<Emission> decode_emission(Decoder& decoder, const Json& value,
                                        const std::string& path)
{
    if (!decoder.object(value, path, {"tint", "strength", "mask"}))
        return std::nullopt;
    Emission result;
    if (const auto* tint = field(value, "tint"))
        result.tint = visual_color(decoder, *tint, pointer_child(path, "tint")).value_or(Color{});
    optional_number(decoder, value, path, "strength", result.strength);
    if (const auto* mask = field(value, "mask")) {
        const auto p = pointer_child(path, "mask");
        if (!decoder.object(*mask, p, {"image", "channel"}))
            return std::nullopt;
        auto image = reference_field<AssetId>(decoder, *mask, p, "image", "asset", true);
        if (!image)
            return std::nullopt;
        auto& target = result.mask.emplace(std::move(*image));
        enum_field(decoder, *mask, p, "channel", stage_node_registry::visual_mask_channel,
                   target.channel);
    }
    return result;
}

std::optional<VisualMask> decode_visual_mask(Decoder& decoder, const Json& value,
                                             const std::string& path)
{
    if (!decoder.object(value, path,
                        {"image", "output", "channel", "coordinates", "offset", "scale", "rotation",
                         "invert", "coverage", "cutoff", "feather"}))
        return std::nullopt;
    std::optional<std::variant<AssetId, StageSurfaceSource>> source;
    if (const auto* output = field(value, "output")) {
        if (field(value, "image")) {
            decoder.error(k_code_variant, "A Visual Mask uses either an image or an output.", path);
            return std::nullopt;
        }
        auto surface = surface_source(decoder, *output, pointer_child(path, "output"));
        if (!surface)
            return std::nullopt;
        source = std::move(*surface);
    } else {
        auto image = reference_field<AssetId>(decoder, value, path, "image", "asset", true);
        if (!image)
            return std::nullopt;
        source = std::move(*image);
    }
    VisualMask mask{.source = std::move(*source)};
    const auto choice = [&](const char* key, const auto& names, auto& target) {
        enum_field(decoder, value, path, key, names, target);
    };
    choice("channel", stage_node_registry::visual_mask_channel, mask.channel);
    choice("coordinates", stage_node_registry::visual_mask_coordinates, mask.coordinates);
    choice("coverage", stage_node_registry::visual_mask_coverage, mask.coverage);
    pair_field(decoder, value, path, "offset", mask.offset);
    pair_field(decoder, value, path, "scale", mask.scale);
    optional_number(decoder, value, path, "rotation", mask.rotation);
    optional_number(decoder, value, path, "cutoff", mask.cutoff);
    optional_number(decoder, value, path, "feather", mask.feather);
    if (const auto* invert = field(value, "invert"))
        mask.invert = decoder.boolean(*invert, pointer_child(path, "invert")).value_or(false);
    return mask;
}

std::optional<StageNodeAddress> stage_address(Decoder& decoder, const Json& value,
                                              const std::string& path);

std::optional<ModelGazeIntent> model_gaze(Decoder& decoder, const Json& value,
                                          const std::string& path, bool allow_damping)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected Model gaze target.", path);
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", path);
    const auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(path, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    ModelGazeIntent result;
    if (*kind == "none" || *kind == "activeCamera") {
        decoder.object(
            value, path,
            {"kind", "smoothMs", "headWeight", "neckWeight", "chestWeight", "eyeOffsetDeg"});
        if (*kind == "activeCamera")
            result.target = ModelGazeActiveCamera{};
    } else if (*kind == "worldPoint") {
        decoder.object(value, path,
                       {"kind", "position", "smoothMs", "headWeight", "neckWeight", "chestWeight",
                        "eyeOffsetDeg"});
        const auto* position = decoder.member(value, "position", path);
        if (!position)
            return std::nullopt;
        result.target =
            ModelWorldPointTarget{vector3(decoder, *position, pointer_child(path, "position"))};
    } else if (*kind == "stageNode" || *kind == "anchor") {
        std::optional<Vec3> offset;
        if (const auto* item = field(value, "offset"))
            offset = vector3(decoder, *item, pointer_child(path, "offset"));
        if (*kind == "stageNode") {
            decoder.object(value, path,
                           {"kind", "address", "offset", "smoothMs", "headWeight", "neckWeight",
                            "chestWeight", "eyeOffsetDeg"});
            const auto* item = decoder.member(value, "address", path);
            const auto address =
                item ? stage_address(decoder, *item, pointer_child(path, "address")) : std::nullopt;
            if (!address)
                return std::nullopt;
            result.target = ModelStageNodeTarget{*address, offset};
        } else {
            decoder.object(value, path,
                           {"kind", "anchor", "offset", "smoothMs", "headWeight", "neckWeight",
                            "chestWeight", "eyeOffsetDeg"});
            const auto* item = decoder.member(value, "anchor", path);
            const auto anchor = item
                                    ? decoder.id<RoomAnchorId>(*item, pointer_child(path, "anchor"))
                                    : std::nullopt;
            if (!anchor)
                return std::nullopt;
            result.target = ModelAnchorTarget{*anchor, offset};
        }
    } else {
        decoder.error(k_code_variant, "Invalid authoritative Model gaze target.", path);
        return std::nullopt;
    }
    if (const auto* damping = field(value, "smoothMs")) {
        if (!allow_damping)
            decoder.error(k_code_type, "Damping belongs to the Model IK intent.", path);
        else
            result.smooth_ms =
                decoder.unsigned_integer<std::uint32_t>(*damping, pointer_child(path, "smoothMs"));
    }
    const auto read_weight = [&](const char* name, std::optional<float>& dest) {
        if (const auto* raw = field(value, name)) {
            if (!allow_damping) {
                decoder.error(k_code_type, "Gaze weights belong to gaze intents, not IK targets.",
                              pointer_child(path, name));
                return;
            }
            const auto parsed = decoder.finite_number(*raw, pointer_child(path, name));
            if (!parsed)
                return;
            if (*parsed < 0.0 || *parsed > 1.0)
                decoder.error(k_code_number, "Gaze weight must be in [0, 1].",
                              pointer_child(path, name));
            else
                dest = static_cast<float>(*parsed);
        }
    };
    read_weight("headWeight", result.head_weight);
    read_weight("neckWeight", result.neck_weight);
    read_weight("chestWeight", result.chest_weight);
    if (const auto* offset_value = field(value, "eyeOffsetDeg")) {
        const auto offset_path = pointer_child(path, "eyeOffsetDeg");
        if (!allow_damping) {
            decoder.error(k_code_type, "Eye offset belongs to gaze intents, not IK targets.",
                          offset_path);
        } else if (decoder.object(*offset_value, offset_path, {"yaw", "pitch"})) {
            const auto read_angle = [&](const char* name) -> std::optional<float> {
                const auto* raw = decoder.member(*offset_value, name, offset_path);
                if (!raw)
                    return std::nullopt;
                const auto parsed = decoder.finite_number(*raw, pointer_child(offset_path, name));
                if (!parsed)
                    return std::nullopt;
                if (*parsed < -model_gaze_eye_offset_limit_deg ||
                    *parsed > model_gaze_eye_offset_limit_deg) {
                    decoder.error(k_code_number, "eyeOffsetDeg angles must be in [-60, 60].",
                                  pointer_child(offset_path, name));
                    return std::nullopt;
                }
                return static_cast<float>(*parsed);
            };
            const auto yaw = read_angle("yaw");
            const auto pitch = read_angle("pitch");
            if (yaw && pitch)
                result.eye_offset_deg = ModelGazeEyeOffset{*yaw, *pitch};
        }
    }
    return result;
}

std::optional<ModelIkIntent> model_ik(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!decoder.object(
            value, path,
            {"binding", "target", "poleVector", "weight", "twistAngleDeg", "soften", "smoothMs"}))
        return std::nullopt;
    const auto* binding = decoder.member(value, "binding", path);
    const auto* target = decoder.member(value, "target", path);
    if (!binding || !target)
        return std::nullopt;
    ModelIkIntent result;
    const auto bp = pointer_child(path, "binding");
    if (const auto* limb = field(*binding, "limb")) {
        decoder.object(*binding, bp, {"limb"});
        const auto parsed =
            decoder.enumeration<ModelHumanoidLimb>(*limb, pointer_child(bp, "limb"),
                                                   {{"leftArm", ModelHumanoidLimb::LeftArm},
                                                    {"rightArm", ModelHumanoidLimb::RightArm},
                                                    {"leftLeg", ModelHumanoidLimb::LeftLeg},
                                                    {"rightLeg", ModelHumanoidLimb::RightLeg}});
        if (!parsed)
            return std::nullopt;
        result.chain.binding = *parsed;
    } else {
        if (!decoder.object(*binding, bp, {"start", "mid", "end"}))
            return std::nullopt;
        const auto index = [&](const char* name) -> std::optional<std::uint32_t> {
            const auto* item = decoder.member(*binding, name, bp);
            return item ? decoder.unsigned_integer<std::uint32_t>(*item, pointer_child(bp, name))
                        : std::nullopt;
        };
        const auto start = index("start"), mid = index("mid"), end = index("end");
        if (!start || !mid || !end)
            return std::nullopt;
        result.chain.binding = ModelIkNodes{*start, *mid, *end};
    }
    const auto tp = pointer_child(path, "target");
    const auto parsed = model_gaze(decoder, *target, tp, false);
    if (!parsed)
        return std::nullopt;
    if (!std::visit(
            [&](const auto& item) {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, ModelWorldPointTarget> ||
                              std::is_same_v<T, ModelStageNodeTarget> ||
                              std::is_same_v<T, ModelAnchorTarget>) {
                    result.chain.target = item;
                    return true;
                }
                return false;
            },
            parsed->target)) {
        decoder.error(k_code_variant, "Model IK requires a spatial target.", tp);
        return std::nullopt;
    }
    if (const auto* pole = field(value, "poleVector"))
        result.chain.pole = vector3(decoder, *pole, pointer_child(path, "poleVector"));
    const auto ratio_field = [&](const char* key) {
        const auto* item = field(value, key);
        if (!item)
            return 1.f;
        const auto p = pointer_child(path, key);
        const auto parsed = decoder.finite_number(*item, p);
        if (!parsed || *parsed < 0 || *parsed > 1) {
            decoder.error(k_code_number, "Model IK ratio must be in [0, 1].", p);
            return 1.f;
        }
        return static_cast<float>(*parsed);
    };
    result.chain.weight = ratio_field("weight");
    result.chain.twist_angle_deg = number_field(decoder, value, path, "twistAngleDeg", 0);
    result.chain.soften = ratio_field("soften");
    if (const auto* damping = field(value, "smoothMs"))
        result.smooth_ms =
            decoder.unsigned_integer<std::uint32_t>(*damping, pointer_child(path, "smoothMs"));
    return result;
}

std::optional<Model> decode_model(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!decoder.object(value, path,
                        {"asset",
                         "scene",
                         "roots",
                         "rootTransformMode",
                         "nodeOverrides",
                         "textures",
                         "excludedClips",
                         "ozzClipCount",
                         "structureHash",
                         "playbackCatalog",
                         "clips",
                         "clipKeys",
                         "nodeKeys",
                         "humanoidBoneKeys",
                         "activeNodeCount",
                         "castShadows",
                         "receiveShadows",
                         "nodeVisibility",
                         "morphWeights",
                         "materialOverrides",
                         "expressionWeights",
                         "gaze",
                         "gazeBinding",
                         "ik"}))
        return std::nullopt;
    auto asset = reference_field<AssetId>(decoder, value, path, "asset", "asset", true);
    const auto* scene_value = decoder.member(value, "scene", path);
    auto scene = scene_value ? decoder.unsigned_integer<std::uint32_t>(*scene_value,
                                                                       pointer_child(path, "scene"))
                             : std::nullopt;
    if (!asset || !scene)
        return std::nullopt;
    Model result{*asset, {*scene, std::nullopt, false, {}}, {}, {}};
    result.cast_shadows = boolean_field(decoder, value, path, "castShadows", true);
    result.receive_shadows = boolean_field(decoder, value, path, "receiveShadows", true);
    result.explicit_cast_shadows = field(value, "castShadows") && result.cast_shadows;
    if (const auto* count = field(value, "activeNodeCount")) {
        auto n =
            decoder.unsigned_integer<std::uint32_t>(*count, pointer_child(path, "activeNodeCount"));
        if (!n || *n > model_limits::scene_nodes)
            decoder.error(k_code_number, "Invalid Model active node count.",
                          pointer_child(path, "activeNodeCount"));
        else
            result.active_node_count = *n;
    }
    if (const auto* count = decoder.member(value, "ozzClipCount", path))
        result.ozz_clip_count =
            decoder.unsigned_integer<std::uint32_t>(*count, pointer_child(path, "ozzClipCount"))
                .value_or(0);
    if (const auto* hash = decoder.member(value, "structureHash", path)) {
        auto text = decoder.string(*hash, pointer_child(path, "structureHash"));
        if (!text || text->size() != 64 ||
            text->find_first_not_of("0123456789abcdef") != std::string::npos)
            decoder.error(k_code_type, "Expected Model structure SHA-256.",
                          pointer_child(path, "structureHash"));
        else
            result.structure_hash = *text;
    }
    if (const auto* mode = field(value, "rootTransformMode"))
        result.occurrence.stage_owned_root =
            decoder
                .enumeration<bool>(*mode, pointer_child(path, "rootTransformMode"),
                                   {{"model-owned", false}, {"stage-owned", true}})
                .value_or(false);
    const auto indices = [&](const Json& items, const std::string& p, std::size_t limit) {
        std::vector<std::uint32_t> decoded;
        if (!items.is_array() || items.size() > limit) {
            decoder.error(k_code_type, "Invalid Model index list size.", p);
            return decoded;
        }
        for (std::size_t i = 0; i < items.size(); ++i)
            if (auto index = decoder.unsigned_integer<std::uint32_t>(items[i], pointer_index(p, i)))
                decoded.push_back(*index);
        return decoded;
    };
    if (const auto* roots = field(value, "roots"))
        result.occurrence.roots =
            indices(*roots, pointer_child(path, "roots"), model_limits::scene_nodes);
    if (const auto* clips = field(value, "excludedClips"))
        result.excluded_clips =
            indices(*clips, pointer_child(path, "excludedClips"), model_limits::clips);
    if (const auto* overrides = field(value, "nodeOverrides")) {
        const auto p = pointer_child(path, "nodeOverrides");
        if (!overrides->is_array() || overrides->size() > model_limits::scene_nodes)
            decoder.error(k_code_type, "Invalid Model Node override list size.", p);
        else
            for (std::size_t i = 0; i < overrides->size(); ++i) {
                const auto* item_ptr = json_access::element(*overrides, i);
                if (!item_ptr)
                    continue;
                const auto& item = *item_ptr;
                const auto entry = pointer_index(p, i);
                if (!decoder.object(item, entry,
                                    {"node", "position", "rotation", "scale", "additive"}))
                    continue;
                const auto* node = decoder.member(item, "node", entry);
                if (!node)
                    continue;
                const auto index =
                    decoder.unsigned_integer<std::uint32_t>(*node, pointer_child(entry, "node"));
                TransformOverride transform;
                if (const auto* position = field(item, "position"))
                    transform.position =
                        vector3(decoder, *position, pointer_child(entry, "position"));
                if (const auto* rotation = field(item, "rotation")) {
                    const auto rp = pointer_child(entry, "rotation");
                    if (!rotation->is_array() || rotation->size() != 4) {
                        decoder.error(k_code_type, "Expected a Model quaternion.", rp);
                        continue;
                    }
                    const auto* r0 = json_access::element(*rotation, 0);
                    const auto* r1 = json_access::element(*rotation, 1);
                    const auto* r2 = json_access::element(*rotation, 2);
                    const auto* r3 = json_access::element(*rotation, 3);
                    transform.rotation =
                        Quaternion{r0 ? number(decoder, *r0, pointer_index(rp, 0)) : 0.0f,
                                   r1 ? number(decoder, *r1, pointer_index(rp, 1)) : 0.0f,
                                   r2 ? number(decoder, *r2, pointer_index(rp, 2)) : 0.0f,
                                   r3 ? number(decoder, *r3, pointer_index(rp, 3)) : 0.0f};
                }
                if (const auto* scale = field(item, "scale"))
                    transform.scale = vector3(decoder, *scale, pointer_child(entry, "scale"));
                if (index)
                    result.occurrence.local_overrides.push_back(
                        {*index, transform,
                         boolean_field(decoder, item, entry, "additive", false)});
            }
    }
    if (const auto* textures = field(value, "textures")) {
        const auto p = pointer_child(path, "textures");
        if (!textures->is_array() || textures->size() > model_limits::texture_slots)
            decoder.error(k_code_type, "Invalid Model texture list size.", p);
        else
            for (std::size_t i = 0; i < textures->size(); ++i) {
                const auto* item_ptr = json_access::element(*textures, i);
                if (!item_ptr)
                    continue;
                const auto& item = *item_ptr;
                const auto entry = pointer_index(p, i);
                if (!decoder.object(item, entry, {"slot", "channel", "image"}))
                    continue;
                const auto* slot = decoder.member(item, "slot", entry);
                const auto* semantic = decoder.member(item, "channel", entry);
                const auto name = semantic
                                      ? decoder.string(*semantic, pointer_child(entry, "channel"))
                                      : std::nullopt;
                const auto channel = name ? parse_model_texture_channel(*name) : std::nullopt;
                if (!channel)
                    decoder.error(k_code_type, "Invalid Model texture channel.",
                                  pointer_child(entry, "channel"));
                auto image = reference_field<AssetId>(decoder, item, entry, "image", "asset", true);
                const auto index = slot ? decoder.unsigned_integer<std::uint32_t>(
                                              *slot, pointer_child(entry, "slot"))
                                        : std::nullopt;
                if (index && image && channel &&
                    !result.textures.emplace(ModelTextureKey{*index, *channel}, *image).second)
                    decoder.error(k_code_duplicate, "Duplicate resolved Model texture slot.",
                                  entry);
            }
    }
    if (const auto* overrides = field(value, "materialOverrides")) {
        const auto p = pointer_child(path, "materialOverrides");
        if (!overrides->is_array() || overrides->size() > model_limits::texture_slots)
            decoder.error(k_code_type, "Invalid Model material override list size.", p);
        else
            for (std::size_t i = 0; i < overrides->size(); ++i) {
                const auto* item_ptr = json_access::element(*overrides, i);
                if (!item_ptr)
                    continue;
                const auto& item = *item_ptr;
                const auto entry = pointer_index(p, i);
                if (!decoder.object(
                        item, entry,
                        {"slot", "materialApplication", "alphaMode", "alphaCutoff", "doubleSided"}))
                    continue;
                const auto* raw_slot = decoder.member(item, "slot", entry);
                const auto slot = raw_slot ? decoder.unsigned_integer<std::uint32_t>(
                                                 *raw_slot, pointer_child(entry, "slot"))
                                           : std::nullopt;
                ModelMaterialOverride override;
                if (const auto* app = field(item, "materialApplication"))
                    override.application = decode_material_application(
                        decoder, *app, pointer_child(entry, "materialApplication"), true);
                if (const auto* mode = field(item, "alphaMode"))
                    override.alpha_mode = decoder.enumeration<ModelAlphaMode>(
                        *mode, pointer_child(entry, "alphaMode"),
                        {{"opaque", ModelAlphaMode::Opaque},
                         {"mask", ModelAlphaMode::Mask},
                         {"blend", ModelAlphaMode::Blend}});
                if (const auto* cutoff = field(item, "alphaCutoff")) {
                    const auto n = number(decoder, *cutoff, pointer_child(entry, "alphaCutoff"));
                    if (n < 0 || n > 1)
                        decoder.error(k_code_number, "Invalid Model alpha cutoff.",
                                      pointer_child(entry, "alphaCutoff"));
                    else
                        override.alpha_cutoff = n;
                }
                if (field(item, "doubleSided"))
                    override.double_sided =
                        boolean_field(decoder, item, entry, "doubleSided", false);
                if (slot && !result.material_overrides.emplace(*slot, std::move(override)).second)
                    decoder.error(k_code_duplicate, "Duplicate resolved Model material slot.",
                                  entry);
            }
    }
    if (const auto* catalog_value = field(value, "playbackCatalog")) {
        const auto cp = pointer_child(path, "playbackCatalog");
        if (decoder.object(*catalog_value, cp,
                           {"nodeCount", "writableNodes", "clips", "nodeParents", "morphChannels",
                            "morphKeys", "externalClips", "externalClipKeys",
                            "externalClipDependencies", "blockedTrackingNodes",
                            "vrmExpressionKeys"})) {
            const auto* count_v = decoder.member(*catalog_value, "nodeCount", cp);
            const auto* writable_v = decoder.member(*catalog_value, "writableNodes", cp);
            const auto* clips_v = decoder.member(*catalog_value, "clips", cp);
            const auto node_count = count_v ? decoder.unsigned_integer<std::uint32_t>(
                                                  *count_v, pointer_child(cp, "nodeCount"))
                                            : std::nullopt;
            if (node_count && (*node_count == 0 || *node_count > model_limits::asset_nodes))
                decoder.error(k_code_number, "Model playbackCatalog nodeCount out of range.",
                              pointer_child(cp, "nodeCount"));
            else if (node_count && writable_v && clips_v) {
                ModelPlaybackCatalog catalog;
                catalog.writable.assign(*node_count, false);
                if (const auto* blocked = field(*catalog_value, "blockedTrackingNodes")) {
                    const auto bp = pointer_child(cp, "blockedTrackingNodes");
                    if (!blocked->is_array() || blocked->empty() || blocked->size() > *node_count)
                        decoder.error(k_code_type, "Invalid blocked Model Node list.", bp);
                    else
                        for (std::size_t i = 0; i < blocked->size(); ++i) {
                            const auto ep = pointer_index(bp, i);
                            const auto index =
                                decoder.unsigned_integer<std::uint32_t>((*blocked)[i], ep);
                            if (!index || *index >= *node_count ||
                                !catalog.blocked_tracking_nodes.insert(*index).second)
                                decoder.error(k_code_number,
                                              "Invalid or duplicate blocked Model Node.", ep);
                        }
                }
                const auto morph_channels = [&](const Json& items, const std::string& mp) {
                    std::set<ModelMorphChannel> channels;
                    if (!items.is_array() ||
                        items.size() > model_limits::asset_nodes * model_limits::morph_targets) {
                        decoder.error(k_code_type, "Invalid Model morph channel list.", mp);
                        return channels;
                    }
                    for (std::size_t i = 0; i < items.size(); ++i) {
                        const auto* item_ptr = json_access::element(items, i);
                        if (!item_ptr)
                            continue;
                        const auto& item = *item_ptr;
                        const auto ep = pointer_index(mp, i);
                        if (!decoder.object(item, ep, {"node", "target"}))
                            continue;
                        const auto* node = decoder.member(item, "node", ep);
                        const auto* target = decoder.member(item, "target", ep);
                        const auto n = node ? decoder.unsigned_integer<std::uint32_t>(
                                                  *node, pointer_child(ep, "node"))
                                            : std::nullopt;
                        const auto t = target ? decoder.unsigned_integer<std::uint32_t>(
                                                    *target, pointer_child(ep, "target"))
                                              : std::nullopt;
                        if (!n || !t || *n >= *node_count || *t >= model_limits::morph_targets ||
                            !channels.insert({*n, *t}).second)
                            decoder.error(k_code_number,
                                          "Invalid or duplicate Model morph channel.", ep);
                    }
                    return channels;
                };
                if (const auto* channels = field(*catalog_value, "morphChannels"))
                    catalog.morph_channels =
                        morph_channels(*channels, pointer_child(cp, "morphChannels"));
                if (const auto* keys = field(*catalog_value, "morphKeys")) {
                    const auto kp = pointer_child(cp, "morphKeys");
                    if (!keys->is_object())
                        decoder.error(k_code_type, "Invalid Model morph binding map.", kp);
                    else
                        for (const auto& entry : keys->object_range()) {
                            const auto name = std::string(entry.key());
                            auto targets = morph_channels(entry.value(), pointer_child(kp, name));
                            if (name.empty() || targets.empty() ||
                                !std::ranges::includes(catalog.morph_channels, targets))
                                decoder.error(k_code_number, "Invalid Model morph binding.",
                                              pointer_child(kp, name));
                            else
                                catalog.morph_keys.emplace(name, std::move(targets));
                        }
                }
                if (const auto* parents = field(*catalog_value, "nodeParents")) {
                    const auto pp = pointer_child(cp, "nodeParents");
                    if (!parents->is_array() || parents->size() != *node_count)
                        decoder.error(k_code_type, "Invalid Model Node parent table.", pp);
                    else {
                        catalog.parents.emplace(*node_count);
                        for (std::uint32_t i = 0; i < *node_count; ++i) {
                            const auto* parent = json_access::element(*parents, i);
                            if (parent && !parent->is_null())
                                (*catalog.parents)[i] = decoder.unsigned_integer<std::uint32_t>(
                                    *parent, pointer_index(pp, i));
                        }
                        for (std::uint32_t i = 0; i < *node_count; ++i)
                            if (!model_tracking_ancestry(catalog, i)) {
                                decoder.error(k_code_number,
                                              "Invalid or cyclic Model Node ancestry.", pp);
                                break;
                            }
                    }
                }
                const auto wp = pointer_child(cp, "writableNodes");
                if (!writable_v->is_array() || writable_v->size() > *node_count)
                    decoder.error(k_code_type, "Invalid writableNodes list.", wp);
                else {
                    for (std::size_t i = 0; i < writable_v->size(); ++i) {
                        const auto* elem = json_access::element(*writable_v, i);
                        const auto idx = elem ? decoder.unsigned_integer<std::uint32_t>(
                                                    *elem, pointer_index(wp, i))
                                              : std::nullopt;
                        if (!idx)
                            continue;
                        if (*idx >= *node_count || catalog.writable[*idx])
                            decoder.error(k_code_number,
                                          "Invalid or duplicate writable Model Node index.",
                                          pointer_index(wp, i));
                        else
                            catalog.writable[*idx] = true;
                    }
                }
                const auto decode_clips = [&](const Json& items, const std::string& clp,
                                              std::vector<ModelClipDefinition>& definitions,
                                              bool external = false) {
                    if (!items.is_array() || items.size() > model_limits::clips) {
                        decoder.error(k_code_type, "Invalid Model Clip definitions list.", clp);
                        return;
                    }
                    for (std::size_t i = 0; i < items.size(); ++i) {
                        const auto* item_ptr = json_access::element(items, i);
                        if (!item_ptr)
                            continue;
                        const auto& item = *item_ptr;
                        const auto ep = pointer_index(clp, i);
                        if (!decoder.object(item, ep,
                                            {"duration", "channels", "morphChannels",
                                             "expressionChannels", "lookAt"}))
                            continue;
                        const auto* dur_v = decoder.member(item, "duration", ep);
                        const auto* ch_v = decoder.member(item, "channels", ep);
                        const auto dur =
                            dur_v ? decoder.finite_number(*dur_v, pointer_child(ep, "duration"))
                                  : std::nullopt;
                        if (dur && (!std::isfinite(*dur) || *dur <= 0.0 ||
                                    *dur > std::numeric_limits<float>::max()))
                            decoder.error(k_code_number, "Invalid Model Clip duration.",
                                          pointer_child(ep, "duration"));
                        ModelClipDefinition def{dur.value_or(0.0), {}};
                        if (const auto* channels = field(item, "morphChannels"))
                            def.morph_channels =
                                morph_channels(*channels, pointer_child(ep, "morphChannels"));
                        if (const auto* expressions = field(item, "expressionChannels")) {
                            const auto xp = pointer_child(ep, "expressionChannels");
                            if (!external || !expressions->is_array() || expressions->empty() ||
                                expressions->size() > model_limits::asset_nodes)
                                decoder.error(k_code_type, "Invalid VRMA expression channels.", xp);
                            else
                                for (std::size_t j = 0; j < expressions->size(); ++j) {
                                    const auto name =
                                        decoder.string((*expressions)[j], pointer_index(xp, j));
                                    if (!name || name->empty() ||
                                        !def.expression_channels.insert(*name).second)
                                        decoder.error(k_code_type, "Invalid VRMA expression name.",
                                                      pointer_index(xp, j));
                                }
                        }
                        if (const auto* look = field(item, "lookAt")) {
                            const auto lp = pointer_child(ep, "lookAt");
                            const auto enabled = decoder.boolean(*look, lp);
                            if (!external || !enabled || !*enabled)
                                decoder.error(k_code_type, "Invalid VRMA look-at channel.", lp);
                            else
                                def.look_at = true;
                        }
                        // Like TRS channels, clip definitions are asset-wide.
                        // Playback rejects targets outside the selected subtrees.
                        const auto chp = pointer_child(ep, "channels");
                        if (!ch_v || !ch_v->is_array() ||
                            (!external && ch_v->empty() && def.morph_channels.empty()) ||
                            ch_v->size() > static_cast<std::size_t>(*node_count) * 3u)
                            decoder.error(k_code_type, "Invalid Model Clip channels list.", chp);
                        else {
                            for (std::size_t j = 0; j < ch_v->size(); ++j) {
                                const auto* ch_ptr = json_access::element(*ch_v, j);
                                if (!ch_ptr)
                                    continue;
                                const auto& ch = *ch_ptr;
                                const auto cjp = pointer_index(chp, j);
                                if (!decoder.object(ch, cjp, {"node", "property"}))
                                    continue;
                                const auto* n_v = decoder.member(ch, "node", cjp);
                                const auto* p_v = decoder.member(ch, "property", cjp);
                                const auto n = n_v ? decoder.unsigned_integer<std::uint32_t>(
                                                         *n_v, pointer_child(cjp, "node"))
                                                   : std::nullopt;
                                const auto prop =
                                    p_v ? decoder.enumeration<ModelProperty>(
                                              *p_v, pointer_child(cjp, "property"),
                                              {{"translation", ModelProperty::Translation},
                                               {"rotation", ModelProperty::Rotation},
                                               {"scale", ModelProperty::Scale}})
                                        : std::nullopt;
                                if (n && prop) {
                                    if (*n >= *node_count ||
                                        !def.channels.insert({*n, *prop}).second)
                                        decoder.error(k_code_number,
                                                      "Invalid or duplicate Model Clip channel.",
                                                      cjp);
                                }
                            }
                        }
                        definitions.push_back(std::move(def));
                    }
                };
                const auto clp = pointer_child(cp, "clips");
                if (!clips_v->is_array() || clips_v->size() != result.ozz_clip_count)
                    decoder.error(k_code_type,
                                  "playbackCatalog clips count must match ozzClipCount.", clp);
                else
                    decode_clips(*clips_v, clp, catalog.clips);
                if (const auto* external = field(*catalog_value, "externalClips")) {
                    const auto xp = pointer_child(cp, "externalClips");
                    if (!external->is_object())
                        decoder.error(k_code_type, "Invalid external Model Clip catalog.", xp);
                    else
                        for (const auto& entry : external->object_range()) {
                            const auto key = std::string(entry.key());
                            const auto& items = entry.value();
                            const auto ep = pointer_child(xp, key);
                            const auto id = decoder.id<AssetId>(Json(key), ep);
                            if (id)
                                decode_clips(items, ep, catalog.external_clips[*id], true);
                        }
                }
                if (const auto* external = field(*catalog_value, "externalClipKeys")) {
                    const auto xp = pointer_child(cp, "externalClipKeys");
                    if (!external->is_object())
                        decoder.error(k_code_type, "Invalid external Model Clip keys.", xp);
                    else
                        for (const auto& [asset, keys] : external->object_range()) {
                            const auto ep = pointer_child(xp, asset);
                            const auto id = decoder.id<AssetId>(Json(asset), ep);
                            if (!id || !keys.is_object()) {
                                decoder.error(k_code_type, "Invalid external Model Clip keys.", ep);
                                continue;
                            }
                            const auto clips = catalog.external_clips.find(*id);
                            if (clips == catalog.external_clips.end()) {
                                decoder.error(k_code_type, "External clip keys require a catalog.",
                                              ep);
                                continue;
                            }
                            for (const auto& [name, value] : keys.object_range()) {
                                const auto kp = pointer_child(ep, name);
                                auto index = decoder.unsigned_integer<std::uint32_t>(value, kp);
                                if (name.empty() || !index || *index >= clips->second.size())
                                    decoder.error(k_code_type, "Invalid external Model Clip key.",
                                                  kp);
                                else
                                    catalog.external_clip_keys[*id].emplace(name, *index);
                            }
                        }
                }
                if (const auto* dependencies = field(*catalog_value, "externalClipDependencies")) {
                    const auto dp = pointer_child(cp, "externalClipDependencies");
                    if (!dependencies->is_array() || dependencies->empty())
                        decoder.error(k_code_type, "Invalid external Model Clip dependencies.", dp);
                    else
                        for (std::size_t i = 0; i < dependencies->size(); ++i) {
                            const auto ip = pointer_index(dp, i);
                            auto id = decoder.id<AssetId>((*dependencies)[i], ip);
                            if (id && (!catalog.external_clips.contains(*id) ||
                                       !catalog.external_clip_dependencies.insert(*id).second))
                                decoder.error(k_code_type,
                                              "Invalid external Model Clip dependency.", ip);
                        }
                }
                if (const auto* expressions = field(*catalog_value, "vrmExpressionKeys")) {
                    const auto xp = pointer_child(cp, "vrmExpressionKeys");
                    if (!expressions->is_array() || expressions->size() > model_limits::asset_nodes)
                        decoder.error(k_code_type, "Invalid VRM expression catalog.", xp);
                    else {
                        catalog.vrm_expression_keys.emplace();
                        for (std::size_t i = 0; i < expressions->size(); ++i) {
                            auto name = decoder.string((*expressions)[i], pointer_index(xp, i));
                            if (!name || name->empty() ||
                                !catalog.vrm_expression_keys->insert(*name).second)
                                decoder.error(k_code_type, "Invalid or duplicate VRM expression.",
                                              xp);
                        }
                    }
                }
                result.playback_catalog = std::move(catalog);
            }
        }
    }
    if (const auto* initial = field(value, "clips")) {
        const auto p = pointer_child(path, "clips");
        if (!initial->is_array() || initial->size() > model_limits::clips)
            decoder.error(k_code_type, "Invalid initial Model clips list size.", p);
        else
            for (std::size_t i = 0; i < initial->size(); ++i) {
                const auto* item_ptr = json_access::element(*initial, i);
                if (!item_ptr)
                    continue;
                const auto& item = *item_ptr;
                const auto ep = pointer_index(p, i);
                if (!decoder.object(item, ep,
                                    {"clip", "loopMode", "rate", "paused", "clock", "layer", "mode",
                                     "weight", "mask", "clipAsset"}))
                    continue;
                const auto* clip_v = decoder.member(item, "clip", ep);
                const auto clip = clip_v ? decoder.unsigned_integer<std::uint32_t>(
                                               *clip_v, pointer_child(ep, "clip"))
                                         : std::nullopt;
                if (!clip)
                    continue;
                ModelClipRequest req{*clip};
                req.clip_asset = reference_field<AssetId>(decoder, item, ep, "clipAsset", "asset");
                if (const auto* loop_v = field(item, "loopMode"))
                    req.loop = decoder
                                   .enumeration<MotionTrackLoop>(
                                       *loop_v, pointer_child(ep, "loopMode"),
                                       {{"once", MotionTrackLoop::Once},
                                        {"loop", MotionTrackLoop::Loop},
                                        {"ping-pong", MotionTrackLoop::PingPong}})
                                   .value_or(MotionTrackLoop::Once);
                if (const auto* clock_v = field(item, "clock"))
                    req.clock = decoder
                                    .enumeration<ModelClock>(*clock_v, pointer_child(ep, "clock"),
                                                             {{"gameplay", ModelClock::Gameplay},
                                                              {"ambient", ModelClock::Ambient}})
                                    .value_or(ModelClock::Gameplay);
                if (const auto* rate_v = field(item, "rate")) {
                    if (auto r = decoder.finite_number(*rate_v, pointer_child(ep, "rate")))
                        req.rate = *r;
                }
                if (const auto* paused_v = field(item, "paused")) {
                    if (auto b = decoder.boolean(*paused_v, pointer_child(ep, "paused")))
                        req.paused = *b;
                }
                if (const auto* layer_v = field(item, "layer")) {
                    const auto layer = decoder.unsigned_integer<std::uint8_t>(
                        *layer_v, pointer_child(ep, "layer"));
                    if (!layer || *layer >= model_layer_count)
                        decoder.error(k_code_number, "Invalid Model clip layer.",
                                      pointer_child(ep, "layer"));
                    else
                        req.layer = *layer;
                }
                if (json_access::member(item, "mode") || json_access::member(item, "weight") ||
                    json_access::member(item, "mask")) {
                    ModelLayerSettings settings;
                    if (const auto* mode = field(item, "mode"))
                        settings.mode = decoder
                                            .enumeration<ModelLayerMode>(
                                                *mode, pointer_child(ep, "mode"),
                                                {{"override", ModelLayerMode::Override},
                                                 {"additive", ModelLayerMode::Additive}})
                                            .value_or(ModelLayerMode::Override);
                    if (const auto* weight = field(item, "weight")) {
                        auto parsed = decoder.finite_number(*weight, pointer_child(ep, "weight"));
                        if (!parsed || *parsed < 0 || *parsed > 1)
                            decoder.error(k_code_number, "Invalid Model layer weight.",
                                          pointer_child(ep, "weight"));
                        else
                            settings.weight = *parsed;
                    }
                    if (const auto* mask = field(item, "mask"))
                        for (auto index :
                             indices(*mask, pointer_child(ep, "mask"), model_limits::scene_nodes))
                            if (index >= model_limits::asset_nodes ||
                                !settings.mask.insert(index).second)
                                decoder.error(k_code_number,
                                              "Invalid or duplicate Model mask node.",
                                              pointer_child(ep, "mask"));
                    req.layer_settings = std::move(settings);
                }
                result.initial_clips.push_back(req);
            }
    }
    const auto decode_key_map = [&](const char* key_name, std::map<std::string, std::uint32_t>& out,
                                    std::uint32_t limit) {
        if (const auto* map_v = field(value, key_name)) {
            const auto mp = pointer_child(path, key_name);
            if (!map_v->is_object())
                decoder.error(k_code_type, "Expected Model key map object.", mp);
            else {
                for (const auto& entry : map_v->object_range()) {
                    const auto k = std::string(entry.key());
                    const auto& v = entry.value();
                    const auto idx =
                        decoder.unsigned_integer<std::uint32_t>(v, pointer_child(mp, k));
                    if (k.empty() || !idx || *idx >= limit)
                        decoder.error(k_code_number, "Invalid Model key mapping.",
                                      pointer_child(mp, k));
                    else
                        out.emplace(k, *idx);
                }
            }
        }
    };
    decode_key_map("clipKeys", result.clip_keys, result.ozz_clip_count);
    decode_key_map("nodeKeys", result.node_keys,
                   result.playback_catalog
                       ? static_cast<std::uint32_t>(result.playback_catalog->writable.size())
                       : model_limits::asset_nodes);
    decode_key_map("humanoidBoneKeys", result.humanoid_bone_keys,
                   result.playback_catalog
                       ? static_cast<std::uint32_t>(result.playback_catalog->writable.size())
                       : model_limits::asset_nodes);
    if (const auto* visibility = field(value, "nodeVisibility")) {
        const auto p = pointer_child(path, "nodeVisibility");
        if (!visibility->is_array() || visibility->size() > model_limits::scene_nodes)
            decoder.error(k_code_type, "Invalid Model node visibility list.", p);
        else
            for (std::size_t i = 0; i < visibility->size(); ++i) {
                const auto* item_ptr = json_access::element(*visibility, i);
                if (!item_ptr)
                    continue;
                const auto& item = *item_ptr;
                const auto ep = pointer_index(p, i);
                if (!decoder.object(item, ep, {"node", "visible"}))
                    continue;
                const auto* n = decoder.member(item, "node", ep);
                const auto* v = decoder.member(item, "visible", ep);
                const auto index =
                    n ? decoder.unsigned_integer<std::uint32_t>(*n, pointer_child(ep, "node"))
                      : std::nullopt;
                const auto visible =
                    v ? decoder.boolean(*v, pointer_child(ep, "visible")) : std::nullopt;
                if (index && visible && !result.node_visibility.emplace(*index, *visible).second)
                    decoder.error(k_code_duplicate, "Duplicate Model node visibility.", ep);
            }
    }
    if (const auto* weights = field(value, "morphWeights")) {
        const auto p = pointer_child(path, "morphWeights");
        if (!weights->is_object())
            decoder.error(k_code_type, "Invalid Model morph weights map.", p);
        else
            for (const auto& entry : weights->object_range()) {
                const auto key = std::string(entry.key());
                auto weight = decoder.finite_number(entry.value(), pointer_child(p, key));
                if (key.empty() || !weight || *weight < -4 || *weight > 4)
                    decoder.error(k_code_number, "Invalid Model morph weight.",
                                  pointer_child(p, key));
                else
                    result.morph_weights.emplace(key, *weight);
            }
    }
    if (const auto* weights = field(value, "expressionWeights")) {
        const auto p = pointer_child(path, "expressionWeights");
        if (!weights->is_object())
            decoder.error(k_code_type, "Invalid Model expression weights map.", p);
        else
            for (const auto& entry : weights->object_range()) {
                const auto key = std::string(entry.key());
                const auto weight = decoder.finite_number(entry.value(), pointer_child(p, key));
                if (key.empty() || !weight || *weight < 0 || *weight > 1)
                    decoder.error(k_code_number, "Invalid Model expression weight.",
                                  pointer_child(p, key));
                else
                    result.expression_weights.emplace(key, *weight);
            }
    }
    if (const auto* gaze = field(value, "gaze"))
        result.gaze = model_gaze(decoder, *gaze, pointer_child(path, "gaze"), true);
    if (const auto* binding = field(value, "gazeBinding")) {
        const auto p = pointer_child(path, "gazeBinding");
        if (decoder.object(*binding, p, {"head", "neck", "chest"})) {
            const auto* head = decoder.member(*binding, "head", p);
            const auto index = [&](const Json* item,
                                   std::string_view name) -> std::optional<std::uint32_t> {
                return item ? decoder.unsigned_integer<std::uint32_t>(*item, pointer_child(p, name))
                            : std::nullopt;
            };
            if (const auto h = index(head, "head"))
                result.gaze_binding = ModelGazeBinding{*h, index(field(*binding, "neck"), "neck"),
                                                       index(field(*binding, "chest"), "chest")};
        }
    }
    if (const auto* chains = field(value, "ik")) {
        const auto p = pointer_child(path, "ik");
        if (!chains->is_array() || chains->size() > model_ik_chain_limit)
            decoder.error(k_code_type, "Invalid Model IK list size.", p);
        else
            for (std::size_t i = 0; i < chains->size(); ++i) {
                const auto* elem = json_access::element(*chains, i);
                if (auto chain =
                        elem ? model_ik(decoder, *elem, pointer_index(p, i)) : std::nullopt)
                    result.ik.push_back(std::move(*chain));
            }
    }
    return result;
}

// A qualified inline identity is legal only in the compiled Stage catalogue
// and its owning Room's mount. Ordinary record references remain kebab-case.
std::optional<StageId> spatial_stage_id(Decoder& decoder, const Json& value,
                                        const std::string& path)
{
    const auto text = decoder.string(value, path);
    if (!text)
        return std::nullopt;
    const bool archetype = text->starts_with("archetype:");
    if (!archetype && !text->starts_with("room:"))
        return decoder.id<StageId>(value, path);
    const auto identity = std::string_view(*text).substr(archetype ? 10 : 5);
    const auto delimiter = identity.find(':');
    if (delimiter != std::string_view::npos) {
        auto id = archetype ? StageId::create_archetype_stage(identity.substr(0, delimiter),
                                                              identity.substr(delimiter + 1))
                            : StageId::create_inline_stage(identity.substr(0, delimiter),
                                                           identity.substr(delimiter + 1));
        if (id)
            return std::move(id.value());
    }
    decoder.error("spatial.invalid_inline_stage_identity", "Invalid inline Stage identity.", path);
    return std::nullopt;
}

std::optional<StageId> room_mount_stage(Decoder& decoder, const Json& value,
                                        const std::string& path)
{
    const auto* reference = decoder.member(value, "stage", path);
    const auto reference_path = pointer_child(path, "stage");
    if (!reference || !decoder.object(*reference, reference_path, {"kind", "id"}))
        return std::nullopt;
    const auto* kind = decoder.member(*reference, "kind", reference_path);
    const auto* id = decoder.member(*reference, "id", reference_path);
    if (!kind || !id)
        return std::nullopt;
    if (*kind != "stage") {
        decoder.error(k_code_variant, "Expected Stage reference.",
                      pointer_child(reference_path, "kind"));
        return std::nullopt;
    }
    return spatial_stage_id(decoder, *id, pointer_child(reference_path, "id"));
}

std::optional<MaterialApplication> material(Decoder& decoder, const Json& value,
                                            const std::string& path)
{
    const auto* item = field(value, "materialApplication");
    return item ? decode_material_application(decoder, *item,
                                              pointer_child(path, "materialApplication"), true)
                : std::nullopt;
}

Transform transform(Decoder& decoder, const Json& value, const std::string& path)
{
    Transform result;
    if (!decoder.object(value, path, {"position", "rotationDeg", "scale", "pivot", "billboard"}))
        return result;
    if (const auto* item = field(value, "position"))
        result.position = vector3(decoder, *item, pointer_child(path, "position"));
    if (const auto* item = field(value, "rotationDeg"))
        result.rotation =
            euler_yxz_degrees(vector3(decoder, *item, pointer_child(path, "rotationDeg")));
    if (const auto* item = field(value, "scale"))
        result.scale = vector3(decoder, *item, pointer_child(path, "scale"));
    if (const auto* item = field(value, "pivot"))
        result.pivot = vector3(decoder, *item, pointer_child(path, "pivot"));
    if (const auto* item = field(value, "billboard"))
        result.billboard = decoder
                               .enumeration<Billboard>(*item, pointer_child(path, "billboard"),
                                                       {{"none", Billboard::None},
                                                        {"y-axis", Billboard::YAxis},
                                                        {"full", Billboard::Full}})
                               .value_or(Billboard::None);
    return result;
}

std::optional<Camera> camera(Decoder& decoder, const Json& value, const std::string& path)
{
    const auto* projection = decoder.member(value, "projection", path);
    const auto kind =
        projection ? decoder.string(*projection, pointer_child(path, "projection")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "canvas-2d") {
        if (!decoder.object(value, path,
                            {"projection", "referenceSize", "zoom", "parallaxReferenceDistance",
                             "containment"}))
            return std::nullopt;
        Canvas2D result;
        if (const auto* size = field(value, "referenceSize")) {
            const auto size_path = pointer_child(path, "referenceSize");
            if (!size->is_array() || size->size() != 2)
                decoder.error(k_code_type, "Expected two reference dimensions.", size_path);
            else {
                const auto* s0 = json_access::element(*size, 0);
                const auto* s1 = json_access::element(*size, 1);
                result.reference_size = {
                    s0 ? number(decoder, *s0, pointer_index(size_path, 0)) : 0.0f,
                    s1 ? number(decoder, *s1, pointer_index(size_path, 1)) : 0.0f};
            }
        }
        result.zoom = number_field(decoder, value, path, "zoom", result.zoom);
        result.parallax_reference_distance = number_field(
            decoder, value, path, "parallaxReferenceDistance", result.parallax_reference_distance);
        std::optional<WorldPresentationRect> containment;
        if (const auto* item = field(value, "containment")) {
            const auto bounds = rectangle(decoder, *item, pointer_child(path, "containment"));
            if (bounds.width <= 0 || bounds.height <= 0)
                decoder.error(k_code_number, "Camera containment requires positive dimensions.",
                              pointer_child(path, "containment"));
            else
                containment =
                    WorldPresentationRect{bounds.x, bounds.y, bounds.width, bounds.height};
        }
        return Camera{result, containment};
    }
    if (*kind == "orthographic-3d") {
        if (!decoder.object(value, path, {"projection", "verticalSize", "near", "far"}))
            return std::nullopt;
        Orthographic3D result;
        result.vertical_size =
            number_field(decoder, value, path, "verticalSize", result.vertical_size);
        result.near_clip = number_field(decoder, value, path, "near", result.near_clip);
        result.far_clip = number_field(decoder, value, path, "far", result.far_clip);
        return Camera{result};
    }
    if (*kind == "perspective-3d") {
        if (!decoder.object(value, path, {"projection", "fovDeg", "near", "far"}))
            return std::nullopt;
        Perspective3D result;
        result.vertical_fov_degrees =
            number_field(decoder, value, path, "fovDeg", result.vertical_fov_degrees);
        result.near_clip = number_field(decoder, value, path, "near", result.near_clip);
        result.far_clip = number_field(decoder, value, path, "far", result.far_clip);
        return Camera{result};
    }
    decoder.error(k_code_variant, "Unknown spatial Camera projection.", path);
    return std::nullopt;
}

std::optional<ResolvedHotspotTarget> target(Decoder& decoder, const Json& value,
                                            const std::string& path)
{
    const auto* kind_value = decoder.member(value, "kind", path);
    const auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(path, "kind")) : std::nullopt;
    const auto room = reference_field<RoomId>(decoder, value, path, "room", "room", true);
    if (!kind || !room)
        return std::nullopt;
    if (*kind == "feature") {
        if (!decoder.object(value, path, {"kind", "room", "feature"}))
            return std::nullopt;
        const auto* id = decoder.member(value, "feature", path);
        const auto feature =
            id ? decoder.id<FeatureId>(*id, pointer_child(path, "feature")) : std::nullopt;
        if (feature)
            return ResolvedHotspotTarget{
                InteractionSubject{FeatureInteractionSubject{RoomFeatureRef{*room, *feature}}}};
    } else if (*kind == "exit") {
        if (!decoder.object(value, path, {"kind", "room", "exit"}))
            return std::nullopt;
        const auto* id = decoder.member(value, "exit", path);
        const auto exit =
            id ? decoder.id<RoomExitId>(*id, pointer_child(path, "exit")) : std::nullopt;
        if (exit)
            return ResolvedHotspotTarget{RoomExitRef{*room, *exit}};
    } else {
        decoder.error(k_code_variant, "Unknown spatial Input Region target.", path);
    }
    return std::nullopt;
}

std::optional<CompositionValue> composition_value(Decoder& decoder, const Json& value,
                                                  const std::string& path)
{
    if (value.is_bool())
        return CompositionValue{*decoder.boolean(value, path)};
    if (value.is_int64() || value.is_uint64()) {
        if (auto v = decoder.integer<std::int64_t>(value, path))
            return CompositionValue{*v};
    } else if (value.is_number()) {
        if (auto v = decoder.finite_number(value, path))
            return CompositionValue{*v};
    } else if (value.is_string()) {
        if (auto v = decoder.string(value, path))
            return CompositionValue{std::move(*v)};
    } else if (value.is_array() && value.size() == 2) {
        const auto* v0 = json_access::element(value, 0);
        const auto* v1 = json_access::element(value, 1);
        return CompositionValue{Vec2{v0 ? number(decoder, *v0, pointer_index(path, 0)) : 0.0f,
                                     v1 ? number(decoder, *v1, pointer_index(path, 1)) : 0.0f}};
    } else if (value.is_array() && value.size() == 3) {
        return CompositionValue{vector3(decoder, value, path)};
    } else if (value.is_object()) {
        const auto* kind_value = decoder.member(value, "kind", path);
        const auto kind =
            kind_value ? json_access::get<std::string_view>(*kind_value) : std::nullopt;
        if (kind == std::nullopt && kind_value == nullptr)
            return std::nullopt;
        if (kind && *kind == "asset") {
            if (auto id = decode_reference<AssetId>(decoder, value, path, "asset"))
                return CompositionValue{*id};
        } else if (kind && *kind == "animation") {
            if (auto id = decode_reference<AnimationId>(decoder, value, path, "animation"))
                return CompositionValue{*id};
        } else if (kind && *kind == "material") {
            if (auto id = decode_reference<MaterialId>(decoder, value, path, "material"))
                return CompositionValue{*id};
        } else if (kind && *kind == "motion-track") {
            if (auto id = decode_reference<MotionTrackId>(decoder, value, path, "motion-track"))
                return CompositionValue{*id};
        } else if (kind && *kind == "text-style") {
            if (auto id = decode_reference<TextStyleId>(decoder, value, path, "text-style"))
                return CompositionValue{*id};
        }
    }
    decoder.error(k_code_type, "Invalid Composition value.", path);
    return std::nullopt;
}

std::optional<CompositionInputType> composition_type(Decoder& decoder, const Json& value,
                                                     const std::string& path)
{
    using K = CompositionInputKind;
    const auto* entry = decoder.member(value, "type", path);
    if (!entry)
        return std::nullopt;
    auto kind = decoder.enumeration<K>(*entry, pointer_child(path, "type"),
                                       {{"boolean", K::Boolean},
                                        {"integer", K::Integer},
                                        {"number", K::Number},
                                        {"string", K::String},
                                        {"enum", K::Enum},
                                        {"color", K::Color},
                                        {"vec2", K::Vec2},
                                        {"vec3", K::Vec3},
                                        {"asset", K::Asset},
                                        {"animation", K::Animation},
                                        {"material", K::Material},
                                        {"motion-track", K::MotionTrack},
                                        {"text-style", K::TextStyle}});
    if (!kind)
        return std::nullopt;
    CompositionInputType result{*kind};
    if (const auto* values = field(value, "values")) {
        auto decoded = decoder.array<std::string>(
            *values, pointer_child(path, "values"),
            [&](const Json& v, const std::string& p) { return decoder.string(v, p, true); });
        if (decoded)
            result.enum_values = std::move(*decoded);
    }
    if (const auto* values = field(value, "allowedKinds")) {
        auto decoded = decoder.array<AssetKind>(
            *values, pointer_child(path, "allowedKinds"), [&](const Json& v, const std::string& p) {
                return decoder.enumeration<AssetKind>(v, p,
                                                      {{"image", AssetKind::Image},
                                                       {"font", AssetKind::Font},
                                                       {"audio", AssetKind::Audio},
                                                       {"video", AssetKind::Video},
                                                       {"text", AssetKind::Text},
                                                       {"data", AssetKind::Data},
                                                       {"binary", AssetKind::Binary},
                                                       {"model", AssetKind::Model}});
            });
        if (decoded)
            result.allowed_kinds = std::move(*decoded);
    }
    if (const auto* values = field(value, "allowedStyles")) {
        if (*kind != K::TextStyle)
            decoder.error(k_code_variant, "Only Text Style inputs have allowedStyles.",
                          pointer_child(path, "allowedStyles"));
        auto decoded = decoder.array<TextStyleId>(
            *values, pointer_child(path, "allowedStyles"),
            [&](const Json& v, const std::string& p) { return decoder.id<TextStyleId>(v, p); });
        if (decoded)
            result.allowed_styles = std::move(*decoded);
    }
    if (auto valid = validate_composition_type(result, path); !valid)
        for (const auto& diagnostic : valid.error())
            decoder.error(diagnostic.code, diagnostic.message, diagnostic.json_pointer);
    return result;
}

CompositionContract composition_contract(Decoder& decoder, const Json& value,
                                         const std::string& path)
{
    CompositionContract result;
    if (const auto* declarations = field(value, "inputs")) {
        const auto p = pointer_child(path, "inputs");
        if (!declarations->is_object())
            decoder.error(k_code_type, "Expected Composition input declarations.", p);
        else
            for (const auto& entry : declarations->object_range()) {
                const auto name = std::string(entry.key());
                const auto& declaration = entry.value();
                const auto ip = pointer_child(p, name);
                if (!decoder.object(declaration, ip,
                                    {"type", "values", "allowedKinds", "allowedStyles", "default",
                                     "label", "group", "min", "max", "step", "viewportHandle"}))
                    continue;
                auto type = composition_type(decoder, declaration, ip);
                const auto* raw = decoder.member(declaration, "default", ip);
                auto default_value =
                    raw ? composition_value(decoder, *raw, pointer_child(ip, "default"))
                        : std::nullopt;
                if (!type || !default_value)
                    continue;
                CompositionInput input{*type, *default_value};
                for (const auto& [key, target] :
                     {std::pair{"label", &input.label}, std::pair{"group", &input.group}})
                    if (const auto* v = field(declaration, key))
                        *target = decoder.string(*v, pointer_child(ip, key));
                for (const auto& [key, target] :
                     {std::pair{"min", &input.min}, std::pair{"max", &input.max},
                      std::pair{"step", &input.step}})
                    if (const auto* v = field(declaration, key))
                        *target = decoder.finite_number(*v, pointer_child(ip, key));
                input.viewport_handle =
                    boolean_field(decoder, declaration, ip, "viewportHandle", false);
                result.inputs.emplace(name, std::move(input));
            }
    }
    if (const auto* signals = field(value, "signals")) {
        const auto p = pointer_child(path, "signals");
        if (!signals->is_object())
            decoder.error(k_code_type, "Expected Composition Signal declarations.", p);
        else
            for (const auto& entry : signals->object_range()) {
                const auto name = std::string(entry.key());
                const auto& fields = entry.value();
                const auto sp = pointer_child(p, name);
                if (!fields.is_object()) {
                    decoder.error(k_code_type, "Expected Composition Signal payload fields.", sp);
                    continue;
                }
                auto& signal = result.signals[name];
                for (const auto& field_entry : fields.object_range()) {
                    const auto key = std::string(field_entry.key());
                    const auto& type = field_entry.value();
                    const auto fp = pointer_child(sp, key);
                    if (decoder.object(type, fp,
                                       {"type", "values", "allowedKinds", "allowedStyles"}))
                        if (auto decoded = composition_type(decoder, type, fp))
                            signal.emplace(key, std::move(*decoded));
                }
            }
    }
    if (const auto* surfaces = field(value, "surfaces")) {
        const auto p = pointer_child(path, "surfaces");
        if (!surfaces->is_object())
            decoder.error(k_code_type, "Expected Composition surface export declarations.", p);
        else
            for (const auto& entry : surfaces->object_range()) {
                const auto name = std::string(entry.key());
                const auto& declaration = entry.value();
                const auto sp = pointer_child(p, name);
                if (!decoder.object(declaration, sp, {"node", "export"}))
                    continue;
                const auto* node_value = decoder.member(declaration, "node", sp);
                const auto node_pointer = pointer_child(sp, "node");
                const auto node_text =
                    node_value ? decoder.string(*node_value, node_pointer, true) : std::nullopt;
                if (!node_text)
                    continue;
                CompositionSurfaceExport exported;
                bool valid_path = true;
                std::size_t start = 0;
                while (start <= node_text->size()) {
                    const auto slash = node_text->find('/', start);
                    const auto part = node_text->substr(start, slash == std::string::npos
                                                                   ? node_text->size() - start
                                                                   : slash - start);
                    auto id = decoder.id<StageNodeId>(Json(part), node_pointer);
                    if (!id) {
                        valid_path = false;
                        break;
                    }
                    exported.node.push_back(std::move(*id));
                    if (slash == std::string::npos)
                        break;
                    start = slash + 1;
                }
                if (!valid_path)
                    continue;
                if (const auto* child_export = field(declaration, "export")) {
                    const auto child_name =
                        decoder.string(*child_export, pointer_child(sp, "export"), true);
                    if (!child_name)
                        continue;
                    exported.export_name = *child_name;
                }
                result.surfaces.emplace(name, std::move(exported));
            }
    }
    if (auto valid = validate_composition_contract(result, path); !valid)
        for (const auto& diagnostic : valid.error())
            decoder.error(diagnostic.code, diagnostic.message, diagnostic.json_pointer);
    return result;
}

std::optional<CompositionSignalEmission> composition_signal(Decoder& decoder, const Json& value,
                                                            const std::string& path)
{
    if (!decoder.object(value, path, {"name", "payload"}))
        return std::nullopt;
    const auto* name = decoder.member(value, "name", path);
    const auto* payload = decoder.member(value, "payload", path);
    auto decoded_name =
        name ? decoder.string(*name, pointer_child(path, "name"), true) : std::nullopt;
    if (!decoded_name || !payload)
        return std::nullopt;
    CompositionSignalEmission result{*decoded_name, {}};
    const auto pp = pointer_child(path, "payload");
    if (!payload->is_object()) {
        decoder.error(k_code_type, "Expected a Composition Signal payload mapping.", pp);
        return std::nullopt;
    }
    for (const auto& entry : payload->object_range()) {
        const auto key = std::string(entry.key());
        const auto& source = entry.value();
        const auto p = pointer_child(pp, key);
        if (!decoder.object(source, p, {"literal", "input"}))
            continue;
        const auto* literal = field(source, "literal");
        const auto* input = field(source, "input");
        if (static_cast<bool>(literal) == static_cast<bool>(input)) {
            decoder.error(k_code_variant, "Expected exactly one literal or input source.", p);
            continue;
        }
        if (literal) {
            if (auto v = composition_value(decoder, *literal, pointer_child(p, "literal")))
                result.payload.emplace(key, std::move(*v));
        } else if (auto ref = decoder.string(*input, pointer_child(p, "input"), true)) {
            result.payload.emplace(key, CompositionInputReference{std::move(*ref)});
        }
    }
    return result;
}

std::vector<StageNode> nodes(Decoder&, const Json&, const std::string&, std::size_t, std::size_t&);

std::optional<ReactiveDriver> reactive_driver(Decoder& decoder, const Json& value,
                                              const std::string& path)
{
    const auto* type_value = decoder.member(value, "type", path);
    const auto type =
        type_value ? decoder.string(*type_value, pointer_child(path, "type")) : std::nullopt;
    if (type == "pointer-parallax") {
        if (!decoder.object(value, path,
                            {"type", "property", "parameter", "clock", "axisScale", "maxOffset",
                             "smoothTimeMs"}))
            return std::nullopt;
    } else if (type == "spring") {
        if (!decoder.object(value, path,
                            {"type", "property", "parameter", "clock", "stiffness", "dampingRatio",
                             "maxDisplacement", "pointerBrush"}))
            return std::nullopt;
    } else if (type == "smooth-damp") {
        if (!decoder.object(value, path,
                            {"type", "property", "parameter", "clock", "smoothTimeMs", "maxSpeed"}))
            return std::nullopt;
    } else if (type == "noise-drift") {
        if (!decoder.object(value, path,
                            {"type", "property", "parameter", "clock", "frequencyHz", "amplitude"}))
            return std::nullopt;
    } else if (type == "speech-reactive") {
        if (!decoder.object(value, path,
                            {"type", "property", "parameter", "clock", "source", "speaker",
                             "threshold", "gain", "attackMs", "releaseMs", "amplitude"}))
            return std::nullopt;
    } else {
        decoder.error(k_code_variant, "Unknown Reactive Driver type.", path);
        return std::nullopt;
    }
    const auto* property_value = decoder.member(value, "property", path);
    using P = ReactiveProperty;
    auto property = property_value
                        ? decoder.enumeration<P>(*property_value, pointer_child(path, "property"),
                                                 {{"position", P::Position},
                                                  {"rotationDeg", P::Rotation},
                                                  {"scale", P::Scale},
                                                  {"pivot", P::Pivot},
                                                  {"materialParameter", P::MaterialParameter},
                                                  {"stageParameter", P::StageParameter}})
                        : std::nullopt;
    if (!property)
        return std::nullopt;
    ReactiveDriver result{*property, {}, LayoutClockDomain::Gameplay, PointerParallax{0.0, 0}};
    if (const auto* parameter = field(value, "parameter"))
        result.parameter =
            decoder.string(*parameter, pointer_child(path, "parameter"), true).value_or("");
    if (const auto* clock = field(value, "clock"))
        result.clock = decoder
                           .enumeration<LayoutClockDomain>(
                               *clock, pointer_child(path, "clock"),
                               {{"gameplay", LayoutClockDomain::Gameplay},
                                {"unscaled", LayoutClockDomain::UnscaledPresentation}})
                           .value_or(result.clock);
    const auto numeric = [&](std::string_view name, bool required = true) {
        const auto* item = required ? decoder.member(value, name, path) : field(value, name);
        return item ? decoder.finite_number(*item, pointer_child(path, name)).value_or(0) : 0.;
    };
    const auto channel_value = [&](std::string_view name) -> ReactiveValue {
        const auto* item = decoder.member(value, name, path);
        const auto p = pointer_child(path, name);
        if (*property == P::MaterialParameter)
            return item ? decoder.finite_number(*item, p).value_or(0) : 0.;
        if (*property == P::StageParameter) {
            const auto* descriptor = stage_parameter_descriptor(
                result.parameter, stage_node_registry::ParameterWriter::reactiveDriver);
            if (!descriptor || descriptor->type == stage_node_registry::ParameterType::number)
                return item ? decoder.finite_number(*item, p).value_or(0) : 0.;
            return item ? vector2(decoder, *item, p) : Vec2{};
        }
        return item ? vector3(decoder, *item, p) : Vec3{};
    };
    if (type == "pointer-parallax")
        result.filter = PointerParallax{channel_value("axisScale"), numeric("maxOffset"),
                                        numeric("smoothTimeMs", false)};
    else if (type == "spring") {
        ReactiveSpring spring{numeric("stiffness"), numeric("dampingRatio"),
                              numeric("maxDisplacement")};
        if (const auto* brush = field(value, "pointerBrush"))
            if (!(spring.pointer_brush =
                      decode_pointer_brush(decoder, *brush, pointer_child(path, "pointerBrush"))))
                return std::nullopt;
        result.filter = spring;
    } else if (type == "smooth-damp")
        result.filter = ReactiveSmoothDamp{
            numeric("smoothTimeMs"),
            field(value, "maxSpeed") ? std::optional{numeric("maxSpeed")} : std::nullopt};
    else if (type == "noise-drift")
        result.filter = NoiseDrift{numeric("frequencyHz"), channel_value("amplitude")};
    else {
        SpeechReactive speech;
        if (const auto* item = field(value, "source")) {
            auto mode = decoder.enumeration<SpeechSyncMode>(*item, pointer_child(path, "source"),
                                                            {{"auto", SpeechSyncMode::Auto},
                                                             {"voice", SpeechSyncMode::Voice},
                                                             {"text", SpeechSyncMode::Text}});
            if (!mode)
                return std::nullopt;
            speech.source = *mode;
        }
        if (const auto* item = field(value, "speaker"); item && !item->is_null()) {
            speech.speaker = decoder.id<CharacterId>(*item, pointer_child(path, "speaker"));
            if (!speech.speaker)
                return std::nullopt;
        }
        for (const auto& [name, target] : {std::pair{"threshold", &speech.threshold},
                                           {"gain", &speech.gain},
                                           {"attackMs", &speech.attack_ms},
                                           {"releaseMs", &speech.release_ms}}) {
            if (const auto* item = field(value, name)) {
                const auto parsed = decoder.finite_number(*item, pointer_child(path, name));
                if (!parsed)
                    return std::nullopt;
                *target = *parsed;
            }
        }
        speech.amplitude = channel_value("amplitude");
        result.filter = std::move(speech);
    }
    if (!valid_reactive_driver(result)) {
        decoder.error("spatial.invalid_reactive_driver", "Invalid Reactive Driver parameters.",
                      path);
        return std::nullopt;
    }
    return result;
}

std::optional<StageNodeAddress> stage_address(Decoder& decoder, const Json& value,
                                              const std::string& path);

std::optional<DropSurface> drop_surface(Decoder& decoder, const Json& value,
                                        const std::string& path)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected Drop Surface object.", path);
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", path);
    if (!kind_value)
        return std::nullopt;
    const auto kind = decoder.string(*kind_value, pointer_child(path, "kind"));
    if (!kind)
        return std::nullopt;
    if (*kind == "world-slots") {
        if (!decoder.object(value, path, {"kind", "slots"}))
            return std::nullopt;
        const auto* entries = decoder.member(value, "slots", path);
        if (!entries)
            return std::nullopt;
        auto slots = decoder.array<DropSlot>(
            *entries, pointer_child(path, "slots"),
            [&](const Json& entry, const std::string& p) -> std::optional<DropSlot> {
                if (!decoder.object(entry, p, {"anchor", "radius"}))
                    return std::nullopt;
                const auto* address_value = decoder.member(entry, "anchor", p);
                if (!address_value)
                    return std::nullopt;
                auto anchor = stage_address(decoder, *address_value, pointer_child(p, "anchor"));
                if (!anchor)
                    return std::nullopt;
                return DropSlot{std::move(*anchor), number_field(decoder, entry, p, "radius", 0)};
            });
        if (!slots)
            return std::nullopt;
        return DropSurface{WorldDropSlots{std::move(*slots)}};
    }
    const bool canvas = *kind == "canvas-region";
    if (!canvas && *kind != "world-plane") {
        decoder.error(k_code_variant, "Unknown Drop Surface kind.", pointer_child(path, "kind"));
        return std::nullopt;
    }
    if (canvas) {
        if (!decoder.object(value, path, {"kind", "bounds", "polygon", "mask", "depthMask"}))
            return std::nullopt;
    } else if (!decoder.object(value, path, {"kind", "bounds", "mask"})) {
        return std::nullopt;
    }
    const auto* bounds = decoder.member(value, "bounds", path);
    if (!bounds)
        return std::nullopt;
    DropRegion region{rectangle(decoder, *bounds, pointer_child(path, "bounds")),
                      {},
                      reference_field<AssetId>(decoder, value, path, "mask", "asset")};
    if (const auto* polygon = field(value, "polygon")) {
        const auto p = pointer_child(path, "polygon");
        if (!polygon->is_array() || polygon->size() < 3 ||
            polygon->size() > max_input_region_polygon_vertices) {
            decoder.error(k_code_type, "Expected 3–128 normalized polygon vertices.", p);
            return std::nullopt;
        }
        for (std::size_t i = 0; i < polygon->size(); ++i) {
            const auto* point_ptr = json_access::element(*polygon, i);
            if (!point_ptr)
                return std::nullopt;
            const auto& point = *point_ptr;
            const auto ip = pointer_index(p, i);
            if (!point.is_array() || point.size() != 2) {
                decoder.error(k_code_type, "Expected two UV coordinates.", ip);
                return std::nullopt;
            }
            const auto* p0 = json_access::element(point, 0);
            const auto* p1 = json_access::element(point, 1);
            region.polygon.push_back({p0 ? number(decoder, *p0, pointer_index(ip, 0)) : 0.0f,
                                      p1 ? number(decoder, *p1, pointer_index(ip, 1)) : 0.0f});
        }
    }
    if (!canvas)
        return DropSurface{WorldDropPlane{std::move(region)}};
    std::optional<DropDepthMask> depth;
    if (const auto* entry = field(value, "depthMask")) {
        const auto p = pointer_child(path, "depthMask");
        if (!decoder.object(*entry, p, {"image", "minScale", "maxScale", "painterOrder", "zpos"}))
            return std::nullopt;
        auto image = reference_field<AssetId>(decoder, *entry, p, "image", "asset", true);
        const auto* min_scale = decoder.member(*entry, "minScale", p);
        const auto* max_scale = decoder.member(*entry, "maxScale", p);
        if (!image || !min_scale || !max_scale)
            return std::nullopt;
        depth = DropDepthMask{*image, number(decoder, *min_scale, pointer_child(p, "minScale")),
                              number(decoder, *max_scale, pointer_child(p, "maxScale"))};
        if (const auto* order = field(*entry, "painterOrder")) {
            const auto op = pointer_child(p, "painterOrder");
            if (!order->is_array() || order->size() != 2) {
                decoder.error(k_code_type, "Expected painter order range.", op);
                return std::nullopt;
            }
            const auto* o0 = json_access::element(*order, 0);
            const auto* o1 = json_access::element(*order, 1);
            const auto low =
                o0 ? decoder.integer<std::int32_t>(*o0, pointer_index(op, 0)) : std::nullopt;
            const auto high =
                o1 ? decoder.integer<std::int32_t>(*o1, pointer_index(op, 1)) : std::nullopt;
            if (!low || !high)
                return std::nullopt;
            depth->painter_order = std::array<std::int32_t, 2>{*low, *high};
        }
        if (const auto* zpos = field(*entry, "zpos")) {
            const auto zp = pointer_child(p, "zpos");
            if (!zpos->is_array() || zpos->size() != 2) {
                decoder.error(k_code_type, "Expected zpos range.", zp);
                return std::nullopt;
            }
            const auto* z0 = json_access::element(*zpos, 0);
            const auto* z1 = json_access::element(*zpos, 1);
            depth->zpos =
                std::array<float, 2>{z0 ? number(decoder, *z0, pointer_index(zp, 0)) : 0.0f,
                                     z1 ? number(decoder, *z1, pointer_index(zp, 1)) : 0.0f};
        }
    }
    return DropSurface{CanvasDropRegion{std::move(region), std::move(depth)}};
}

std::optional<StageControllerAttachment> stage_controller(Decoder& decoder, const Json& value,
                                                          const std::string& path)
{
    if (!decoder.object(value, path,
                        {"script", "clock", "fixedStepMs", "escapeBehavior", "maxTransientNodes",
                         "hudLayout", "activityContract", "dependencies", "inferredDependencies",
                         "requiresSpatial3D"}))
        return std::nullopt;
    const auto script = reference_field<ScriptId>(decoder, value, path, "script", "script", true);
    if (!script)
        return std::nullopt;
    StageControllerAttachment result{*script};
    if (field(value, "hudLayout"))
        result.hud_layout =
            reference_field<LayoutId>(decoder, value, path, "hudLayout", "layout", true);
    if (const auto* clock = field(value, "clock"))
        result.clock = decoder
                           .enumeration<LayoutClockDomain>(
                               *clock, pointer_child(path, "clock"),
                               {{"gameplay", LayoutClockDomain::Gameplay},
                                {"unscaled", LayoutClockDomain::UnscaledPresentation}})
                           .value_or(LayoutClockDomain::Gameplay);
    if (const auto* step = field(value, "fixedStepMs"))
        result.fixed_step_ms =
            decoder.integer<std::uint32_t>(*step, pointer_child(path, "fixedStepMs"), true);
    if (const auto* cap = field(value, "maxTransientNodes"))
        result.max_transient_nodes =
            decoder.integer<std::uint32_t>(*cap, pointer_child(path, "maxTransientNodes"), true)
                .value_or(0);
    if (const auto* behavior = field(value, "escapeBehavior")) {
        using E = StageControllerEscapeBehavior;
        result.escape_behavior =
            decoder
                .enumeration<E>(*behavior, pointer_child(path, "escapeBehavior"),
                                {{"shell-pause", E::ShellPause},
                                 {"cancel-activity", E::CancelActivity},
                                 {"controller-input", E::ControllerInput}})
                .value_or(E::ShellPause);
    }
    if (const auto* contract = field(value, "activityContract")) {
        const auto p = pointer_child(path, "activityContract");
        if (decoder.object(*contract, p, {"inputs", "outcomes", "allowCancel"})) {
            auto& activity = result.activity_contract.emplace();
            activity.allow_cancel = boolean_field(decoder, *contract, p, "allowCancel", false);
            if (const auto* inputs = field(*contract, "inputs")) {
                const auto ip = pointer_child(p, "inputs");
                if (!inputs->is_object())
                    decoder.error(k_code_type, "Expected activity input declarations.", ip);
                else
                    for (const auto& entry_item : inputs->object_range()) {
                        const auto name = std::string(entry_item.key());
                        const auto& raw = entry_item.value();
                        const auto entry = pointer_child(ip, name);
                        if (decoder.object(raw, entry,
                                           {"type", "values", "allowedKinds", "allowedStyles"}))
                            if (auto type = composition_type(decoder, raw, entry))
                                activity.inputs.emplace(name, std::move(*type));
                    }
            }
            if (const auto* outcomes = decoder.member(*contract, "outcomes", p)) {
                const auto op = pointer_child(p, "outcomes");
                if (!outcomes->is_object())
                    decoder.error(k_code_type, "Expected named activity outcomes.", op);
                else
                    for (const auto& entry_item : outcomes->object_range()) {
                        const auto name = std::string(entry_item.key());
                        const auto& raw = entry_item.value();
                        const auto entry = pointer_child(op, name);
                        if (!decoder.object(raw, entry, {"payload"}))
                            continue;
                        std::optional<CompositionInputType> type;
                        if (const auto* payload = field(raw, "payload")) {
                            const auto pp = pointer_child(entry, "payload");
                            if (decoder.object(*payload, pp, {"type", "values"}))
                                type = composition_type(decoder, *payload, pp);
                        }
                        activity.outcomes.emplace(name, std::move(type));
                    }
            }
        }
    }
    const auto decode_dependencies = [&](std::string_view field_name,
                                         StageControllerDependencies& target) {
        const auto* dependencies = field(value, field_name);
        if (!dependencies)
            return;
        const auto p = pointer_child(path, field_name);
        if (decoder.object(*dependencies, p,
                           {"assets", "models", "materials", "animations", "textStyles",
                            "compositions", "audio", "stages"})) {
            const auto refs = [&]<class Id>(std::string_view key, std::string_view kind,
                                            std::set<Id>& target) {
                if (const auto* entries = field(*dependencies, key)) {
                    const auto ep = pointer_child(p, key);
                    auto decoded = decoder.array<Id>(
                        *entries, ep, [&](const Json& raw, const std::string& rp) {
                            return kind.empty() ? decoder.id<Id>(raw, rp)
                                                : decode_reference<Id>(decoder, raw, rp, kind);
                        });
                    if (decoded)
                        for (const auto& id : *decoded)
                            if (!target.insert(id).second)
                                decoder.error("stage.duplicate_controller_dependency",
                                              "Duplicate Controller dependency.", ep);
                }
            };
            refs("assets", "asset", target.assets);
            refs("models", "asset", target.models);
            refs("materials", "material", target.materials);
            refs("animations", "animation", target.animations);
            refs("textStyles", "", target.text_styles);
            refs("compositions", "composition", target.compositions);
            refs("audio", "asset", target.audio);
            refs("stages", "stage", target.stages);
        }
    };
    decode_dependencies("dependencies", result.dependencies);
    decode_dependencies("inferredDependencies", result.inferred_dependencies);
    if (!result.inferred_dependencies.stages.empty())
        decoder.error(k_code_variant, "Unexpected inferred Stage dependency.",
                      pointer_child(path, "inferredDependencies"));
    result.requires_spatial_3d = boolean_field(decoder, value, path, "requiresSpatial3D", false);
    return result;
}

std::optional<StageSurfaceSource> surface_source(Decoder& decoder, const Json& value,
                                                 const std::string& path)
{
    if (!decoder.object(value, path, {"surface", "mount", "flipX", "flipY"}))
        return std::nullopt;
    const auto* id = decoder.member(value, "surface", path);
    auto surface =
        id ? decoder.id<RenderSurfaceId>(*id, pointer_child(path, "surface")) : std::nullopt;
    if (!surface)
        return std::nullopt;
    std::optional<StageMountSlotId> mount;
    if (const auto* slot = field(value, "mount")) {
        mount = decoder.id<StageMountSlotId>(*slot, pointer_child(path, "mount"));
        if (!mount)
            return std::nullopt;
    }
    return StageSurfaceSource{
        std::move(*surface), boolean_field(decoder, value, path, "flipX", false),
        boolean_field(decoder, value, path, "flipY", false), std::move(mount)};
}

// A tracked Model Node keeps its pose across Save and Load, as for an Input Region with
// `modelNode`.
void resolve_model_sockets(Decoder& decoder, StageNode& parent, const std::string& path)
{
    Model* model = nullptr;
    for (auto& attachment : parent.attachments)
        if (auto* value = std::get_if<Model>(&attachment))
            model = value;
    for (std::size_t i = 0; i < parent.children.size(); ++i) {
        auto& socket = parent.children[i].model_socket;
        if (!socket || socket->cast)
            continue;
        const auto p = path + "/children/" + std::to_string(i) + "/modelSocket";
        if (!model || !model->playback_catalog) {
            decoder.error("model.socket_parent",
                          "A Model Socket requires a World Model on the immediate parent.", p);
            continue;
        }
        const auto& keys = socket->target == ModelSocket::Target::Binding
                               ? model->node_keys
                               : model->humanoid_bone_keys;
        const auto found = keys.find(socket->key);
        const auto ancestry =
            found == keys.end() ? std::nullopt
                                : model_tracking_ancestry(*model->playback_catalog, found->second);
        if (!ancestry) {
            decoder.error("model.socket_target",
                          "The parent Model has no Node binding or bone '" + socket->key + "'.", p);
            continue;
        }
        socket->node = found->second;
        model->playback_catalog->socket_nodes.insert(found->second);
        model->playback_catalog->gameplay_tracked_ancestors.insert(ancestry->begin(),
                                                                   ancestry->end());
    }
}

void validate_cast_sockets(Decoder& decoder, const Stage& stage, const std::string& path)
{
    const auto walk = [&](const auto& self, const std::vector<StageNode>& list,
                          const StageNodePath& parent_path, const std::string& base) -> void {
        for (std::size_t i = 0; i < list.size(); ++i) {
            const auto& current = list[i];
            const auto node_path = base + "/" + std::to_string(i);
            if (current.model_socket && current.model_socket->cast) {
                const auto p = node_path + "/modelSocket/cast";
                const auto entry =
                    std::ranges::find(stage.cast, *current.model_socket->cast, &StageCastEntry::id);
                if (stage.space != StageSpace::World3D)
                    decoder.error("model.socket_parent",
                                  "A cast Model Socket requires a World3D Stage.", p);
                else if (parent_path.empty() || entry == stage.cast.end() ||
                         entry->node != parent_path)
                    decoder.error("model.socket_cast",
                                  "A cast Model Socket requires its Stage Cast entry on the "
                                  "immediate parent anchor.",
                                  p);
            }
            auto next = parent_path;
            next.push_back(current.id);
            self(self, current.children, next, node_path + "/children");
        }
    };
    walk(walk, stage.nodes, {}, pointer_child(path, "nodes"));
}

void reject_composition_cast_sockets(Decoder& decoder, const std::vector<StageNode>& list,
                                     const std::string& base)
{
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto node_path = base + "/" + std::to_string(i);
        if (list[i].model_socket && list[i].model_socket->cast)
            decoder.error("model.socket_cast",
                          "A cast Model Socket cannot be used inside a Composition.",
                          node_path + "/modelSocket/cast");
        reject_composition_cast_sockets(decoder, list[i].children, node_path + "/children");
    }
}

std::optional<StageNode> node(Decoder& decoder, const Json& value, const std::string& path,
                              std::size_t depth, std::size_t& count)
{
    if (!decoder.object(value, path,
                        {"id",
                         "transform",
                         "visible",
                         "bounds",
                         "zpos",
                         "zzoom",
                         "painterOrder",
                         "plane",
                         "anchor",
                         "flatten",
                         "flattenBounds",
                         "gridMesh",
                         "flattenMaterialApplication",
                         "visual",
                         "visualOutput",
                         "visualColor",
                         "sourceUv",
                         "visualClock",
                         "visualOpacity",
                         "scrollPerSecond",
                         "canvasLayout",
                         "materialApplication",
                         "mesh",
                         "model",
                         "light",
                         "compositing",
                         "deformation",
                         "audioSource",
                         "simulationSurface",
                         "particleEmitter",
                         "camera",
                         "inputRegion",
                         "inputRegions",
                         "colliders",
                         "layoutSurface",
                         "dropSurface",
                         "text",
                         "composition",
                         "children",
                         "inputs",
                         "bindings",
                         "motion",
                         "reactiveDrivers",
                         "controller",
                         "modelSocket"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", path);
    auto id =
        id_value ? decoder.id<StageNodeId>(*id_value, pointer_child(path, "id")) : std::nullopt;
    if (!id)
        return std::nullopt;
    StageNode result{*id};
    if (const auto* item = field(value, "light"))
        if (auto light = decode_light(decoder, *item, pointer_child(path, "light")))
            result.attachments.emplace_back(std::move(*light));
    if (const auto* item = field(value, "audioSource"))
        if (auto source = decode_audio_source(decoder, *item, pointer_child(path, "audioSource")))
            result.attachments.emplace_back(std::move(*source));
    if (const auto* item = field(value, "simulationSurface"))
        if (auto simulation =
                decode_simulation(decoder, *item, pointer_child(path, "simulationSurface")))
            result.attachments.emplace_back(std::move(*simulation));
    if (const auto* item = field(value, "particleEmitter"))
        if (auto emitter =
                decode_particle_emitter(decoder, *item, pointer_child(path, "particleEmitter")))
            result.attachments.emplace_back(std::move(*emitter));
    if (const auto* item = field(value, "compositing")) {
        const auto p = pointer_child(path, "compositing");
        if (decoder.object(
                *item, p, {"blendMode", "clip", "colorMatrix", "emission", "mask", "blurRadius"})) {
            Compositing compositing;
            if (const auto* mode = field(*item, "blendMode")) {
                const auto name = decoder.string(*mode, pointer_child(p, "blendMode"), true);
                const auto& modes = stage_node_registry::blend_modes;
                const auto found = std::ranges::find_if(
                    modes, [&](const auto& rule) { return name && rule.id == *name; });
                if (found != modes.end())
                    compositing.blend_mode = found->mode;
                else if (name)
                    decoder.error(k_code_enum, "Unknown Blend Mode.",
                                  pointer_child(p, "blendMode"));
            }
            if (const auto* clip = field(*item, "clip"))
                compositing.clip = rectangle(decoder, *clip, pointer_child(p, "clip"));
            if (const auto* values = field(*item, "colorMatrix")) {
                const auto matrix_path = pointer_child(p, "colorMatrix");
                auto& matrix = compositing.color_matrix.emplace();
                if (!values->is_array() || values->size() != matrix.size())
                    decoder.error(k_code_type, "Expected 20 Color Matrix values.", matrix_path);
                else
                    for (std::size_t i = 0; i < matrix.size(); ++i)
                        matrix[i] = number(decoder, values->at(i),
                                           pointer_child(matrix_path, std::to_string(i)));
            }
            if (const auto* mask = field(*item, "mask"))
                compositing.mask = decode_visual_mask(decoder, *mask, pointer_child(p, "mask"));
            if (const auto* emission = field(*item, "emission"))
                compositing.emission =
                    decode_emission(decoder, *emission, pointer_child(p, "emission"));
            if (const auto* radius = field(*item, "blurRadius"))
                compositing.blur_radius = number(decoder, *radius, pointer_child(p, "blurRadius"));
            result.attachments.emplace_back(std::move(compositing));
        }
    }
    if (const auto* item = field(value, "deformation"))
        if (auto deformation =
                decode_deformation(decoder, *item, pointer_child(path, "deformation")))
            result.attachments.emplace_back(std::move(*deformation));
    if (const auto* item = field(value, "controller"))
        if (auto decoded = stage_controller(decoder, *item, pointer_child(path, "controller")))
            result.attachments.emplace_back(std::move(*decoded));
    if (const auto* drivers = field(value, "reactiveDrivers")) {
        const auto p = pointer_child(path, "reactiveDrivers");
        if (!drivers->is_array() || drivers->size() > 64)
            decoder.error(k_code_type, "Expected at most 64 Reactive Drivers.", p);
        else
            result.reactive_drivers =
                decoder
                    .array<ReactiveDriver>(*drivers, p,
                                           [&](const Json& v, const std::string& entry) {
                                               return reactive_driver(decoder, v, entry);
                                           })
                    .value_or(std::vector<ReactiveDriver>{});
    }
    if (const auto* item = field(value, "transform"))
        result.transform = transform(decoder, *item, pointer_child(path, "transform"));
    result.visible = boolean_field(decoder, value, path, "visible", true);
    result.canvas.zpos = number_field(decoder, value, path, "zpos", 0);
    result.canvas.zzoom = boolean_field(decoder, value, path, "zzoom", true);
    if (const auto* item = field(value, "painterOrder"))
        result.canvas.painter_order =
            decoder.integer<std::int32_t>(*item, pointer_child(path, "painterOrder")).value_or(0);
    if (const auto* item = field(value, "plane"))
        result.canvas.plane = decoder
                                  .enumeration<PresentationPlane>(
                                      *item, pointer_child(path, "plane"),
                                      {{"world-background", PresentationPlane::WorldBackground},
                                       {"world-content", PresentationPlane::WorldContent},
                                       {"world-overlay", PresentationPlane::WorldOverlay}})
                                  .value_or(PresentationPlane::WorldContent);
    result.anchor = boolean_field(decoder, value, path, "anchor", false);
    result.flatten = boolean_field(decoder, value, path, "flatten", false);
    if (const auto* item = field(value, "flattenBounds"))
        result.flatten_bounds = rectangle(decoder, *item, pointer_child(path, "flattenBounds"));
    if (const auto* item = field(value, "gridMesh")) {
        const auto p = pointer_child(path, "gridMesh");
        if (decoder.object(*item, p, {"columns", "rows"})) {
            const auto dimension = [&](std::string_view key) -> std::uint16_t {
                const auto* entry = decoder.member(*item, key, p);
                return entry ? decoder.integer<std::uint16_t>(*entry, pointer_child(p, key), true)
                                   .value_or(0)
                             : 0;
            };
            result.grid_mesh = GridMesh{dimension("columns"), dimension("rows")};
        }
    }
    if (const auto* item = field(value, "flattenMaterialApplication"))
        result.flatten_material = decode_material_application(
            decoder, *item, pointer_child(path, "flattenMaterialApplication"), true);
    if (const auto* item = field(value, "bounds"))
        result.canvas_bounds = rectangle(decoder, *item, pointer_child(path, "bounds"));
    result.composition =
        reference_field<CompositionId>(decoder, value, path, "composition", "composition");
    if (const auto* values = field(value, "inputs")) {
        const auto p = pointer_child(path, "inputs");
        if (!values->is_object())
            decoder.error(k_code_type, "Expected Composition input overrides.", p);
        else
            for (const auto& entry : values->object_range()) {
                const auto name = std::string(entry.key());
                const auto& raw = entry.value();
                const auto ip = pointer_child(p, name);
                if (const auto* kind = raw.is_object() ? field(raw, "kind") : nullptr;
                    kind && kind->is_string() && kind->as_string_view() == "property") {
                    if (!decoder.object(raw, ip, {"kind", "property"}))
                        continue;
                    if (const auto* property = decoder.member(raw, "property", ip))
                        if (auto id =
                                decoder.id<PropertyId>(*property, pointer_child(ip, "property")))
                            result.input_properties.emplace(name, std::move(*id));
                } else if (auto decoded = composition_value(decoder, raw, ip))
                    result.inputs.emplace(name, std::move(*decoded));
            }
    }
    if (const auto* values = field(value, "bindings")) {
        const auto p = pointer_child(path, "bindings");
        if (!values->is_object())
            decoder.error(k_code_type, "Expected Composition input bindings.", p);
        else {
            const auto decode_endpoint =
                [&](const Json& item,
                    const std::string& ep) -> std::optional<CompositionResponseEndpoint> {
                if (item.is_number()) {
                    if (auto n = decoder.finite_number(item, ep))
                        return CompositionResponseEndpoint{*n};
                    return std::nullopt;
                }
                if (item.is_string()) {
                    if (auto color = visual_color(decoder, item, ep))
                        return CompositionResponseEndpoint{*color};
                    return std::nullopt;
                }
                if (item.is_array() && item.size() == 2) {
                    const auto* v0 = json_access::element(item, 0);
                    const auto* v1 = json_access::element(item, 1);
                    return CompositionResponseEndpoint{
                        Vec2{v0 ? number(decoder, *v0, pointer_index(ep, 0)) : 0.0f,
                             v1 ? number(decoder, *v1, pointer_index(ep, 1)) : 0.0f}};
                }
                if (item.is_array() && item.size() == 3)
                    return CompositionResponseEndpoint{vector3(decoder, item, ep)};
                decoder.error(k_code_type, "Expected a number, vec2, vec3 or color endpoint.", ep);
                return std::nullopt;
            };
            for (const auto& entry : values->object_range()) {
                const auto target = std::string(entry.key());
                const auto& raw = entry.value();
                const auto bp = pointer_child(p, target);
                if (raw.is_string()) {
                    if (auto decoded = decoder.string(raw, bp, true))
                        result.bindings.emplace(target, CompositionBinding{std::move(*decoded)});
                } else if (raw.is_object()) {
                    if (!decoder.object(raw, bp, {"input", "from", "to", "curve"}))
                        continue;
                    const auto* input_val = decoder.member(raw, "input", bp);
                    const auto* from_val = decoder.member(raw, "from", bp);
                    const auto* to_val = decoder.member(raw, "to", bp);
                    auto input = input_val
                                     ? decoder.string(*input_val, pointer_child(bp, "input"), true)
                                     : std::nullopt;
                    if (!input || !from_val || !to_val)
                        continue;
                    CompositionResponseMapping mapping{.input = *input};
                    const auto from_p = pointer_child(bp, "from");
                    if (!from_val->is_array() || from_val->size() != 2) {
                        decoder.error(k_code_type, "Expected two finite source range values.",
                                      from_p);
                        continue;
                    }
                    const auto f0 = decoder.finite_number(*json_access::element(*from_val, 0),
                                                          pointer_index(from_p, 0));
                    const auto f1 = decoder.finite_number(*json_access::element(*from_val, 1),
                                                          pointer_index(from_p, 1));
                    if (!f0 || !f1)
                        continue;
                    mapping.from = {*f0, *f1};
                    if (!(*f0 < *f1)) {
                        decoder.error(k_code_number, "Response Mapping requires from[0] < from[1].",
                                      from_p);
                        continue;
                    }
                    const auto to_p = pointer_child(bp, "to");
                    if (!to_val->is_array() || to_val->size() != 2) {
                        decoder.error(k_code_type, "Expected two target range endpoints.", to_p);
                        continue;
                    }
                    const auto t0 =
                        decode_endpoint(*json_access::element(*to_val, 0), pointer_index(to_p, 0));
                    const auto t1 =
                        decode_endpoint(*json_access::element(*to_val, 1), pointer_index(to_p, 1));
                    if (!t0 || !t1)
                        continue;
                    if (t0->index() != t1->index()) {
                        decoder.error(k_code_type,
                                      "Response Mapping endpoints must have the same type.", to_p);
                        continue;
                    }
                    mapping.to = {*t0, *t1};
                    if (const auto* curve_val = field(raw, "curve")) {
                        const auto curve_p = pointer_child(bp, "curve");
                        auto curve = material_curve_from_json(*curve_val);
                        if (!curve) {
                            decoder.error(k_code_type, "Invalid Response Mapping curve stops.",
                                          curve_p);
                            continue;
                        }
                        mapping.curve = std::move(*curve);
                    }
                    result.bindings.emplace(target, CompositionBinding{std::move(mapping)});
                } else {
                    decoder.error(k_code_type,
                                  "Expected a Composition input name or Response Mapping object.",
                                  bp);
                }
            }
        }
    }
    if (const auto* motion = field(value, "motion")) {
        const auto p = pointer_child(path, "motion");
        if (!motion->is_array() || motion->empty() || motion->size() > max_ambient_motion_entries)
            decoder.error(k_code_type, "Expected a list of 1 to 8 Ambient Motion Entries.", p);
        else {
            auto entries = decoder.array<AmbientMotionEntry>(
                *motion, p,
                [&](const Json& item, const std::string& ep) -> std::optional<AmbientMotionEntry> {
                    if (!decoder.object(item, ep, {"id", "track", "enabled", "playbackRate"}))
                        return std::nullopt;
                    const auto* id_value = decoder.member(item, "id", ep);
                    auto id = id_value ? decoder.id<AmbientMotionEntryId>(*id_value,
                                                                          pointer_child(ep, "id"))
                                       : std::nullopt;
                    if (!id)
                        return std::nullopt;
                    AmbientMotionEntry entry{.id = std::move(*id)};
                    const bool bound =
                        result.bindings.contains("motion." + entry.id.text() + ".track");
                    if (const auto* track =
                            bound ? field(item, "track") : decoder.member(item, "track", ep)) {
                        entry.track =
                            decode_motion_track_ref(decoder, *track, pointer_child(ep, "track"));
                        if (!entry.track)
                            return std::nullopt;
                    }
                    entry.enabled = boolean_field(decoder, item, ep, "enabled", true);
                    if (const auto* rate = field(item, "playbackRate"))
                        entry.playback_rate =
                            decoder.finite_number(*rate, pointer_child(ep, "playbackRate"))
                                .value_or(0);
                    return entry;
                });
            if (entries) {
                decoder.duplicate_ids(*entries, p, [](const auto& entry) { return entry.id; });
                result.motion = std::move(*entries);
            }
        }
    }
    if (field(value, "visual") || field(value, "visualOutput") || field(value, "visualColor") ||
        field(value, "sourceUv") || field(value, "materialApplication") ||
        result.bindings.contains("visual.source") || result.bindings.contains("visual.tint")) {
        core::Visual visual;
        if (const auto* item = field(value, "visual"))
            visual.source =
                decode_visual(decoder, *item, pointer_child(path, "visual"), &visual.video_audio);
        if (visual.video_audio && result.bindings.contains("visual.source"))
            decoder.error(k_code_variant, "A bound Visual source cannot have video audio.",
                          pointer_child(pointer_child(path, "visual"), "audio"));
        if (const auto* item = field(value, "visualOutput"))
            visual.surface = surface_source(decoder, *item, pointer_child(path, "visualOutput"));
        if (const auto* item = field(value, "visualColor"))
            visual.color = visual_color(decoder, *item, pointer_child(path, "visualColor"));
        if (const auto* item = field(value, "visualOpacity")) {
            const auto p = pointer_child(path, "visualOpacity");
            const auto opacity = number(decoder, *item, p);
            if (opacity < 0 || opacity > 1)
                decoder.error(k_code_number, "Visual opacity must be in [0, 1].", p);
            auto color = visual.color.value_or(Color{1, 1, 1, 1});
            color.a *= opacity;
            visual.color = color;
        }
        if (const auto* item = field(value, "visualClock"))
            visual.clock =
                decoder
                    .enumeration<LayoutClockDomain>(
                        *item, pointer_child(path, "visualClock"),
                        {{"gameplay", LayoutClockDomain::Gameplay},
                         {"unscaled-presentation", LayoutClockDomain::UnscaledPresentation}})
                    .value_or(LayoutClockDomain::Gameplay);
        if (const auto* item = field(value, "scrollPerSecond")) {
            const auto p = pointer_child(path, "scrollPerSecond");
            if (item->is_array() && item->size() == 2) {
                const auto* s0 = json_access::element(*item, 0);
                const auto* s1 = json_access::element(*item, 1);
                visual.scroll_per_second = {s0 ? number(decoder, *s0, pointer_index(p, 0)) : 0.0f,
                                            s1 ? number(decoder, *s1, pointer_index(p, 1)) : 0.0f};
            } else
                decoder.error(k_code_type, "Expected two finite scroll components.", p);
        }
        if (const auto* item = field(value, "sourceUv")) {
            visual.source_uv = rectangle(decoder, *item, pointer_child(path, "sourceUv"));
            if (!visual.source && !visual.surface && !result.bindings.contains("visual.source"))
                decoder.error(k_code_variant, "Raster source UVs require a Visual source.",
                              pointer_child(path, "sourceUv"));
        }
        visual.material = material(decoder, value, path);
        if (result.canvas_bounds)
            visual.bounds = *result.canvas_bounds;
        result.attachments.emplace_back(std::move(visual));
    }
    std::optional<Mesh> mesh;
    if (const auto* item = field(value, "mesh")) {
        const auto p = pointer_child(path, "mesh");
        if (decoder.object(*item, p,
                           {"primitive", "size", "texture", "output", "materialApplication",
                            "transparent", "castShadows", "receiveShadows"})) {
            const auto* primitive = decoder.member(*item, "primitive", p);
            auto kind = primitive
                            ? decoder.enumeration<MeshPrimitive>(
                                  *primitive, pointer_child(p, "primitive"),
                                  {{"box", MeshPrimitive::Box}, {"plane", MeshPrimitive::Plane}})
                            : std::nullopt;
            if (kind) {
                mesh = Mesh{*kind};
                mesh->texture = reference_field<AssetId>(decoder, *item, p, "texture", "asset");
                if (const auto* output = field(*item, "output"))
                    mesh->surface = surface_source(decoder, *output, pointer_child(p, "output"));
                mesh->material = material(decoder, *item, p);
                mesh->transparent = boolean_field(decoder, *item, p, "transparent", false);
                if (mesh->material && field(*item, "transparent"))
                    decoder.error(k_code_variant,
                                  "Mesh Material owns transparency through its alpha mode.", p);
                mesh->cast_shadows =
                    boolean_field(decoder, *item, p, "castShadows", !mesh->transparent);
                mesh->receive_shadows = boolean_field(decoder, *item, p, "receiveShadows", true);
                if (mesh->transparent && mesh->cast_shadows)
                    decoder.error(k_code_variant, "Blend-only Mesh cannot cast shadows.", p);
                if (const auto* size = field(*item, "size"))
                    mesh->size = vector3(decoder, *size, pointer_child(p, "size"));
                result.attachments.emplace_back(*mesh);
            }
        }
    }
    if (const auto* item = field(value, "model"))
        if (auto model = decode_model(decoder, *item, pointer_child(path, "model")))
            result.attachments.emplace_back(std::move(*model));
    if (const auto* item = field(value, "camera")) {
        if (id->text() == "inherit") {
            decoder.error("spatial.reserved_camera_id",
                          "Camera node ID 'inherit' is reserved for Room mount policy",
                          pointer_child(path, "id"));
            return std::nullopt;
        }
        if (auto decoded = camera(decoder, *item, pointer_child(path, "camera")))
            result.attachments.emplace_back(*decoded);
    }
    const auto decode_region = [&](const Json* item, const std::string& p, bool named) {
        if (decoder.object(*item, p,
                           {"shape", "rect", "minimum", "maximum", "alphaMask", "alphaThreshold",
                            "sampleVisualAlpha", "target", "signal", "polygon", "hitTolerance",
                            "inputOrder", "id", "maskMode", "maskIndex", "highlight", "cursor",
                            "modelNode"})) {
            const auto* shape_value = decoder.member(*item, "shape", p);
            const auto shape = shape_value ? decoder.string(*shape_value, pointer_child(p, "shape"))
                                           : std::nullopt;
            InputRegion region{InputRegionId::create(id->text()).value(), Rect{0, 0, 1, 1}};
            if (const auto* selector = field(*item, "modelNode")) {
                const auto sp = pointer_child(p, "modelNode");
                const auto name = decoder.string(*selector, sp, true);
                const auto owner = std::ranges::find_if(result.attachments, [](const auto& a) {
                    return std::holds_alternative<Model>(a);
                });
                if (owner != result.attachments.end() && name) {
                    auto& model = std::get<Model>(*owner);
                    region.model_node = model.resolve_node(*name);
                    if (region.model_node && model.playback_catalog) {
                        auto ancestry =
                            model_tracking_ancestry(*model.playback_catalog, *region.model_node);
                        if (ancestry)
                            model.playback_catalog->gameplay_tracked_ancestors.insert(
                                ancestry->begin(), ancestry->end());
                        else
                            region.model_node.reset();
                    } else
                        region.model_node.reset();
                }
                if (!region.model_node)
                    decoder.error("model.tracked_region_target",
                                  "Missing or ambiguous tracked Model Node.", sp);
                if (shape != "rect" && shape != "box")
                    decoder.error("model.tracked_region_shape",
                                  "Tracked regions require explicit rect or box geometry.", p);
            }
            if (named) {
                const auto* region_id = decoder.member(*item, "id", p);
                if (!region_id)
                    return;
                const auto decoded = decoder.id<InputRegionId>(*region_id, pointer_child(p, "id"));
                if (!decoded)
                    return;
                region.id = *decoded;
            } else if (field(*item, "id")) {
                decoder.error(k_code_variant, "Named Input Regions require inputRegions.", p);
            }
            if (shape == "bounds" || shape == "polygon" || shape == "normalized-rect") {
                if (mesh && mesh->primitive == MeshPrimitive::Box)
                    region.shape =
                        InputBox{{-mesh->size.x / 2, -mesh->size.y / 2, -mesh->size.z / 2},
                                 {mesh->size.x / 2, mesh->size.y / 2, mesh->size.z / 2}};
                else if (mesh)
                    region.shape =
                        Rect{-mesh->size.x / 2, -mesh->size.y / 2, mesh->size.x, mesh->size.y};
                else if (result.canvas_bounds) {
                    region.shape = *result.canvas_bounds;
                    region.canvas_bounds_linked = true;
                }
                if (shape != "bounds" && (!std::holds_alternative<Rect>(region.shape) ||
                                          (!mesh && !result.canvas_bounds)))
                    decoder.error(k_code_variant, "Normalized Input Region requires planar bounds.",
                                  p);
                if (shape == "polygon") {
                    const auto* points = decoder.member(*item, "polygon", p);
                    const auto pp = pointer_child(p, "polygon");
                    if (points && (!points->is_array() || points->size() < 3 ||
                                   points->size() > max_input_region_polygon_vertices)) {
                        decoder.error(k_code_type, "Expected 3–128 polygon vertices.", pp);
                    } else if (points) {
                        for (std::size_t i = 0; i < points->size(); ++i) {
                            const auto* point_ptr = json_access::element(*points, i);
                            if (!point_ptr)
                                continue;
                            const auto& point = *point_ptr;
                            const auto ip = pointer_index(pp, i);
                            if (!point.is_array() || point.size() != 2) {
                                decoder.error(k_code_type, "Expected two UV coordinates.", ip);
                                continue;
                            }
                            const auto* p0 = json_access::element(point, 0);
                            const auto* p1 = json_access::element(point, 1);
                            region.polygon.push_back(
                                {p0 ? number(decoder, *p0, pointer_index(ip, 0)) : 0.0f,
                                 p1 ? number(decoder, *p1, pointer_index(ip, 1)) : 0.0f});
                        }
                    }
                } else if (shape == "normalized-rect") {
                    if (const auto* entry = decoder.member(*item, "rect", p)) {
                        const auto r = rectangle(decoder, *entry, pointer_child(p, "rect"));
                        if (!(r.width > 0 && r.height > 0 && r.x >= 0 && r.y >= 0 &&
                              r.x + r.width <= 1 && r.y + r.height <= 1))
                            decoder.error(k_code_number, "Expected normalized rectangle in [0, 1].",
                                          pointer_child(p, "rect"));
                        region.polygon = {{r.x, r.y},
                                          {r.x + r.width, r.y},
                                          {r.x + r.width, r.y + r.height},
                                          {r.x, r.y + r.height}};
                    }
                }
            } else if (shape == "rect") {
                if (const auto* rect = decoder.member(*item, "rect", p))
                    region.shape = rectangle(decoder, *rect, pointer_child(p, "rect"));
            } else if (shape == "box") {
                const auto* minimum = decoder.member(*item, "minimum", p);
                const auto* maximum = decoder.member(*item, "maximum", p);
                if (minimum && maximum)
                    region.shape =
                        InputBox{vector3(decoder, *minimum, pointer_child(p, "minimum")),
                                 vector3(decoder, *maximum, pointer_child(p, "maximum"))};
            } else {
                decoder.error(k_code_variant, "Unknown spatial Input Region shape.", p);
            }
            if ((shape != "rect" && shape != "normalized-rect" && field(*item, "rect")) ||
                (shape != "polygon" && field(*item, "polygon")) ||
                (shape != "box" && (field(*item, "minimum") || field(*item, "maximum"))))
                decoder.error(k_code_variant, "Input Region geometry does not match its shape.", p);
            region.alpha_mask = reference_field<AssetId>(decoder, *item, p, "alphaMask", "asset");
            region.alpha_threshold = number_field(decoder, *item, p, "alphaThreshold", 0.5f);
            if (const auto* mode = field(*item, "maskMode"))
                region.mask_mode = decoder
                                       .enumeration<InputMaskMode>(
                                           *mode, pointer_child(p, "maskMode"),
                                           {{"alpha", InputMaskMode::Alpha},
                                            {"alpha-or-luminance", InputMaskMode::AlphaOrLuminance},
                                            {"indexed", InputMaskMode::Indexed}})
                                       .value_or(InputMaskMode::Alpha);
            if (const auto* key = field(*item, "maskIndex"))
                region.mask_index = decoder.unsigned_integer<std::uint8_t>(
                    *key, pointer_child(p, "maskIndex"), true);
            if (const auto* entry = field(*item, "highlight"))
                if (auto decoded =
                        decode_region_highlight(decoder, *entry, pointer_child(p, "highlight")))
                    region.highlight = std::move(*decoded);
            region.sample_visual_alpha =
                boolean_field(decoder, *item, p, "sampleVisualAlpha", false);
            if (const auto* entry = field(*item, "cursor"))
                region.cursor = decode_region_cursor(decoder, *entry, pointer_child(p, "cursor"));
            if (named && region.alpha_mask && region.sample_visual_alpha)
                decoder.error(k_code_variant, "Explicit and visual-alpha masks are exclusive.", p);
            region.hit_tolerance_px = number_field(decoder, *item, p, "hitTolerance", 0);
            if (const auto* order = field(*item, "inputOrder"))
                region.input_order =
                    decoder.integer<std::int32_t>(*order, pointer_child(p, "inputOrder"))
                        .value_or(0);
            if (const auto* entry = field(*item, "target"))
                region.target = target(decoder, *entry, pointer_child(p, "target"));
            if (const auto* entry = field(*item, "signal"))
                region.signal = composition_signal(decoder, *entry, pointer_child(p, "signal"));
            if (named)
                region.admits_input = region.target.has_value() || region.signal.has_value() ||
                                      field(value, "layoutSurface") != nullptr;
            // Named planar coverage is expressed in the displayed Visual's
            // local bounds. Preserve the raster crop for CPU alpha and
            // highlight sampling instead of interpreting it as the full image.
            if (!mesh && (field(value, "sourceUv") ||
                          (named && (region.has_highlight() || region.sample_visual_alpha)))) {
                const auto owner = std::ranges::find_if(result.attachments, [](const auto& a) {
                    return std::holds_alternative<core::Visual>(a);
                });
                if (owner != result.attachments.end())
                    if (const auto* bounds = std::get_if<Rect>(&region.shape)) {
                        const auto& visual = std::get<core::Visual>(*owner);
                        const auto& uv = visual.source_uv;
                        const auto& full = visual.bounds;
                        if (full.width > 0 && full.height > 0)
                            region.source_uv = {uv.x + (bounds->x - full.x) / full.width * uv.width,
                                                uv.y +
                                                    (bounds->y - full.y) / full.height * uv.height,
                                                bounds->width / full.width * uv.width,
                                                bounds->height / full.height * uv.height};
                    }
            }
            result.attachments.emplace_back(std::move(region));
        }
    };
    if (const auto* item = field(value, "inputRegion"))
        decode_region(item, pointer_child(path, "inputRegion"), false);
    if (const auto* items = field(value, "inputRegions")) {
        const auto p = pointer_child(path, "inputRegions");
        if (field(value, "inputRegion"))
            decoder.error(k_code_variant, "Use either inputRegion or inputRegions, not both.", p);
        if (!items->is_array() || items->size() > 128)
            decoder.error(k_code_type, "Expected at most 128 named Input Regions.", p);
        else
            for (std::size_t i = 0; i < items->size(); ++i)
                if (const auto* elem = json_access::element(*items, i))
                    decode_region(elem, pointer_index(p, i), true);
    }
    if (const auto* items = field(value, "colliders")) {
        const auto p = pointer_child(path, "colliders");
        if (!items->is_array() || items->size() > max_stage_node_colliders)
            decoder.error(k_code_type, "Expected at most 128 Colliders.", p);
        else
            for (std::size_t i = 0; i < items->size(); ++i)
                if (const auto* item = json_access::element(*items, i))
                    if (auto collider = decode_collider(decoder, *item, pointer_index(p, i)))
                        result.attachments.emplace_back(std::move(*collider));
    }
    if (const auto* item = field(value, "layoutSurface")) {
        const auto p = pointer_child(path, "layoutSurface");
        if (decoder.object(*item, p,
                           {"layout", "surface", "width", "height", "materialApplication"})) {
            auto layout = reference_field<LayoutId>(decoder, *item, p, "layout", "layout", true);
            const auto* surface_value = decoder.member(*item, "surface", p);
            auto surface = surface_value ? decoder.id<RenderSurfaceId>(*surface_value,
                                                                       pointer_child(p, "surface"))
                                         : std::nullopt;
            const auto* width_value = decoder.member(*item, "width", p);
            const auto* height_value = decoder.member(*item, "height", p);
            auto width = width_value ? decoder.integer<std::uint32_t>(*width_value,
                                                                      pointer_child(p, "width"))
                                     : std::nullopt;
            auto height = height_value ? decoder.integer<std::uint32_t>(*height_value,
                                                                        pointer_child(p, "height"))
                                       : std::nullopt;
            if (width && (*width == 0 || *width > core::max_stage_surface_axis))
                decoder.error(k_code_type, "LayoutSurface width must be an integer in [1, 8192].",
                              pointer_child(p, "width"));
            if (height && (*height == 0 || *height > core::max_stage_surface_axis))
                decoder.error(k_code_type, "LayoutSurface height must be an integer in [1, 8192].",
                              pointer_child(p, "height"));
            if (width && height && *width > 0 && *height > 0 &&
                *width <= core::max_stage_surface_axis && *height <= core::max_stage_surface_axis &&
                !core::valid_layout_surface_size(*width, *height))
                decoder.error(k_code_type, "A surface can have at most 16777216 pixels.", p);
            if (layout && surface && width && height &&
                core::valid_layout_surface_size(*width, *height))
                result.attachments.emplace_back(
                    LayoutSurface{*layout, *surface, *width, *height, material(decoder, *item, p)});
        }
    }
    if (const auto* item = field(value, "dropSurface"))
        if (auto surface = drop_surface(decoder, *item, pointer_child(path, "dropSurface")))
            result.attachments.emplace_back(std::move(*surface));
    if (const auto* item = field(value, "canvasLayout")) {
        const auto p = pointer_child(path, "canvasLayout");
        if (decoder.object(*item, p,
                           {"layout", "mode", "condition", "order", "duringModalActivity"})) {
            auto layout = reference_field<LayoutId>(decoder, *item, p, "layout", "layout", true);
            const auto* mode = decoder.member(*item, "mode", p);
            auto screen = mode ? decoder.enumeration<bool>(*mode, pointer_child(p, "mode"),
                                                           {{"screen", true}, {"bounds", false}})
                               : std::nullopt;
            bool valid = false;
            auto condition = decode_optional_condition(decoder, *item, p, valid);
            if (layout && screen && valid) {
                auto order = result.canvas.painter_order;
                if (const auto* raw = field(*item, "order"))
                    order = decoder.integer<std::int32_t>(*raw, pointer_child(p, "order"))
                                .value_or(order);
                auto modal = LayoutDuringModalActivity::Hide;
                if (const auto* raw = field(*item, "duringModalActivity"))
                    modal = decoder
                                .enumeration<LayoutDuringModalActivity>(
                                    *raw, pointer_child(p, "duringModalActivity"),
                                    {{"hide", LayoutDuringModalActivity::Hide},
                                     {"visible", LayoutDuringModalActivity::Visible}})
                                .value_or(modal);
                result.canvas_layout = StageNode::CanvasLayout{
                    *layout, *screen, condition.value_or(Condition{}), order, modal};
            }
        }
    }
    if (const auto* item = field(value, "text")) {
        const auto p = pointer_child(path, "text");
        if (decoder.object(*item, p,
                           {"content", "style", "bounds", "alignment", "wrap", "reveal",
                            "revealFeatherGlyphs", "pixelsPerMeter"})) {
            const auto* content = decoder.member(*item, "content", p);
            const auto* bounds = decoder.member(*item, "bounds", p);
            if (content && bounds) {
                if (auto decoded = decode_text(decoder, *content, pointer_child(p, "content"))) {
                    StageText text{std::move(*decoded)};
                    text.bounds = rectangle(decoder, *bounds, pointer_child(p, "bounds"));
                    if (const auto* style = field(*item, "style"))
                        text.style = decoder.id<TextStyleId>(*style, pointer_child(p, "style"));
                    if (const auto* alignment = field(*item, "alignment"))
                        text.alignment = decoder
                                             .enumeration<StageTextAlignment>(
                                                 *alignment, pointer_child(p, "alignment"),
                                                 {{"start", StageTextAlignment::Start},
                                                  {"center", StageTextAlignment::Center},
                                                  {"end", StageTextAlignment::End}})
                                             .value_or(StageTextAlignment::Start);
                    if (const auto* wrap = field(*item, "wrap"))
                        text.wrap = decoder
                                        .enumeration<StageTextWrap>(
                                            *wrap, pointer_child(p, "wrap"),
                                            {{"none", StageTextWrap::None},
                                             {"word", StageTextWrap::Word},
                                             {"character", StageTextWrap::Character}})
                                        .value_or(StageTextWrap::Word);
                    const auto read_number = [&](const char* key, double fallback) {
                        const auto* entry = field(*item, key);
                        return entry ? decoder.finite_number(*entry, pointer_child(p, key))
                                           .value_or(fallback)
                                     : fallback;
                    };
                    text.reveal = read_number("reveal", 1.0);
                    text.reveal_feather_glyphs = read_number("revealFeatherGlyphs", 1.0);
                    text.pixels_per_meter = read_number("pixelsPerMeter", 100.0);
                    result.attachments.emplace_back(std::move(text));
                }
            }
        }
    }
    if (const auto* item = field(value, "children"))
        result.children = nodes(decoder, *item, pointer_child(path, "children"), depth + 1, count);
    if (const auto* item = field(value, "modelSocket")) {
        const auto p = pointer_child(path, "modelSocket");
        if (decoder.object(*item, p, {"binding", "bone", "cast"})) {
            const auto* binding = field(*item, "binding");
            const auto* bone = field(*item, "bone");
            const auto* cast_value = field(*item, "cast");
            std::optional<StageCastEntryId> cast_id;
            if (cast_value)
                cast_id = decoder.id<StageCastEntryId>(*cast_value, pointer_child(p, "cast"));
            if (!binding == !bone)
                decoder.error(k_code_variant, "A Model Socket names one binding or one bone.", p);
            else if (auto key =
                         decoder.string(binding ? *binding : *bone,
                                        pointer_child(p, binding ? "binding" : "bone"), true))
                result.model_socket =
                    ModelSocket{binding ? ModelSocket::Target::Binding : ModelSocket::Target::Bone,
                                std::move(*key), 0, std::move(cast_id)};
        }
    }
    resolve_model_sockets(decoder, result, path);
    return result;
}

std::vector<StageNode> nodes(Decoder& decoder, const Json& value, const std::string& path,
                             std::size_t depth, std::size_t& count)
{
    if (!value.is_array() || (!value.empty() && depth >= max_stage_node_depth) ||
        value.size() > max_expanded_stage_nodes - count) {
        decoder.error(k_code_type, "Spatial node array exceeds its bounded hierarchy.", path);
        return {};
    }
    count += value.size();
    auto result =
        decoder.array<StageNode>(value, path, [&](const Json& child, const std::string& p) {
            return node(decoder, child, p, depth, count);
        });
    return result.value_or(std::vector<StageNode>{});
}

std::optional<StageNodePath> node_path(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!value.is_array() || value.empty() || value.size() > max_stage_node_depth) {
        decoder.error(k_code_type, "Expected a bounded, nonempty Stage Node path.", path);
        return std::nullopt;
    }
    return decoder.array<StageNodeId>(value, path, [&](const Json& item, const std::string& p) {
        return decoder.id<StageNodeId>(item, p);
    });
}

std::optional<StageNodePath> motion_target(Decoder& decoder, const Json& value,
                                           const std::string& path)
{
    if (value == "self")
        return StageNodePath{};
    return node_path(decoder, value, path);
}

template<class E>
E motion_enum(Decoder& decoder, const Json& value, const std::string& path, std::string_view name,
              E fallback, std::initializer_list<std::pair<std::string_view, E>> entries)
{
    const auto* item = field(value, name);
    return item ? decoder.enumeration<E>(*item, pointer_child(path, name), entries)
                      .value_or(fallback)
                : fallback;
}

std::int64_t motion_time(Decoder& decoder, const Json& value, const std::string& path,
                         std::string_view name, bool required = true)
{
    const auto* item = required ? decoder.member(value, name, path) : field(value, name);
    if (!item)
        return 0;
    const auto p = pointer_child(path, name);
    auto n = decoder.integer<std::int64_t>(*item, p);
    if (n && (*n < 0 || *n > max_motion_time_ms)) {
        decoder.error(k_code_number, "Motion time exceeds its integer millisecond range.", p);
        return 0;
    }
    return n.value_or(0);
}

LayoutClockDomain motion_clock(Decoder& decoder, const Json& value, const std::string& path)
{
    return motion_enum(decoder, value, path, "clock", LayoutClockDomain::Gameplay,
                       {{"gameplay", LayoutClockDomain::Gameplay},
                        {"unscaled", LayoutClockDomain::UnscaledPresentation}});
}

MotionEasing motion_easing(Decoder& decoder, const Json& value, const std::string& path)
{
    using E = MotionEasingPreset;
    if (value.is_object()) {
        if (!decoder.object(value, path, {"x1", "y1", "x2", "y2"}))
            return E::Linear;
        const auto component = [&](std::string_view name) {
            const auto* v = decoder.member(value, name, path);
            return v ? decoder.finite_number(*v, pointer_child(path, name)).value_or(0) : 0.;
        };
        return MotionBezier{component("x1"), component("y1"), component("x2"), component("y2")};
    }
    return decoder
        .enumeration<E>(value, path,
                        {{"linear", E::Linear},
                         {"quadratic-in", E::QuadraticIn},
                         {"quadratic-out", E::QuadraticOut},
                         {"quadratic-in-out", E::QuadraticInOut},
                         {"cubic-in", E::CubicIn},
                         {"cubic-out", E::CubicOut},
                         {"cubic-in-out", E::CubicInOut},
                         {"quartic-in", E::QuarticIn},
                         {"quartic-out", E::QuarticOut},
                         {"quartic-in-out", E::QuarticInOut},
                         {"quintic-in", E::QuinticIn},
                         {"quintic-out", E::QuinticOut},
                         {"quintic-in-out", E::QuinticInOut},
                         {"sine-in", E::SineIn},
                         {"sine-out", E::SineOut},
                         {"sine-in-out", E::SineInOut},
                         {"exponential-in", E::ExponentialIn},
                         {"exponential-out", E::ExponentialOut},
                         {"exponential-in-out", E::ExponentialInOut},
                         {"circular-in", E::CircularIn},
                         {"circular-out", E::CircularOut},
                         {"circular-in-out", E::CircularInOut},
                         {"back-in", E::BackIn},
                         {"back-out", E::BackOut},
                         {"back-in-out", E::BackInOut},
                         {"bounce-in", E::BounceIn},
                         {"bounce-out", E::BounceOut},
                         {"bounce-in-out", E::BounceInOut},
                         {"elastic-in", E::ElasticIn},
                         {"elastic-out", E::ElasticOut},
                         {"elastic-in-out", E::ElasticInOut}})
        .value_or(E::Linear);
}

template<std::size_t N>
std::array<double, N> motion_vector(Decoder& decoder, const Json& value, const std::string& path)
{
    std::array<double, N> result{};
    for (std::size_t i = 0; i < N; ++i) {
        const auto* elem = json_access::element(value, i);
        result[i] = elem ? decoder.finite_number(*elem, pointer_index(path, i)).value_or(0) : 0;
    }
    return result;
}

std::optional<MotionValue> motion_value(Decoder& decoder, const Json& value,
                                        const std::string& path, MotionProperty property)
{
    switch (property) {
    case MotionProperty::Position:
    case MotionProperty::Scale:
    case MotionProperty::Pivot:
        return vector3(decoder, value, path);
    case MotionProperty::Rotation:
        return euler_yxz_degrees(vector3(decoder, value, path));
    case MotionProperty::Visible:
        if (auto v = decoder.boolean(value, path))
            return *v;
        return std::nullopt;
    case MotionProperty::Opacity:
    case MotionProperty::TextReveal:
    case MotionProperty::LightIntensity:
    case MotionProperty::LightRange:
    case MotionProperty::LightInnerConeAngle:
    case MotionProperty::LightOuterConeAngle:
    case MotionProperty::ModelMorphWeight:
    case MotionProperty::CharacterExpression:
        if (auto v = decoder.finite_number(value, path))
            return *v;
        return std::nullopt;
    case MotionProperty::GazeEyeOffset: {
        if (!value.is_array() || value.size() != 2) {
            decoder.error(k_code_type, "Expected a yaw and pitch pair.", path);
            return std::nullopt;
        }
        const auto yaw = decoder.finite_number(value[0], pointer_index(path, 0));
        const auto pitch = decoder.finite_number(value[1], pointer_index(path, 1));
        if (yaw && pitch)
            return std::array<double, 2>{*yaw, *pitch};
        return std::nullopt;
    }
    case MotionProperty::ModelClip:
        return std::nullopt;
    case MotionProperty::LightColor:
    case MotionProperty::LightGroundColor: {
        const auto text = decoder.string(value, path);
        if (text && text->size() == 7) {
            if (const auto color = parse_light_color(*text)) {
                const auto linear = [](double c) {
                    return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4);
                };
                return std::array<double, 3>{linear(color->r), linear(color->g), linear(color->b)};
            }
        }
        decoder.error(k_code_type, "Expected a Light color in #rrggbb form.", path);
        return std::nullopt;
    }
    case MotionProperty::MaterialParameter:
    case MotionProperty::StageParameter:
    case MotionProperty::CompositionInput:
        if (value.is_number()) {
            if (auto v = decoder.finite_number(value, path))
                return *v;
        } else if (value.is_array()) {
            switch (value.size()) {
            case 2:
                return motion_vector<2>(decoder, value, path);
            case 3:
                return motion_vector<3>(decoder, value, path);
            case 4:
                return motion_vector<4>(decoder, value, path);
            }
        } else if (value.is_object()) {
            decoder.object(value, path, {"r", "g", "b", "a"});
            const auto component = [&](std::string_view name) {
                const auto* v = decoder.member(value, name, path);
                return v ? decoder.finite_number(*v, pointer_child(path, name)).value_or(0) : 0.;
            };
            return MaterialColorValue{component("r"), component("g"), component("b"),
                                      component("a")};
        }
        decoder.error(k_code_type, "Expected a numeric or RGBA Motion Track parameter.", path);
        return std::nullopt;
    }
    return std::nullopt;
}

struct MotionDecodeBudget {
    std::size_t segments = 0, frames = 0;
};

std::optional<MotionSegment> motion_segment(Decoder& decoder, const Json& value,
                                            const std::string& path, unsigned depth,
                                            MotionDecodeBudget& budget)
{
    if (depth > 16 || budget.segments >= 64) {
        decoder.error("motion.complexity_limit", "Motion Track segment limit exceeded.", path);
        return std::nullopt;
    }
    ++budget.segments;
    const auto* type_value = decoder.member(value, "type", path);
    auto type =
        type_value ? decoder.string(*type_value, pointer_child(path, "type")) : std::nullopt;
    if (!type)
        return std::nullopt;
    const auto duration = motion_time(decoder, value, path, "durationMs");
    if (*type == "wait") {
        if (!decoder.object(value, path, {"type", "durationMs"}))
            return std::nullopt;
        return MotionSegment{duration, MotionWait{}};
    }
    if (*type == "modelClip") {
        if (!decoder.object(value, path,
                            {"type", "durationMs", "target", "clipAsset", "clip", "layer", "mode",
                             "layerMask", "loop", "playbackRate", "weight", "fadeInMs",
                             "fadeOutMs"}))
            return std::nullopt;
        const auto* raw_target = decoder.member(value, "target", path);
        const auto* raw_asset = decoder.member(value, "clipAsset", path);
        auto target = raw_target
                          ? motion_target(decoder, *raw_target, pointer_child(path, "target"))
                          : std::nullopt;
        auto asset = raw_asset ? decode_reference<AssetId>(
                                     decoder, *raw_asset, pointer_child(path, "clipAsset"), "asset")
                               : std::nullopt;
        if (!target || !asset)
            return std::nullopt;
        MotionModelClip clip{std::move(*target), std::move(*asset)};
        if (const auto* name = field(value, "clip"))
            clip.clip = decoder.string(*name, pointer_child(path, "clip"), true);
        if (const auto* mask = field(value, "layerMask"))
            clip.layer_mask = decoder.string(*mask, pointer_child(path, "layerMask"), true);
        if (const auto* layer = field(value, "layer")) {
            const auto number = decoder.integer<std::uint8_t>(*layer, pointer_child(path, "layer"));
            if (!number || *number >= 8) {
                decoder.error(k_code_number, "Model Clip layer must be in [0, 7].", path);
                return std::nullopt;
            }
            clip.layer = static_cast<std::uint8_t>(*number);
        }
        clip.additive = motion_enum(decoder, value, path, "mode", false,
                                    {{"override", false}, {"additive", true}});
        clip.loop = motion_enum(decoder, value, path, "loop", MotionTrackLoop::Once,
                                {{"once", MotionTrackLoop::Once}, {"loop", MotionTrackLoop::Loop}});
        if (const auto* rate = field(value, "playbackRate"))
            clip.playback_rate =
                decoder.finite_number(*rate, pointer_child(path, "playbackRate")).value_or(0);
        if (const auto* weight = field(value, "weight"))
            clip.weight =
                decoder.finite_number(*weight, pointer_child(path, "weight")).value_or(-1);
        if (field(value, "fadeInMs"))
            clip.fade_in_ms = motion_time(decoder, value, path, "fadeInMs");
        if (field(value, "fadeOutMs"))
            clip.fade_out_ms = motion_time(decoder, value, path, "fadeOutMs");
        return MotionSegment{duration, std::move(clip)};
    }
    if (*type == "keyframes" || *type == "oscillate") {
        const auto* target_value = decoder.member(value, "target", path);
        auto target = target_value
                          ? motion_target(decoder, *target_value, pointer_child(path, "target"))
                          : std::nullopt;
        if (!target)
            return std::nullopt;
        if (*type == "oscillate") {
            if (!decoder.object(value, path,
                                {"type", "durationMs", "target", "kind", "amplitude", "periodMs",
                                 "phaseOffsetMs", "space", "clock", "parameter"}))
                return std::nullopt;
            const auto* kind_value = decoder.member(value, "kind", path);
            const auto* amp = decoder.member(value, "amplitude", path);
            auto kind = kind_value
                            ? decoder.enumeration<MotionOscillationKind>(
                                  *kind_value, pointer_child(path, "kind"),
                                  {{"horizontal", MotionOscillationKind::Horizontal},
                                   {"vertical", MotionOscillationKind::Vertical},
                                   {"scale", MotionOscillationKind::Scale},
                                   {"parameter", MotionOscillationKind::Parameter},
                                   {"compositionInput", MotionOscillationKind::CompositionInput}})
                            : std::nullopt;
            auto amplitude =
                amp ? decoder.finite_number(*amp, pointer_child(path, "amplitude")) : std::nullopt;
            if (!kind || !amplitude)
                return std::nullopt;
            std::string parameter;
            if (const auto* item = field(value, "parameter"))
                parameter =
                    decoder.string(*item, pointer_child(path, "parameter"), true).value_or("");
            return MotionSegment{
                duration,
                MotionOscillate{std::move(*target), *kind, *amplitude,
                                motion_time(decoder, value, path, "periodMs"),
                                motion_time(decoder, value, path, "phaseOffsetMs", false),
                                motion_enum(decoder, value, path, "space", MotionSpace::Local,
                                            {{"local", MotionSpace::Local},
                                             {"viewport", MotionSpace::Viewport}}),
                                motion_clock(decoder, value, path), std::move(parameter)}};
        }
        if (!decoder.object(value, path,
                            {"type", "durationMs", "target", "property", "parameter", "frames",
                             "modelNode", "modelMorph", "expression"}))
            return std::nullopt;
        const auto* property_value = decoder.member(value, "property", path);
        const auto* frames_value = decoder.member(value, "frames", path);
        using P = MotionProperty;
        auto property =
            property_value
                ? decoder.enumeration<P>(*property_value, pointer_child(path, "property"),
                                         {{"position", P::Position},
                                          {"rotationDeg", P::Rotation},
                                          {"scale", P::Scale},
                                          {"pivot", P::Pivot},
                                          {"visible", P::Visible},
                                          {"opacity", P::Opacity},
                                          {"textReveal", P::TextReveal},
                                          {"lightColor", P::LightColor},
                                          {"lightGroundColor", P::LightGroundColor},
                                          {"lightIntensity", P::LightIntensity},
                                          {"lightRange", P::LightRange},
                                          {"lightInnerConeAngle", P::LightInnerConeAngle},
                                          {"lightOuterConeAngle", P::LightOuterConeAngle},
                                          {"model-morph-weight", P::ModelMorphWeight},
                                          {"characterExpression", P::CharacterExpression},
                                          {"gazeEyeOffset", P::GazeEyeOffset},
                                          {"materialParameter", P::MaterialParameter},
                                          {"stageParameter", P::StageParameter},
                                          {"compositionInput", P::CompositionInput}})
                : std::nullopt;
        if (!property || !frames_value)
            return std::nullopt;
        if (!frames_value->is_array() || frames_value->size() > 256 - budget.frames) {
            decoder.error("motion.complexity_limit", "Motion Track keyframe limit exceeded.", path);
            return std::nullopt;
        }
        budget.frames += frames_value->size();
        const bool expression = *property == P::CharacterExpression;
        if (expression != (field(value, "expression") != nullptr) ||
            (is_avatar_motion_property(*property) &&
             (field(value, "parameter") || field(value, "modelNode") ||
              field(value, "modelMorph")))) {
            decoder.error("motion.avatar_selector", "Expression selector does not match property.",
                          path);
            return std::nullopt;
        }
        std::string parameter;
        const auto* parameter_field = expression ? "expression" : "parameter";
        if (const auto* item = field(value, parameter_field))
            parameter =
                decoder.string(*item, pointer_child(path, parameter_field), true).value_or("");
        std::optional<std::string> model_node;
        const bool morph = *property == P::ModelMorphWeight;
        if ((morph && field(value, "modelNode")) || (!morph && field(value, "modelMorph"))) {
            decoder.error("motion.model_target_invalid", "Model selector does not match property.",
                          path);
            return std::nullopt;
        }
        const auto* selector = morph ? "modelMorph" : "modelNode";
        if (const auto* item = field(value, selector))
            model_node = decoder.string(*item, pointer_child(path, selector), true);
        if (morph && !model_node) {
            decoder.error("motion.model_target_invalid", "Model morph selector is required.", path);
            return std::nullopt;
        }
        auto frames = decoder.array<MotionKeyframe>(
            *frames_value, pointer_child(path, "frames"),
            [&](const Json& frame, const std::string& p) -> std::optional<MotionKeyframe> {
                if (!decoder.object(frame, p, {"timeMs", "value", "easing"}))
                    return std::nullopt;
                const auto time = motion_time(decoder, frame, p, "timeMs");
                const auto* item = decoder.member(frame, "value", p);
                auto decoded =
                    item ? motion_value(decoder, *item, pointer_child(p, "value"), *property)
                         : std::nullopt;
                if (!decoded)
                    return std::nullopt;
                const auto* ease = field(frame, "easing");
                return MotionKeyframe{
                    time, std::move(*decoded),
                    ease ? motion_easing(decoder, *ease, pointer_child(p, "easing"))
                         : MotionEasing{MotionEasingPreset::Linear}};
            });
        if (!frames)
            return std::nullopt;
        return MotionSegment{duration,
                             MotionKeyframes{{std::move(*target), *property, std::move(parameter),
                                              std::move(model_node)},
                                             std::move(*frames)}};
    }
    const bool stagger = *type == "stagger";
    if (*type != "sequence" && *type != "parallel" && !stagger) {
        decoder.error(k_code_variant, "Unknown Motion Track segment type.", path);
        return std::nullopt;
    }
    if (stagger) {
        if (!decoder.object(value, path, {"type", "durationMs", "children", "targets", "stepMs"}))
            return std::nullopt;
    } else if (!decoder.object(value, path, {"type", "durationMs", "children"}))
        return std::nullopt;
    const auto* children_value = decoder.member(value, "children", path);
    if (!children_value || !children_value->is_array() ||
        children_value->size() > 64 - budget.segments) {
        decoder.error("motion.complexity_limit", "Invalid Motion Track children.", path);
        return std::nullopt;
    }
    auto children = decoder.array<MotionSegment>(*children_value, pointer_child(path, "children"),
                                                 [&](const Json& child, const std::string& p) {
                                                     return motion_segment(decoder, child, p,
                                                                           depth + 1, budget);
                                                 });
    if (!children)
        return std::nullopt;
    if (!stagger) {
        if (*type == "sequence")
            return MotionSegment{duration, MotionSequence{std::move(*children)}};
        return MotionSegment{duration, MotionParallel{std::move(*children)}};
    }
    std::vector<StageNodePath> targets;
    if (const auto* values = field(value, "targets")) {
        if (!values->is_array() || values->empty() || values->size() > 64) {
            decoder.error("motion.complexity_limit", "Invalid stagger targets.", path);
            return std::nullopt;
        }
        auto decoded = decoder.array<StageNodePath>(
            *values, pointer_child(path, "targets"),
            [&](const Json& v, const std::string& p) { return motion_target(decoder, v, p); });
        if (decoded)
            targets = std::move(*decoded);
    }
    return MotionSegment{duration, MotionStagger{motion_time(decoder, value, path, "stepMs"),
                                                 std::move(*children), std::move(targets)}};
}

std::optional<MotionTrack> motion_track(Decoder& decoder, const Json& value,
                                        const std::string& path)
{
    if (!decoder.object(
            value, path,
            {"id", "durationMs", "root", "loop", "blend", "playbackRate", "clock", "markers"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", path);
    const auto* root_value = decoder.member(value, "root", path);
    auto id =
        id_value ? decoder.id<MotionTrackId>(*id_value, pointer_child(path, "id")) : std::nullopt;
    MotionDecodeBudget budget;
    auto root = root_value
                    ? motion_segment(decoder, *root_value, pointer_child(path, "root"), 1, budget)
                    : std::nullopt;
    if (!id || !root)
        return std::nullopt;
    MotionTrack track{*id,
                      motion_time(decoder, value, path, "durationMs"),
                      std::move(*root),
                      MotionTrackLoop::Once,
                      MotionBlend::Replace,
                      1,
                      LayoutClockDomain::Gameplay,
                      {}};
    track.loop = motion_enum(decoder, value, path, "loop", MotionTrackLoop::Once,
                             {{"once", MotionTrackLoop::Once},
                              {"loop", MotionTrackLoop::Loop},
                              {"ping-pong", MotionTrackLoop::PingPong}});
    track.blend =
        motion_enum(decoder, value, path, "blend", MotionBlend::Replace,
                    {{"replace", MotionBlend::Replace}, {"additive", MotionBlend::Additive}});
    if (const auto* rate = field(value, "playbackRate"))
        track.playback_rate =
            decoder.finite_number(*rate, pointer_child(path, "playbackRate")).value_or(0);
    track.clock = motion_clock(decoder, value, path);
    if (const auto* markers = field(value, "markers")) {
        if (!markers->is_array() || markers->size() > 32) {
            decoder.error("motion.complexity_limit", "Invalid Motion Track marker count.", path);
            return std::nullopt;
        }
        auto decoded = decoder.array<MotionMarker>(
            *markers, pointer_child(path, "markers"),
            [&](const Json& marker, const std::string& p) -> std::optional<MotionMarker> {
                if (!decoder.object(marker, p, {"timeMs", "name", "payload", "signal"}))
                    return std::nullopt;
                const auto* name_value = decoder.member(marker, "name", p);
                auto name = name_value ? decoder.string(*name_value, pointer_child(p, "name"), true)
                                       : std::nullopt;
                if (!name)
                    return std::nullopt;
                MotionMarker result{
                    motion_time(decoder, marker, p, "timeMs"), std::move(*name), {}, std::nullopt};
                if (const auto* signal = field(marker, "signal")) {
                    const auto sp = pointer_child(p, "signal");
                    if (signal->is_string()) {
                        auto decoded_signal = decoder.string(*signal, sp, true);
                        if (!decoded_signal)
                            return std::nullopt;
                        result.signal = std::move(*decoded_signal);
                    } else {
                        result.composition_signal = composition_signal(decoder, *signal, sp);
                        if (!result.composition_signal)
                            return std::nullopt;
                    }
                }
                if (const auto* payload = field(marker, "payload")) {
                    const auto pp = pointer_child(p, "payload");
                    if (payload->is_bool())
                        result.payload = decoder.boolean(*payload, pp).value_or(false);
                    else if (payload->is_string())
                        result.payload = decoder.string(*payload, pp).value_or("");
                    else if (payload->is_int64() || payload->is_uint64()) {
                        const auto integer = json_access::get<std::int64_t>(*payload);
                        if (integer)
                            result.payload = *integer;
                        else
                            decoder.error(k_code_number,
                                          "Marker integer is outside the signed 64-bit range.", pp);
                    } else if (payload->is_number())
                        result.payload = decoder.finite_number(*payload, pp).value_or(0);
                    else
                        decoder.error(k_code_type, "Expected a scalar marker payload.", pp);
                }
                return result;
            });
        if (decoded)
            track.markers = std::move(*decoded);
    }
    const auto checked = validate_motion_track(track);
    if (!checked) {
        for (const auto& error : checked.error())
            decoder.error(error.code, error.message, path);
        return std::nullopt;
    }
    return track;
}

std::vector<MotionTrack> motion_tracks(Decoder& decoder, const Json& value, const std::string& path)
{
    const auto* tracks = field(value, "motionTracks");
    if (!tracks)
        return {};
    auto decoded = decoder.array<MotionTrack>(
        *tracks, pointer_child(path, "motionTracks"),
        [&](const Json& v, const std::string& p) { return motion_track(decoder, v, p); });
    return decoded.value_or(std::vector<MotionTrack>{});
}

std::optional<StageNodeAddress> stage_address(Decoder& decoder, const Json& value,
                                              const std::string& path)
{
    if (!decoder.object(value, path, {"compositionInstances", "terminal"}))
        return std::nullopt;
    const auto* instances = decoder.member(value, "compositionInstances", path);
    const auto* terminal = decoder.member(value, "terminal", path);
    if (!instances || !terminal)
        return std::nullopt;
    if (!instances->is_array() || instances->size() > max_composition_depth) {
        decoder.error(k_code_type, "Composition instance address exceeds its limit.", path);
        return std::nullopt;
    }
    auto segments = decoder.array<StageNodePath>(
        *instances, pointer_child(path, "compositionInstances"),
        [&](const Json& item, const std::string& p) { return node_path(decoder, item, p); });
    auto last = node_path(decoder, *terminal, pointer_child(path, "terminal"));
    if (!segments || !last)
        return std::nullopt;
    return StageNodeAddress{std::move(*segments), std::move(*last)};
}

std::optional<RoomCompositionSignalBinding> room_signal_binding(Decoder& decoder, const Json& value,
                                                                const std::string& path)
{
    if (!decoder.object(value, path, {"instance", "signalId", "target"}))
        return std::nullopt;
    const auto* instance_value = decoder.member(value, "instance", path);
    const auto* signal_value = decoder.member(value, "signalId", path);
    const auto* target_value = decoder.member(value, "target", path);
    if (!instance_value || !signal_value || !target_value)
        return std::nullopt;
    auto instance = stage_address(decoder, *instance_value, pointer_child(path, "instance"));
    auto signal = decoder.string(*signal_value, pointer_child(path, "signalId"));
    const auto tp = pointer_child(path, "target");
    if (!instance || !signal || signal->empty() ||
        !decoder.object(*target_value, tp, {"kind", "id"}))
        return std::nullopt;
    const auto* kind = decoder.member(*target_value, "kind", tp);
    const auto* id = decoder.member(*target_value, "id", tp);
    if (!kind || !id)
        return std::nullopt;
    if (*kind == "feature") {
        if (auto feature = decoder.id<FeatureId>(*id, pointer_child(tp, "id")))
            return RoomCompositionSignalBinding{std::move(*instance), std::move(*signal), *feature};
    } else if (*kind == "exit") {
        if (auto exit = decoder.id<RoomExitId>(*id, pointer_child(tp, "id")))
            return RoomCompositionSignalBinding{std::move(*instance), std::move(*signal), *exit};
    }
    decoder.error(k_code_variant, "Unknown Room Composition Signal target.", tp);
    return std::nullopt;
}

std::optional<StageNodeAddress> node_address(Decoder& decoder, const Json& value,
                                             const std::string& path)
{
    if (!decoder.object(value, path, {"compositionInstances", "terminal"}))
        return std::nullopt;
    const auto* instances = decoder.member(value, "compositionInstances", path);
    const auto* terminal = decoder.member(value, "terminal", path);
    if (!instances || !terminal)
        return std::nullopt;
    if (!instances->is_array() || instances->size() > max_composition_depth) {
        decoder.error(k_code_type, "Composition instance address exceeds its limit.", path);
        return std::nullopt;
    }
    auto segments = decoder.array<StageNodePath>(
        *instances, pointer_child(path, "compositionInstances"),
        [&](const Json& item, const std::string& p) { return node_path(decoder, item, p); });
    auto last = node_path(decoder, *terminal, pointer_child(path, "terminal"));
    if (!segments || !last)
        return std::nullopt;
    return StageNodeAddress{std::move(*segments), std::move(*last)};
}

std::optional<StageOutput> output(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!decoder.object(value, path,
                        {"id", "camera", "target", "colorPipeline", "bloom", "postprocess"}))
        return std::nullopt;
    std::optional<StageOutputId> id;
    if (const auto* id_value = field(value, "id")) {
        id = decoder.id<StageOutputId>(*id_value, pointer_child(path, "id"));
        if (!id)
            return std::nullopt;
    }
    const auto* camera_value = decoder.member(value, "camera", path);
    const auto* target_value = decoder.member(value, "target", path);
    if (!camera_value || !target_value)
        return std::nullopt;
    ColorPipeline pipeline = ColorPipeline::Sdr;
    if (const auto* pipeline_value = field(value, "colorPipeline")) {
        auto decoded = decoder.enumeration<ColorPipeline>(
            *pipeline_value, pointer_child(path, "colorPipeline"),
            {{"sdr", ColorPipeline::Sdr}, {"hdr", ColorPipeline::Hdr}});
        if (!decoded)
            return std::nullopt;
        pipeline = *decoded;
    }
    std::optional<StageBloom> bloom;
    if (const auto* bloom_value = field(value, "bloom")) {
        const auto bp = pointer_child(path, "bloom");
        if (!decoder.object(*bloom_value, bp, {"threshold", "softKnee", "intensity", "scatter"}))
            return std::nullopt;
        const StageBloom defaults;
        bloom = StageBloom{number_field(decoder, *bloom_value, bp, "threshold", defaults.threshold),
                           number_field(decoder, *bloom_value, bp, "softKnee", defaults.soft_knee),
                           number_field(decoder, *bloom_value, bp, "intensity", defaults.intensity),
                           number_field(decoder, *bloom_value, bp, "scatter", defaults.scatter)};
        if (!bloom->valid()) {
            decoder.error(k_code_number, "Stage output bloom value is out of range.", bp);
            return std::nullopt;
        }
        if (pipeline != ColorPipeline::Hdr) {
            decoder.error(k_code_variant, "Stage output bloom requires colorPipeline hdr.", bp);
            return std::nullopt;
        }
    }
    auto address = node_address(decoder, *camera_value, pointer_child(path, "camera"));
    if (!address)
        return std::nullopt;
    std::vector<StageOutputPass> postprocess;
    if (const auto* chain = field(value, "postprocess")) {
        const auto pp = pointer_child(path, "postprocess");
        auto decoded =
            decoder.array<StageOutputPass>(*chain, pp, [&](const Json& pass, const std::string& p) {
                using Output = std::optional<StageOutputPass>;
                if (!decoder.object(pass, p, {"material", "parameters", "textures", "clock"}))
                    return Output{};
                auto clock = LayoutClockDomain::Gameplay;
                if (const auto* clock_value = field(pass, "clock")) {
                    const auto selected = decoder.enumeration<LayoutClockDomain>(
                        *clock_value, pointer_child(p, "clock"),
                        {{"gameplay", LayoutClockDomain::Gameplay},
                         {"unscaled", LayoutClockDomain::UnscaledPresentation}});
                    if (!selected)
                        return Output{};
                    clock = *selected;
                }
                auto source = pass;
                source.erase("clock");
                auto application = decode_material_application(decoder, source, p);
                return application ? Output{{std::move(*application), clock}} : Output{};
            });
        if (!decoded)
            return std::nullopt;
        if (decoded->size() > max_stage_output_postprocess_passes) {
            decoder.error(k_code_number, "Stage output supports at most four postprocess passes.",
                          pp);
            return std::nullopt;
        }
        postprocess = std::move(*decoded);
    }
    const auto tp = pointer_child(path, "target");
    const auto* kind_value = decoder.member(*target_value, "kind", tp);
    auto kind = kind_value ? decoder.string(*kind_value, pointer_child(tp, "kind")) : std::nullopt;
    if (kind == "viewport") {
        if (!decoder.object(*target_value, tp, {"kind", "bounds", "admitsInput", "visible"}))
            return std::nullopt;
        ViewportOutput viewport;
        if (const auto* bounds = field(*target_value, "bounds"))
            viewport.bounds = rectangle(decoder, *bounds, pointer_child(tp, "bounds"));
        viewport.admits_input = boolean_field(decoder, *target_value, tp, "admitsInput", true);
        viewport.visible = boolean_field(decoder, *target_value, tp, "visible", true);
        return StageOutput{std::move(*address), viewport, std::move(postprocess), pipeline, bloom,
                           std::move(id)};
    }
    if (kind == "surface") {
        if (id) {
            decoder.error(k_code_variant, "A surface output is named by its surface.",
                          pointer_child(path, "id"));
            return std::nullopt;
        }
        if (!decoder.object(
                *target_value, tp,
                {"kind", "surface", "scale", "width", "height", "exclude", "forwardInput"}))
            return std::nullopt;
        const auto* surface_value = decoder.member(*target_value, "surface", tp);
        auto surface = surface_value ? decoder.id<RenderSurfaceId>(*surface_value,
                                                                   pointer_child(tp, "surface"))
                                     : std::nullopt;
        if (!surface)
            return std::nullopt;
        SurfaceOutput result{std::move(*surface)};
        const auto* scale = field(*target_value, "scale");
        const auto* width = field(*target_value, "width");
        const auto* height = field(*target_value, "height");
        if ((width != nullptr) != (height != nullptr) || (scale && width)) {
            decoder.error(k_code_variant,
                          "Stage output surface needs a scale, or both width and height.", tp);
            return std::nullopt;
        }
        if (scale)
            result.size = StageSurfaceScale{
                decoder.finite_number(*scale, pointer_child(tp, "scale")).value_or(1)};
        else if (width)
            result.size = StageSurfaceExtent{
                decoder.unsigned_integer<std::uint32_t>(*width, pointer_child(tp, "width"))
                    .value_or(0),
                decoder.unsigned_integer<std::uint32_t>(*height, pointer_child(tp, "height"))
                    .value_or(0)};
        if (!valid_stage_surface_size(result.size))
            decoder.error(k_code_number, "Stage output surface size is out of range.", tp);
        if (const auto* exclude = field(*target_value, "exclude"))
            if (auto nodes =
                    decoder.array<StageNodeAddress>(*exclude, pointer_child(tp, "exclude"),
                                                    [&](const Json& item, const std::string& p) {
                                                        return node_address(decoder, item, p);
                                                    }))
                result.exclude = std::move(*nodes);
        result.forward_input = boolean_field(decoder, *target_value, tp, "forwardInput", false);
        return StageOutput{std::move(*address), std::move(result), std::move(postprocess), pipeline,
                           bloom};
    }
    decoder.error(k_code_variant, "Unknown Stage output target.", tp);
    return std::nullopt;
}

} // namespace

std::optional<ModelGazeIntent>
decode_model_gaze_intent(Decoder& decoder, const jsoncons::json& value, std::string_view path)
{
    return model_gaze(decoder, value, std::string(path), true);
}

std::optional<ModelIkIntent> decode_model_ik_intent(Decoder& decoder, const jsoncons::json& value,
                                                    std::string_view path)
{
    return model_ik(decoder, value, std::string(path));
}

std::shared_ptr<const ModelSpawnCatalog> decode_model_spawn_catalog(Decoder& decoder,
                                                                    const Json& value,
                                                                    std::string_view pointer,
                                                                    const AssetId& asset)
{
    const std::string path(pointer);
    const auto invalid = [&]() -> std::shared_ptr<const ModelSpawnCatalog> {
        decoder.error(k_code_type, "Invalid Model spawn catalog.", path);
        return {};
    };
    if (!decoder.object(value, path, {"defaultScene", "scenes", "sourceRevision"}))
        return invalid();
    const auto* scenes = decoder.member(value, "scenes", path);
    if (!scenes || !scenes->is_array() || scenes->empty() ||
        scenes->size() > model_limits::asset_scenes)
        return invalid();
    ModelSpawnCatalog catalog;
    const auto* revision = decoder.member(value, "sourceRevision", path);
    const auto hash =
        revision ? decoder.string(*revision, pointer_child(path, "sourceRevision")) : std::nullopt;
    if (!hash || hash->size() != 71 || !hash->starts_with("sha256:") ||
        hash->find_first_not_of("0123456789abcdef", 7) != std::string::npos)
        return invalid();
    catalog.source_revision = *hash;
    if (const auto* index = field(value, "defaultScene")) {
        catalog.default_scene =
            decoder.unsigned_integer<std::uint32_t>(*index, pointer_child(path, "defaultScene"));
        if (!catalog.default_scene || *catalog.default_scene >= scenes->size())
            return invalid();
    }
    const auto indices = [&](const Json& wire, const std::string& p,
                             std::uint32_t bound) -> std::optional<std::vector<std::uint32_t>> {
        if (!wire.is_array() || wire.size() > bound)
            return std::nullopt;
        auto result =
            decoder.array<std::uint32_t>(wire, p, [&](const Json& item, const std::string& ip) {
                return decoder.unsigned_integer<std::uint32_t>(item, ip);
            });
        if (!result || std::ranges::any_of(*result, [&](auto n) { return n >= bound; }) ||
            std::set<std::uint32_t>(result->begin(), result->end()).size() != result->size())
            return std::nullopt;
        return result;
    };
    for (std::size_t i = 0; i < scenes->size(); ++i) {
        const auto* wire_ptr = json_access::element(*scenes, i);
        if (!wire_ptr)
            return invalid();
        const auto& wire = *wire_ptr;
        const auto p = pointer_child(pointer_child(path, "scenes"), std::to_string(i));
        if (!decoder.object(wire, p,
                            {"name", "model", "roots", "nodeMaterials", "rootKeys", "textureKeys",
                             "nodeBindings", "unlitMaterials"}))
            return invalid();
        const auto* name_wire = decoder.member(wire, "name", p);
        const auto* model_wire = decoder.member(wire, "model", p);
        const auto* roots_wire = decoder.member(wire, "roots", p);
        const auto* materials = decoder.member(wire, "nodeMaterials", p);
        auto name = name_wire ? decoder.string(*name_wire, pointer_child(p, "name")) : std::nullopt;
        auto model = model_wire ? decode_model(decoder, *model_wire, pointer_child(p, "model"))
                                : std::nullopt;
        if (!name || !model || model->asset != asset || model->occurrence.scene != i ||
            model->occurrence.roots || model->occurrence.stage_owned_root ||
            !model->occurrence.local_overrides.empty() || !model->initial_clips.empty() ||
            !model->excluded_clips.empty() || !model->active_node_count ||
            (model->playback_catalog && !model->playback_catalog->parents) ||
            (!model->playback_catalog && *model->active_node_count != 0) || !roots_wire ||
            !materials || !materials->is_array() || materials->size() != *model->active_node_count)
            return invalid();
        const auto count =
            model->playback_catalog
                ? static_cast<std::uint32_t>(model->playback_catalog->writable.size())
                : 0u;
        auto roots = indices(*roots_wire, pointer_child(p, "roots"), count);
        if (!roots)
            return invalid();
        ModelSpawnScene scene{std::move(*name), std::move(*model), std::move(*roots), {}, {}, {}};
        for (const auto& entry : materials->array_range()) {
            const auto mp = pointer_child(p, "nodeMaterials");
            if (!decoder.object(entry, mp, {"node", "slots", "name", "mesh"}))
                return invalid();
            const auto* node = decoder.member(entry, "node", mp);
            const auto* slots = decoder.member(entry, "slots", mp);
            auto index = node ? decoder.unsigned_integer<std::uint32_t>(*node, mp) : std::nullopt;
            // Material indices are asset-wide; only the number of selected texture slots
            // is bounded, not the numeric index of a material.
            if (!index || *index >= count || !slots || !slots->is_array() ||
                slots->size() > model_limits::texture_slots)
                return invalid();
            auto list = decoder.array<std::uint32_t>(
                *slots, mp, [&](const Json& item, const std::string& ip) {
                    return decoder.unsigned_integer<std::uint32_t>(item, ip);
                });
            if (!list || !scene.node_materials.emplace(*index, std::move(*list)).second)
                return invalid();
            if (const auto* raw_mesh = field(entry, "mesh")) {
                auto mesh =
                    decoder.unsigned_integer<std::uint32_t>(*raw_mesh, pointer_child(mp, "mesh"));
                if (!mesh || *mesh >= model_limits::vertices)
                    return invalid();
                scene.node_meshes.emplace(*index, *mesh);
            }
            if (const auto* raw_name = field(entry, "name")) {
                auto node_name = decoder.string(*raw_name, pointer_child(mp, "name"));
                if (!node_name)
                    return invalid();
                scene.node_names.emplace(*index, std::move(*node_name));
            }
        }
        const auto key_map = [&](const char* key, auto& out, bool nodes) {
            const auto* map = decoder.member(wire, key, p);
            if (!map || !map->is_object())
                return false;
            for (const auto& entry : map->object_range()) {
                const auto name = std::string(entry.key());
                const auto& raw = entry.value();
                auto index = decoder.unsigned_integer<std::uint32_t>(raw, pointer_child(p, key));
                if (name.empty() || !index ||
                    (nodes ? !scene.node_materials.contains(*index)
                           : std::ranges::none_of(scene.node_materials, [&](const auto& entry) {
                                 return std::ranges::find(entry.second, *index) !=
                                        entry.second.end();
                             })))
                    return false;
                out.emplace(name, *index);
            }
            return true;
        };
        if (!key_map("rootKeys", scene.root_keys, true) ||
            !key_map("textureKeys", scene.texture_keys, false))
            return invalid();
        if (json_access::member(wire, "nodeBindings") &&
            !key_map("nodeBindings", scene.node_bindings, true))
            return invalid();
        const auto* unlit = decoder.member(wire, "unlitMaterials", p);
        if (!unlit || !unlit->is_array())
            return invalid();
        for (const auto& item : unlit->array_range()) {
            const auto index =
                decoder.unsigned_integer<std::uint32_t>(item, pointer_child(p, "unlitMaterials"));
            if (!index || !scene.unlit_materials.insert(*index).second ||
                std::ranges::none_of(scene.node_materials, [&](const auto& entry) {
                    return std::ranges::find(entry.second, *index) != entry.second.end();
                }))
                return invalid();
        }
        for (const auto& [key, image] : scene.model.textures) {
            (void)image;
            const auto replacement = scene.model.material_overrides.find(key.material);
            if (scene.unlit_materials.contains(key.material) &&
                key.channel != ModelTextureChannel::BaseColor &&
                (replacement == scene.model.material_overrides.end() ||
                 !replacement->second.application))
                return invalid();
        }
        if (!scene.node_names.empty() && scene.node_names.size() != scene.node_materials.size())
            return invalid();
        if (!catalog.scenes.empty() &&
            (scene.model.structure_hash != catalog.scenes.front().model.structure_hash ||
             scene.model.ozz_clip_count != catalog.scenes.front().model.ozz_clip_count))
            return invalid();
        // Verify that the complete tree really has the certified number of nodes.
        ModelSpawnCatalog probe{0, {scene}, catalog.source_revision};
        auto selection = select_spawn_model(probe, std::nullopt, std::nullopt, {});
        if (!selection || selection.value().active_node_count != scene.model.active_node_count ||
            selection.value().textures != scene.model.textures ||
            selection.value().material_overrides != scene.model.material_overrides)
            return invalid();
        if (scene.model.playback_catalog && (selection.value().playback_catalog->morph_channels !=
                                                 scene.model.playback_catalog->morph_channels ||
                                             selection.value().playback_catalog->morph_keys !=
                                                 scene.model.playback_catalog->morph_keys))
            return invalid();
        if (scene.model.playback_catalog &&
            std::ranges::any_of(scene.model.playback_catalog->morph_channels, [&](auto channel) {
                return !scene.node_meshes.contains(channel.node);
            }))
            return invalid();
        catalog.scenes.push_back(std::move(scene));
    }
    return std::make_shared<const ModelSpawnCatalog>(std::move(catalog));
}

std::optional<CompositionValue> decode_composition_value(Decoder& decoder, const Json& value,
                                                         const std::string& path)
{
    return composition_value(decoder, value, path);
}

Transform decode_spatial_transform(Decoder& decoder, const Json& value, const std::string& path)
{
    return transform(decoder, value, path);
}

std::optional<StageMountDeclaration>
decode_stage_mount_declaration(Decoder& decoder, const Json& value, const std::string& path)
{
    const auto* slot_value = decoder.member(value, "slotId", path);
    auto slot = slot_value
                    ? decoder.id<StageMountSlotId>(*slot_value, pointer_child(path, "slotId"))
                    : std::nullopt;
    auto stage = room_mount_stage(decoder, value, path);
    if (!slot || !stage)
        return std::nullopt;
    if (stage->text().starts_with("room:") || stage->text().starts_with("archetype:")) {
        decoder.error("spatial.invalid_inline_stage_owner",
                      "Dynamic Stage mounts require a standalone Stage.",
                      pointer_child(path, "stage"));
        return std::nullopt;
    }
    StageMountDeclaration result{.slot = *slot, .stage = *stage, .bounds = std::nullopt};
    if (const auto* v = field(value, "order")) {
        auto order = decoder.integer<std::int32_t>(*v, pointer_child(path, "order"));
        if (!order)
            return std::nullopt;
        result.order = *order;
    }
    if (const auto* v = field(value, "bounds")) {
        const auto p = pointer_child(path, "bounds");
        if (!decoder.object(*v, p, {"x", "y", "width", "height"}))
            return std::nullopt;
        const auto coordinate = [&](const char* name) -> std::optional<double> {
            const auto* item = decoder.member(*v, name, p);
            return item ? decoder.finite_number(*item, pointer_child(p, name)) : std::nullopt;
        };
        auto x = coordinate("x"), y = coordinate("y"), width = coordinate("width"),
             height = coordinate("height");
        if (!x || !y || !width || !height)
            return std::nullopt;
        result.bounds = NormalizedRect{*x, *y, *width, *height};
        if (!valid_stage_mount_bounds(*result.bounds)) {
            decoder.error(k_code_number, "Expected normalized Stage viewport bounds.", p);
            return std::nullopt;
        }
    }
    for (const auto& [key, destination] :
         {std::pair{"visible", &result.visible}, std::pair{"admitsInput", &result.admits_input}}) {
        if (const auto* v = field(value, key)) {
            auto flag = decoder.boolean(*v, pointer_child(path, key));
            if (!flag)
                return std::nullopt;
            *destination = *flag;
        }
    }
    if (const auto* v = field(value, "duringModalActivity")) {
        auto modal = decoder.enumeration<StageDuringModalActivity>(
            *v, pointer_child(path, "duringModalActivity"),
            {{"hide", StageDuringModalActivity::Hide},
             {"visible", StageDuringModalActivity::Visible}});
        if (!modal)
            return std::nullopt;
        result.during_modal_activity = *modal;
    }
    return result;
}

std::shared_ptr<const SpatialDefinitions> decode_spatial_definitions(Decoder& decoder,
                                                                     const Json& document)
{
    if (!field(document, "stages") && !field(document, "compositions") &&
        !field(document, "sessionStages") && !field(document, "roomStageMounts") &&
        !field(document, "roomDropSurfaces") && !field(document, "motionTracks") &&
        !field(document, "roomArchetypeStageMounts") &&
        !field(document, "roomArchetypeDropSurfaces"))
        return {};
    auto definitions = std::make_shared<SpatialDefinitions>();
    if (const auto* values = field(document, "stages")) {
        auto stages = decoder.array<Stage>(
            *values, "/stages",
            [&](const Json& value, const std::string& path) -> std::optional<Stage> {
                if (!decoder.object(value, path,
                                    {"id", "space", "nodes", "outputs", "motionTracks",
                                     "continuity", "cast", "toneMapping", "springWind",
                                     "audioListener"}))
                    return std::nullopt;
                const auto* id_value = decoder.member(value, "id", path);
                const auto* space_value = decoder.member(value, "space", path);
                const auto* node_values = decoder.member(value, "nodes", path);
                auto id = id_value ? spatial_stage_id(decoder, *id_value, pointer_child(path, "id"))
                                   : std::nullopt;
                auto space = space_value ? decoder.enumeration<StageSpace>(
                                               *space_value, pointer_child(path, "space"),
                                               {{"canvas-2d", StageSpace::Canvas2D},
                                                {"world-3d", StageSpace::World3D}})
                                         : std::nullopt;
                if (!id || !space || !node_values)
                    return std::nullopt;
                std::size_t count = 0;
                Stage stage{*id,
                            *space,
                            nodes(decoder, *node_values, pointer_child(path, "nodes"), 0, count),
                            {}};
                std::optional<std::string> tone_path;
                if (const auto* tone = field(value, "toneMapping")) {
                    const auto p = pointer_child(path, "toneMapping");
                    if (auto curve =
                            decoder.enumeration<ToneMapping>(*tone, p,
                                                             {{"aces", ToneMapping::Aces},
                                                              {"reinhard", ToneMapping::Reinhard},
                                                              {"none", ToneMapping::None}})) {
                        stage.tone_mapping = *curve;
                        tone_path = p;
                    }
                }
                if (const auto* wind = field(value, "springWind")) {
                    const auto p = pointer_child(path, "springWind");
                    if (*space == StageSpace::Canvas2D)
                        decoder.error(k_code_variant, "Spring wind requires World3D.", p);
                    stage.spring_wind = vector3(decoder, *wind, p);
                }
                if (const auto* listener = field(value, "audioListener")) {
                    const auto p = pointer_child(path, "audioListener");
                    auto address = stage_address(decoder, *listener, p);
                    if (!address)
                        return std::nullopt;
                    if (!address->composition_instances.empty() ||
                        !find_stage_slot(stage, address->terminal))
                        decoder.error(k_code_variant,
                                      "Audio Listener requires a Node owned by this Stage.", p);
                    stage.audio_listener = std::move(*address);
                }
                stage.motion_tracks = motion_tracks(decoder, value, path);
                if (const auto* entries = field(value, "cast")) {
                    auto cast = decoder.array<StageCastEntry>(
                        *entries, pointer_child(path, "cast"),
                        [&](const Json& item,
                            const std::string& p) -> std::optional<StageCastEntry> {
                            if (!decoder.object(item, p,
                                                {"id", "node", "character", "condition", "visible",
                                                 "profileId", "poseId", "expressionId",
                                                 "appearanceId", "idleId", "weight"}))
                                return std::nullopt;
                            const auto* id = decoder.member(item, "id", p);
                            const auto* node = decoder.member(item, "node", p);
                            auto entry_id =
                                id ? decoder.id<StageCastEntryId>(*id, pointer_child(p, "id"))
                                   : std::nullopt;
                            auto slot = node ? node_path(decoder, *node, pointer_child(p, "node"))
                                             : std::nullopt;
                            auto character = reference_field<CharacterId>(
                                decoder, item, p, "character", "character", true);
                            bool valid = false;
                            auto condition = decode_optional_condition(decoder, item, p, valid);
                            if (!entry_id || !slot || !character || !valid || !condition)
                                return std::nullopt;
                            bool visible = true;
                            if (const auto* v = field(item, "visible")) {
                                const auto decoded =
                                    decoder.boolean(*v, pointer_child(p, "visible"));
                                if (!decoded)
                                    return std::nullopt;
                                visible = *decoded;
                            }
                            StageCastEntry result{*entry_id, std::move(*slot), *character,
                                                  std::move(*condition), visible};
                            const auto optional_id = [&]<class Id>(std::string_view key,
                                                                   std::optional<Id>& output) {
                                if (const auto* v = field(item, key))
                                    output = decoder.id<Id>(*v, pointer_child(p, key));
                            };
                            optional_id("profileId", result.profile_id);
                            optional_id("poseId", result.pose_id);
                            optional_id("expressionId", result.expression_id);
                            optional_id("appearanceId", result.appearance_id);
                            optional_id("idleId", result.idle_id);
                            std::optional<double> weight;
                            if (!decode_expression_weight(decoder, item, p, weight))
                                return std::nullopt;
                            result.expression_weight = weight.value_or(1.0);
                            return result;
                        });
                    if (!cast)
                        return std::nullopt;
                    stage.cast = std::move(*cast);
                }
                validate_cast_sockets(decoder, stage, path);
                if (const auto* continuity = field(value, "continuity")) {
                    const auto decoded = decoder.enumeration<StageContinuity>(
                        *continuity, pointer_child(path, "continuity"),
                        {{"room-local", StageContinuity::RoomLocal},
                         {"continuous", StageContinuity::Continuous}});
                    if (!decoded)
                        return std::nullopt;
                    stage.continuity = *decoded;
                }
                if (const auto* outputs = field(value, "outputs")) {
                    auto decoded =
                        decoder.array<StageOutput>(*outputs, pointer_child(path, "outputs"),
                                                   [&](const Json& item, const std::string& p) {
                                                       return output(decoder, item, p);
                                                   });
                    if (decoded)
                        stage.outputs = std::move(*decoded);
                    std::set<std::string_view> names;
                    for (std::size_t i = 0; i < stage.outputs.size(); ++i) {
                        const auto name = stage_output_name(stage.outputs[i]);
                        if (!name.empty() && !names.insert(name).second)
                            decoder.error(k_code_duplicate, "Duplicate Stage output name.",
                                          pointer_child(path, "outputs") + "/" + std::to_string(i) +
                                              (stage.outputs[i].id ? "/id" : "/target/surface"));
                    }
                } else {
                    // The compact authoring form defaults a single direct Camera
                    // to a full viewport. Multiple Cameras require explicit outputs.
                    for (const auto& root : stage.nodes)
                        if (std::ranges::any_of(root.attachments, [](const auto& attachment) {
                                return std::holds_alternative<Camera>(attachment);
                            }))
                            stage.outputs.push_back({{{}, {root.id}}, ViewportOutput{}});
                    if (stage.outputs.size() > 1)
                        decoder.error(k_code_variant, "Multiple Cameras require explicit outputs.",
                                      path);
                }
                if (tone_path && *space == StageSpace::Canvas2D &&
                    stage.tone_mapping != ToneMapping::None && !stage_has_hdr_output(stage.outputs))
                    decoder.error(
                        k_code_variant,
                        "Canvas2D requires tone mapping to be none unless an output uses HDR.",
                        *tone_path);
                return stage;
            });
        if (stages)
            for (auto& stage : *stages)
                if (!definitions->stages.emplace(stage.id, std::move(stage)).second)
                    decoder.error(k_code_duplicate, "Duplicate Stage ID.", "/stages");
    }
    if (const auto* values = field(document, "compositions")) {
        auto compositions = decoder.array<Composition>(
            *values, "/compositions",
            [&](const Json& value, const std::string& path) -> std::optional<Composition> {
                if (!decoder.object(
                        value, path,
                        {"id", "nodes", "motionTracks", "inputs", "signals", "surfaces"}))
                    return std::nullopt;
                const auto* id_value = decoder.member(value, "id", path);
                const auto* node_values = decoder.member(value, "nodes", path);
                auto id = id_value ? decoder.id<CompositionId>(*id_value, pointer_child(path, "id"))
                                   : std::nullopt;
                if (!id || !node_values)
                    return std::nullopt;
                std::size_t count = 0;
                auto composition_nodes =
                    nodes(decoder, *node_values, pointer_child(path, "nodes"), 0, count);
                reject_composition_cast_sockets(decoder, composition_nodes,
                                                pointer_child(path, "nodes"));
                return Composition{*id, std::move(composition_nodes),
                                   motion_tracks(decoder, value, path),
                                   composition_contract(decoder, value, path)};
            });
        if (compositions)
            for (auto& composition : *compositions)
                if (!definitions->compositions.emplace(composition.id, std::move(composition))
                         .second)
                    decoder.error(k_code_duplicate, "Duplicate Composition ID.", "/compositions");
    }
    for (auto& track : motion_tracks(decoder, document, ""))
        if (!definitions->motion_tracks.emplace(track.id, std::move(track)).second)
            decoder.error(k_code_duplicate, "Duplicate Motion Track ID.", "/motionTracks");
    for (const auto* mapping : {"roomStageMounts", "roomArchetypeStageMounts"}) {
        const bool archetype = std::string_view(mapping) == "roomArchetypeStageMounts";
        const auto root = pointer_child("", mapping);
        if (const auto* values = field(document, mapping)) {
            if (!values->is_object())
                decoder.error(k_code_type, "Expected Room mount mapping.", root);
            else
                for (const auto& entry : values->object_range()) {
                    const auto key = std::string(entry.key());
                    const auto& value = entry.value();
                    const auto path = pointer_child(root, key);
                    auto room = decoder.id<RoomId>(key, path);
                    auto mounts = decoder.array<RoomStageMount>(
                        value, path,
                        [&](const Json& item,
                            const std::string& p) -> std::optional<RoomStageMount> {
                            if (!decoder.object(item, p,
                                                {"slotId", "stage", "signalBindings", "camera",
                                                 "slotClaims", "regionBindings"}))
                                return std::nullopt;
                            const auto* slot_value = decoder.member(item, "slotId", p);
                            auto slot = slot_value ? decoder.id<StageMountSlotId>(
                                                         *slot_value, pointer_child(p, "slotId"))
                                                   : std::nullopt;
                            auto stage = room_mount_stage(decoder, item, p);
                            if (!slot || !stage)
                                return std::nullopt;
                            if (stage->text().starts_with("room:") ||
                                stage->text().starts_with("archetype:")) {
                                const auto expected =
                                    archetype ? StageId::create_archetype_stage(key, slot->text())
                                              : StageId::create_inline_stage(key, slot->text());
                                if (!expected || expected.value() != *stage) {
                                    decoder.error("spatial.invalid_inline_stage_owner",
                                                  "Inline Stage must be mounted by its owning Room "
                                                  "and local slot.",
                                                  pointer_child(p, "stage"));
                                    return std::nullopt;
                                }
                            }
                            std::vector<RoomCompositionSignalBinding> bindings;
                            if (const auto* binding_values = field(item, "signalBindings")) {
                                auto decoded = decoder.array<RoomCompositionSignalBinding>(
                                    *binding_values, pointer_child(p, "signalBindings"),
                                    [&](const Json& value, const std::string& bp) {
                                        return room_signal_binding(decoder, value, bp);
                                    });
                                if (!decoded)
                                    return std::nullopt;
                                bindings = std::move(*decoded);
                            }
                            std::optional<StageNodeId> camera;
                            if (const auto* camera_value = field(item, "camera")) {
                                const auto camera_sv =
                                    json_access::get<std::string_view>(*camera_value);
                                if (!camera_sv || *camera_sv != "inherit") {
                                    camera = decoder.id<StageNodeId>(*camera_value,
                                                                     pointer_child(p, "camera"));
                                    if (!camera)
                                        return std::nullopt;
                                }
                            }
                            std::vector<RoomStageSlotClaim> claims;
                            if (const auto* claim_values = field(item, "slotClaims")) {
                                auto decoded = decoder.array<RoomStageSlotClaim>(
                                    *claim_values, pointer_child(p, "slotClaims"),
                                    [&](const Json& claim, const std::string& cp)
                                        -> std::optional<RoomStageSlotClaim> {
                                        if (!decoder.object(claim, cp,
                                                            {"node", "placementId", "group",
                                                             "label", "occupants"}))
                                            return std::nullopt;
                                        const auto* node = decoder.member(claim, "node", cp);
                                        const auto* placement =
                                            decoder.member(claim, "placementId", cp);
                                        if (!node || !placement)
                                            return std::nullopt;
                                        auto path =
                                            node_path(decoder, *node, pointer_child(cp, "node"));
                                        auto id = decoder.id<RoomPlacementId>(
                                            *placement, pointer_child(cp, "placementId"));
                                        if (!path || !id)
                                            return std::nullopt;
                                        std::optional<std::string> group;
                                        if (const auto* value = field(claim, "group")) {
                                            auto parsed = decoder.id<RoomPlacementId>(
                                                *value, pointer_child(cp, "group"));
                                            if (!parsed)
                                                return std::nullopt;
                                            group = parsed->text();
                                        }
                                        RoomStageSlotClaim result{std::move(*path), *id,
                                                                  std::move(group)};
                                        if (const auto* label = field(claim, "label"))
                                            result.label = decode_text(decoder, *label,
                                                                       pointer_child(cp, "label"));
                                        if (const auto* occupants = field(claim, "occupants")) {
                                            auto decoded = decoder.array<RoomStageSlotOccupant>(
                                                *occupants, pointer_child(cp, "occupants"),
                                                [&](const Json& entry, const std::string& op)
                                                    -> std::optional<RoomStageSlotOccupant> {
                                                    if (!decoder.object(entry, op,
                                                                        {"id", "interactable",
                                                                         "condition", "visible"}))
                                                        return std::nullopt;
                                                    const auto* raw_id =
                                                        decoder.member(entry, "id", op);
                                                    auto occurrence =
                                                        raw_id
                                                            ? decoder.id<RoomInteractableEntryId>(
                                                                  *raw_id, pointer_child(op, "id"))
                                                            : std::nullopt;
                                                    auto instance =
                                                        reference_field<InteractableInstanceId>(
                                                            decoder, entry, op, "interactable",
                                                            "interactable", true);
                                                    bool valid = false;
                                                    auto condition = decode_optional_condition(
                                                        decoder, entry, op, valid);
                                                    if (!occurrence || !instance || !condition ||
                                                        !valid)
                                                        return std::nullopt;
                                                    return RoomStageSlotOccupant{
                                                        *occurrence, *instance,
                                                        std::move(*condition),
                                                        boolean_field(decoder, entry, op, "visible",
                                                                      true)};
                                                });
                                            if (!decoded)
                                                return std::nullopt;
                                            result.occupants = std::move(*decoded);
                                        }
                                        return result;
                                    });
                                if (!decoded)
                                    return std::nullopt;
                                claims = std::move(*decoded);
                            }
                            std::vector<RoomStageRegionBinding> regions;
                            if (const auto* entries = field(item, "regionBindings")) {
                                auto decoded = decoder.array<RoomStageRegionBinding>(
                                    *entries, pointer_child(p, "regionBindings"),
                                    [&](const Json& entry, const std::string& bp)
                                        -> std::optional<RoomStageRegionBinding> {
                                        if (!decoder.object(entry, bp,
                                                            {"node", "regionId", "target"}))
                                            return std::nullopt;
                                        const auto* node = decoder.member(entry, "node", bp);
                                        const auto* region = decoder.member(entry, "regionId", bp);
                                        const auto* target = decoder.member(entry, "target", bp);
                                        if (!node || !region || !target)
                                            return std::nullopt;
                                        auto address = stage_address(decoder, *node,
                                                                     pointer_child(bp, "node"));
                                        auto id = decoder.id<InputRegionId>(
                                            *region, pointer_child(bp, "regionId"));
                                        auto resolved = decode_room_region_target(
                                            decoder, *target, pointer_child(bp, "target"));
                                        if (!address || !id || !resolved)
                                            return std::nullopt;
                                        return RoomStageRegionBinding{std::move(*address), *id,
                                                                      std::move(*resolved)};
                                    });
                                if (!decoded)
                                    return std::nullopt;
                                regions = std::move(*decoded);
                            }
                            return RoomStageMount{*slot,
                                                  *stage,
                                                  std::move(bindings),
                                                  camera,
                                                  std::move(claims),
                                                  std::move(regions)};
                        });
                    if (room && mounts) {
                        if (archetype) {
                            const auto id = ArchetypeId::create(key);
                            if (id)
                                definitions->room_archetypes[id.value()].mounts =
                                    std::move(*mounts);
                        } else
                            definitions->room_mounts.emplace(*room, std::move(*mounts));
                    }
                }
        }
    }
    for (const auto* mapping : {"roomDropSurfaces", "roomArchetypeDropSurfaces"}) {
        const bool archetype = std::string_view(mapping) == "roomArchetypeDropSurfaces";
        const auto root = pointer_child("", mapping);
        if (const auto* values = field(document, mapping)) {
            if (!values->is_object())
                decoder.error(k_code_type, "Expected Room Drop Surface mapping.", root);
            else
                for (const auto& entry : values->object_range()) {
                    const auto key = std::string(entry.key());
                    const auto& value = entry.value();
                    const auto path = pointer_child(root, key);
                    const auto room = decoder.id<RoomId>(key, path);
                    auto claims = decoder.array<DropSurfaceClaim>(
                        value, path,
                        [&](const Json& item,
                            const std::string& p) -> std::optional<DropSurfaceClaim> {
                            if (!decoder.object(item, p, {"slotId", "node"}))
                                return std::nullopt;
                            const auto* slot_value = decoder.member(item, "slotId", p);
                            const auto* node_value = decoder.member(item, "node", p);
                            if (!slot_value || !node_value)
                                return std::nullopt;
                            auto slot = decoder.id<StageMountSlotId>(*slot_value,
                                                                     pointer_child(p, "slotId"));
                            auto node =
                                stage_address(decoder, *node_value, pointer_child(p, "node"));
                            if (!slot || !node)
                                return std::nullopt;
                            return DropSurfaceClaim{std::move(*slot), std::move(*node)};
                        });
                    if (room && claims) {
                        if (archetype) {
                            const auto id = ArchetypeId::create(key);
                            const auto found = id ? definitions->room_archetypes.find(id.value())
                                                  : definitions->room_archetypes.end();
                            if (found == definitions->room_archetypes.end())
                                decoder.error(
                                    "spatial.room_stage_stack_required",
                                    "Archetype Drop Surface requires an explicit Stage stack.",
                                    path);
                            else
                                found->second.drop_surfaces = std::move(*claims);
                        } else
                            definitions->room_drop_surfaces.emplace(*room, std::move(*claims));
                    }
                }
        }
    }
    for (const auto& [id, stage] : definitions->stages) {
        if (id.text().starts_with("archetype:")) {
            std::size_t owners = 0;
            for (const auto& [archetype, configuration] : definitions->room_archetypes)
                for (const auto& mount : configuration.mounts)
                    if (mount.stage == id)
                        ++owners;
            if (owners != 1 || stage.continuity != StageContinuity::RoomLocal)
                decoder.error("spatial.invalid_inline_stage_owner",
                              "Archetype inline Stage requires exactly one owning mount and "
                              "room-local continuity.",
                              "/stages");
            continue;
        }
        if (!id.text().starts_with("room:"))
            continue;
        if (stage.continuity != StageContinuity::RoomLocal ||
            !resolve_focused_stage_identity(*definitions, id.text()))
            decoder.error("spatial.invalid_inline_stage_owner",
                          "Inline Stage must be room-local and have its owning Room mount.",
                          "/stages");
    }
    if (const auto* values = field(document, "sessionStages")) {
        auto mounts = decoder.array<StageMountDeclaration>(
            *values, "/sessionStages",
            [&](const Json& value,
                const std::string& path) -> std::optional<StageMountDeclaration> {
                if (!decoder.object(value, path,
                                    {"slotId", "stage", "order", "bounds", "visible", "admitsInput",
                                     "duringModalActivity"}))
                    return std::nullopt;
                auto mount = decode_stage_mount_declaration(decoder, value, path);
                if (mount && !definitions->stages.contains(mount->stage)) {
                    decoder.error("spatial.missing_stage", "Unknown Session Stage.", path);
                    return std::nullopt;
                }
                return mount;
            });
        if (mounts) {
            decoder.duplicate_ids(*mounts, "/sessionStages",
                                  [](const auto& mount) { return mount.slot; });
            definitions->session_stages = std::move(*mounts);
        }
    }
    return definitions;
}

} // namespace noveltea::core::compiled::wire::detail
