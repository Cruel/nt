#include "noveltea/core/stage_controller_resources.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/spatial_stage_persistence.hpp"
#include "noveltea/core/stage_node_attachment_registry.generated.hpp"
#include "noveltea/core/session_random.hpp"
#include "noveltea/core/spatial_region_coverage.hpp"
#include "canvas_frames.hpp"
#include "spatial_region_coverage_internal.hpp"
#include "noveltea/core/feature_contract_graph.hpp"
#include "noveltea/core/stage_motion.hpp"
#include "noveltea/vrm/humanoid.hpp"
#include "noveltea/vrm/constraints.hpp"

#include <numbers>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>
#include <ranges>
#include <type_traits>

namespace noveltea::core {

std::optional<Color> parse_light_color(std::string_view text)
{
    if ((text.size() != 4 && text.size() != 7 && text.size() != 9) || text.front() != '#')
        return std::nullopt;
    const auto width = text.size() == 4 ? 1u : 2u;
    unsigned channels[]{0, 0, 0, 255};
    for (std::size_t i = 0; i < (text.size() - 1) / width; ++i) {
        const auto* start = text.data() + 1 + i * width;
        const auto* end = start + width;
        const auto parsed = std::from_chars(start, end, channels[i], 16);
        if (parsed.ec != std::errc{} || parsed.ptr != end)
            return std::nullopt;
        if (width == 1)
            channels[i] *= 17;
    }
    return Color::from_rgba8(channels[0], channels[1], channels[2], channels[3]);
}

bool valid_light(const Light& light)
{
    const auto nonnegative = [](float n) { return std::isfinite(n) && n >= 0; };
    const auto positive = [](float n) { return std::isfinite(n) && n > 0; };
    const auto color = [&](const Color& c) {
        return nonnegative(c.r) && c.r <= 1 && nonnegative(c.g) && c.g <= 1 && nonnegative(c.b) &&
               c.b <= 1 && nonnegative(c.a) && c.a <= 1;
    };
    if (light.kind > LightKind::Spot || !color(light.color) || !nonnegative(light.intensity))
        return false;
    if (light.kind == LightKind::Hemisphere)
        return !light.cast_shadows && (!light.ground_color || color(*light.ground_color));
    if (light.ground_color)
        return false;
    if (light.kind == LightKind::Point)
        return !light.cast_shadows && positive(light.range);
    if (!positive(light.shadow_near) || !nonnegative(light.shadow_bias) ||
        !nonnegative(light.shadow_normal_bias) ||
        (light.shadow_resolution != 512 && light.shadow_resolution != 1024 &&
         light.shadow_resolution != 2048))
        return false;
    if (light.kind == LightKind::Directional)
        return positive(light.shadow_extent) && positive(light.shadow_far) &&
               light.shadow_far > light.shadow_near;
    return positive(light.range) && nonnegative(light.inner_cone_angle_deg) &&
           nonnegative(light.outer_cone_angle_deg) &&
           light.inner_cone_angle_deg <= light.outer_cone_angle_deg &&
           light.outer_cone_angle_deg < 90 &&
           (!light.cast_shadows ||
            (light.outer_cone_angle_deg > 0 && light.range > light.shadow_near));
}

bool valid_light_override(const LightOverride& value)
{
    const auto channel = [](float n) { return std::isfinite(n) && n >= 0 && n <= 1; };
    const auto color = [&](const std::optional<Color>& c) {
        return !c || (channel(c->r) && channel(c->g) && channel(c->b) && channel(c->a));
    };
    const auto nonnegative = [](const std::optional<float>& n) {
        return !n || (std::isfinite(*n) && *n >= 0);
    };
    const auto angle = [&](const std::optional<float>& n) {
        return nonnegative(n) && (!n || *n < 90);
    };
    return color(value.color) && color(value.ground_color) && nonnegative(value.intensity) &&
           (!value.range || (std::isfinite(*value.range) && *value.range > 0)) &&
           angle(value.inner_cone_angle_deg) && angle(value.outer_cone_angle_deg) &&
           (!value.inner_cone_angle_deg || !value.outer_cone_angle_deg ||
            *value.inner_cone_angle_deg <= *value.outer_cone_angle_deg);
}

bool valid_sampled_light_override(LightKind kind, const LightOverride& value)
{
    auto colors = value;
    colors.intensity.reset();
    colors.range.reset();
    colors.inner_cone_angle_deg.reset();
    colors.outer_cone_angle_deg.reset();
    const auto finite = [](const auto& field) { return !field || std::isfinite(*field); };
    return valid_light_override(colors) && (!value.ground_color || kind == LightKind::Hemisphere) &&
           (!value.range || kind == LightKind::Point || kind == LightKind::Spot) &&
           (!(value.inner_cone_angle_deg || value.outer_cone_angle_deg) ||
            kind == LightKind::Spot) &&
           finite(value.intensity) && finite(value.range) && finite(value.inner_cone_angle_deg) &&
           finite(value.outer_cone_angle_deg);
}

void merge_light_override(LightOverride& target, const LightOverride& patch)
{
    if (patch.enabled)
        target.enabled = patch.enabled;
    if (patch.color)
        target.color = patch.color;
    if (patch.ground_color)
        target.ground_color = patch.ground_color;
    if (patch.intensity)
        target.intensity = patch.intensity;
    if (patch.range)
        target.range = patch.range;
    if (patch.inner_cone_angle_deg)
        target.inner_cone_angle_deg = patch.inner_cone_angle_deg;
    if (patch.outer_cone_angle_deg)
        target.outer_cone_angle_deg = patch.outer_cone_angle_deg;
}

std::optional<Light> apply_light_override(const Light& light, const LightOverride& patch)
{
    return apply_light_override(light, patch, LightOverridePolicy::Strict);
}

std::optional<Light> apply_light_override(const Light& light, const LightOverride& patch,
                                          LightOverridePolicy policy)
{
    if (!valid_light_override(patch) ||
        (patch.ground_color && light.kind != LightKind::Hemisphere) ||
        (patch.range && light.kind != LightKind::Point && light.kind != LightKind::Spot) ||
        ((patch.inner_cone_angle_deg || patch.outer_cone_angle_deg) &&
         light.kind != LightKind::Spot))
        return std::nullopt;
    auto result = light;
    if (patch.enabled)
        result.enabled = *patch.enabled;
    if (patch.color)
        result.color = *patch.color;
    if (patch.ground_color)
        result.ground_color = *patch.ground_color;
    if (patch.intensity)
        result.intensity = *patch.intensity;
    if (patch.range)
        result.range = *patch.range;
    if (patch.inner_cone_angle_deg)
        result.inner_cone_angle_deg = *patch.inner_cone_angle_deg;
    if (patch.outer_cone_angle_deg)
        result.outer_cone_angle_deg = *patch.outer_cone_angle_deg;
    if (valid_light(result))
        return result;
    if (policy == LightOverridePolicy::Sampled && result.kind == LightKind::Spot &&
        result.cast_shadows) {
        auto direct = result;
        direct.cast_shadows = false;
        if (valid_light(direct))
            return result;
    }
    return std::nullopt;
}

float light_range_attenuation(float distance, float range)
{
    if (!(range > 0) || !(distance >= 0) || distance >= range)
        return 0;
    const auto ratio = distance / range;
    const auto squared = ratio * ratio;
    const auto window = 1 - squared * squared;
    return window * window / std::max(distance * distance, 1e-4f);
}

float light_spot_attenuation(float cosine, float inner_deg, float outer_deg)
{
    constexpr float radians = 0.01745329251994329577f;
    const auto inner = std::cos(inner_deg * radians);
    const auto outer = std::cos(outer_deg * radians);
    if (inner <= outer)
        return cosine >= outer ? 1.0f : 0.0f;
    const auto t = std::clamp((cosine - outer) / (inner - outer), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

Light evaluate_sampled_light(Light light, StageOccurrenceId occurrence,
                             const StageEvaluationSamples& evaluation)
{
    const auto* samples = &evaluation;
    const auto linear = [](float srgb) {
        return srgb <= .04045f ? srgb / 12.92f : std::pow((srgb + .055f) / 1.055f, 2.4f);
    };
    const auto sample_light = [&](Light& light, StageOccurrenceId occurrence) {
        const auto controller = samples->controllers.find(occurrence);
        const LightOverride patch =
            controller == samples->controllers.end() ? LightOverride{} : controller->second.light;
        if (patch.enabled)
            light.enabled = *patch.enabled;
        const auto encode = [](double c) {
            c = std::clamp(c, 0., 1.);
            return static_cast<float>(c <= .0031308 ? c * 12.92
                                                    : 1.055 * std::pow(c, 1. / 2.4) - .055);
        };
        const auto linear_color = [&](Color c) {
            return std::array<double, 3>{linear(c.r), linear(c.g), linear(c.b)};
        };
        const auto apply = [&](MotionProperty property, MotionValue base) {
            for (const auto* layer : {&samples->light_motion_replace, &samples->light_motion_finite,
                                      &samples->light_motion_additive}) {
                const auto node = layer->find(occurrence);
                if (node == layer->end())
                    continue;
                const auto value = node->second.find(property);
                if (value == node->second.end())
                    continue;
                auto blended = blend_motion_value(property, base, value->second,
                                                  layer == &samples->light_motion_additive
                                                      ? MotionBlend::Additive
                                                      : MotionBlend::Replace);
                if (blended)
                    base = std::move(blended).value();
            }
            return base;
        };
        const auto color = [&](MotionProperty property, Color base,
                               const std::optional<Color>& disposable) {
            if (disposable)
                return *disposable;
            const auto v = std::get<std::array<double, 3>>(apply(property, linear_color(base)));
            return Color{encode(v[0]), encode(v[1]), encode(v[2]), base.a};
        };
        const auto number = [&](MotionProperty property, float base,
                                const std::optional<float>& disposable, double minimum,
                                double maximum) {
            const auto v = disposable
                               ? static_cast<double>(*disposable)
                               : std::get<double>(apply(property, static_cast<double>(base)));
            return static_cast<float>(std::clamp(v, minimum, maximum));
        };
        const auto has_channel = [&](MotionProperty property) {
            for (const auto* layer : {&samples->light_motion_replace, &samples->light_motion_finite,
                                      &samples->light_motion_additive})
                if (const auto node = layer->find(occurrence);
                    node != layer->end() && node->second.contains(property))
                    return true;
            return false;
        };
        const auto ground = light.ground_color.value_or(light.color);
        if (has_channel(MotionProperty::LightColor) || patch.color)
            light.color = color(MotionProperty::LightColor, light.color, patch.color);
        if (light.kind == LightKind::Hemisphere &&
            (has_channel(MotionProperty::LightGroundColor) || patch.ground_color))
            light.ground_color =
                color(MotionProperty::LightGroundColor, ground, patch.ground_color);
        constexpr double max_float = std::numeric_limits<float>::max();
        if (has_channel(MotionProperty::LightIntensity) || patch.intensity)
            light.intensity = number(MotionProperty::LightIntensity, light.intensity,
                                     patch.intensity, 0, max_float);
        if ((light.kind == LightKind::Point || light.kind == LightKind::Spot) &&
            (has_channel(MotionProperty::LightRange) || patch.range))
            light.range =
                number(MotionProperty::LightRange, light.range, patch.range, .001, max_float);
        if (light.kind == LightKind::Spot) {
            const double max_angle = std::nextafter(90.f, 0.f);
            if (has_channel(MotionProperty::LightOuterConeAngle) || patch.outer_cone_angle_deg)
                light.outer_cone_angle_deg =
                    number(MotionProperty::LightOuterConeAngle, light.outer_cone_angle_deg,
                           patch.outer_cone_angle_deg, 0, max_angle);
            light.inner_cone_angle_deg =
                number(MotionProperty::LightInnerConeAngle, light.inner_cone_angle_deg,
                       patch.inner_cone_angle_deg, 0, light.outer_cone_angle_deg);
            if (light.cast_shadows &&
                (light.outer_cone_angle_deg <= 0 || light.range <= light.shadow_near))
                light.cast_shadows = false;
        }
    };
    sample_light(light, occurrence);
    return light;
}

StageLighting evaluate_stage_lighting(const MountedStage& stage,
                                      std::span<const EvaluatedStageNode> transforms,
                                      const std::map<StageOccurrenceId, bool>& visibility,
                                      const StageEvaluationSamples* samples)
{
    StageLighting result;
    if (stage.space != StageSpace::World3D)
        return result;
    const auto linear = [](float srgb) {
        return srgb <= .04045f ? srgb / 12.92f : std::pow((srgb + .055f) / 1.055f, 2.4f);
    };
    const auto rgb = [&](const Color& color, float intensity) {
        return Vec3{linear(color.r) * intensity, linear(color.g) * intensity,
                    linear(color.b) * intensity};
    };
    const auto add = [](Vec3& a, Vec3 b) {
        a.x += b.x;
        a.y += b.y;
        a.z += b.z;
    };
    std::map<StageOccurrenceId, const Mat4*> worlds;
    for (const auto& node : transforms)
        worlds.emplace(node.occurrence, &node.transform.world);
    std::map<StageOccurrenceId, bool> visible;
    unsigned directional_shadows = 0;
    unsigned spot_shadows = 0;
    for (const auto& node : stage.nodes) {
        const auto sample = visibility.find(node.occurrence);
        const bool shown = (sample == visibility.end() ? node.visible : sample->second) &&
                           (!node.parent || visible[*node.parent]);
        visible.emplace(node.occurrence, shown);
        if (!shown)
            continue;
        for (const auto& attachment : node.attachments) {
            const auto* authored = std::get_if<Light>(&attachment);
            auto desired = node.desired_light;
            if (samples)
                if (const auto source = samples->light_source_desired.find(node.occurrence);
                    source != samples->light_source_desired.end())
                    desired = source->second;
            auto light = authored ? std::optional{*authored} : std::nullopt;
            if (light && samples)
                if (const auto inputs = samples->inputs.find(node.occurrence);
                    inputs != samples->inputs.end())
                    light = apply_light_override(*light, inputs->second.light,
                                                 LightOverridePolicy::Sampled);
            if (light)
                light = apply_light_override(*light, desired, LightOverridePolicy::Sampled);
            if (!light)
                continue;
            if (samples)
                *light = evaluate_sampled_light(*light, node.occurrence, *samples);
            else if (light->kind == LightKind::Spot &&
                     (light->outer_cone_angle_deg <= 0 || light->range <= light->shadow_near))
                light->cast_shadows = false;
            if (!light->enabled)
                continue;
            if (light->kind == LightKind::Hemisphere) {
                add(result.sky, rgb(light->color, light->intensity));
                add(result.ground,
                    rgb(light->ground_color.value_or(light->color), light->intensity));
                continue;
            }
            const auto world = worlds.find(node.occurrence);
            if (world == worlds.end())
                continue;
            auto direction = transform_vector(*world->second, {0, 0, -1});
            const auto length = std::hypot(direction.x, direction.y, direction.z);
            if (length > 0 && std::isfinite(length))
                direction = {direction.x / length, direction.y / length, direction.z / length};
            else
                direction = {0, 0, -1};
            auto effective = *light;
            if (effective.cast_shadows) {
                auto& count =
                    effective.kind == LightKind::Directional ? directional_shadows : spot_shadows;
                const unsigned limit = effective.kind == LightKind::Directional ? 1 : 2;
                if (count >= limit) {
                    effective.cast_shadows = false;
                    result.cap_exceeded = true;
                } else
                    ++count;
            }
            result.direct.push_back(
                {node.occurrence, effective, rgb(light->color, light->intensity),
                 transform_point(*world->second, {}), direction, *world->second});
        }
    }
    std::stable_sort(result.direct.begin(), result.direct.end(), [](const auto& a, const auto& b) {
        if (a.light.cast_shadows != b.light.cast_shadows)
            return a.light.cast_shadows;
        return (a.light.kind == LightKind::Directional) > (b.light.kind == LightKind::Directional);
    });
    if (result.direct.size() > 8) {
        result.direct.erase(result.direct.begin() + 8, result.direct.end());
        result.cap_exceeded = true;
    }
    return result;
}

const StageControllerAttachment* find_stage_activity_controller(const Stage& stage,
                                                                StageNodePath* path)
{
    const StageControllerAttachment* primary = nullptr;
    StageNodePath current;
    bool ambiguous = false;
    const auto visit = [&](const auto& self, const std::vector<StageNode>& nodes) -> void {
        for (const auto& node : nodes) {
            current.push_back(node.id);
            for (const auto& attachment : node.attachments) {
                const auto* controller = std::get_if<StageControllerAttachment>(&attachment);
                if (!controller || !controller->activity_contract)
                    continue;
                if (primary)
                    ambiguous = true;
                primary = controller;
                if (path)
                    *path = current;
            }
            self(self, node.children);
            current.pop_back();
        }
    };
    visit(visit, stage.nodes);
    return ambiguous ? nullptr : primary;
}
namespace {

using region_coverage_detail::aligned_region_bounds;
using region_coverage_detail::invertible_canvas_projection;
using region_coverage_detail::polygon_contains;
using region_coverage_detail::valid_polygon;
using region_coverage_detail::valid_rectangle;
using region_coverage_detail::valid_region;
using region_coverage_detail::valid_source_uv;

std::atomic<std::uint64_t> g_next_stage_occurrence{1};

Diagnostic spatial_error(std::string code, std::string message)
{
    return Diagnostic{.code = std::move(code), .message = std::move(message)};
}

template<class T> Result<T, Diagnostics> fail(std::string code, std::string message)
{
    return Result<T, Diagnostics>::failure({spatial_error(std::move(code), std::move(message))});
}

std::string address_text(const StageNodeAddress& address)
{
    std::string result;
    const auto append = [&](const StageNodePath& path) {
        for (const auto& id : path)
            result += "/" + id.text();
    };
    for (const auto& instance : address.composition_instances) {
        append(instance);
        result += "::";
    }
    append(address.terminal);
    return result;
}

bool valid_output(const ViewportOutput& output)
{
    const auto& b = output.bounds;
    return b.x >= 0 && b.y >= 0 && b.width > 0 && b.height > 0 && b.x + b.width <= 1 &&
           b.y + b.height <= 1;
}

Rect padded_text_bounds(const StageText& text, StageOccurrenceId node,
                        const StageEvaluationSamples& samples)
{
    auto bounds = text.bounds;
    if (const auto padding = samples.text_effect_padding.find(node);
        padding != samples.text_effect_padding.end()) {
        bounds.x -= padding->second;
        bounds.y -= padding->second;
        bounds.width += 2 * padding->second;
        bounds.height += 2 * padding->second;
    }
    return bounds;
}

bool sampled_visibility(const MountedStageNode& node, const StageEvaluationSamples& samples)
{
    const auto controller = samples.controllers.find(node.occurrence);
    if (controller != samples.controllers.end() && controller->second.visible)
        return *controller->second.visible;
    const auto visibility = samples.visibility.find(node.occurrence);
    return visibility != samples.visibility.end() ? visibility->second : node.visible;
}

bool sampled_region_admission(const MountedStageNode& node, const InputRegion& region,
                              const StageEvaluationSamples& samples)
{
    const auto controller = samples.controllers.find(node.occurrence);
    if (controller != samples.controllers.end()) {
        const auto admission = controller->second.region_admission.find(region.id);
        if (admission != controller->second.region_admission.end())
            return admission->second;
    }
    return region.admits_input;
}

bool outside_canvas(const std::array<Vec2, 4>& corners, Rect viewport)
{
    const auto all = [&](auto predicate) { return std::ranges::all_of(corners, predicate); };
    return all([&](Vec2 p) { return p.x < viewport.x; }) ||
           all([&](Vec2 p) { return p.x > viewport.x + viewport.width; }) ||
           all([&](Vec2 p) { return p.y < viewport.y; }) ||
           all([&](Vec2 p) { return p.y > viewport.y + viewport.height; });
}

bool outside_world_box(InputBox shape, const Mat4& world, const CameraMatrices& camera)
{
    const auto clip = multiply(camera.projection, multiply(camera.view, world));
    // Test the bounds' corners against each canonical homogeneous clip plane.
    // Do not divide by W: bounds crossing the near plane must remain visible.
    std::array<bool, 6> outside{true, true, true, true, true, true};
    for (float x : {shape.minimum.x, shape.maximum.x})
        for (float y : {shape.minimum.y, shape.maximum.y})
            for (float z : {shape.minimum.z, shape.maximum.z}) {
                const float w = clip[3] * x + clip[7] * y + clip[11] * z + clip[15];
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    const float p =
                        clip[axis] * x + clip[axis + 4] * y + clip[axis + 8] * z + clip[axis + 12];
                    outside[2 * axis] &= p < -w;
                    outside[2 * axis + 1] &= p > w;
                }
            }
    return std::ranges::any_of(outside, [](bool value) { return value; });
}

bool outside_world(Rect shape, const Mat4& world, const CameraMatrices& camera)
{
    return outside_world_box(
        {{shape.x, shape.y, 0}, {shape.x + shape.width, shape.y + shape.height, 0}}, world, camera);
}
bool region_order(const InputRegion& a, const InputRegion& b)
{
    if (a.input_order != b.input_order)
        return a.input_order > b.input_order;
    if (a.legacy_owner_order != b.legacy_owner_order)
        return a.legacy_owner_order;
    return a.legacy_owner_order && a.id < b.id;
}

struct ExpandedNode {
    StageNodeAddress address;
    AuthoredStageNodeId authored;
    std::optional<std::size_t> parent_index;
    const StageNode* definition;
    std::optional<StageNode> bound = std::nullopt;
    CompositionInputs mount_inputs = {};
    // JSON pointer of the definition.
    std::string path = {};

    const StageNode& effective() const { return bound ? *bound : *definition; }
};

template<class Map, class Id>
std::string record_path(const Map& records, const Id& id, const char* family)
{
    const auto found = records.find(id);
    return std::string("/") + family + "/" +
           (found == records.end() ? id.text()
                                   : std::to_string(std::distance(records.begin(), found)));
}

std::optional<std::pair<compiled::MaterialParameterType, compiled::MaterialParameterValue>>
material_parameter(const CompositionInputType& type, const CompositionValue& value)
{
    using K = CompositionInputKind;
    using M = compiled::MaterialParameterType;
    using P = compiled::MaterialParameterValue;
    switch (type.kind) {
    case K::Boolean:
        return std::pair{M::Bool, P{std::get<bool>(value)}};
    case K::Integer: {
        const auto integer = std::get<std::int64_t>(value);
        if (!compiled::material_int_is_exact(integer))
            return std::nullopt;
        return std::pair{M::Int, P{integer}};
    }
    case K::Number:
        return std::pair{M::Float, P{std::holds_alternative<double>(value)
                                         ? std::get<double>(value)
                                         : static_cast<double>(std::get<std::int64_t>(value))}};
    case K::Vec2: {
        const auto v = std::get<Vec2>(value);
        return std::pair{M::Vec2, P{std::array<double, 2>{v.x, v.y}}};
    }
    case K::Vec3: {
        const auto v = std::get<Vec3>(value);
        return std::pair{M::Vec3, P{std::array<double, 3>{v.x, v.y, v.z}}};
    }
    case K::Color: {
        const auto v = std::get<Color>(value);
        return std::pair{M::Color, P{compiled::MaterialColorValue{v.r, v.g, v.b, v.a}}};
    }
    default:
        return std::nullopt;
    }
}

bool bind_material(compiled::MaterialApplication& application, std::string_view field,
                   const CompositionInputType& type, const CompositionValue& value)
{
    if (field == "material" && type.kind == CompositionInputKind::Material) {
        application.material = std::get<MaterialId>(value);
        return true;
    }
    if (field.starts_with("parameters.")) {
        const auto parameter = field.substr(11);
        const auto converted = material_parameter(type, value);
        const auto found = std::ranges::find(application.parameters, parameter,
                                             &compiled::MaterialApplicationParameterOverride::name);
        if (!converted || found == application.parameters.end() || found->type != converted->first)
            return false;
        found->source = compiled::MaterialApplicationLiteralSource{converted->second};
        return true;
    }
    if (field.starts_with("textures.") && type.kind == CompositionInputKind::Asset &&
        type.allowed_kinds == std::vector{compiled::AssetKind::Image}) {
        const auto found = std::ranges::find(application.textures, field.substr(9),
                                             &compiled::MaterialApplicationTextureOverride::name);
        if (found == application.textures.end())
            return false;
        found->source = std::get<AssetId>(value);
        return true;
    }
    return false;
}

bool scale_crosses_zero(const CompositionResponseEndpoint& a,
                        const CompositionResponseEndpoint& b) noexcept
{
    const auto crosses = [](double v0, double v1) {
        return v0 == 0.0 || v1 == 0.0 || (v0 < 0.0) != (v1 < 0.0);
    };
    if (const auto* va = std::get_if<Vec2>(&a)) {
        const auto& vb = std::get<Vec2>(b);
        return crosses(va->x, vb.x) || crosses(va->y, vb.y);
    }
    if (const auto* va = std::get_if<Vec3>(&a)) {
        const auto& vb = std::get<Vec3>(b);
        return crosses(va->x, vb.x) || crosses(va->y, vb.y) || crosses(va->z, vb.z);
    }
    return false;
}

bool valid_response_mapping_target(const StageNode& node, std::string_view target,
                                   const CompositionResponseMapping& mapping,
                                   const CompositionInputType& endpoint_type,
                                   const CompositionContract* nested, std::string& reason)
{
    using K = CompositionInputKind;
    const auto check_endpoint = [&](const CompositionValue& endpoint) -> bool {
        if (target.starts_with("motion.")) {
            const auto separator = target.rfind('.');
            const auto field = target.substr(separator + 1);
            const auto id = separator > 7 ? target.substr(7, separator - 7) : std::string_view{};
            const auto entry = std::ranges::find_if(
                node.motion, [&](const auto& candidate) { return candidate.id.text() == id; });
            if (entry == node.motion.end() || field != "playbackRate" ||
                endpoint_type.kind != K::Number)
                return false;
            const auto rate = std::get<double>(endpoint);
            return valid_ambient_playback_rate(rate);
        }
        if (target.starts_with("inputs.") && nested) {
            const auto child = std::string(target.substr(7));
            const auto found = nested->inputs.find(child);
            return found != nested->inputs.end() &&
                   composition_type_assignable(endpoint_type, found->second.type) &&
                   !node.inputs.contains(child);
        }
        if (target.starts_with("compositing.") || target.starts_with("deformation.") ||
            target.starts_with("audioSource.") || target == simulation_time_scale_parameter ||
            target == particle_rate_scale_parameter || target == particle_speed_scale_parameter) {
            std::optional<StageParameterValue> parameter;
            if (endpoint_type.kind == K::Vec2) {
                const auto v = std::get<Vec2>(endpoint);
                parameter = std::array<double, 2>{v.x, v.y};
            } else if (endpoint_type.kind == K::Color) {
                const auto v = std::get<Color>(endpoint);
                if (target == "compositing.emission.tint" && v.a < 1.0f) {
                    reason = "Emission tint binding rejects colors with alpha below 1";
                    return false;
                }
                if (v.a == 1.0f)
                    parameter = StageRgb{v.r, v.g, v.b};
            } else if (endpoint_type.kind == K::Number) {
                parameter = std::get<double>(endpoint);
            }
            return parameter &&
                   valid_stage_parameter(target, *parameter,
                                         stage_node_registry::ParameterWriter::compositionInput);
        }
        if (target.starts_with("transform.")) {
            if (endpoint_type.kind != K::Vec2 && endpoint_type.kind != K::Vec3)
                return false;
            if (target == "transform.rotationDeg")
                return endpoint_type.kind == K::Vec3;
            return target == "transform.position" || target == "transform.scale" ||
                   target == "transform.pivot";
        }
        if (target.starts_with("materialApplication.") ||
            target.starts_with("flattenMaterialApplication.")) {
            const bool flatten = target.starts_with("flattenMaterialApplication.");
            const compiled::MaterialApplication* application = nullptr;
            if (flatten && node.flatten_material)
                application = &*node.flatten_material;
            if (!flatten)
                for (const auto& attachment : node.attachments) {
                    if (const auto* visual = std::get_if<Visual>(&attachment);
                        visual && visual->material)
                        application = &*visual->material;
                    else if (const auto* mesh = std::get_if<Mesh>(&attachment);
                             mesh && mesh->material)
                        application = &*mesh->material;
                }
            if (!application)
                return false;
            auto probe = *application;
            return bind_material(probe, target.substr(flatten ? 27 : 20), endpoint_type, endpoint);
        }
        if (target.starts_with("model.morphWeight.")) {
            const auto key =
                std::string(target.substr(std::string_view("model.morphWeight.").size()));
            const auto it = std::ranges::find_if(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<Model>(attachment);
            });
            if (endpoint_type.kind != K::Number || it == node.attachments.end())
                return false;
            const auto& model = std::get<Model>(*it);
            ModelPlayback probe;
            return model.playback_catalog &&
                   probe.set_morph_weight(*model.playback_catalog, key, std::get<double>(endpoint));
        }
        if (target.starts_with("light.")) {
            const auto it = std::ranges::find_if(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<Light>(attachment);
            });
            if (it == node.attachments.end())
                return false;
            const auto& light = std::get<Light>(*it);
            const auto kind = light.kind;
            if (endpoint_type.kind == K::Color) {
                const auto color = std::get<Color>(endpoint);
                if (color.a < 1.0f) {
                    reason = "Light color binding rejects colors with alpha below 1";
                    return false;
                }
                return (target == "light.color" && kind != LightKind::Hemisphere) ||
                       (target == "light.skyColor" && kind == LightKind::Hemisphere) ||
                       (target == "light.groundColor" && kind == LightKind::Hemisphere);
            }
            if (endpoint_type.kind == K::Number) {
                const double v = std::get<double>(endpoint);
                if (!std::isfinite(v) || std::abs(v) > std::numeric_limits<float>::max())
                    return false;
                const auto n = static_cast<float>(v);
                if (target == "light.intensity")
                    return n >= 0.0f;
                if (target == "light.range" &&
                    (kind == LightKind::Point || kind == LightKind::Spot))
                    return n > 0.0f;
                if ((target == "light.innerConeAngleDeg" || target == "light.outerConeAngleDeg") &&
                    kind == LightKind::Spot)
                    return n >= 0.0f && n < 90.0f;
            }
            return false;
        }
        if (target == "text.reveal") {
            if (endpoint_type.kind != K::Number)
                return false;
            const double v = std::get<double>(endpoint);
            return std::isfinite(v) && v >= 0.0 && v <= 1.0;
        }
        if (target == "visual.tint") {
            return endpoint_type.kind == K::Color &&
                   std::ranges::any_of(node.attachments, [](const auto& attachment) {
                       return std::holds_alternative<Visual>(attachment);
                   });
        }
        return false;
    };
    if (target == "transform.scale" && scale_crosses_zero(mapping.to[0], mapping.to[1])) {
        reason = "Response Mapping for transform.scale cannot cross or reach zero";
        return false;
    }
    return check_endpoint(composition_response_endpoint_value(mapping.to[0])) &&
           check_endpoint(composition_response_endpoint_value(mapping.to[1]));
}

Result<void, Diagnostics>
apply_composition_bindings(StageNode& node, const CompositionContract* contract,
                           const CompositionInputs& inputs, const CompositionContract* nested,
                           const std::string& path,
                           const std::set<std::string>* translucent_inputs = nullptr,
                           std::set<std::string>* nested_translucent_inputs = nullptr)
{
    using K = CompositionInputKind;
    for (const auto& [target, binding] : node.bindings) {
        const auto& name = binding.input;
        const auto p = composition_pointer_child(path + "/bindings", target);
        const auto reject = [&](std::string message) {
            return Result<void, Diagnostics>::failure({Diagnostic{
                .code = "composition.binding", .message = std::move(message), .json_pointer = p}});
        };
        if (!contract)
            return reject("Binding must name an input of its owning Composition");
        const auto declared = contract->inputs.find(name);
        const auto effective = inputs.find(name);
        if (declared == contract->inputs.end() || effective == inputs.end())
            return reject("Binding must name an input of its owning Composition");
        CompositionInputType type = declared->second.type;
        CompositionValue value = effective->second;
        const bool input_translucent = translucent_inputs && translucent_inputs->contains(name);
        bool value_may_be_translucent = input_translucent;
        if (binding.mapping) {
            if (auto valid = validate_response_mapping(*binding.mapping, declared->second.type, p);
                !valid)
                return valid;
            const auto endpoint_type = CompositionInputType{
                .kind = composition_response_endpoint_kind(binding.mapping->to[0])};
            if (declared->second.viewport_handle)
                return reject("Viewport handle must bind a direct invertible transform field");
            std::string reason;
            if (!valid_response_mapping_target(node, target, *binding.mapping, endpoint_type,
                                               nested, reason))
                return reject(reason.empty()
                                  ? "Response Mapping endpoints are invalid for target '" + target +
                                        "'"
                                  : std::move(reason));
            auto mapped = evaluate_response_mapping(*binding.mapping, effective->second);
            if (!mapped)
                return reject("Response Mapping failed to evaluate source value");
            if (endpoint_type.kind == K::Color) {
                const auto& c0 = std::get<Color>(binding.mapping->to[0]);
                const auto& c1 = std::get<Color>(binding.mapping->to[1]);
                value_may_be_translucent = (c0.a < 1.0f || c1.a < 1.0f);
            }
            type = endpoint_type;
            value = std::move(*mapped);
        }
        if (target == "visible" && type.kind == K::Boolean) {
            node.visible = std::get<bool>(value);
        } else if (target.starts_with("motion.")) {
            const auto separator = target.rfind('.');
            const auto field = std::string_view(target).substr(separator + 1);
            const auto id = separator > 7 ? std::string_view(target).substr(7, separator - 7)
                                          : std::string_view{};
            const auto entry = std::ranges::find_if(
                node.motion, [&](const auto& candidate) { return candidate.id.text() == id; });
            if (entry == node.motion.end())
                return reject("Motion binding must name an Ambient Motion Entry of its Node");
            if (field == "track" && type.kind == K::MotionTrack)
                entry->track =
                    MotionTrackRef{MotionTrackRefKind::Record, std::get<MotionTrackId>(value)};
            else if (field == "enabled" && type.kind == K::Boolean)
                entry->enabled = std::get<bool>(value);
            else if (field == "playbackRate" && (type.kind == K::Integer || type.kind == K::Number))
                entry->playback_rate = std::holds_alternative<double>(value)
                                           ? std::get<double>(value)
                                           : static_cast<double>(std::get<std::int64_t>(value));
            else
                return reject("Invalid Motion Track input binding");
        } else if (target.starts_with("inputs.") && nested) {
            const auto child = target.substr(7);
            const auto found = nested->inputs.find(child);
            if (found == nested->inputs.end() ||
                !composition_type_assignable(type, found->second.type) ||
                node.inputs.contains(child))
                return reject("Invalid or multiply authored nested Composition input binding");
            if (value_may_be_translucent && nested_translucent_inputs)
                nested_translucent_inputs->insert(child);
            node.inputs.emplace(child, value);
        } else if (target == "audioSource.playing") {
            const auto it = std::ranges::find_if(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<AudioSource>(attachment);
            });
            const auto* playing = std::get_if<bool>(&value);
            if (type.kind != K::Boolean || !playing || it == node.attachments.end() ||
                !apply_stage_audio(std::get<AudioSource>(*it), {.playing = *playing}))
                return reject(
                    "Playing binding requires a Boolean input and a local loop or interval "
                    "Audio Source");
        } else if (target == "audioSource.asset") {
            const auto it = std::ranges::find_if(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<AudioSource>(attachment);
            });
            if (type.kind != K::Asset ||
                type.allowed_kinds != std::vector{compiled::AssetKind::Audio} ||
                it == node.attachments.end())
                return reject(
                    "Clip binding requires an audio Asset input and a local Audio Source");
            std::get<AudioSource>(*it).asset = std::get<AssetId>(value);
        } else if (target == "particleEmitter.emitting") {
            const auto it = std::ranges::find_if(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<ParticleEmitter>(attachment);
            });
            const auto* emitting = std::get_if<bool>(&value);
            if (type.kind != K::Boolean || !emitting || it == node.attachments.end())
                return reject(
                    "Emitting binding requires a Boolean input and a local Particle Emitter");
            std::get<ParticleEmitter>(*it).emitting = *emitting;
        } else if (target.starts_with("compositing.") || target.starts_with("deformation.") ||
                   target.starts_with("audioSource.") ||
                   target == simulation_time_scale_parameter ||
                   target == particle_rate_scale_parameter ||
                   target == particle_speed_scale_parameter) {
            std::optional<StageParameterValue> parameter;
            if (type.kind == K::Vec2) {
                const auto v = std::get<Vec2>(value);
                parameter = std::array<double, 2>{v.x, v.y};
            } else if (type.kind == K::Color) {
                // A translucent color has no opaque tint, so it is rejected below.
                const auto v = std::get<Color>(value);
                if (value_may_be_translucent || v.a < 1.0f)
                    return reject("Emission tint binding rejects colors with alpha below 1");
                if (v.a == 1)
                    parameter = StageRgb{v.r, v.g, v.b};
            } else if (type.kind == K::Number || type.kind == K::Integer)
                parameter = std::holds_alternative<double>(value)
                                ? std::get<double>(value)
                                : static_cast<double>(std::get<std::int64_t>(value));
            if (!parameter ||
                !stage_parameter_descriptor(
                    target, stage_node_registry::ParameterWriter::compositionInput) ||
                !set_stage_parameter(node.attachments, node.flatten, target, *parameter))
                return reject("Invalid Compositing, Deformation, Audio Source, "
                              "Simulation Surface or Particle Emitter input binding");
        } else if (target.starts_with("transform.") &&
                   (type.kind == K::Vec2 || type.kind == K::Vec3)) {
            const auto update = [&](Vec3& field) {
                if (const auto* v = std::get_if<Vec3>(&value))
                    field = *v;
                else {
                    const auto& planar = std::get<Vec2>(value);
                    field.x = planar.x;
                    field.y = planar.y;
                }
            };
            if (target == "transform.position")
                update(node.transform.position);
            else if (target == "transform.scale")
                update(node.transform.scale);
            else if (target == "transform.pivot")
                update(node.transform.pivot);
            else if (target == "transform.rotationDeg" && type.kind == K::Vec3 &&
                     !declared->second.viewport_handle)
                node.transform.rotation = euler_yxz_degrees(std::get<Vec3>(value));
            else
                return reject("Invalid transform input binding");
        } else if (target.starts_with("materialApplication.") ||
                   target.starts_with("flattenMaterialApplication.")) {
            const bool flatten = target.starts_with("flattenMaterialApplication.");
            compiled::MaterialApplication* application = nullptr;
            if (flatten && node.flatten_material)
                application = &*node.flatten_material;
            if (!flatten)
                for (auto& attachment : node.attachments) {
                    if (auto* visual = std::get_if<Visual>(&attachment); visual && visual->material)
                        application = &*visual->material;
                    else if (auto* mesh = std::get_if<Mesh>(&attachment); mesh && mesh->material)
                        application = &*mesh->material;
                }
            const auto field = std::string_view(target).substr(flatten ? 27 : 20);
            if (!application || !bind_material(*application, field, type, value))
                return reject("Invalid local Material Application binding");
        } else if (target.starts_with("model.morphWeight.")) {
            const auto key = target.substr(std::string_view("model.morphWeight.").size());
            const auto it = std::ranges::find_if(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<Model>(attachment);
            });
            if (type.kind != K::Number || it == node.attachments.end())
                return reject("Model morph binding requires a Number input and local Model");
            auto& model = std::get<Model>(*it);
            const auto weight = std::holds_alternative<double>(value)
                                    ? std::get<double>(value)
                                    : static_cast<double>(std::get<std::int64_t>(value));
            ModelPlayback probe;
            if (!model.playback_catalog ||
                !probe.set_morph_weight(*model.playback_catalog, key, weight))
                return reject("Invalid Model morph binding key or weight");
            model.morph_weights.insert_or_assign(key, weight);
        } else if (target.starts_with("light.")) {
            auto it = std::ranges::find_if(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<Light>(attachment);
            });
            if (it == node.attachments.end())
                return reject("Light binding requires a local Light attachment");
            auto& light = std::get<Light>(*it);
            const auto kind = light.kind;
            if (target == "light.enabled" && type.kind == K::Boolean)
                light.enabled = std::get<bool>(value);
            else if (type.kind == K::Color) {
                const auto color = std::get<Color>(value);
                if (value_may_be_translucent || color.a < 1.0f)
                    return reject("Light color binding rejects colors with alpha below 1");
                if ((target == "light.color" && kind != LightKind::Hemisphere) ||
                    (target == "light.skyColor" && kind == LightKind::Hemisphere))
                    light.color = color;
                else if (target == "light.groundColor" && kind == LightKind::Hemisphere)
                    light.ground_color = color;
                else
                    return reject("Invalid Light color binding for this kind");
            } else if (type.kind == K::Number) {
                const auto v = std::holds_alternative<double>(value)
                                   ? std::get<double>(value)
                                   : static_cast<double>(std::get<std::int64_t>(value));
                if (std::abs(v) > std::numeric_limits<float>::max())
                    return reject("Light binding number exceeds float range");
                const auto n = static_cast<float>(v);
                if (target == "light.intensity")
                    light.intensity = n;
                else if (target == "light.range" &&
                         (kind == LightKind::Point || kind == LightKind::Spot))
                    light.range = n;
                else if (target == "light.innerConeAngleDeg" && kind == LightKind::Spot)
                    light.inner_cone_angle_deg = n;
                else if (target == "light.outerConeAngleDeg" && kind == LightKind::Spot)
                    light.outer_cone_angle_deg = n;
                else
                    return reject("Invalid Light number binding for this kind");
            } else
                return reject("Invalid Light input binding");
        } else if (target.starts_with("text.")) {
            auto it = std::ranges::find_if(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<StageText>(attachment);
            });
            if (it == node.attachments.end())
                return reject("Text binding requires a local Text attachment");
            auto& text = std::get<StageText>(*it);
            if (target == "text.style" && type.kind == K::TextStyle)
                text.style = std::get<TextStyleId>(value);
            else if (target == "text.content" && type.kind == K::String)
                text.content =
                    TextContent{InlineText{std::get<std::string>(value)}, TextMarkup::Plain};
            else if (target == "text.reveal" && type.kind == K::Number)
                text.reveal = std::clamp(std::holds_alternative<double>(value)
                                             ? std::get<double>(value)
                                             : static_cast<double>(std::get<std::int64_t>(value)),
                                         0.0, 1.0);
            else
                return reject("Invalid Text input binding");
        } else if (target == "visual.source" || target == "visual.tint") {
            auto it = std::ranges::find_if(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<Visual>(attachment);
            });
            if (it == node.attachments.end())
                return reject("Visual binding requires a local Visual attachment");
            auto& visual = std::get<Visual>(*it);
            if (target == "visual.tint" && type.kind == K::Color)
                visual.color = std::get<Color>(value);
            else if (target == "visual.source" && type.kind == K::Animation)
                visual.source = compiled::AnimationVisual{std::get<AnimationId>(value), {}};
            else if (target == "visual.source" && type.kind == K::Asset &&
                     type.allowed_kinds == std::vector{compiled::AssetKind::Image})
                visual.source = compiled::ImageVisual{std::get<AssetId>(value)};
            else
                return reject("Invalid Visual input binding");
        } else {
            return reject("Unknown or incompatible Composition binding target");
        }
        if (declared->second.viewport_handle && target != "transform.position" &&
            target != "transform.scale" && target != "transform.pivot")
            return reject("Viewport handle must bind a direct invertible transform field");
    }
    return Result<void, Diagnostics>::success();
}

// Producers in dependency order, otherwise in their given order. Members of a cycle are left out.
std::vector<std::size_t> place_producers(const std::vector<std::vector<std::size_t>>& inputs)
{
    std::vector<std::size_t> order;
    std::vector<bool> placed(inputs.size());
    while (order.size() < inputs.size()) {
        std::size_t next = 0;
        while (next < inputs.size() &&
               (placed[next] ||
                !std::ranges::all_of(inputs[next], [&](auto input) { return placed[input]; })))
            ++next;
        if (next == inputs.size())
            break;
        placed[next] = true;
        order.push_back(next);
    }
    return order;
}

// The Motion Track channel that writes the same value as a Composition binding target.
std::optional<MotionChannel> binding_motion_channel(std::string_view target)
{
    using P = MotionProperty;
    static constexpr std::array<std::pair<std::string_view, P>, 13> fields{{
        {"transform.position", P::Position},
        {"transform.rotationDeg", P::Rotation},
        {"transform.scale", P::Scale},
        {"transform.pivot", P::Pivot},
        {"visible", P::Visible},
        {"text.reveal", P::TextReveal},
        {"light.color", P::LightColor},
        {"light.skyColor", P::LightColor},
        {"light.groundColor", P::LightGroundColor},
        {"light.intensity", P::LightIntensity},
        {"light.range", P::LightRange},
        {"light.innerConeAngleDeg", P::LightInnerConeAngle},
        {"light.outerConeAngleDeg", P::LightOuterConeAngle},
    }};
    if (const auto found =
            std::ranges::find(fields, target, &std::pair<std::string_view, P>::first);
        found != fields.end())
        return MotionChannel{{}, found->second, {}};
    static constexpr std::array<std::pair<std::string_view, P>, 3> prefixes{{
        {"inputs.", P::CompositionInput},
        {"materialApplication.parameters.", P::MaterialParameter},
        {"flattenMaterialApplication.parameters.", P::MaterialParameter},
    }};
    for (const auto& [prefix, property] : prefixes)
        if (target.starts_with(prefix))
            return MotionChannel{{}, property, std::string(target.substr(prefix.size()))};
    if (constexpr std::string_view morph = "model.morphWeight."; target.starts_with(morph))
        return MotionChannel{{}, P::ModelMorphWeight, {}, std::string(target.substr(morph.size()))};
    if (stage_parameter_descriptor(target, stage_node_registry::ParameterWriter::compositionInput))
        return MotionChannel{{}, P::StageParameter, std::string(target)};
    return std::nullopt;
}

bool animatable_input(CompositionInputKind kind) noexcept
{
    using K = CompositionInputKind;
    return kind == K::Number || kind == K::Vec2 || kind == K::Vec3 || kind == K::Color;
}

StageInputRouteTable build_input_routes(std::span<const ExpandedNode> nodes,
                                        const SpatialDefinitions& definitions)
{
    StageInputRouteTable table;
    std::map<StageNodeAddress, std::size_t> mounts;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (const auto& composition = node.effective().composition) {
            const auto found = definitions.compositions.find(*composition);
            if (found == definitions.compositions.end())
                continue;
            mounts.emplace(node.address, i);
            for (const auto& [name, input] : found->second.contract.inputs) {
                const auto value = node.mount_inputs.find(name);
                if (animatable_input(input.type.kind) && value != node.mount_inputs.end())
                    table[i].emplace(name,
                                     StageInputRoutes{.kind = input.type.kind,
                                                      .base = input_motion_value(value->second)});
            }
        }
        if (node.definition->bindings.empty() || node.address.composition_instances.empty())
            continue;
        StageNodeAddress owner{node.address.composition_instances,
                               node.address.composition_instances.back()};
        owner.composition_instances.pop_back();
        const auto mount = mounts.find(owner);
        const auto inputs = mount == mounts.end() ? table.end() : table.find(mount->second);
        if (inputs == table.end())
            continue;
        for (const auto& [target, binding] : node.definition->bindings) {
            const auto input = inputs->second.find(binding.input);
            if (input == inputs->second.end())
                continue;
            const auto pointer = composition_pointer_child(node.path + "/bindings", target);
            if (target.starts_with("motion.")) {
                input->second.rate_binding = pointer;
                continue;
            }
            const auto channel = binding_motion_channel(target);
            if (!channel && target != "visual.tint")
                continue;
            StageInputRoute route{.node = i, .mapping = binding.mapping};
            if (channel) {
                route.property = channel->property;
                route.parameter = channel->model_node.value_or(channel->parameter);
                route.flatten = target.starts_with("flattenMaterialApplication.");
                if (channel->property == MotionProperty::CompositionInput) {
                    const auto child = table.find(i);
                    if (child == table.end())
                        continue;
                    const auto nested = child->second.find(route.parameter);
                    if (nested == child->second.end())
                        continue;
                    nested->second.source.emplace(mount->second, binding.input);
                }
                if (!binding.mapping && input->second.kind == CompositionInputKind::Color &&
                    (channel->property == MotionProperty::StageParameter ||
                     is_light_motion_property(channel->property)))
                    input->second.opaque_binding = pointer;
            }
            input->second.routes.push_back(std::move(route));
        }
    }
    // Mounts precede the Nodes they expand, so one reverse pass reaches every outer input.
    for (auto& [index, inputs] : std::views::reverse(table))
        for (auto& [name, input] : inputs) {
            if (!input.source)
                continue;
            const auto mount = table.find(input.source->first);
            if (mount == table.end())
                continue;
            const auto found = mount->second.find(input.source->second);
            if (found == mount->second.end())
                continue;
            auto& outer = found->second;
            if (!input.rate_binding.empty())
                outer.rate_binding = input.rate_binding;
            if (!input.opaque_binding.empty() && outer.kind == CompositionInputKind::Color)
                outer.opaque_binding = input.opaque_binding;
        }
    return table;
}

class StageExpansion {
public:
    StageExpansion(const SpatialDefinitions& definitions, std::optional<StageSpace> space,
                   const CompositionAssetKinds* assets = nullptr,
                   const StageMountKey* mount = nullptr,
                   const CompositionDesiredInputs* desired = nullptr,
                   std::size_t node_limit = max_expanded_stage_nodes,
                   std::size_t composition_depth_offset = 0)
        : m_definitions(definitions), m_space(space), m_assets(assets), m_mount(mount),
          m_desired(desired), m_node_limit(node_limit),
          m_composition_depth_offset(composition_depth_offset)
    {
    }

    Result<std::vector<ExpandedNode>, Diagnostics>
    expand(const Stage& stage, std::size_t initial_depth = 0, std::size_t socket_links = 0)
    {
        m_stage_tracks = m_root_tracks = stage.motion_tracks;
        m_stage_cast = stage.cast;
        if (stage.tone_mapping > ToneMapping::None)
            return fail<std::vector<ExpandedNode>>("spatial.invalid_tone_mapping",
                                                   "Unknown Stage tone mapping curve.");
        for (const auto& output : stage.outputs)
            if (output.color_pipeline != ColorPipeline::Sdr &&
                output.color_pipeline != ColorPipeline::Hdr)
                return fail<std::vector<ExpandedNode>>("spatial.invalid_color_pipeline",
                                                       "Unknown Stage output color pipeline.");
        for (const auto& output : stage.outputs)
            if (output.bloom &&
                (output.color_pipeline != ColorPipeline::Hdr || !output.bloom->valid()))
                return fail<std::vector<ExpandedNode>>(
                    "spatial.invalid_bloom",
                    "Stage output bloom requires HDR and values within their ranges.");
        if (stage.space == StageSpace::Canvas2D && stage.tone_mapping != ToneMapping::None &&
            !stage_has_hdr_output(stage.outputs))
            return fail<std::vector<ExpandedNode>>(
                "spatial.invalid_tone_mapping",
                "Canvas2D requires tone mapping to be none unless an output uses HDR.");
        if (!visit(stage.nodes, stage.id, {}, {}, std::nullopt, initial_depth, nullptr, {},
                   record_path(m_definitions.stages, stage.id, "stages") + "/nodes"))
            return Result<std::vector<ExpandedNode>, Diagnostics>::failure(std::move(m_errors));
        if (!validate_inline_input_tracks() || !validate_text_motion_targets() ||
            !validate_simulation_bindings() || !validate_model_sockets(stage.outputs, socket_links))
            return Result<std::vector<ExpandedNode>, Diagnostics>::failure(std::move(m_errors));
        std::set<StageNodeAddress> cameras;
        for (const auto& node : m_nodes)
            if (std::any_of(node.effective().attachments.begin(),
                            node.effective().attachments.end(),
                            [](const auto& a) { return std::holds_alternative<Camera>(a); }))
                cameras.insert(node.address);
        std::vector<SurfaceProducer> surfaces;
        std::set<std::string_view> output_names;
        m_output_order.clear();
        m_preview_host = stage.preview_host;
        std::vector<std::size_t> viewports;
        for (std::size_t index = 0; index < stage.outputs.size(); ++index) {
            const auto& output = stage.outputs[index];
            if (!cameras.contains(output.camera))
                return fail<std::vector<ExpandedNode>>(
                    "spatial.missing_camera",
                    "Stage output does not reference a Camera: " + address_text(output.camera));
            if (const auto* viewport = std::get_if<ViewportOutput>(&output.target)) {
                if (output.id && !output_names.insert(output.id->text()).second)
                    return fail<std::vector<ExpandedNode>>(
                        "spatial.duplicate_output_id",
                        "Stage output name is used more than once: " + output.id->text());
                if (!valid_output(*viewport))
                    return fail<std::vector<ExpandedNode>>("spatial.invalid_viewport",
                                                           "Invalid normalized Stage viewport");
                viewports.push_back(index);
            } else {
                const auto& target = std::get<SurfaceOutput>(output.target);
                if (output.id)
                    return fail<std::vector<ExpandedNode>>(
                        "spatial.surface_output_id",
                        "A surface output is named by its surface: " + target.surface.text());
                if (std::ranges::any_of(surfaces, [&](const auto& producer) {
                        return producer.target->surface == target.surface;
                    }))
                    return fail<std::vector<ExpandedNode>>(
                        "spatial.duplicate_surface_producer",
                        "Multiple Camera outputs produce one Render Surface: " +
                            target.surface.text());
                if (!output_names.insert(target.surface.text()).second)
                    return fail<std::vector<ExpandedNode>>(
                        "spatial.duplicate_output_id",
                        "Stage output name is used more than once: " + target.surface.text());
                if (!valid_stage_surface_size(target.size))
                    return fail<std::vector<ExpandedNode>>(
                        "spatial.invalid_surface_size",
                        "Stage output surface needs a scale in (0, 2], or positive dimensions of "
                        "at most 8192 per axis and 16777216 pixels: " +
                            target.surface.text());
                surfaces.push_back({index, &target, {}});
            }
        }
        if (!order_surface_producers(surfaces))
            return Result<std::vector<ExpandedNode>, Diagnostics>::failure(std::move(m_errors));
        m_output_order.insert(m_output_order.end(), viewports.begin(), viewports.end());
        return Result<std::vector<ExpandedNode>, Diagnostics>::success(std::move(m_nodes));
    }

    // Output indices after expand(): surface producers before their consumers, then
    // viewports in authored order.
    const std::vector<std::size_t>& output_order() const noexcept { return m_output_order; }
    const std::map<std::pair<std::size_t, std::string>, std::size_t>&
    surface_exports() const noexcept
    {
        return m_surface_exports;
    }

    Result<void, Diagnostics> validate_composition(const Composition& composition,
                                                   const CompositionInputs& overrides)
    {
        const auto path = record_path(m_definitions.compositions, composition.id, "compositions");
        auto contract = validate_composition_contract(composition.contract, path, m_assets);
        if (!contract)
            return contract;
        auto inputs = resolve_composition_inputs(composition.contract, {}, overrides,
                                                 path + "/inputs", m_assets);
        if (!inputs)
            return Result<void, Diagnostics>::failure(inputs.error());
        std::map<std::string, std::size_t> handle_bindings;
        const auto count_handles = [&](const auto& self, const std::vector<StageNode>& nodes,
                                       std::size_t depth) -> void {
            if (depth >= max_stage_node_depth)
                return;
            for (const auto& node : nodes) {
                for (const auto& [target, binding] : node.bindings) {
                    (void)target;
                    ++handle_bindings[binding.input];
                }
                self(self, node.children, depth + 1);
            }
        };
        count_handles(count_handles, composition.nodes, 0);
        for (const auto& [name, input] : composition.contract.inputs)
            if (input.viewport_handle && handle_bindings[name] != 1)
                return Result<void, Diagnostics>::failure({Diagnostic{
                    .code = "composition.viewport_handle",
                    .message = "Viewport handle requires exactly one direct transform binding",
                    .json_pointer =
                        composition_pointer_child(path + "/inputs", name) + "/viewportHandle"}});
        m_active_compositions.insert(composition.id);
        m_root_tracks = composition.motion_tracks;
        if (!visit(composition.nodes, composition.id, {}, {}, std::nullopt, 0,
                   &composition.contract, inputs.value(), path + "/nodes"))
            return Result<void, Diagnostics>::failure(std::move(m_errors));
        if (!validate_inline_input_tracks() || !validate_text_motion_targets() ||
            !validate_simulation_bindings(&composition.contract, path) ||
            !validate_model_sockets({}, 0))
            return Result<void, Diagnostics>::failure(std::move(m_errors));
        return Result<void, Diagnostics>::success();
    }

private:
    struct SurfaceProducer {
        std::size_t output;
        const SurfaceOutput* target;
        std::vector<std::size_t> inputs; // Indices of other producers.
    };

    // Every producer draws this whole Stage except its exclusions, so any other displayed
    // surface is an input. Hidden nodes count because they can be shown without remounting.
    // Sibling mounts are ordered later, when the presentation context is known.
    bool order_surface_producers(std::vector<SurfaceProducer>& producers)
    {
        const auto reject = [&](std::string code, std::string message) {
            m_errors.push_back({.code = std::move(code), .message = std::move(message)});
            return false;
        };
        std::vector<std::vector<std::size_t>> sources(m_nodes.size());
        for (std::size_t i = 0; i < m_nodes.size(); ++i) {
            for (const auto& use : stage_surface_uses(m_nodes[i].effective().attachments)) {
                if (use.source->mount)
                    continue;
                const auto found = std::ranges::find_if(producers, [&](const auto& producer) {
                    return producer.target->surface == use.source->surface;
                });
                if (found != producers.end())
                    sources[i].push_back(static_cast<std::size_t>(found - producers.begin()));
                else if (!m_preview_host)
                    return reject("spatial.missing_surface_producer",
                                  "No Stage output produces the displayed surface: " +
                                      use.source->surface.text());
            }
        }
        for (std::size_t producer = 0; producer < producers.size(); ++producer) {
            auto& entry = producers[producer];
            for (const auto& address : entry.target->exclude)
                if (std::ranges::find(m_nodes, address, &ExpandedNode::address) == m_nodes.end())
                    return reject("spatial.missing_surface_exclusion",
                                  "Stage output excludes an unknown node: " +
                                      address_text(address));
            std::vector<bool> excluded(m_nodes.size());
            for (std::size_t i = 0; i < m_nodes.size(); ++i) {
                const auto& node = m_nodes[i];
                excluded[i] = (node.parent_index && excluded[*node.parent_index]) ||
                              std::ranges::find(entry.target->exclude, node.address) !=
                                  entry.target->exclude.end();
                if (excluded[i])
                    continue;
                for (const auto source : sources[i]) {
                    if (source == producer)
                        return reject("spatial.surface_feedback",
                                      "Stage output shows its own surface " +
                                          entry.target->surface.text() + " on " +
                                          address_text(node.address) +
                                          "; exclude that node from the output");
                    entry.inputs.push_back(source);
                }
            }
        }
        std::vector<std::vector<std::size_t>> inputs;
        for (const auto& producer : producers)
            inputs.push_back(producer.inputs);
        const auto order = place_producers(inputs);
        if (order.size() < producers.size()) {
            std::string names;
            for (std::size_t i = 0; i < producers.size(); ++i)
                if (std::ranges::find(order, i) == order.end())
                    names += (names.empty() ? "" : ", ") + producers[i].target->surface.text();
            return reject("spatial.surface_cycle",
                          "Stage output surfaces depend on each other: " + names);
        }
        for (const auto producer : order)
            m_output_order.push_back(producers[producer].output);
        return true;
    }

    std::optional<std::size_t> find_expanded_node(const StageNodeAddress& address) const
    {
        const auto found = std::ranges::find(m_nodes, address, &ExpandedNode::address);
        if (found == m_nodes.end())
            return std::nullopt;
        return static_cast<std::size_t>(found - m_nodes.begin());
    }

    std::optional<std::size_t> resolve_exported_surface(std::vector<StageNodePath> instances,
                                                        StageNodePath mount_path,
                                                        std::string export_name,
                                                        std::string_view json_pointer = "")
    {
        for (std::size_t hop = 0; hop <= max_composition_depth; ++hop) {
            const StageNodeAddress mount_address{instances, mount_path};
            const auto mount_index = find_expanded_node(mount_address);
            if (!mount_index || !m_nodes[*mount_index].effective().composition) {
                m_errors.push_back(
                    {.code = "spatial.missing_simulation_surface_export",
                     .message = "Simulation Surface export requires a local Composition mount: " +
                                address_text(mount_address),
                     .json_pointer = std::string(json_pointer)});
                return std::nullopt;
            }
            const auto& composition_id = *m_nodes[*mount_index].effective().composition;
            const auto comp = m_definitions.compositions.find(composition_id);
            if (comp == m_definitions.compositions.end()) {
                m_errors.push_back({.code = "spatial.missing_composition",
                                    .message = "Unknown Composition: " + composition_id.text(),
                                    .json_pointer = std::string(json_pointer)});
                return std::nullopt;
            }
            const auto exported = comp->second.contract.surfaces.find(export_name);
            if (exported == comp->second.contract.surfaces.end()) {
                m_errors.push_back({.code = "spatial.missing_simulation_surface_export",
                                    .message = "Composition '" + composition_id.text() +
                                               "' does not export Simulation Surface '" +
                                               export_name + "'",
                                    .json_pointer = std::string(json_pointer)});
                return std::nullopt;
            }
            instances.push_back(std::move(mount_path));
            if (!exported->second.export_name) {
                const StageNodeAddress terminal_address{instances, exported->second.node};
                const auto terminal_index = find_expanded_node(terminal_address);
                if (!terminal_index ||
                    !stage_simulation(m_nodes[*terminal_index].effective().attachments)) {
                    m_errors.push_back({.code = "spatial.missing_simulation_surface",
                                        .message = "Composition surface export '" + export_name +
                                                   "' does not name a Simulation Surface: " +
                                                   address_text(terminal_address),
                                        .json_pointer = std::string(json_pointer)});
                    return std::nullopt;
                }
                return terminal_index;
            }
            mount_path = exported->second.node;
            export_name = *exported->second.export_name;
        }
        m_errors.push_back({.code = "spatial.composition_depth",
                            .message = "Composition surface export chain exceeds depth limit",
                            .json_pointer = std::string(json_pointer)});
        return std::nullopt;
    }

    std::optional<std::size_t>
    resolve_simulation_binding(const ExpandedNode& consumer,
                               const compiled::MaterialApplicationSimulationOverride& binding)
    {
        std::optional<std::size_t> producer_index;
        if (binding.export_name) {
            producer_index = resolve_exported_surface(consumer.address.composition_instances,
                                                      binding.node, *binding.export_name);
            if (!producer_index)
                return std::nullopt;
        } else {
            const StageNodeAddress address{consumer.address.composition_instances, binding.node};
            producer_index = find_expanded_node(address);
            if (!producer_index ||
                !stage_simulation(m_nodes[*producer_index].effective().attachments)) {
                m_errors.push_back({.code = "spatial.missing_simulation_surface",
                                    .message = "Texture binding names a Node without a "
                                               "Simulation Surface: " +
                                               address_text(address)});
                return std::nullopt;
            }
        }
        const auto* simulation = stage_simulation(m_nodes[*producer_index].effective().attachments);
        if (!simulation || binding.attachment >= simulation->attachment_count) {
            m_errors.push_back({.code = "spatial.simulation_attachment_range",
                                .message = "Texture binding reads an attachment that the "
                                           "Simulation Surface does not have: " +
                                           address_text(m_nodes[*producer_index].address)});
            return std::nullopt;
        }
        return producer_index;
    }

    // References are local to the definition that authored them, or target an explicit
    // public surface export on a local mounted Composition.
    bool validate_simulation_bindings(const CompositionContract* root_contract = nullptr,
                                      std::string_view root_path = "")
    {
        m_surface_exports.clear();
        if (root_contract) {
            for (const auto& [name, entry] : root_contract->surfaces) {
                const auto pointer = composition_pointer_child(
                    composition_pointer_child(root_path, "surfaces"), name);
                if (!entry.export_name) {
                    const StageNodeAddress address{{}, entry.node};
                    const auto terminal = find_expanded_node(address);
                    if (!terminal ||
                        !stage_simulation(m_nodes[*terminal].effective().attachments)) {
                        m_errors.push_back({.code = "spatial.missing_simulation_surface",
                                            .message = "Composition surface export '" + name +
                                                       "' does not name a Simulation Surface: " +
                                                       address_text(address),
                                            .json_pointer = pointer});
                        return false;
                    }
                } else if (!resolve_exported_surface({}, entry.node, *entry.export_name, pointer)) {
                    return false;
                }
            }
        }
        for (std::size_t i = 0; i < m_nodes.size(); ++i) {
            const auto& effective = m_nodes[i].effective();
            if (!effective.composition)
                continue;
            const auto comp = m_definitions.compositions.find(*effective.composition);
            if (comp == m_definitions.compositions.end())
                continue;
            for (const auto& [name, _] : comp->second.contract.surfaces) {
                const auto terminal = resolve_exported_surface(
                    m_nodes[i].address.composition_instances, m_nodes[i].address.terminal, name);
                if (!terminal)
                    return false;
                m_surface_exports.emplace(std::pair{i, name}, *terminal);
            }
        }

        std::vector<std::size_t> sim_nodes;
        std::map<std::size_t, std::size_t> sim_index_by_node;
        for (std::size_t i = 0; i < m_nodes.size(); ++i) {
            if (stage_simulation(m_nodes[i].effective().attachments)) {
                sim_index_by_node.emplace(i, sim_nodes.size());
                sim_nodes.push_back(i);
            }
        }
        std::vector<std::vector<std::size_t>> sim_inputs(sim_nodes.size());
        for (std::size_t i = 0; i < m_nodes.size(); ++i) {
            const auto& node = m_nodes[i];
            const auto* own_sim = stage_simulation(node.effective().attachments);
            for (const auto* application : stage_node_materials(node.effective())) {
                const bool is_sim_material = own_sim && application == &own_sim->material;
                for (const auto& binding : application->simulations) {
                    const auto producer = resolve_simulation_binding(node, binding);
                    if (!producer)
                        return false;
                    if (is_sim_material) {
                        const auto consumer_it = sim_index_by_node.find(i);
                        const auto producer_it = sim_index_by_node.find(*producer);
                        if (consumer_it != sim_index_by_node.end() &&
                            producer_it != sim_index_by_node.end())
                            sim_inputs[consumer_it->second].push_back(producer_it->second);
                    }
                }
            }
        }
        const auto order = place_producers(sim_inputs);
        if (order.size() < sim_nodes.size()) {
            std::string names;
            for (std::size_t i = 0; i < sim_nodes.size(); ++i)
                if (std::ranges::find(order, i) == order.end())
                    names +=
                        (names.empty() ? "" : ", ") + address_text(m_nodes[sim_nodes[i]].address);
            m_errors.push_back(
                {.code = "spatial.simulation_cycle",
                 .message = "Simulation Surfaces form a dependency cycle: " + names});
            return false;
        }
        return true;
    }

    // A Scene cue may play an inline track that no entry binds.
    bool validate_inline_input_tracks()
    {
        std::optional<StageInputRouteTable> routes;
        for (const auto& track : m_root_tracks) {
            const auto writers = motion_track_input_writers(track);
            if (!writers) {
                m_errors = writers.error();
                return false;
            }
            for (const auto& writer : writers.value()) {
                const StageNodeAddress address{{}, writer.channel.target};
                const auto node = std::ranges::find(m_nodes, address, &ExpandedNode::address);
                // The feature graph reports missing Nodes. A preview may expand only a subtree.
                if (node == m_nodes.end())
                    continue;
                if (!routes)
                    routes = build_input_routes(m_nodes, m_definitions);
                if (auto checked = validate_motion_input_target(
                        *routes, static_cast<std::size_t>(node - m_nodes.begin()), writer);
                    !checked) {
                    m_errors = std::move(checked).error();
                    return false;
                }
            }
        }
        return true;
    }

    bool validate_text_motion_targets()
    {
        // Record track paths are relative to the binding occurrence, including
        // descendants introduced by Composition expansion. Resolve them using
        // the same parent-before-child order as the runtime sampler.
        std::optional<std::map<std::pair<std::size_t, StageNodeId>, std::size_t>> children;
        std::map<const MotionTrack*, std::set<MotionChannel>> channels_by_track;
        std::optional<StageInputRouteTable> input_routes;
        for (std::size_t i = 0; i < m_nodes.size(); ++i) {
            const auto& effective = m_nodes[i].effective();
            std::vector<std::pair<const MotionTrack*, MotionTrackRefKind>> tracks;
            for (const auto& entry : effective.motion)
                if (entry.track)
                    if (const auto* track = ambient_track(*entry.track, m_nodes[i].authored.record))
                        tracks.push_back({track, entry.track->kind});
            if (effective.motion.empty() && effective.ambient_motion)
                tracks.push_back({&*effective.ambient_motion, MotionTrackRefKind::Record});
            for (const auto& [track, kind] : tracks) {
                auto found = channels_by_track.find(track);
                if (found == channels_by_track.end()) {
                    auto channels = motion_track_channels(*track);
                    if (!channels) {
                        m_errors = std::move(channels).error();
                        return false;
                    }
                    found = channels_by_track.emplace(track, std::move(channels).value()).first;
                }
                const auto target_index =
                    [&](const MotionChannel& channel) -> std::optional<std::size_t> {
                    std::size_t target = i;
                    if (kind == MotionTrackRefKind::Inline && !channel.target.empty()) {
                        const StageNodeAddress address{m_nodes[i].address.composition_instances,
                                                       channel.target};
                        const auto found_node =
                            std::ranges::find(m_nodes, address, &ExpandedNode::address);
                        if (found_node == m_nodes.end())
                            return std::nullopt;
                        return static_cast<std::size_t>(found_node - m_nodes.begin());
                    }
                    if (!channel.target.empty() && !children) {
                        children.emplace();
                        for (std::size_t j = 0; j < m_nodes.size(); ++j)
                            if (m_nodes[j].parent_index)
                                children->emplace(
                                    std::pair{*m_nodes[j].parent_index, m_nodes[j].definition->id},
                                    j);
                    }
                    for (const auto& segment : channel.target) {
                        const auto child = children->find({target, segment});
                        if (child == children->end())
                            return std::nullopt;
                        target = child->second;
                    }
                    return target;
                };
                if (std::ranges::any_of(found->second, [](const auto& c) {
                        return c.property == MotionProperty::CompositionInput;
                    })) {
                    if (!input_routes)
                        input_routes = build_input_routes(m_nodes, m_definitions);
                    const auto writers = motion_track_input_writers(*track);
                    if (!writers) {
                        m_errors = writers.error();
                        return false;
                    }
                    for (const auto& writer : writers.value())
                        if (auto checked = validate_motion_input_target(
                                *input_routes, target_index(writer.channel), writer);
                            !checked) {
                            m_errors = std::move(checked).error();
                            return false;
                        }
                }
                if (std::ranges::any_of(found->second,
                                        [](const auto& c) { return c.model_node.has_value(); })) {
                    auto checked = validate_model_motion_targets(
                        *track,
                        [&](const MotionChannel& channel)
                            -> std::optional<std::pair<std::size_t, std::uint32_t>> {
                            const auto target = target_index(channel);
                            if (!target)
                                return std::nullopt;
                            for (const auto& attachment : m_nodes[*target].effective().attachments)
                                if (const auto* model = std::get_if<Model>(&attachment))
                                    if (const auto node = model->resolve_motion_channel(channel))
                                        return std::pair{*target, *node};
                            return std::nullopt;
                        });
                    if (!checked) {
                        m_errors = std::move(checked).error();
                        return false;
                    }
                }
                for (const auto& channel : found->second) {
                    if (is_avatar_motion_property(channel.property)) {
                        const auto target = target_index(channel);
                        if (!target)
                            return error("motion.avatar_target",
                                         "Avatar Motion Track target is missing.");
                        const auto& node = m_nodes[*target];
                        if (node.address.composition_instances.empty() &&
                            std::ranges::any_of(m_stage_cast, [&](const auto& entry) {
                                return entry.node == node.address.terminal;
                            }))
                            continue;
                        const Model* avatar = nullptr;
                        for (const auto& attachment : node.effective().attachments)
                            if (const auto* model = std::get_if<Model>(&attachment);
                                model && model->playback_catalog &&
                                model->playback_catalog->vrm_expression_keys)
                                avatar = model;
                        if (!avatar)
                            return error("motion.avatar_target",
                                         "Avatar Motion Track needs a VRM Model.");
                        if (channel.property == MotionProperty::CharacterExpression &&
                            !(avatar->character
                                  ? avatar->character->motion_expressions.contains(
                                        channel.parameter)
                                  : avatar->playback_catalog->vrm_expression_keys->contains(
                                        channel.parameter)))
                            return error("motion.expression_target",
                                         "Unknown Expression '" + channel.parameter + "'.");
                        continue;
                    }
                    if (channel.model_node &&
                        channel.property != MotionProperty::ModelMorphWeight &&
                        track->clock != LayoutClockDomain::Gameplay) {
                        const auto target = target_index(channel);
                        if (target)
                            for (const auto& attachment : m_nodes[*target].effective().attachments)
                                if (const auto* model = std::get_if<Model>(&attachment);
                                    model && model->playback_catalog) {
                                    const auto index = model->resolve_node(*channel.model_node);
                                    if (index && model->playback_catalog->gameplay_tracked_ancestors
                                                     .contains(*index))
                                        return error("motion.model_ambient_tracked_region",
                                                     "Unscaled Model Motion Track targets "
                                                     "gameplay-tracked ancestry.");
                                }
                    }
                    if (channel.property != MotionProperty::TextReveal) {
                        if (!is_attachment_motion_property(channel.property))
                            continue;
                        const auto target = target_index(channel);
                        if (!target ||
                            !supports_motion_channel(m_nodes[*target].effective().attachments,
                                                     m_nodes[*target].effective().flatten, channel))
                            return error(attachment_motion_error(channel.property).first,
                                         attachment_motion_error(channel.property).second);
                        continue;
                    }
                    const auto target = target_index(channel);
                    if (!target)
                        return error("motion.text_reveal_target", "textReveal target is missing");
                    if (std::ranges::none_of(
                            m_nodes[*target].effective().attachments,
                            [](const auto& a) { return std::holds_alternative<StageText>(a); }))
                        return error("motion.text_reveal_target",
                                     "textReveal requires a Stage Text attachment");
                }
            }
        }
        return true;
    }

    // A socket needs its parent's Model pose (or an exact cast entry anchored on its parent), and
    // that pose may read only ordinary Nodes.
    bool validate_model_sockets(std::span<const StageOutput> outputs, std::size_t initial_links)
    {
        if (initial_links == 0 && std::ranges::none_of(m_nodes, [](const auto& node) {
                return node.definition->model_socket.has_value();
            }))
            return true;
        std::vector<std::size_t> links;
        links.reserve(m_nodes.size());
        for (const auto& node : m_nodes) {
            auto count = node.parent_index ? links[*node.parent_index] : initial_links;
            if (const auto& socket = node.definition->model_socket) {
                if (socket->cast) {
                    const auto entry =
                        std::ranges::find(m_stage_cast, *socket->cast, &StageCastEntry::id);
                    const auto valid_parent =
                        node.parent_index && m_space && *m_space == StageSpace::World3D &&
                        m_nodes[*node.parent_index].address.composition_instances.empty() &&
                        entry != m_stage_cast.end() &&
                        entry->node == m_nodes[*node.parent_index].address.terminal;
                    if (!valid_parent)
                        return error("model.socket_cast",
                                     "A cast Model Socket requires its Stage Cast entry on the "
                                     "immediate parent anchor: " +
                                         address_text(node.address));
                } else {
                    const Model* model = nullptr;
                    if (node.parent_index)
                        for (const auto& attachment :
                             m_nodes[*node.parent_index].effective().attachments)
                            if (const auto* value = std::get_if<Model>(&attachment))
                                model = value;
                    if (!model || !model->playback_catalog ||
                        !model->playback_catalog->socket_nodes.contains(socket->node) ||
                        (m_space && *m_space != StageSpace::World3D))
                        return error(
                            "model.socket_parent",
                            "A Model Socket requires a World Model on the immediate parent: " +
                                address_text(node.address));
                }
                if (++count > max_model_socket_links)
                    return error("model.socket_depth",
                                 "More than " + std::to_string(max_model_socket_links) +
                                     " Model Sockets on one path: " + address_text(node.address));
            }
            links.push_back(count);
        }
        const auto follows = [&](const StageNodeAddress& address) {
            for (std::size_t i = 0; i < m_nodes.size(); ++i)
                if (links[i] != 0 && m_nodes[i].address == address)
                    return true;
            return false;
        };
        const bool camera_follows = std::ranges::any_of(
            outputs, [&](const auto& output) { return follows(output.camera); });
        for (const auto& node : m_nodes)
            for (const auto& attachment : node.effective().attachments) {
                const auto* model = std::get_if<Model>(&attachment);
                if (!model)
                    continue;
                const auto cyclic = [&](const auto& target) {
                    return std::visit(
                        [&](const auto& value) {
                            using T = std::decay_t<decltype(value)>;
                            if constexpr (std::is_same_v<T, ModelStageNodeTarget>)
                                return follows(value.address);
                            else if constexpr (std::is_same_v<T, ModelAnchorTarget>) {
                                for (std::size_t i = 0; i < m_nodes.size(); ++i)
                                    if (links[i] != 0 && m_nodes[i].effective().anchor &&
                                        !m_nodes[i].address.terminal.empty() &&
                                        m_nodes[i].address.terminal.back().text() ==
                                            value.anchor.text())
                                        return true;
                                return false;
                            } else
                                return std::is_same_v<T, ModelGazeActiveCamera> && camera_follows;
                        },
                        target);
                };
                if ((model->gaze && cyclic(model->gaze->target)) ||
                    std::ranges::any_of(model->ik,
                                        [&](const auto& ik) { return cyclic(ik.chain.target); }))
                    return error("model.socket_target",
                                 "Gaze and IK targets cannot follow a Model Socket: " +
                                     address_text(node.address));
            }
        return true;
    }

    bool error(std::string code, std::string message)
    {
        m_errors.push_back(spatial_error(std::move(code), std::move(message)));
        return false;
    }

    bool visit(const std::vector<StageNode>& nodes,
               const std::variant<StageId, CompositionId>& record,
               const std::vector<StageNodePath>& instances, const StageNodePath& prefix,
               std::optional<std::size_t> parent, std::size_t depth,
               const CompositionContract* contract, const CompositionInputs& inputs,
               const std::string& nodes_path,
               const std::set<std::string>* translucent_inputs = nullptr)
    {
        if (nodes.empty())
            return true;
        if (depth >= max_stage_node_depth)
            return error("spatial.node_depth", "Stage Node hierarchy exceeds its depth limit");
        std::set<StageNodeId> siblings;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto& node = nodes[i];
            const auto node_path = nodes_path + "/" + std::to_string(i);
            if (!siblings.insert(node.id).second)
                return error("spatial.duplicate_node",
                             "Duplicate sibling Stage Node: " + node.id.text());
            if (m_nodes.size() >= m_node_limit)
                return error("spatial.node_limit", "Expanded Stage exceeds its node limit");
            const auto nested = node.composition
                                    ? m_definitions.compositions.find(*node.composition)
                                    : m_definitions.compositions.end();
            const auto* nested_contract =
                nested == m_definitions.compositions.end() ? nullptr : &nested->second.contract;
            std::optional<StageNode> bound;
            std::set<std::string> nested_translucent_inputs;
            const bool emits = std::ranges::any_of(node.attachments, [](const auto& attachment) {
                const auto* region = std::get_if<InputRegion>(&attachment);
                return region && region->signal.has_value();
            });
            if (!node.bindings.empty() || emits) {
                bound.emplace(StageNode{node.id,
                                        node.transform,
                                        node.canvas,
                                        node.attachments,
                                        node.composition,
                                        {},
                                        node.visible,
                                        node.canvas_bounds,
                                        node.flatten,
                                        node.flatten_bounds,
                                        node.grid_mesh,
                                        node.flatten_material,
                                        node.ambient_motion,
                                        node.inputs,
                                        node.input_properties,
                                        node.bindings,
                                        node.motion,
                                        node.reactive_drivers});
                bound->model_socket = node.model_socket;
                auto applied =
                    apply_composition_bindings(*bound, contract, inputs, nested_contract, node_path,
                                               translucent_inputs, &nested_translucent_inputs);
                if (!applied) {
                    m_errors = std::move(applied.error());
                    return false;
                }
                for (auto& attachment : bound->attachments) {
                    auto* region = std::get_if<InputRegion>(&attachment);
                    if (!region || !region->signal)
                        continue;
                    const auto signal_path = node_path + "/inputRegion/signal";
                    if (!contract || region->target) {
                        m_errors.push_back(
                            Diagnostic{.code = "composition.signal",
                                       .message = "Composition Signal requires an internal Input "
                                                  "Region without a direct target",
                                       .json_pointer = signal_path});
                        return false;
                    }
                    auto payload = resolve_composition_signal(*contract, inputs, *region->signal,
                                                              signal_path, m_assets);
                    if (!payload) {
                        m_errors = std::move(payload.error());
                        return false;
                    }
                    for (const auto& [name, value] : payload.value())
                        region->signal->payload.insert_or_assign(name, value);
                }
            }
            const auto& effective = bound ? *bound : node;
            if (!effective.composition &&
                (!effective.inputs.empty() || !effective.input_properties.empty())) {
                m_errors.push_back(Diagnostic{.code = "composition.inputs_without_mount",
                                              .message = "Inputs require a Composition mount",
                                              .json_pointer = node_path + "/inputs"});
                return false;
            }
            auto checked = validate_stage_node(effective, m_space);
            if (!checked) {
                m_errors = std::move(checked.error());
                for (auto& diagnostic : m_errors)
                    if (diagnostic.json_pointer.empty())
                        diagnostic.json_pointer = node_path;
                return false;
            }
            for (const auto& attachment : effective.attachments) {
                const auto* controller = std::get_if<StageControllerAttachment>(&attachment);
                if (!controller || !controller->activity_contract)
                    continue;
                if (std::holds_alternative<CompositionId>(record) || m_activity_controller_seen) {
                    m_errors.push_back(Diagnostic{
                        .code = "stage.invalid_activity_contract",
                        .message = "Only one Stage-owned node may declare an activity contract",
                        .json_pointer = node_path + "/controller/activityContract"});
                    return false;
                }
                m_activity_controller_seen = true;
            }
            for (std::size_t entry_index = 0; entry_index < effective.motion.size();
                 ++entry_index) {
                const auto& ref = *effective.motion[entry_index].track;
                const auto* track = ambient_track(ref, record);
                if (!track) {
                    m_errors.push_back(
                        Diagnostic{.code = "motion.missing_track",
                                   .message = "Unknown selected Motion Track: " + ref.id.text(),
                                   .json_pointer = node_path + "/motion/" +
                                                   std::to_string(entry_index) + "/track"});
                    return false;
                }
                for (std::size_t marker_index = 0; marker_index < track->markers.size();
                     ++marker_index) {
                    const auto& marker = track->markers[marker_index];
                    if (!marker.composition_signal)
                        continue;
                    const auto signal_path =
                        (ref.kind == MotionTrackRefKind::Record
                             ? record_path(m_definitions.motion_tracks, ref.id, "motionTracks")
                             : inline_track_path(*track, record)) +
                        "/markers/" + std::to_string(marker_index) + "/signal";
                    if (!contract) {
                        m_errors.push_back(
                            Diagnostic{.code = "composition.signal_owner",
                                       .message = "Signal marker requires a Composition owner",
                                       .json_pointer = signal_path});
                        return false;
                    }
                    auto payload = resolve_composition_signal(
                        *contract, inputs, *marker.composition_signal, signal_path, m_assets);
                    if (!payload) {
                        m_errors = std::move(payload.error());
                        return false;
                    }
                }
            }
            auto path = prefix;
            path.push_back(node.id);
            const auto index = m_nodes.size();
            auto overrides = effective.inputs;
            CompositionInputs desired;
            if (m_mount && m_desired) {
                const auto found = m_desired->find(StageNodeKey{*m_mount, {instances, path}});
                if (found != m_desired->end()) {
                    if (!effective.composition || !instances.empty()) {
                        m_errors.push_back(Diagnostic{
                            .code = "composition.invalid_desired_target",
                            .message = "Desired inputs require a public Stage Composition mount",
                            .json_pointer = node_path + "/inputs"});
                        return false;
                    }
                    desired = found->second;
                }
            }
            m_nodes.push_back({{instances, path}, {record, path}, parent, &node, std::move(bound)});
            m_nodes.back().path = node_path;
            if (node.composition) {
                if (instances.size() + m_composition_depth_offset >= max_composition_depth)
                    return error("spatial.composition_depth",
                                 "Composition nesting exceeds its depth limit");
                if (!m_active_compositions.insert(*node.composition).second)
                    return error("spatial.composition_cycle",
                                 "Composition cycle: " + node.composition->text());
                const auto found = nested;
                if (found == m_definitions.compositions.end() || found->second.id != found->first)
                    return error("spatial.missing_composition",
                                 "Unknown Composition: " + node.composition->text());
                auto nested_instances = instances;
                nested_instances.push_back(path);
                auto resolved = resolve_composition_inputs(
                    found->second.contract, overrides, desired, node_path + "/inputs", m_assets);
                if (!resolved) {
                    m_errors = std::move(resolved.error());
                    return false;
                }
                m_nodes[index].mount_inputs = resolved.value();
                if (!visit(found->second.nodes, found->first, nested_instances, {}, index,
                           depth + 1, &found->second.contract, resolved.value(),
                           record_path(m_definitions.compositions, found->first, "compositions") +
                               "/nodes",
                           nested_translucent_inputs.empty() ? nullptr
                                                             : &nested_translucent_inputs))
                    return false;
                m_active_compositions.erase(*node.composition);
            }
            if (!visit(node.children, record, instances, path, index, depth + 1, contract, inputs,
                       node_path + "/children", translucent_inputs))
                return false;
        }
        return true;
    }

    std::span<const MotionTrack>
    inline_tracks(const std::variant<StageId, CompositionId>& record) const
    {
        if (const auto* composition = std::get_if<CompositionId>(&record)) {
            const auto found = m_definitions.compositions.find(*composition);
            if (found == m_definitions.compositions.end())
                return {};
            return found->second.motion_tracks;
        }
        return m_stage_tracks;
    }

    const MotionTrack* ambient_track(const MotionTrackRef& ref,
                                     const std::variant<StageId, CompositionId>& record) const
    {
        return find_motion_track(m_definitions.motion_tracks, inline_tracks(record), ref);
    }

    std::string inline_track_path(const MotionTrack& track,
                                  const std::variant<StageId, CompositionId>& record) const
    {
        const auto owner =
            std::holds_alternative<StageId>(record)
                ? record_path(m_definitions.stages, std::get<StageId>(record), "stages")
                : record_path(m_definitions.compositions, std::get<CompositionId>(record),
                              "compositions");
        return owner + "/motionTracks/" + std::to_string(&track - inline_tracks(record).data());
    }

    const SpatialDefinitions& m_definitions;
    std::span<const MotionTrack> m_stage_tracks;
    std::span<const StageCastEntry> m_stage_cast;
    // Inline tracks of the expanded record.
    std::span<const MotionTrack> m_root_tracks;
    std::optional<StageSpace> m_space;
    const CompositionAssetKinds* m_assets;
    const StageMountKey* m_mount;
    const CompositionDesiredInputs* m_desired;
    std::size_t m_node_limit;
    std::size_t m_composition_depth_offset;
    std::vector<std::size_t> m_output_order;
    std::map<std::pair<std::size_t, std::string>, std::size_t> m_surface_exports;
    bool m_preview_host = false;
    std::set<CompositionId> m_active_compositions;
    bool m_activity_controller_seen = false;
    std::vector<ExpandedNode> m_nodes;
    Diagnostics m_errors;
};

bool defines_containment(const decltype(StageNode::attachments)& attachments)
{
    return std::ranges::any_of(attachments, [](const auto& item) {
        const auto* collider = std::get_if<Collider>(&item);
        return collider && collider->role == ColliderRole::Containment;
    });
}

SavedStageNodeKey project_key(const StageNodeKey& key, const SavedPresentationOwner& owner)
{
    return SavedStageNodeKey{owner, key.mount.slot, key.address};
}

} // namespace

Result<StageTransientSubtree, Diagnostics>
prepare_stage_transient_subtree(const SpatialDefinitions& definitions, const MountedStage& stage,
                                StageOccurrenceId parent, StageNode root, std::size_t node_limit)
{
    using Result = core::Result<StageTransientSubtree, Diagnostics>;
    node_limit = std::min<std::size_t>(node_limit, max_stage_transient_nodes);
    if (node_limit == 0)
        return fail<StageTransientSubtree>("spatial.node_limit", "Transient node budget exhausted");

    auto ancestor = std::optional{parent};
    std::size_t depth = 0;
    std::size_t composition_depth = 0;
    std::size_t socket_links = 0;
    while (ancestor) {
        const auto found = std::ranges::find(stage.nodes, *ancestor, &MountedStageNode::occurrence);
        if (found == stage.nodes.end())
            return fail<StageTransientSubtree>("spatial.stale_node",
                                               "Transient parent is not mounted");
        if (++depth >= max_stage_node_depth)
            return fail<StageTransientSubtree>("spatial.node_depth",
                                               "Stage Node hierarchy exceeds its depth limit");
        if (found->composition)
            ++composition_depth;
        if (found->model_socket)
            ++socket_links;
        ancestor = found->parent;
    }
    const bool parent_follows_model = socket_links != 0;

    // Use the same process-wide occurrence allocator as authored mounts. The synthetic
    // address only supports presentation-local lookup and never reaches SessionState.
    std::optional<StageOccurrenceId> root_occurrence;
    do {
        root_occurrence = allocate_process_identity<StageOccurrenceId>(g_next_stage_occurrence);
        if (!root_occurrence)
            return fail<StageTransientSubtree>("spatial.occurrence_exhausted",
                                               "Stage occurrence IDs exhausted");
        root.id = StageNodeId::create("nt-transient-" + std::to_string(root_occurrence->number()))
                      .value();
    } while (std::ranges::any_of(stage.nodes, [&](const auto& node) {
        const auto& address = node.key.address;
        const auto& prefix = address.composition_instances.empty()
                                 ? address.terminal
                                 : address.composition_instances.front();
        return !prefix.empty() && prefix.front() == root.id;
    }));

    const Stage synthetic{stage.stage, stage.space, {std::move(root)}, {}};
    auto expanded = StageExpansion(definitions, stage.space, nullptr, &stage.key, nullptr,
                                   node_limit, composition_depth)
                        .expand(synthetic, depth, socket_links);
    if (!expanded)
        return Result::failure(std::move(expanded).error());
    for (const auto& entry : expanded.value())
        if (std::ranges::any_of(entry.effective().attachments, [](const auto& item) {
                return std::holds_alternative<StageControllerAttachment>(item);
            }))
            return fail<StageTransientSubtree>("spatial.transient_controller",
                                               "Transient subtrees cannot contain Controllers");
    // Producers were ordered when the Stage was published, so a later consumer has no place.
    for (const auto& entry : expanded.value())
        if (!stage_surface_uses(entry.effective().attachments).empty())
            return fail<StageTransientSubtree>("spatial.transient_surface",
                                               "Transient subtrees cannot show Stage outputs");

    if (stage.space == StageSpace::World3D) {
        // As for authored Stages, by authored rotations. Later transform writes may still tilt it.
        bool tilted = false;
        for (auto at = std::optional{parent}; at && !tilted;) {
            const auto found = std::ranges::find(stage.nodes, *at, &MountedStageNode::occurrence);
            tilted = has_pitch_or_roll(found->authored_transform.rotation);
            at = found->parent;
        }
        std::vector<bool> tilts;
        for (const auto& entry : expanded.value()) {
            tilts.push_back((entry.parent_index ? tilts[*entry.parent_index] : tilted) ||
                            has_pitch_or_roll(entry.effective().transform.rotation));
            if (tilts.back() && defines_containment(entry.effective().attachments))
                return fail<StageTransientSubtree>(
                    "spatial.tilted_containment",
                    "A transient containment Collider and its parents must stay upright");
        }
    }

    StageTransientSubtree subtree;
    subtree.nodes.reserve(expanded.value().size());
    for (const auto& entry : expanded.value()) {
        const auto occurrence =
            subtree.nodes.empty()
                ? root_occurrence
                : allocate_process_identity<StageOccurrenceId>(g_next_stage_occurrence);
        if (!occurrence)
            return fail<StageTransientSubtree>("spatial.occurrence_exhausted",
                                               "Stage occurrence IDs exhausted");
        const auto& node = entry.effective();
        subtree.nodes.push_back(
            {StageNodeKey{stage.key, entry.address}, entry.authored, *occurrence,
             entry.parent_index ? subtree.nodes[*entry.parent_index].occurrence : parent,
             node.transform, node.canvas, node.attachments, node.visible, node.canvas_bounds,
             node.flatten, node.flatten_bounds, node.grid_mesh, node.flatten_material,
             node.ambient_motion, node.composition, entry.mount_inputs, node.motion,
             node.reactive_drivers});
        subtree.nodes.back().transient = true;
        subtree.nodes.back().model_socket = node.model_socket;
        subtree.nodes.back().follows_model =
            node.model_socket ||
            (entry.parent_index ? subtree.nodes[*entry.parent_index].follows_model
                                : parent_follows_model);
        if (const auto* composition = std::get_if<CompositionId>(&entry.authored.record))
            if (const auto found = definitions.compositions.find(*composition);
                found != definitions.compositions.end() && !found->second.motion_tracks.empty())
                subtree.composition_motion_tracks.try_emplace(*composition,
                                                              found->second.motion_tracks);
    }
    return Result::success(std::move(subtree));
}

InputRegion lower_interactable_input_region(const compiled::InteractableInputRegion& region,
                                            Rect owner_bounds, bool admits_input, StageSpace space)
{
    const auto* envelope = std::get_if<compiled::RectHotspotShape>(&region.shape);
    const auto uv = envelope ? envelope->bounds : compiled::NormalizedRect{0, 0, 1, 1};
    const auto y = space == StageSpace::World3D ? 1 - uv.y - uv.height : uv.y;
    InputRegion result{.id = InputRegionId::create(region.id.text()).value(),
                       .shape = Rect{static_cast<float>(owner_bounds.x + uv.x * owner_bounds.width),
                                     static_cast<float>(owner_bounds.y + y * owner_bounds.height),
                                     static_cast<float>(uv.width * owner_bounds.width),
                                     static_cast<float>(uv.height * owner_bounds.height)},
                       .alpha_mask = region.alpha_mask,
                       .alpha_threshold = region.alpha_threshold,
                       .sample_visual_alpha = region.sample_visual_alpha,
                       .admits_input = admits_input,
                       .input_order = region.input_order,
                       .source_uv =
                           Rect{static_cast<float>(uv.x), static_cast<float>(uv.y),
                                static_cast<float>(uv.width), static_cast<float>(uv.height)},
                       .include_max_x = uv.x + uv.width >= 1,
                       .include_max_y = uv.y + uv.height >= 1,
                       .hit_tolerance_px = region.hit_tolerance_px,
                       .mask_mode = region.mask_mode,
                       .mask_index = region.mask_index,
                       .highlight = region.highlight,
                       .cursor = region.cursor};
    if (const auto* box = std::get_if<InputBox>(&region.shape))
        result.shape = *box;
    for (const auto& vertex : region.polygon)
        result.polygon.push_back({static_cast<float>(vertex.x), static_cast<float>(vertex.y)});
    return result;
}

Mesh lower_interactable_mesh(const compiled::InteractableMesh& mesh)
{
    return Mesh{.primitive = mesh.primitive,
                .texture = mesh.texture,
                .transparent = mesh.transparent,
                .size = mesh.size};
}

InputRegion lower_world_interactable_input_region(
    const compiled::InteractableInputRegion& region, const compiled::InteractableMesh& mesh,
    const std::optional<InteractableInstanceId>& instance, bool eligible)
{
    auto result = lower_interactable_input_region(
        region, {-mesh.size.x / 2, -mesh.size.y / 2, mesh.size.x, mesh.size.y}, false,
        StageSpace::World3D);
    if (instance) {
        result.target = std::visit(
            [&](const auto& target) -> std::optional<compiled::ResolvedHotspotTarget> {
                using T = std::decay_t<decltype(target)>;
                if constexpr (std::is_same_v<T, compiled::NoHotspotTarget>)
                    return std::nullopt;
                else if constexpr (std::is_same_v<T, compiled::HotspotOwnerTarget>)
                    return compiled::InteractionSubject{
                        compiled::InteractableInteractionSubject{*instance}};
                else if constexpr (std::is_same_v<T, compiled::HotspotOwnerFeatureTarget>)
                    return compiled::InteractionSubject{compiled::FeatureInteractionSubject{
                        InteractableFeatureRef{*instance, target.feature_id}}};
                else
                    return target.subject;
            },
            region.target);
        result.admits_input = eligible && result.target.has_value();
    }
    return result;
}

bool valid_drop_surface(const DropSurface& surface, std::optional<StageSpace> space)
{
    const auto valid_drop_region = [](const DropRegion& region) {
        return valid_rectangle(region.bounds) && valid_polygon(region.polygon) &&
               (!region.mask || region.polygon.empty());
    };
    if (const auto* canvas = std::get_if<CanvasDropRegion>(&surface.geometry)) {
        if (space == StageSpace::World3D || !valid_drop_region(canvas->region))
            return false;
        if (const auto& depth = canvas->depth) {
            return std::isfinite(depth->min_scale) && std::isfinite(depth->max_scale) &&
                   depth->min_scale > 0 && depth->max_scale >= depth->min_scale &&
                   (!depth->painter_order ||
                    (*depth->painter_order)[0] <= (*depth->painter_order)[1]) &&
                   (!depth->zpos ||
                    (std::isfinite((*depth->zpos)[0]) && std::isfinite((*depth->zpos)[1]) &&
                     (*depth->zpos)[0] <= (*depth->zpos)[1]));
        }
        return true;
    }
    if (space == StageSpace::Canvas2D)
        return false;
    if (const auto* plane = std::get_if<WorldDropPlane>(&surface.geometry))
        return valid_drop_region(plane->region) && plane->region.polygon.empty();
    const auto& slots = std::get<WorldDropSlots>(surface.geometry).slots;
    std::set<StageNodeAddress> seen;
    return !slots.empty() && std::ranges::all_of(slots, [&](const DropSlot& slot) {
        return !slot.anchor.terminal.empty() && std::isfinite(slot.radius) && slot.radius >= 0 &&
               seen.insert(slot.anchor).second;
    });
}

Result<SampledDropPlacement, Diagnostics>
sample_drop_surface(const DropSurface& surface, const Mat4& stage_from_node,
                    const CanvasPlacement& canvas, std::uint64_t random_state,
                    const DropMaskLookup& masks, const DropAnchorLookup& anchors,
                    std::optional<DropTarget> target)
{
    const auto reject = [](const char* message) {
        return fail<SampledDropPlacement>("spatial.drop_rejected", message);
    };
    if (!valid_drop_surface(surface))
        return reject("Invalid Drop Surface geometry");
    const auto draw = [&] { return advance_session_random_unit(random_state); };
    const auto valid_mask = [](const DropMaskView& mask) {
        return mask.width && mask.height &&
               std::uint64_t{mask.width} * mask.height == mask.texels.size();
    };
    const auto texel = [](const DropMaskView& mask, Vec2 uv) {
        const auto x =
            static_cast<std::size_t>(std::min<double>(mask.width - 1, double{uv.x} * mask.width));
        const auto y =
            static_cast<std::size_t>(std::min<double>(mask.height - 1, double{uv.y} * mask.height));
        return mask.texels[y * mask.width + x];
    };
    const auto unit_uv = [](Vec2 uv) { return uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1; };
    SampledDropPlacement placement{};
    placement.painter_order = canvas.painter_order;
    placement.zpos = canvas.zpos;
    Mat4 matrix = stage_from_node;
    Vec3 local{};
    const auto* canvas_region = std::get_if<CanvasDropRegion>(&surface.geometry);
    if (const auto* pool = std::get_if<WorldDropSlots>(&surface.geometry)) {
        std::size_t index;
        Vec2 offset{};
        if (target) {
            const auto* slot = std::get_if<DropSlotTarget>(&*target);
            if (!slot || slot->index >= pool->slots.size())
                return reject("Explicit target is not a Drop Slot");
            index = slot->index;
            offset = slot->offset;
        } else {
            index = static_cast<std::size_t>(draw() * pool->slots.size());
            const auto radius = pool->slots[index].radius;
            if (radius > 0) {
                const auto distance = radius * std::sqrt(draw());
                const auto angle = 6.28318530717958647692 * draw();
                offset = {static_cast<float>(distance * std::cos(angle)),
                          static_cast<float>(distance * std::sin(angle))};
            }
        }
        const auto& slot = pool->slots[index];
        if (!(std::hypot(offset.x, offset.y) <= slot.radius))
            return reject("Explicit target exceeds Drop Slot radius");
        const auto anchor = anchors ? anchors(slot.anchor) : std::nullopt;
        if (!anchor)
            return reject("Drop Slot anchor is unresolved");
        matrix = *anchor;
        local = {offset.x, offset.y, 0};
    } else {
        const auto& region = canvas_region ? canvas_region->region
                                           : std::get<WorldDropPlane>(surface.geometry).region;
        std::optional<DropMaskView> coverage;
        std::optional<DropMaskView> depth;
        if (region.mask) {
            coverage = masks ? masks(*region.mask, false) : std::nullopt;
            if (!coverage || !valid_mask(*coverage) ||
                std::ranges::none_of(coverage->texels, [](auto value) { return value > 0; }))
                return reject("Drop mask is missing, malformed, or has no valid coverage");
        }
        if (canvas_region && canvas_region->depth) {
            depth = masks ? masks(canvas_region->depth->image, true) : std::nullopt;
            if (!depth || !valid_mask(*depth))
                return reject("Drop depth mask is missing or malformed");
        }
        const auto admits = [&](Vec2 uv) {
            return unit_uv(uv) && polygon_contains(region.polygon, uv) &&
                   (!coverage || texel(*coverage, uv) > 0);
        };
        std::optional<Vec2> point;
        if (target) {
            const auto* uv = std::get_if<Vec2>(&*target);
            if (uv && admits(*uv))
                point = *uv;
        } else {
            for (std::size_t i = 0; i < max_drop_attempts; ++i) {
                const Vec2 uv{static_cast<float>(draw()), static_cast<float>(draw())};
                if (admits(uv)) {
                    point = uv;
                    break;
                }
            }
        }
        if (!point)
            return reject("Drop target lies outside coverage or sampling attempts exhausted");
        local = {region.bounds.x + region.bounds.width * point->x,
                 region.bounds.y + region.bounds.height * (canvas_region ? point->y : 1 - point->y),
                 0};
        if (depth) {
            const auto& policy = *canvas_region->depth;
            const auto luma = texel(*depth, *point) / 255.0;
            placement.scale = static_cast<float>(
                std::lerp(double{policy.min_scale}, double{policy.max_scale}, luma));
            if (policy.painter_order)
                placement.painter_order = static_cast<std::int32_t>(
                    std::round(std::lerp(static_cast<double>((*policy.painter_order)[0]),
                                         static_cast<double>((*policy.painter_order)[1]), luma)));
            if (policy.zpos)
                placement.zpos = static_cast<float>(
                    std::lerp(double{(*policy.zpos)[0]}, double{(*policy.zpos)[1]}, luma));
        }
    }
    const auto inverse = inverse_affine(matrix);
    if (!inverse)
        return reject("Drop transform is singular");
    placement.position = transform_point(matrix, local);
    if (!std::isfinite(placement.position.x) || !std::isfinite(placement.position.y) ||
        !std::isfinite(placement.position.z))
        return reject("Drop position is not finite");
    if (canvas_region) {
        if (!invertible_canvas_projection(matrix))
            return reject("Drop transform has no Canvas projection");
        const auto half_angle = std::atan2(matrix[1], matrix[0]) / 2;
        placement.rotation = {0, 0, std::sin(half_angle), std::cos(half_angle)};
    } else {
        // The inverse transpose keeps the normal perpendicular even under parent shear.
        Vec3 normal{(*inverse)[2], (*inverse)[6], (*inverse)[10]};
        const auto length = std::hypot(normal.x, normal.y, normal.z);
        if (!(length > 0 && std::isfinite(length)))
            return reject("Drop plane normal is invalid");
        normal = {normal.x / length, normal.y / length, normal.z / length};
        placement.normal = normal;
        const auto tangent_length = std::hypot(normal.x, normal.y);
        if (tangent_length > 0) {
            const auto half_angle = std::atan2(tangent_length, normal.z) / 2;
            const auto sine = std::sin(half_angle);
            placement.rotation = {-normal.y / tangent_length * sine,
                                  normal.x / tangent_length * sine, 0, std::cos(half_angle)};
        } else if (normal.z < 0) {
            placement.rotation = {1, 0, 0, 0};
        }
    }
    placement.random_state = random_state;
    return Result<SampledDropPlacement, Diagnostics>::success(placement);
}

static bool valid_local_rectangle(Rect rect)
{
    constexpr double limit = stage_node_registry::maximum_local_edge;
    return valid_rectangle(rect) && rect.x >= -limit && rect.y >= -limit &&
           static_cast<double>(rect.x) + rect.width <= limit &&
           static_cast<double>(rect.y) + rect.height <= limit;
}

StageBlendMode stage_blend_mode(std::span<const StageAttachment> attachments) noexcept
{
    for (const auto& attachment : attachments)
        if (const auto* compositing = std::get_if<Compositing>(&attachment))
            return compositing->blend_mode;
    return stage_node_registry::default_blend_mode;
}

const Compositing* stage_compositing(std::span<const StageAttachment> attachments) noexcept
{
    for (const auto& attachment : attachments)
        if (const auto* compositing = std::get_if<Compositing>(&attachment))
            return compositing;
    return nullptr;
}

std::optional<ColorMatrix> stage_color_matrix(std::span<const StageAttachment> attachments) noexcept
{
    const auto* compositing = stage_compositing(attachments);
    return compositing && compositing->color_matrix != identity_color_matrix
               ? compositing->color_matrix
               : std::nullopt;
}

std::vector<StageSurfaceUse> stage_surface_uses(std::span<const StageAttachment> attachments)
{
    std::vector<StageSurfaceUse> uses;
    for (const auto& attachment : attachments) {
        if (const auto* visual = std::get_if<Visual>(&attachment); visual && visual->surface)
            uses.push_back({&*visual->surface, false});
        else if (const auto* mesh = std::get_if<Mesh>(&attachment); mesh && mesh->surface)
            uses.push_back({&*mesh->surface, false});
    }
    if (const auto* mask = stage_visual_mask(attachments); mask && mask->surface())
        uses.push_back({mask->surface(), true});
    return uses;
}

const VisualMask* stage_visual_mask(std::span<const StageAttachment> attachments) noexcept
{
    const auto* compositing = stage_compositing(attachments);
    return compositing && compositing->mask ? &*compositing->mask : nullptr;
}

float stage_blur_radius(std::span<const StageAttachment> attachments) noexcept
{
    const auto* compositing = stage_compositing(attachments);
    return compositing ? compositing->blur_radius : 0;
}

// Places an image about the middle of a rectangle. Offsets and rotation are in y-down local units.
static VisualMaskRows image_rows(Vec2 size, double ox, double oy, Vec2 scale,
                                 double degrees) noexcept
{
    // Rotate in local units so a non-square image keeps its shape. UV space runs y down.
    const double angle = degrees * std::numbers::pi / 180;
    const double c = std::cos(angle), s = std::sin(angle);
    const double w = size.x, h = size.y;
    const double x0 = -0.5 * w - ox, y0 = -0.5 * h - oy;
    const double mw = w * scale.x, mh = h * scale.y;
    const auto row = [](double a, double b, double d) {
        return std::array{static_cast<float>(a), static_cast<float>(b), static_cast<float>(d)};
    };
    return {row(c * w / mw, s * h / mw, (c * x0 + s * y0) / mw + 0.5),
            row(-s * w / mh, c * h / mh, (c * y0 - s * x0) / mh + 0.5)};
}

VisualMaskRows visual_mask_rows(const VisualMask& mask, Vec2 size, bool y_up) noexcept
{
    const bool local = mask.coordinates == stage_node_registry::VisualMaskCoordinates::local;
    const double up = local && y_up ? -1 : 1;
    return image_rows(size, local ? mask.offset.x : double{mask.offset.x} * size.x,
                      local ? up * mask.offset.y : double{mask.offset.y} * size.y, mask.scale,
                      up * mask.rotation);
}

const AudioSource* stage_audio_source(std::span<const StageAttachment> attachments) noexcept
{
    for (const auto& attachment : attachments)
        if (const auto* source = std::get_if<AudioSource>(&attachment))
            return source;
    return nullptr;
}

bool accepts_stage_audio_write(const AudioSource& source, const StageAudioWrite& write) noexcept
{
    if (std::holds_alternative<StageAudioTrigger>(write))
        return source.playback == AudioSourcePlayback::OneShot;
    if (std::holds_alternative<StageAudioPlayingWrite>(write))
        return source.playback != AudioSourcePlayback::OneShot;
    const auto& range = std::get<StageAudioLoopRangeWrite>(write).value;
    return source.playback == AudioSourcePlayback::Loop &&
           (!range || compiled::valid_audio_loop_override(*range));
}

void merge_stage_audio(StageAudioOverride& target, const StageAudioWrite& write)
{
    if (const auto* playing = std::get_if<StageAudioPlayingWrite>(&write))
        target.playing = playing->value;
    else if (const auto* range = std::get_if<StageAudioLoopRangeWrite>(&write))
        target.loop_range = range->value;
}

bool apply_stage_audio(AudioSource& source, const StageAudioOverride& value)
{
    if ((value.playing &&
         !accepts_stage_audio_write(source, StageAudioPlayingWrite{value.playing})) ||
        (value.loop_range &&
         !accepts_stage_audio_write(source, StageAudioLoopRangeWrite{value.loop_range})))
        return false;
    if (value.playing)
        source.playing = *value.playing;
    if (value.loop_range)
        source.loop_range = *value.loop_range;
    return true;
}

std::optional<AudibleStageVideo>
audible_stage_video(std::span<const StageAttachment> attachments) noexcept
{
    for (std::size_t i = 0; i < attachments.size(); ++i)
        if (const auto* visual = std::get_if<Visual>(&attachments[i]);
            visual && visual->source && visual->video_audio)
            if (const auto* video = std::get_if<compiled::VideoVisual>(&*visual->source))
                return AudibleStageVideo{i, video, &*visual->video_audio, visual->clock};
    return std::nullopt;
}

bool valid_video_audio(const VideoAudio& audio)
{
    return audio.volume >= 0 && audio.volume <= 1 &&
           (!audio.mode || *audio.mode <= AcousticMode::Spatial) &&
           (audio.mode == AcousticMode::Spatial || (!audio.attenuation && !audio.cone)) &&
           (!audio.attenuation || valid_attenuation(*audio.attenuation)) &&
           (!audio.cone || valid_cone(*audio.cone));
}

namespace {
template<class Node>
std::vector<const compiled::MaterialApplication*> collect_node_materials(const Node& node)
{
    std::vector<const compiled::MaterialApplication*> result;
    const auto add = [&](const std::optional<compiled::MaterialApplication>& application) {
        if (application)
            result.push_back(&*application);
    };
    add(node.flatten_material);
    for (const auto& attachment : node.attachments)
        if (const auto* visual = std::get_if<Visual>(&attachment))
            add(visual->material);
        else if (const auto* mesh = std::get_if<Mesh>(&attachment))
            add(mesh->material);
        else if (const auto* surface = std::get_if<LayoutSurface>(&attachment))
            add(surface->material);
        else if (const auto* simulation = std::get_if<SimulationAttachment>(&attachment))
            result.push_back(&simulation->material);
        else if (const auto* emitter = std::get_if<ParticleEmitter>(&attachment)) {
            result.push_back(&emitter->process_material);
            result.push_back(&emitter->draw_material);
        } else if (const auto* model = std::get_if<Model>(&attachment))
            for (const auto& [slot, override] : model->material_overrides)
                add(override.application);
    return result;
}
} // namespace

std::vector<const compiled::MaterialApplication*> stage_node_materials(const StageNode& node)
{
    return collect_node_materials(node);
}

std::vector<const compiled::MaterialApplication*> stage_node_materials(const MountedStageNode& node)
{
    return collect_node_materials(node);
}

std::optional<StageOccurrenceId> resolve_mounted_simulation_surface(
    const MountedStage& stage, const MountedStageNode& consumer,
    const compiled::MaterialApplicationSimulationOverride& binding) noexcept
{
    const StageNodeAddress target_address{consumer.key.address.composition_instances, binding.node};
    const auto found_node = std::ranges::find_if(stage.nodes, [&](const auto& candidate) {
        return candidate.key.mount == consumer.key.mount && candidate.key.address == target_address;
    });
    if (found_node == stage.nodes.end())
        return std::nullopt;
    if (!binding.export_name) {
        const auto* simulation = stage_simulation(found_node->attachments);
        if (!simulation || binding.attachment >= simulation->attachment_count)
            return std::nullopt;
        return found_node->occurrence;
    }
    const auto exported =
        stage.composition_surface_exports.find({found_node->occurrence, *binding.export_name});
    if (exported == stage.composition_surface_exports.end())
        return std::nullopt;
    const auto terminal =
        std::ranges::find(stage.nodes, exported->second, &MountedStageNode::occurrence);
    if (terminal == stage.nodes.end())
        return std::nullopt;
    const auto* simulation = stage_simulation(terminal->attachments);
    if (!simulation || binding.attachment >= simulation->attachment_count)
        return std::nullopt;
    return terminal->occurrence;
}

const SimulationAttachment* stage_simulation(std::span<const StageAttachment> attachments) noexcept
{
    for (const auto& attachment : attachments)
        if (const auto* simulation = std::get_if<SimulationAttachment>(&attachment))
            return simulation;
    return nullptr;
}

const ParticleEmitter* stage_particle_emitter(std::span<const StageAttachment> attachments) noexcept
{
    for (const auto& attachment : attachments)
        if (const auto* emitter = std::get_if<ParticleEmitter>(&attachment))
            return emitter;
    return nullptr;
}

bool accepts_stage_impulse(std::span<const StageAttachment> attachments,
                           std::span<const ReactiveDriver> drivers, const StageImpulse& impulse)
{
    if (const auto* spatial = std::get_if<SpatialImpulse>(&impulse)) {
        // Impulses arrive in the unit square, so an emitter needs bounds to place them.
        const auto* emitter = stage_particle_emitter(attachments);
        return (stage_simulation(attachments) || (emitter && emitter->pointer_brush)) &&
               valid_spatial_impulse(*spatial);
    }
    const auto& kick = std::get<ReactiveSpringKick>(impulse);
    if (!valid_spring_kick(kick))
        return false;
    for (std::size_t index = 0; index < drivers.size(); ++index)
        if (matches_spring_kick(drivers[index], index, kick))
            return true;
    return false;
}

bool valid_simulation(const SimulationAttachment& value)
{
    const auto within = [](auto number, auto low, auto high) {
        return number >= low && number <= high;
    };
    return !value.material.material.text().empty() && within(value.width, 16, 1024) &&
           within(value.height, 16, 1024) && within(value.attachment_count, 1, 4) &&
           within(value.fixed_fps, 15, 120) && within(value.max_substeps, 1, 8) &&
           value.prewarm_steps <= 240 &&
           (!value.pointer_brush || valid_pointer_brush(*value.pointer_brush)) &&
           (value.pause_policy == LayoutClockDomain::Gameplay ||
            value.pause_policy == LayoutClockDomain::UnscaledPresentation) &&
           valid_stage_parameter(simulation_time_scale_parameter, double{value.time_scale},
                                 stage_node_registry::ParameterWriter::authored);
}

bool valid_particle_emitter(const ParticleEmitter& value)
{
    const auto within = [](auto number, auto low, auto high) {
        return number >= low && number <= high;
    };
    return !value.process_material.material.text().empty() &&
           !value.draw_material.material.text().empty() &&
           within(value.max_particles, 1u, max_particle_count) &&
           (!value.burst_count || within(*value.burst_count, 1u, value.max_particles)) &&
           within(value.rate, 0.f, max_particle_rate) && within(value.fixed_fps, 15, 120) &&
           within(value.max_substeps, 1, 8) && value.prewarm_steps <= 240 &&
           (!value.pointer_brush || valid_pointer_brush(*value.pointer_brush)) &&
           valid_stage_parameter(particle_rate_scale_parameter, double{value.rate_scale},
                                 stage_node_registry::ParameterWriter::authored) &&
           valid_stage_parameter(particle_speed_scale_parameter, double{value.speed_scale},
                                 stage_node_registry::ParameterWriter::authored) &&
           (value.pause_policy == LayoutClockDomain::Gameplay ||
            value.pause_policy == LayoutClockDomain::UnscaledPresentation);
}

bool valid_audio_source(const AudioSource& source)
{
    const auto accepts = [](std::string_view path, float value) {
        return valid_stage_parameter(path, double{value},
                                     stage_node_registry::ParameterWriter::authored);
    };
    const bool interval = source.playback == AudioSourcePlayback::Interval;
    const bool loop = source.playback == AudioSourcePlayback::Loop;
    return !source.asset.text().empty() && source.playback <= AudioSourcePlayback::Interval &&
           (source.playing || source.playback != AudioSourcePlayback::OneShot) &&
           (loop || std::holds_alternative<std::monostate>(source.loop_range)) &&
           source.pitch_jitter >= 0 &&
           source.pitch_jitter <= (loop ? 0.0F : max_audio_pitch_jitter) &&
           (interval
                ? source.min_interval_ms >= 1 && source.min_interval_ms <= source.max_interval_ms &&
                      source.max_interval_ms <= max_audio_interval_ms
                : source.min_interval_ms == 0 && source.max_interval_ms == 0) &&
           (source.purpose == compiled::AudioPurpose::Ambience ||
            source.purpose == compiled::AudioPurpose::SoundEffect) &&
           (source.pause_policy == compiled::AudioPausePolicy::Gameplay ||
            source.pause_policy == compiled::AudioPausePolicy::Unscaled) &&
           accepts("audioSource.gain", source.gain) && accepts("audioSource.pitch", source.pitch) &&
           compiled::valid_audio_loop_override(source.loop_range) &&
           source.mode <= AcousticMode::Spatial &&
           (source.mode == AcousticMode::Spatial || (!source.attenuation && !source.cone)) &&
           (!source.attenuation || valid_attenuation(*source.attenuation)) &&
           (!source.cone || valid_cone(*source.cone));
}

const Deformation* stage_deformation(std::span<const StageAttachment> attachments) noexcept
{
    for (const auto& attachment : attachments)
        if (const auto* deformation = std::get_if<Deformation>(&attachment))
            return deformation;
    return nullptr;
}

// Largest value of a (u, v, 1) row on the artwork, which is always at a corner.
static double farthest_corner(const std::array<double, 3>& row) noexcept
{
    return std::max({std::abs(row[2]), std::abs(row[0] + row[2]), std::abs(row[1] + row[2]),
                     std::abs(row[0] + row[1] + row[2])});
}

static DeformationSample sample_weighted_transform(const WeightedTransformDeformation& deformation,
                                                   Vec2 size, bool y_up) noexcept
{
    DeformationSample result{};
    auto& sample = result.transform.emplace();
    const double w = size.x, h = size.y, up = y_up ? -1 : 1;
    for (std::size_t i = 0; i < deformation.slots.size(); ++i) {
        if (!deformation.slots[i])
            continue;
        const auto& slot = *deformation.slots[i];
        const double angle = std::fmod(double{slot.rotation}, 360.0) * std::numbers::pi / 180;
        const double c = std::cos(angle), s = std::sin(angle);
        // Scale, then rotate about the pivot in Node-local units, then subtract the rest point.
        const double xu = c * slot.scale.x - 1, xv = -up * s * slot.scale.y * h / w;
        const double yu = up * s * slot.scale.x * w / h, yv = c * slot.scale.y - 1;
        const auto rest = [&](double u, double v, double moved) {
            return moved - u * slot.pivot.x - v * slot.pivot.y;
        };
        const std::array x{xu, xv, rest(xu, xv, slot.translation.x / w)};
        const std::array y{yu, yv, rest(yu, yv, up * slot.translation.y / h)};
        sample.slots[i] = 1;
        for (std::size_t row = 0; row < 3; ++row) {
            sample.x[row][i] = static_cast<float>(x[row]);
            sample.y[row][i] = static_cast<float>(y[row]);
        }
        sample.mirrored |= slot.scale.x * slot.scale.y < 0;
        // Blending never exceeds its slots.
        result.reach.x = std::max(result.reach.x, static_cast<float>(farthest_corner(x)));
        result.reach.y = std::max(result.reach.y, static_cast<float>(farthest_corner(y)));
    }
    return result;
}

// A unit direction in the plane, and the quarter turn from it in the direction the Node itself
// turns, tilted toward the front. x and y are Node-local.
struct TiltedDirection {
    double x, y, tilt_cos, tilt_sin;
    [[nodiscard]] std::array<double, 3> along() const { return {x, y, 0}; }
    [[nodiscard]] std::array<double, 3> across() const
    {
        return {-y * tilt_cos, x * tilt_cos, tilt_sin};
    }
};

static std::optional<TiltedDirection> tilted_direction(Vec2 direction, float tilt) noexcept
{
    const double length = std::hypot(double{direction.x}, double{direction.y});
    if (!(length > 0))
        return std::nullopt;
    const double angle = std::fmod(double{tilt}, 360.0) * std::numbers::pi / 180;
    return TiltedDirection{direction.x / length, direction.y / length, std::cos(angle),
                           std::sin(angle)};
}

static std::array<float, 3> artwork_axis(const std::array<double, 3>& local, double scale,
                                         Vec2 size, double up) noexcept
{
    return {static_cast<float>(local[0] * scale / size.x),
            static_cast<float>(up * local[1] * scale / size.y),
            static_cast<float>(local[2] * scale)};
}

// Distance from `origin` along a Node-local direction, as a row over (u, v, 1).
static std::array<double, 3> distance_row(double x, double y, Vec2 origin, Vec2 size,
                                          double up) noexcept
{
    const double a = x * size.x, b = up * y * size.y;
    return {a, b, -a * origin.x - b * origin.y};
}

static std::array<float, 3> float_row(const std::array<double, 3>& row, double scale) noexcept
{
    return {static_cast<float>(row[0] * scale), static_cast<float>(row[1] * scale),
            static_cast<float>(row[2] * scale)};
}

static DeformationSample sample_bend(const BendDeformation& bend, Vec2 size, double up) noexcept
{
    const auto direction = tilted_direction(bend.axis, bend.tilt);
    if (!direction)
        return {};
    const auto along = distance_row(direction->x, direction->y, bend.pivot, size, up);
    auto sideways = distance_row(-direction->y, direction->x, bend.pivot, size, up);
    for (auto& value : sideways)
        value *= direction->tilt_cos;
    const double length = farthest_corner(along);
    const double angle = double{bend.angle} * std::numbers::pi / 180;
    DeformationSample result{};
    result.curve =
        CurveSample{.kind = CurveSample::Kind::Bend,
                    .axes = {artwork_axis(direction->along(), length, size, up),
                             artwork_axis(direction->across(), length, size, up)},
                    .rows = {float_row(along, 1 / length), float_row(sideways, 1 / length)},
                    .angle = static_cast<float>(angle),
                    .falloff = bend.falloff};
    // No point turns by more than the whole angle, so none moves farther than its longest chord.
    // The movement is a vector in the plane of both axes, which bounds each component.
    const double chord = 2 * std::hypot(length, farthest_corner(sideways)) *
                         std::sin(std::min(std::abs(angle), std::numbers::pi) / 2);
    const auto a = direction->along(), m = direction->across();
    result.depth_reach = static_cast<float>(chord * std::hypot(a[2], m[2]));
    result.reach = {static_cast<float>(chord * std::hypot(a[0], m[0]) / size.x),
                    static_cast<float>(chord * std::hypot(a[1], m[1]) / size.y)};
    return result;
}

static DeformationSample sample_wave(const WaveDeformation& wave, Vec2 size, double seconds,
                                     double up) noexcept
{
    const auto direction = tilted_direction(wave.direction, wave.tilt);
    if (!direction)
        return {};
    auto cycles = distance_row(direction->x, direction->y, {.5f, .5f}, size, up);
    for (auto& value : cycles)
        value /= wave.wavelength;
    cycles[2] = std::fmod(cycles[2], 1.0) + std::fmod(double{wave.phase}, 360.0) / 360.0 -
                std::fmod(seconds * wave.speed / wave.wavelength, 1.0);
    const auto axis = artwork_axis(direction->across(), wave.amplitude, size, up);
    DeformationSample result{};
    result.curve = CurveSample{.kind = CurveSample::Kind::Wave,
                               .axes = {axis},
                               .rows = {float_row(cycles, 2 * std::numbers::pi)}};
    result.reach = {std::abs(axis[0]), std::abs(axis[1])};
    result.depth_reach = std::abs(axis[2]);
    return result;
}

// One planar slot on the chosen channel. Factors never go below zero, so nothing turns over.
static DeformationSample sample_expand(const ExpandDeformation& expand,
                                       const std::optional<DeformationInfluence>& influence,
                                       Vec2 size, bool y_up) noexcept
{
    WeightedTransformDeformation planar;
    planar.slots[influence ? static_cast<std::size_t>(influence->channel) : 0] =
        WeightedTransformSlot{.pivot = expand.pivot,
                              .scale = {1 + expand.strength * (expand.scale.x - 1),
                                        1 + expand.strength * (expand.scale.y - 1)}};
    return sample_weighted_transform(planar, size, y_up);
}

static DeformationSample sample_displacement_map(const DisplacementMapDeformation& map, Vec2 size,
                                                 bool y_up) noexcept
{
    const double up = y_up ? -1 : 1;
    const auto rows =
        image_rows(size, double{map.uv_offset.x} * size.x, double{map.uv_offset.y} * size.y,
                   map.uv_scale, up * std::fmod(double{map.uv_rotation}, 360.0));
    DeformationSample result{};
    auto& curve = result.curve.emplace();
    curve.kind = CurveSample::Kind::Map;
    curve.rows = {rows.u, rows.v};
    curve.alpha_influence = map.alpha_influence;
    const std::array movement{map.amplitude.x / size.x,
                              static_cast<float>(up * map.amplitude.y / size.y), map.depth};
    for (std::size_t axis = 0; axis < 3; ++axis)
        curve.axes[map.channels[axis]][axis] = movement[axis];
    result.reach = {std::abs(movement[0]), std::abs(movement[1])};
    result.depth_reach = std::abs(movement[2]);
    return result;
}

static DeformationSample sample_interactive_ripple(const InteractiveRippleDeformation& ripple,
                                                   Vec2 size, double seconds, bool y_up,
                                                   std::optional<Vec2> pointer_uv) noexcept
{
    DeformationSample result{};
    if (!(ripple.amplitude > 0) || !(ripple.radius > 0))
        return result;
    // Conservative reach stays valid even when pointer mode is currently neutral, so enclosing
    // flattened groups do not resize as the pointer enters or leaves the drawable.
    if (y_up)
        result.depth_reach = ripple.amplitude;
    else
        result.reach = {ripple.amplitude / size.x, ripple.amplitude / size.y};
    std::optional<Vec2> center;
    if (ripple.center_mode == RippleCenterMode::pointer) {
        if (pointer_uv && pointer_uv->x >= 0 && pointer_uv->x <= 1 && pointer_uv->y >= 0 &&
            pointer_uv->y <= 1)
            center = *pointer_uv;
    } else {
        center = ripple.center;
    }
    if (!center)
        return result;
    const double cycles = std::fmod(double{ripple.phase}, 360.0) / 360.0 -
                          std::fmod(seconds * ripple.speed / ripple.wavelength, 1.0);
    CurveSample curve{};
    curve.kind = CurveSample::Kind::Ripple;
    if (y_up) {
        curve.axes[2] = {0, 0, ripple.amplitude};
    } else {
        curve.axes[0] = {ripple.amplitude / size.x, 0, 0};
        curve.axes[1] = {0, ripple.amplitude / size.y, 0};
    }
    curve.rows[0] = {size.x, 0, -center->x * size.x};
    curve.rows[1] = {0, size.y, -center->y * size.y};
    curve.angle = 1.0f / ripple.radius;
    curve.falloff = static_cast<float>(2 * std::numbers::pi / ripple.wavelength);
    curve.phase = static_cast<float>(cycles * 2 * std::numbers::pi);
    result.curve = curve;
    return result;
}

bool deformation_moves(const Deformation& deformation) noexcept
{
    return std::holds_alternative<SwayDeformation>(deformation.behavior) ||
           std::holds_alternative<WaveDeformation>(deformation.behavior) ||
           std::holds_alternative<InteractiveRippleDeformation>(deformation.behavior);
}

DeformationSample sample_deformation(const Deformation& deformation, Vec2 size, double seconds,
                                     bool y_up, std::optional<Vec2> pointer_uv) noexcept
{
    if (!(size.x > 0) || !(size.y > 0))
        return {};
    const double up = y_up ? -1 : 1;
    if (const auto* weighted = std::get_if<WeightedTransformDeformation>(&deformation.behavior))
        return sample_weighted_transform(*weighted, size, y_up);
    if (const auto* bend = std::get_if<BendDeformation>(&deformation.behavior))
        return sample_bend(*bend, size, up);
    if (const auto* wave = std::get_if<WaveDeformation>(&deformation.behavior))
        return sample_wave(*wave, size, seconds, up);
    if (const auto* expand = std::get_if<ExpandDeformation>(&deformation.behavior))
        return sample_expand(*expand, deformation.influence, size, y_up);
    if (const auto* map = std::get_if<DisplacementMapDeformation>(&deformation.behavior))
        return sample_displacement_map(*map, size, y_up);
    if (const auto* ripple = std::get_if<InteractiveRippleDeformation>(&deformation.behavior))
        return sample_interactive_ripple(*ripple, size, seconds, y_up, pointer_uv);
    const auto& sway = std::get<SwayDeformation>(deformation.behavior);
    const auto direction = tilted_direction(sway.direction, sway.tilt);
    if (!direction)
        return {};
    const double dx = direction->x, dy = up * direction->y;
    // Distance from the still line, in local units so the angle survives a non-square artwork.
    const double a = -dy * size.x, b = dx * size.y;
    const double c = -a * sway.anchor.x - b * sway.anchor.y;
    const double farthest =
        std::max({std::abs(c), std::abs(a + c), std::abs(b + c), std::abs(a + b + c)});
    const double cycles =
        std::fmod(seconds * sway.frequency, 1.0) + std::fmod(double{sway.phase}, 360.0) / 360.0;
    const double wave = std::sin(cycles * 2 * std::numbers::pi);
    const Vec2 reach{static_cast<float>(sway.amplitude * direction->tilt_cos * dx / size.x),
                     static_cast<float>(sway.amplitude * direction->tilt_cos * dy / size.y)};
    return {{static_cast<float>(reach.x * wave), static_cast<float>(reach.y * wave)},
            {std::abs(reach.x), std::abs(reach.y)},
            {static_cast<float>(a / farthest), static_cast<float>(b / farthest),
             static_cast<float>(c / farthest)},
            std::nullopt,
            std::nullopt,
            static_cast<float>(sway.amplitude * wave * direction->tilt_sin),
            static_cast<float>(sway.amplitude * std::abs(direction->tilt_sin))};
}

static bool accepts_parameter(std::string_view attachment, std::string_view behavior,
                              std::string_view parameter, std::initializer_list<double> value,
                              std::string_view influence = {}) noexcept
{
    namespace registry = stage_node_registry;
    const auto found = registry::resolve_parameter({attachment, behavior, influence, parameter},
                                                   registry::ParameterWriter::authored);
    return found.descriptor &&
           registry::parameter_accepts(*found.descriptor, {value.begin(), value.size()});
}

namespace {
// The one place that ties parameter paths to attachment fields.
template<class MaskT, class Visitor>
bool visit_mask_parameter(MaskT& mask, std::string_view path, Visitor&& visit)
{
    if (path == "compositing.mask.offset")
        return visit(mask.offset);
    if (path == "compositing.mask.scale")
        return visit(mask.scale);
    if (path == "compositing.mask.rotation")
        return visit(mask.rotation);
    if (path == "compositing.mask.cutoff")
        return visit(mask.cutoff);
    if (path == "compositing.mask.feather")
        return visit(mask.feather);
    return false;
}

template<class EmissionT, class Visitor>
bool visit_emission_parameter(EmissionT& emission, std::string_view path, Visitor&& visit)
{
    if (path == "compositing.emission.tint")
        return visit(emission.tint);
    if (path == "compositing.emission.strength")
        return visit(emission.strength);
    return false;
}

template<class SourceT, class Visitor>
bool visit_audio_parameter(SourceT& source, std::string_view path, Visitor&& visit)
{
    if (path == "audioSource.gain")
        return visit(source.gain);
    if (path == "audioSource.pitch")
        return visit(source.pitch);
    return false;
}

template<class DeformationT, class Visitor>
bool visit_deformation_parameter(DeformationT& deformation, std::string_view path, Visitor&& visit)
{
    if (auto* weighted = std::get_if<WeightedTransformDeformation>(&deformation.behavior)) {
        constexpr std::string_view prefix = "deformation.weightedTransform.";
        if (!path.starts_with(prefix) || path.size() < prefix.size() + 2 ||
            path[prefix.size() + 1] != '.')
            return false;
        const auto influence = std::ranges::find(stage_node_registry::parameter_influences,
                                                 path.substr(prefix.size(), 1));
        if (influence == stage_node_registry::parameter_influences.end())
            return false;
        auto& slot = weighted->slots[static_cast<std::size_t>(
            influence - stage_node_registry::parameter_influences.begin())];
        if (!slot)
            return false;
        path.remove_prefix(prefix.size() + 2);
        if (path == "pivot")
            return visit(slot->pivot);
        if (path == "translation")
            return visit(slot->translation);
        if (path == "scale")
            return visit(slot->scale);
        if (path == "rotation")
            return visit(slot->rotation);
        return false;
    }
    if (auto* bend = std::get_if<BendDeformation>(&deformation.behavior)) {
        if (path == "deformation.bend.axis")
            return visit(bend->axis);
        if (path == "deformation.bend.pivot")
            return visit(bend->pivot);
        if (path == "deformation.bend.angle")
            return visit(bend->angle);
        if (path == "deformation.bend.falloff")
            return visit(bend->falloff);
        if (path == "deformation.bend.tilt")
            return visit(bend->tilt);
        return false;
    }
    if (auto* wave = std::get_if<WaveDeformation>(&deformation.behavior)) {
        if (path == "deformation.wave.direction")
            return visit(wave->direction);
        if (path == "deformation.wave.amplitude")
            return visit(wave->amplitude);
        if (path == "deformation.wave.wavelength")
            return visit(wave->wavelength);
        if (path == "deformation.wave.speed")
            return visit(wave->speed);
        if (path == "deformation.wave.phase")
            return visit(wave->phase);
        if (path == "deformation.wave.tilt")
            return visit(wave->tilt);
        return false;
    }
    if (auto* expand = std::get_if<ExpandDeformation>(&deformation.behavior)) {
        if (path == "deformation.expand.pivot")
            return visit(expand->pivot);
        if (path == "deformation.expand.scale")
            return visit(expand->scale);
        if (path == "deformation.expand.strength")
            return visit(expand->strength);
        return false;
    }
    if (auto* map = std::get_if<DisplacementMapDeformation>(&deformation.behavior)) {
        if (path == "deformation.displacementMap.amplitude")
            return visit(map->amplitude);
        if (path == "deformation.displacementMap.depth")
            return visit(map->depth);
        if (path == "deformation.displacementMap.uvOffset")
            return visit(map->uv_offset);
        if (path == "deformation.displacementMap.uvScale")
            return visit(map->uv_scale);
        if (path == "deformation.displacementMap.uvRotation")
            return visit(map->uv_rotation);
        return false;
    }
    if (auto* ripple = std::get_if<InteractiveRippleDeformation>(&deformation.behavior)) {
        if (path == "deformation.interactiveRipple.center")
            return visit(ripple->center);
        if (path == "deformation.interactiveRipple.radius")
            return visit(ripple->radius);
        if (path == "deformation.interactiveRipple.amplitude")
            return visit(ripple->amplitude);
        if (path == "deformation.interactiveRipple.wavelength")
            return visit(ripple->wavelength);
        if (path == "deformation.interactiveRipple.speed")
            return visit(ripple->speed);
        if (path == "deformation.interactiveRipple.phase")
            return visit(ripple->phase);
        return false;
    }
    auto* sway = std::get_if<SwayDeformation>(&deformation.behavior);
    if (!sway)
        return false;
    if (path == "deformation.sway.direction")
        return visit(sway->direction);
    if (path == "deformation.sway.amplitude")
        return visit(sway->amplitude);
    if (path == "deformation.sway.frequency")
        return visit(sway->frequency);
    if (path == "deformation.sway.tilt")
        return visit(sway->tilt);
    if (path == "deformation.sway.phase")
        return visit(sway->phase);
    if (path == "deformation.sway.anchor")
        return visit(sway->anchor);
    return false;
}

struct ReadStageParameter {
    std::optional<StageParameterValue>& result;
    bool operator()(const float& field) const
    {
        result = double{field};
        return true;
    }
    bool operator()(const Vec2& field) const
    {
        result = std::array<double, 2>{field.x, field.y};
        return true;
    }
    bool operator()(const Color& field) const
    {
        result = StageRgb{field.r, field.g, field.b};
        return true;
    }
};

struct WriteStageParameter {
    const StageParameterValue& value;
    bool operator()(float& field) const
    {
        const auto* number = std::get_if<double>(&value);
        if (number)
            field = static_cast<float>(*number);
        return number;
    }
    bool operator()(Vec2& field) const
    {
        const auto* pair = std::get_if<std::array<double, 2>>(&value);
        if (pair)
            field = {static_cast<float>((*pair)[0]), static_cast<float>((*pair)[1])};
        return pair;
    }
    bool operator()(Color& field) const
    {
        const auto* rgb = std::get_if<StageRgb>(&value);
        if (rgb)
            field = {static_cast<float>((*rgb)[0]), static_cast<float>((*rgb)[1]),
                     static_cast<float>((*rgb)[2]), 1};
        return rgb;
    }
};
} // namespace

std::optional<StageParameterValue> stage_parameter(const Emission* emission, const VisualMask* mask,
                                                   const Deformation* deformation,
                                                   std::optional<float> blur_radius,
                                                   std::string_view path) noexcept
{
    std::optional<StageParameterValue> result;
    const ReadStageParameter read{result};
    if (path == stage_blur_parameter) {
        if (blur_radius)
            result = double{*blur_radius};
    } else if ((!emission || !visit_emission_parameter(*emission, path, read)) &&
               (!mask || !visit_mask_parameter(*mask, path, read))) {
        if (deformation)
            visit_deformation_parameter(*deformation, path, read);
    }
    return result;
}

std::optional<StageParameterValue> stage_parameter(std::span<const StageAttachment> attachments,
                                                   bool flatten, std::string_view path) noexcept
{
    if (const auto* source = stage_audio_source(attachments)) {
        std::optional<StageParameterValue> result;
        if (visit_audio_parameter(*source, path, ReadStageParameter{result}))
            return result;
    }
    if (path == simulation_time_scale_parameter) {
        const auto* simulation = stage_simulation(attachments);
        return simulation ? std::optional<StageParameterValue>{double{simulation->time_scale}}
                          : std::nullopt;
    }
    if (path == particle_rate_scale_parameter || path == particle_speed_scale_parameter) {
        const auto* emitter = stage_particle_emitter(attachments);
        if (!emitter)
            return std::nullopt;
        return StageParameterValue{double{
            path == particle_rate_scale_parameter ? emitter->rate_scale : emitter->speed_scale}};
    }
    const auto* compositing = stage_compositing(attachments);
    return stage_parameter(compositing && compositing->emission ? &*compositing->emission : nullptr,
                           stage_visual_mask(attachments), stage_deformation(attachments),
                           flatten ? std::optional{stage_blur_radius(attachments)} : std::nullopt,
                           path);
}

bool set_stage_parameter(std::vector<StageAttachment>& attachments, bool flatten,
                         std::string_view path, const StageParameterValue& value)
{
    if (!valid_stage_parameter(path, value, stage_node_registry::ParameterWriter::authored))
        return false;
    const WriteStageParameter write{value};
    for (auto& attachment : attachments) {
        if (auto* compositing = std::get_if<Compositing>(&attachment)) {
            if (path == stage_blur_parameter)
                return flatten && write(compositing->blur_radius);
            if (compositing->mask && visit_mask_parameter(*compositing->mask, path, write))
                return true;
            if (compositing->emission &&
                visit_emission_parameter(*compositing->emission, path, write))
                return true;
        } else if (auto* deformation = std::get_if<Deformation>(&attachment);
                   deformation && visit_deformation_parameter(*deformation, path, write))
            return true;
        else if (auto* source = std::get_if<AudioSource>(&attachment);
                 source && visit_audio_parameter(*source, path, write))
            return true;
        else if (auto* simulation = std::get_if<SimulationAttachment>(&attachment);
                 simulation && path == simulation_time_scale_parameter)
            return write(simulation->time_scale);
        else if (auto* emitter = std::get_if<ParticleEmitter>(&attachment);
                 emitter &&
                 (path == particle_rate_scale_parameter || path == particle_speed_scale_parameter))
            return write(path == particle_rate_scale_parameter ? emitter->rate_scale
                                                               : emitter->speed_scale);
    }
    if (path != stage_blur_parameter || !flatten)
        return false;
    Compositing compositing;
    if (!write(compositing.blur_radius))
        return false;
    attachments.push_back(std::move(compositing));
    return true;
}

Result<void, Diagnostics> validate_motion_input_target(const StageInputRouteTable& table,
                                                       std::optional<std::size_t> node,
                                                       const MotionInputWriter& writer)
{
    const auto reject = [](std::string code, std::string message, std::string pointer = {}) {
        return Result<void, Diagnostics>::failure({Diagnostic{.code = std::move(code),
                                                              .message = std::move(message),
                                                              .json_pointer = std::move(pointer)}});
    };
    const auto& name = writer.channel.parameter;
    const auto mount = node ? table.find(*node) : table.end();
    const auto input =
        mount == table.end() ? decltype(mount->second.find(name)){} : mount->second.find(name);
    if (mount == table.end() || input == mount->second.end())
        return reject("motion.input_target",
                      "Motion Track input '" + name +
                          "' must name a number, vec2, vec3 or color input of a Composition mount");
    if (input->second.kind != writer.kind)
        return reject("motion.input_target",
                      "Motion Track keys do not match the type of input '" + name + "'");
    if (!input->second.rate_binding.empty())
        return reject("motion.input_playback_rate",
                      "Input '" + name + "' cannot be animated because the binding at " +
                          input->second.rate_binding + " makes it a Motion Track playback rate",
                      input->second.rate_binding);
    if (writer.translucent && !input->second.opaque_binding.empty())
        return reject("motion.input_translucent",
                      "Motion Track color keys of input '" + name +
                          "' need full alpha because the binding at " +
                          input->second.opaque_binding + " has an opaque target",
                      input->second.opaque_binding);
    return Result<void, Diagnostics>::success();
}

bool supports_motion_channel(std::span<const StageAttachment> attachments, bool flatten,
                             const MotionChannel& channel) noexcept
{
    if (channel.property == MotionProperty::StageParameter)
        return stage_parameter(attachments, flatten, channel.parameter).has_value();
    return !is_light_motion_property(channel.property) ||
           std::ranges::any_of(attachments, [&](const auto& attachment) {
               const auto* light = std::get_if<Light>(&attachment);
               return light && supports_light_motion_property(light->kind, channel.property);
           });
}

StageParameterOverride evaluate_stage_parameters(const MountedStageNode& node,
                                                 const StageEvaluationSamples& samples)
{
    const auto source = samples.parameter_source_desired.find(node.occurrence);
    auto result =
        source == samples.parameter_source_desired.end() ? node.desired_parameters : source->second;
    if (const auto inputs = samples.inputs.find(node.occurrence); inputs != samples.inputs.end())
        result.insert(inputs->second.parameters.begin(), inputs->second.parameters.end());
    for (const auto* layer : {&samples.parameter_motion_replace, &samples.parameter_motion_finite,
                              &samples.parameter_motion_additive}) {
        const auto writes = layer->find(node.occurrence);
        if (writes == layer->end())
            continue;
        for (const auto& [path, value] : writes->second) {
            const auto found = result.find(path);
            const auto base = found != result.end()
                                  ? std::optional{found->second}
                                  : stage_parameter(node.attachments, node.flatten, path);
            if (!base)
                continue;
            result.insert_or_assign(
                path, constrain_stage_parameter(path,
                                                layer == &samples.parameter_motion_additive
                                                    ? add_stage_parameter(*base, value)
                                                    : value,
                                                *base));
        }
    }
    if (const auto controller = samples.controllers.find(node.occurrence);
        controller != samples.controllers.end()) {
        for (const auto& [path, value] : controller->second.stage_parameters) {
            const auto found = result.find(path);
            const auto base = found != result.end()
                                  ? std::optional{found->second}
                                  : stage_parameter(node.attachments, node.flatten, path);
            if (!base)
                continue;
            result.insert_or_assign(path, constrain_stage_parameter(path, value, *base));
        }
    }
    if (const auto disposable = samples.parameter_disposable.find(node.occurrence);
        disposable != samples.parameter_disposable.end()) {
        for (const auto& [path, value] : disposable->second) {
            const auto found = result.find(path);
            const auto base = found != result.end()
                                  ? std::optional{found->second}
                                  : stage_parameter(node.attachments, node.flatten, path);
            if (!base)
                continue;
            result.insert_or_assign(path, constrain_stage_parameter(path, value, *base));
        }
    }
    return result;
}

bool apply_stage_parameters(std::vector<StageAttachment>& attachments, bool flatten,
                            const StageParameterOverride& patch)
{
    return std::ranges::all_of(patch, [&](const auto& item) {
        return set_stage_parameter(attachments, flatten, item.first, item.second);
    });
}

void apply_stage_parameters(VisualMask& mask, const StageParameterOverride& values)
{
    for (const auto& [path, value] : values)
        visit_mask_parameter(mask, path, WriteStageParameter{value});
}

void apply_stage_parameters(Emission& emission, const StageParameterOverride& values)
{
    for (const auto& [path, value] : values)
        visit_emission_parameter(emission, path, WriteStageParameter{value});
}

void apply_stage_parameters(Deformation& deformation, const StageParameterOverride& values)
{
    for (const auto& [path, value] : values)
        visit_deformation_parameter(deformation, path, WriteStageParameter{value});
}

static bool valid_visual_mask(const VisualMask& mask) noexcept
{
    const auto accepts = [](std::string_view parameter, std::initializer_list<double> value) {
        return accepts_parameter("compositing", {}, parameter, value);
    };
    return accepts("mask.offset", {mask.offset.x, mask.offset.y}) &&
           accepts("mask.scale", {mask.scale.x, mask.scale.y}) &&
           accepts("mask.rotation", {mask.rotation}) && accepts("mask.cutoff", {mask.cutoff}) &&
           accepts("mask.feather", {mask.feather});
}

static bool valid_deformation(const Deformation& deformation) noexcept
{
    if (const auto* weighted = std::get_if<WeightedTransformDeformation>(&deformation.behavior)) {
        for (std::size_t i = 0; i < weighted->slots.size(); ++i) {
            if (!weighted->slots[i])
                continue;
            const auto& slot = *weighted->slots[i];
            const auto accepts = [&](std::string_view parameter,
                                     std::initializer_list<double> value) {
                return accepts_parameter("deformation", "weightedTransform", parameter, value,
                                         stage_node_registry::parameter_influences[i]);
            };
            if (!accepts("pivot", {slot.pivot.x, slot.pivot.y}) ||
                !accepts("translation", {slot.translation.x, slot.translation.y}) ||
                !accepts("scale", {slot.scale.x, slot.scale.y}) ||
                !accepts("rotation", {slot.rotation}))
                return false;
        }
        return true;
    }
    if (deformation.clock != LayoutClockDomain::Gameplay &&
        deformation.clock != LayoutClockDomain::UnscaledPresentation)
        return false;
    const auto accepts = [&](std::string_view parameter, std::initializer_list<double> value) {
        return accepts_parameter(
            "deformation", stage_node_registry::deformation_behavior[deformation.behavior.index()],
            parameter, value);
    };
    if (const auto* bend = std::get_if<BendDeformation>(&deformation.behavior))
        return accepts("axis", {bend->axis.x, bend->axis.y}) &&
               accepts("pivot", {bend->pivot.x, bend->pivot.y}) &&
               accepts("angle", {bend->angle}) && accepts("falloff", {bend->falloff}) &&
               accepts("tilt", {bend->tilt});
    if (const auto* wave = std::get_if<WaveDeformation>(&deformation.behavior))
        return accepts("direction", {wave->direction.x, wave->direction.y}) &&
               accepts("amplitude", {wave->amplitude}) &&
               accepts("wavelength", {wave->wavelength}) && accepts("speed", {wave->speed}) &&
               accepts("phase", {wave->phase}) && accepts("tilt", {wave->tilt});
    if (const auto* expand = std::get_if<ExpandDeformation>(&deformation.behavior))
        return accepts("pivot", {expand->pivot.x, expand->pivot.y}) &&
               accepts("scale", {expand->scale.x, expand->scale.y}) &&
               accepts("strength", {expand->strength});
    if (const auto* map = std::get_if<DisplacementMapDeformation>(&deformation.behavior))
        return std::ranges::all_of(map->channels,
                                   [](auto channel) {
                                       return channel <
                                              stage_node_registry::displacement_channel.size();
                                   }) &&
               accepts("amplitude", {map->amplitude.x, map->amplitude.y}) &&
               accepts("depth", {map->depth}) &&
               accepts("uvOffset", {map->uv_offset.x, map->uv_offset.y}) &&
               accepts("uvScale", {map->uv_scale.x, map->uv_scale.y}) &&
               accepts("uvRotation", {map->uv_rotation});
    if (const auto* ripple = std::get_if<InteractiveRippleDeformation>(&deformation.behavior))
        return static_cast<std::size_t>(ripple->center_mode) <
                   stage_node_registry::ripple_center_mode.size() &&
               accepts("center", {ripple->center.x, ripple->center.y}) &&
               accepts("radius", {ripple->radius}) && accepts("amplitude", {ripple->amplitude}) &&
               accepts("wavelength", {ripple->wavelength}) && accepts("speed", {ripple->speed}) &&
               accepts("phase", {ripple->phase});
    const auto& sway = std::get<SwayDeformation>(deformation.behavior);
    return accepts("direction", {sway.direction.x, sway.direction.y}) &&
           accepts("amplitude", {sway.amplitude}) && accepts("frequency", {sway.frequency}) &&
           accepts("tilt", {sway.tilt}) && accepts("phase", {sway.phase}) &&
           accepts("anchor", {sway.anchor.x, sway.anchor.y});
}

static std::optional<ColliderSpace> collider_space(std::optional<StageSpace> space)
{
    if (!space)
        return std::nullopt;
    return *space == StageSpace::Canvas2D ? ColliderSpace::Canvas : ColliderSpace::World;
}

Result<void, Diagnostics> validate_stage_node(const StageNode& node,
                                              std::optional<StageSpace> space)
{
    std::set<AmbientMotionEntryId> motion_entries;
    if (node.motion.size() > max_ambient_motion_entries ||
        !std::ranges::all_of(node.motion, [&](const AmbientMotionEntry& entry) {
            return entry.track && valid_ambient_playback_rate(entry.playback_rate) &&
                   motion_entries.insert(entry.id).second;
        }))
        return fail<void>("composition.invalid_motion", "Invalid Stage Node Motion Track binding");
    if (!local_matrix(node.transform))
        return fail<void>("spatial.invalid_transform",
                          "Invalid Stage Node transform: " + node.id.text());
    if (node.reactive_drivers.size() > 64 ||
        !std::ranges::all_of(node.reactive_drivers, valid_reactive_driver))
        return fail<void>("spatial.invalid_reactive_driver", "Invalid Reactive Driver list");
    if (node.canvas_bounds && !valid_rectangle(*node.canvas_bounds))
        return fail<void>("spatial.invalid_canvas_bounds", "Invalid Stage Node canvas bounds");
    if (node.flatten_bounds && (!node.flatten || !valid_local_rectangle(*node.flatten_bounds)))
        return fail<void>("spatial.invalid_flatten_bounds",
                          "Flatten bounds require a flattened group and a positive rectangle "
                          "within the local coordinate range");
    const bool canvas = space == StageSpace::Canvas2D;
    // Compositions have no space of their own, so there either kind of geometry counts.
    const bool derived_pointer_bounds =
        (space != StageSpace::World3D && node.flatten && node.flatten_bounds) ||
        std::ranges::any_of(node.attachments, [&](const StageAttachment& attachment) {
            if (std::holds_alternative<Visual>(attachment))
                return space != StageSpace::World3D;
            const auto* mesh = std::get_if<Mesh>(&attachment);
            return space != StageSpace::Canvas2D && mesh && mesh->primitive == MeshPrimitive::Plane;
        });
    const auto needs_bounds = [&](const std::optional<PointerBrush>& brush) {
        return brush && !brush->interaction_bounds && !derived_pointer_bounds;
    };
    const auto* simulation = stage_simulation(node.attachments);
    const auto* emitter = stage_particle_emitter(node.attachments);
    if ((simulation && needs_bounds(simulation->pointer_brush)) ||
        (emitter && emitter->pointer_brush && !emitter->pointer_brush->interaction_bounds) ||
        std::ranges::any_of(node.reactive_drivers, [&](const ReactiveDriver& driver) {
            const auto* spring = std::get_if<ReactiveSpring>(&driver.filter);
            return spring && needs_bounds(spring->pointer_brush);
        }))
        return fail<void>(
            "spatial.pointer_brush_requires_bounds",
            "Pointer brush requires interactionBounds on a Node without bounded geometry");
    if ((node.flatten && space == StageSpace::World3D) || (!node.flatten && node.flatten_material))
        return fail<void>("spatial.invalid_flatten", "Flatten is a Canvas-only group operation");
    namespace registry = stage_node_registry;
    if (node.grid_mesh && !registry::valid_grid_mesh(node.grid_mesh->columns, node.grid_mesh->rows))
        return fail<void>("spatial.invalid_grid_mesh", "Invalid grid mesh subdivisions");
    using A = registry::Attachment;
    registry::Counts counts{};
    const auto add_count = [&](A kind, unsigned count = 1) {
        counts[static_cast<unsigned>(kind)] += count;
    };
    const bool world = space == StageSpace::World3D;
    const bool billboard = node.transform.billboard != Billboard::None;
    if (!std::isfinite(node.canvas.zpos) || node.canvas.plane > PresentationPlane::WorldOverlay ||
        !registry::valid_billboard(canvas, world, billboard))
        return fail<void>("spatial.invalid_canvas_node", "Invalid Canvas placement or billboard");
    bool camera_seen = false;
    bool light_seen = false;
    bool controller_seen = false;
    if (node.canvas_layout &&
        (space == StageSpace::World3D || (!node.canvas_layout->screen && !node.canvas_bounds)))
        return fail<void>("spatial.invalid_canvas_layout",
                          "Canvas Layout requires Canvas2D and bounds in bounds mode");
    const Mesh* panel_mesh = nullptr;
    const Model* region_model = nullptr;
    std::size_t mesh_count = 0;
    std::size_t layout_count = 0;
    bool text_seen = false;
    bool drop_surface_seen = false;
    bool rectangular_regions = true;
    std::set<InputRegionId> regions;
    std::set<ColliderId> colliders;
    std::set<std::pair<AssetId, std::uint8_t>> indexed_regions;
    for (const auto& attachment : node.attachments) {
        if (const auto* camera = std::get_if<Camera>(&attachment)) {
            add_count(A::camera);
            if (node.id.text() == "inherit")
                return fail<void>("spatial.reserved_camera_id",
                                  "Camera node ID 'inherit' is reserved for Room mount policy");
            if (camera_seen || !valid_projection(camera->projection) ||
                node.transform.billboard != Billboard::None ||
                (space && canvas != std::holds_alternative<Canvas2D>(camera->projection)))
                return fail<void>("spatial.invalid_camera",
                                  "Duplicate, invalid, or cross-space Camera");
            if (camera->canvas_containment) {
                const auto& bounds = *camera->canvas_containment;
                if (!std::holds_alternative<Canvas2D>(camera->projection) ||
                    !std::isfinite(bounds.x) || !std::isfinite(bounds.y) ||
                    !std::isfinite(bounds.width) || !std::isfinite(bounds.height) ||
                    bounds.width <= 0 || bounds.height <= 0)
                    return fail<void>(
                        "spatial.invalid_camera_containment",
                        "Containment requires a Canvas Camera and positive finite bounds");
            }
            camera_seen = true;
        } else if (const auto* light = std::get_if<Light>(&attachment)) {
            add_count(A::light);
            if (light_seen || canvas || !valid_light(*light))
                return fail<void>("spatial.invalid_light",
                                  "Duplicate, invalid, or cross-space Light");
            light_seen = true;
        } else if (const auto* compositing = std::get_if<Compositing>(&attachment)) {
            if (compositing->clip &&
                (!valid_local_rectangle(*compositing->clip) ||
                 (space && !(*space == StageSpace::Canvas2D ? registry::canvas_allows_child_clip
                                                            : registry::world_allows_child_clip))))
                return fail<void>("spatial.invalid_child_clip",
                                  "A child clip requires a Canvas Stage and a positive rectangle "
                                  "within the local coordinate range");
            if (compositing->color_matrix &&
                !std::ranges::all_of(*compositing->color_matrix,
                                     [](float value) { return std::isfinite(value); }))
                return fail<void>("spatial.invalid_color_matrix",
                                  "Color Matrix requires finite values");
            if (const auto& emission = compositing->emission) {
                const auto& tint = emission->tint;
                const auto unit = [](float v) { return v >= 0 && v <= 1; };
                if (!(emission->strength >= 0 &&
                      emission->strength <= registry::maximum_emission_strength) ||
                    !unit(tint.r) || !unit(tint.g) || !unit(tint.b) || tint.a != 1 ||
                    (emission->mask && (emission->mask->image.text().empty() ||
                                        emission->mask->channel > registry::VisualMaskChannel::a)))
                    return fail<void>(
                        "spatial.invalid_emission",
                        "Emission requires opaque RGB, strength from 0 to 64 and a valid mask");
                if (registry::emission_requires_unmaterialed_mesh &&
                    std::ranges::any_of(node.attachments, [](const auto& item) {
                        const auto* mesh = std::get_if<Mesh>(&item);
                        return mesh && mesh->material;
                    }))
                    return fail<void>("spatial.emission_material",
                                      "Emission requires a Mesh without a Material");
            }
            if (compositing->mask) {
                if (!valid_visual_mask(*compositing->mask))
                    return fail<void>("spatial.invalid_visual_mask",
                                      "A Visual Mask requires a finite transform, a positive scale "
                                      "and a cutoff and feather between 0 and 1");
                if (node.flatten && !node.flatten_bounds &&
                    compositing->mask->coordinates == registry::VisualMaskCoordinates::local)
                    return fail<void>("spatial.visual_mask_requires_bounds",
                                      "A local-space Visual Mask on a flattened group requires "
                                      "flattenBounds");
            }
            if (!(compositing->blur_radius >= 0 &&
                  compositing->blur_radius <= registry::maximum_blur_radius) ||
                (compositing->blur_radius > 0 && !node.flatten))
                return fail<void>("spatial.invalid_blur",
                                  "Blur requires a flattened group and a radius from 0 to 64");
            // A clip alone needs no drawable. Output effects always do.
            if (!compositing->clip || compositing->blend_mode != registry::default_blend_mode ||
                stage_color_matrix(node.attachments) || compositing->mask ||
                compositing->emission || compositing->blur_radius > 0)
                add_count(A::compositing);
        } else if (const auto* deformation = std::get_if<Deformation>(&attachment)) {
            add_count(A::deformation);
            if (!valid_deformation(*deformation))
                return fail<void>("spatial.invalid_deformation",
                                  "Deformation has a parameter outside its domain");
            if (!deformation->influence &&
                (std::holds_alternative<WeightedTransformDeformation>(deformation->behavior) ||
                 std::holds_alternative<DisplacementMapDeformation>(deformation->behavior)))
                return fail<void>(
                    "spatial.deformation_requires_influence",
                    "A weighted transform or displacement map requires an influence image");
            if (!node.grid_mesh)
                return fail<void>("spatial.deformation_requires_grid",
                                  "Deformation requires a gridMesh");
            if (node.flatten && !node.flatten_bounds)
                return fail<void>("spatial.deformation_requires_bounds",
                                  "Deformation of a flattened group requires flattenBounds");
        } else if (const auto* source = std::get_if<AudioSource>(&attachment)) {
            add_count(A::audioSource);
            if (!valid_audio_source(*source))
                return fail<void>("spatial.invalid_audio_source",
                                  "Audio Source has invalid playback or acoustic settings");
        } else if (const auto* simulation = std::get_if<SimulationAttachment>(&attachment)) {
            add_count(A::simulationSurface);
            if (!valid_simulation(*simulation))
                return fail<void>("spatial.invalid_simulation_surface",
                                  "Simulation Surface has a value outside its range: " +
                                      node.id.text());
        } else if (const auto* particles = std::get_if<ParticleEmitter>(&attachment)) {
            add_count(A::particleEmitter);
            if (!valid_particle_emitter(*particles))
                return fail<void>("spatial.invalid_particle_emitter",
                                  "Particle Emitter has a value outside its range: " +
                                      node.id.text());
            // A particle-draw Material owns its color and emission.
            if (const auto* compositing = stage_compositing(node.attachments);
                compositing && !node.flatten &&
                (compositing->emission || stage_color_matrix(node.attachments)))
                return fail<void>("spatial.particle_compositing",
                                  "Particle Emitter supports Blend Mode and Visual Mask, but not "
                                  "Color Matrix or Emission: " +
                                      node.id.text());
        } else if (const auto* region = std::get_if<InputRegion>(&attachment)) {
            add_count(A::inputRegions);
            rectangular_regions &= std::holds_alternative<Rect>(region->shape) &&
                                   region->polygon.empty() && region->hit_tolerance_px == 0;
            if (!regions.insert(region->id).second || !valid_region(*region) ||
                (canvas && !std::holds_alternative<Rect>(region->shape)))
                return fail<void>("spatial.invalid_input_region",
                                  "Duplicate or invalid Input Region");
            if (region->mask_mode == InputMaskMode::Indexed &&
                !indexed_regions.emplace(*region->alpha_mask, *region->mask_index).second)
                return fail<void>("spatial.duplicate_mask_index",
                                  "Indexed Input Regions on one node must have distinct keys");
            if (region->has_highlight() && !std::holds_alternative<Rect>(region->shape))
                return fail<void>("spatial.invalid_region_highlight",
                                  "Region highlights require planar coverage");
        } else if (const auto* collider = std::get_if<Collider>(&attachment)) {
            add_count(A::colliders);
            const auto problem = collider_problem(*collider, collider_space(space));
            if (problem)
                return fail<void>("spatial.invalid_collider", *problem);
            if (!colliders.insert(collider->id).second ||
                colliders.size() > max_stage_node_colliders)
                return fail<void>("spatial.invalid_collider",
                                  "A Node needs unique Collider IDs and at most 128 Colliders: " +
                                      collider->id.text());
        } else if (const auto* visual = std::get_if<Visual>(&attachment)) {
            add_count(A::visual);
            if (space == StageSpace::World3D && visual->material)
                return fail<void>("spatial.world_material_unavailable",
                                  "World Visual requires the built-in Material");
            if (visual->surface && visual->source)
                return fail<void>("spatial.surface_source_conflict",
                                  "Visual displays either a source or a Stage output surface");
            if ((!visual->source && !visual->surface && !visual->material && !visual->color) ||
                !valid_rectangle(visual->bounds) || !valid_source_uv(visual->source_uv))
                return fail<void>("spatial.invalid_visual",
                                  "Visual needs a source, color, or Material and valid bounds");
        } else if (const auto* mesh = std::get_if<Mesh>(&attachment)) {
            add_count(A::mesh);
            panel_mesh = mesh;
            ++mesh_count;
            if (mesh->surface && (mesh->texture || mesh->material))
                return fail<void>("spatial.surface_source_conflict",
                                  "Mesh displays either a Stage output surface or its own texture "
                                  "and Material");
            if (mesh->material && mesh->transparent)
                return fail<void>("spatial.mesh_material_transparency_conflict",
                                  "Mesh Material owns transparency through its alpha mode");
            if (canvas)
                return fail<void>("spatial.cross_space_mesh", "Mesh requires a 3D World Stage");
            if (!std::isfinite(mesh->size.x) || !std::isfinite(mesh->size.y) ||
                !std::isfinite(mesh->size.z) || mesh->size.x <= 0 || mesh->size.y <= 0 ||
                mesh->size.z <= 0)
                return fail<void>("spatial.invalid_mesh_size",
                                  "Mesh size must be finite and positive");
        } else if (const auto* model = std::get_if<Model>(&attachment)) {
            add_count(A::model);
            region_model = model;
            if (canvas)
                return fail<void>("model.cross_space", "Model requires a 3D World Stage.");
            const auto& selection = model->occurrence;
            const auto unique = [](const auto& values) {
                return std::set(values.begin(), values.end()).size() == values.size();
            };
            if (selection.stage_owned_root && !selection.roots)
                return fail<void>("model.roots_invalid",
                                  "Stage-owned Model needs a resolved root.");
            if (selection.roots &&
                (selection.roots->empty() || selection.roots->size() > model_limits::scene_nodes ||
                 !unique(*selection.roots) ||
                 (selection.stage_owned_root && selection.roots->size() != 1)))
                return fail<void>("model.roots_invalid", "Invalid resolved Model roots.");
            if (selection.local_overrides.size() > model_limits::scene_nodes ||
                model->textures.size() > model_limits::texture_slots ||
                model->material_overrides.size() > model_limits::texture_slots ||
                model->ozz_clip_count > model_limits::clips ||
                model->excluded_clips.size() > model->ozz_clip_count ||
                model->initial_clips.size() > model_limits::clips ||
                std::ranges::any_of(model->excluded_clips,
                                    [&](auto clip) { return clip >= model->ozz_clip_count; }) ||
                !unique(model->excluded_clips))
                return fail<void>("model.selection_invalid", "Invalid resolved Model selection.");
            if (model->playback_catalog) {
                const auto& catalog = *model->playback_catalog;
                if (catalog.writable.empty() ||
                    catalog.writable.size() > model_limits::asset_nodes ||
                    catalog.clips.size() != model->ozz_clip_count ||
                    std::ranges::any_of(catalog.blocked_tracking_nodes, [&](auto index) {
                        return index >= catalog.writable.size();
                    }))
                    return fail<void>("model.selection_invalid",
                                      "Invalid Model playback catalog dimensions.");
                const auto valid_clip = [&](const ModelClipDefinition& clip, bool external) {
                    if (!std::isfinite(clip.duration) || clip.duration <= 0.0 ||
                        clip.duration > std::numeric_limits<float>::max() ||
                        (!external &&
                         (clip.empty() || !clip.expression_channels.empty() || clip.look_at)) ||
                        (external && !clip.morph_channels.empty()) ||
                        clip.expression_channels.size() > model_limits::asset_nodes ||
                        std::ranges::any_of(clip.expression_channels,
                                            [](const auto& name) { return name.empty(); }) ||
                        clip.channels.size() > catalog.writable.size() * 3u ||
                        clip.morph_channels.size() >
                            model_limits::asset_nodes * model_limits::morph_targets)
                        return false;
                    for (const auto channel : clip.channels)
                        if (channel.node >= catalog.writable.size() ||
                            channel.property > ModelProperty::Scale)
                            return false;
                    for (const auto channel : clip.morph_channels)
                        if (channel.node >= catalog.writable.size() ||
                            channel.target >= model_limits::morph_targets)
                            return false;
                    return true;
                };
                if (!std::ranges::all_of(catalog.clips,
                                         [&](const auto& clip) { return valid_clip(clip, false); }))
                    return fail<void>("model.selection_invalid",
                                      "Invalid Model playback catalog clip definition.");
                for (const auto& [asset, clips] : catalog.external_clips) {
                    if (clips.empty() || clips.size() > model_limits::clips ||
                        !std::ranges::all_of(
                            clips, [&](const auto& clip) { return valid_clip(clip, true); }))
                        return fail<void>("model.selection_invalid",
                                          "Invalid external Model Clip catalog definition.");
                }
                for (const auto& [asset, keys] : catalog.external_clip_keys) {
                    const auto found = catalog.external_clips.find(asset);
                    if (found == catalog.external_clips.end() ||
                        std::ranges::any_of(keys, [&](const auto& key) {
                            return key.first.empty() || key.second >= found->second.size();
                        }))
                        return fail<void>("model.selection_invalid",
                                          "Invalid external Model Clip name binding.");
                }
                for (const auto channel : catalog.morph_channels)
                    if (channel.node >= catalog.writable.size() ||
                        channel.target >= model_limits::morph_targets)
                        return fail<void>("model.selection_invalid", "Invalid Model morph target.");
                if (std::ranges::any_of(catalog.external_clip_dependencies, [&](const auto& asset) {
                        return !catalog.external_clips.contains(asset);
                    }))
                    return fail<void>("model.selection_invalid",
                                      "External Model Clip dependency requires a catalog.");
                for (const auto& [key, targets] : catalog.morph_keys)
                    if (key.empty() || targets.empty() ||
                        !std::ranges::includes(catalog.morph_channels, targets))
                        return fail<void>("model.selection_invalid",
                                          "Invalid Model morph binding.");
            }
            for (const auto& [name, clip] : model->clip_keys)
                if (name.empty() || clip >= model->ozz_clip_count)
                    return fail<void>("model.selection_invalid", "Invalid Model clip key.");
            for (const auto& [name, node_index] : model->node_keys)
                if (name.empty() || node_index >= model_limits::asset_nodes ||
                    (model->playback_catalog &&
                     node_index >= model->playback_catalog->writable.size()))
                    return fail<void>("model.selection_invalid", "Invalid Model node key.");
            for (const auto& [name, node_index] : model->humanoid_bone_keys)
                if (!model->playback_catalog || !model->playback_catalog->vrm_expression_keys ||
                    std::ranges::find(humanoid_bone_names, name) == humanoid_bone_names.end() ||
                    node_index >= model->playback_catalog->writable.size() ||
                    !model->playback_catalog->writable[node_index])
                    return fail<void>("model.selection_invalid", "Invalid humanoid bone key.");
            if (!model->node_visibility.empty() || !model->morph_weights.empty()) {
                if (!model->playback_catalog)
                    return fail<void>("model.selection_invalid",
                                      "Model overrides require a playback catalog.");
                const auto catalog = model->effective_playback_catalog();
                ModelPlayback probe;
                for (const auto& [index, visible] : model->node_visibility)
                    if (!probe.set_node_visibility(catalog, index, visible))
                        return fail<void>("model.locked_node",
                                          "Invalid Model visibility override.");
                for (const auto& [key, weight] : model->morph_weights)
                    if (!probe.set_morph_weight(catalog, key, weight))
                        return fail<void>("model.morph_unavailable",
                                          "Invalid Model morph override.");
            }
            if (model->gaze_binding) {
                if (!model->playback_catalog)
                    return fail<void>("model.invalid_gaze_binding",
                                      "Gaze binding requires a Model catalog.");
                const auto& catalog = *model->playback_catalog;
                const auto& binding = *model->gaze_binding;
                const auto valid = [&](std::uint32_t node) {
                    return node < catalog.writable.size() && catalog.writable[node];
                };
                const auto chain = model_tracking_ancestry(catalog, binding.head);
                const auto ancestor = [&](std::uint32_t parent, std::uint32_t child) {
                    const auto ancestry = model_tracking_ancestry(catalog, child);
                    return parent != child && ancestry && ancestry->contains(parent);
                };
                if (!valid(binding.head) || !chain ||
                    (binding.neck &&
                     (!valid(*binding.neck) || !ancestor(*binding.neck, binding.head))) ||
                    (binding.chest &&
                     (!valid(*binding.chest) ||
                      !ancestor(*binding.chest, binding.neck.value_or(binding.head)))))
                    return fail<void>("model.invalid_gaze_binding",
                                      "Gaze nodes must be writable and form an ancestral chain.");
            }
            if (!model->expression_weights.empty() || model->gaze || !model->ik.empty()) {
                if (!model->playback_catalog)
                    return fail<void>("model.selection_invalid",
                                      "Model humanoid intents require a playback catalog.");
                if (model->gaze && !std::holds_alternative<ModelGazeNone>(model->gaze->target) &&
                    !model->gaze_binding && !model->playback_catalog->vrm_expression_keys)
                    return fail<void>("model.invalid_gaze_binding",
                                      "Gaze requires an explicit or VRM binding.");
                ModelPlayback probe;
                for (const auto& [key, weight] : model->expression_weights)
                    if (!probe.set_expression_weight(key, weight))
                        return fail<void>("model.invalid_expression",
                                          "Invalid Model expression weight.");
                if ((model->gaze &&
                     std::holds_alternative<ModelGazePointer>(model->gaze->target)) ||
                    !probe.set_gaze(model->gaze) || !probe.set_ik(model->ik))
                    return fail<void>("model.invalid_ik",
                                      "Invalid authoritative Model gaze or IK.");
                const auto checked = probe.validate(model->effective_playback_catalog());
                if (!checked)
                    return Result<void, Diagnostics>::failure({checked.error()});
            }
            if (!model->initial_clips.empty()) {
                for (const auto& request : model->initial_clips) {
                    if ((!request.clip_asset &&
                         (request.clip >= model->ozz_clip_count ||
                          std::ranges::find(model->excluded_clips, request.clip) !=
                              model->excluded_clips.end())) ||
                        (request.clip_asset && !model->playback_catalog) ||
                        request.loop > MotionTrackLoop::PingPong ||
                        request.layer >= model_layer_count || request.clock > ModelClock::Ambient ||
                        !std::isfinite(request.rate) || request.rate <= 0.0 || request.rate > 64.0)
                        return fail<void>("model.initial_clip_invalid",
                                          "Invalid initial Model Clip entry.");
                }
                if (model->playback_catalog) {
                    const auto catalog = model->effective_playback_catalog();
                    ModelPlayback probe;
                    for (const auto& request : model->initial_clips) {
                        auto played = probe.play(catalog, request, false);
                        if (!played)
                            return Result<void, Diagnostics>::failure({played.error()});
                    }
                }
            }
            std::set<std::uint32_t> overridden;
            for (const auto& entry : selection.local_overrides) {
                if (!overridden.insert(entry.node).second || entry.transform.pivot ||
                    entry.transform.billboard || !valid_stage_transform_override(entry.transform) ||
                    (model->playback_catalog &&
                     (entry.node >= model->playback_catalog->writable.size() ||
                      !model->playback_catalog->writable[entry.node])))
                    return fail<void>("model.node_overrides_invalid",
                                      "Invalid resolved Model Node override.");
                if (selection.stage_owned_root && selection.roots &&
                    entry.node == selection.roots->front())
                    return fail<void>("model.stage_owned_root_override",
                                      "Cannot override a stage-owned Model root.");
            }
        } else if (const auto* text = std::get_if<StageText>(&attachment)) {
            add_count(A::text);
            if (text_seen || !valid_rectangle(text->bounds) ||
                std::holds_alternative<LuaTextExpression>(text->content.source) ||
                !std::isfinite(text->reveal) || text->reveal < 0 || text->reveal > 1 ||
                !std::isfinite(text->reveal_feather_glyphs) || text->reveal_feather_glyphs <= 0 ||
                !std::isfinite(text->pixels_per_meter) || text->pixels_per_meter <= 0 ||
                text->alignment > StageTextAlignment::End || text->wrap > StageTextWrap::Character)
                return fail<void>("spatial.invalid_text", "Duplicate or invalid Stage Text");
            text_seen = true;
        } else if (const auto* surface = std::get_if<DropSurface>(&attachment)) {
            add_count(A::dropSurface);
            if (drop_surface_seen || !valid_drop_surface(*surface, space) ||
                node.transform.billboard != Billboard::None)
                return fail<void>("spatial.invalid_drop_surface",
                                  "Duplicate, invalid, or cross-space Drop Surface");
            drop_surface_seen = true;
        } else if (const auto* controller = std::get_if<StageControllerAttachment>(&attachment)) {
            add_count(A::controller);
            using Escape = StageControllerEscapeBehavior;
            if (controller_seen || controller->clock > LayoutClockDomain::UnscaledPresentation ||
                controller->escape_behavior > Escape::ControllerInput ||
                (controller->fixed_step_ms &&
                 (*controller->fixed_step_ms < 8 || *controller->fixed_step_ms > 250)) ||
                controller->max_transient_nodes == 0 ||
                controller->max_transient_nodes > max_stage_transient_nodes ||
                (controller->escape_behavior == Escape::CancelActivity &&
                 (!controller->activity_contract || !controller->activity_contract->allow_cancel)))
                return fail<void>("stage.invalid_controller", "Invalid or duplicate Controller");
            controller_seen = true;
            if (const auto& activity = controller->activity_contract) {
                const auto valid_name = [](const std::string& name) {
                    return !name.empty() && name.find_first_of("./~") == std::string::npos;
                };
                if (activity->outcomes.empty())
                    return fail<void>("stage.invalid_activity_contract",
                                      "Activity requires at least one named outcome");
                for (const auto& [name, type] : activity->inputs)
                    if (!valid_name(name) || !validate_composition_type(type))
                        return fail<void>("stage.invalid_activity_contract",
                                          "Invalid activity input declaration");
                for (const auto& [name, type] : activity->outcomes)
                    if (!valid_name(name) || (type && (type->kind > CompositionInputKind::Enum ||
                                                       !validate_composition_type(*type))))
                        return fail<void>("stage.invalid_activity_contract",
                                          "Invalid activity outcome declaration");
            }
        } else if (const auto* surface = std::get_if<LayoutSurface>(&attachment)) {
            add_count(A::layoutSurface);
            ++layout_count;
            if (!valid_layout_surface_size(surface->width, surface->height))
                return fail<void>("spatial.invalid_layout_surface_size",
                                  "LayoutSurface requires integral positive width and height "
                                  "within 8192 per axis and 16777216 pixels.");
        }
    }
    if (node.composition)
        add_count(A::composition);
    if (node.canvas_layout)
        add_count(A::canvasLayout);
    if (!node.motion.empty())
        add_count(A::motion);
    if (node.flatten)
        add_count(A::flatten);
    add_count(A::reactiveDrivers, static_cast<unsigned>(node.reactive_drivers.size()));
    if (const auto invalid = registry::validate(counts, canvas, world, billboard);
        !invalid.empty()) {
        const bool involves_model = invalid.id == "model" || invalid.conflicts_with == "model";
        const bool model_drawable_conflict =
            (invalid.primary_pair && involves_model) ||
            (invalid.id == "model" && invalid.conflicts_with.empty() &&
             counts[static_cast<unsigned>(A::model)] > 1);
        const auto code =
            model_drawable_conflict ? "model.drawable_conflict" : "spatial.attachment_conflict";
        if (!invalid.conflicts_with.empty())
            return fail<void>(code,
                              "Conflicting Stage Node attachments: " + std::string(invalid.id) +
                                  " and " + std::string(invalid.conflicts_with) + ".");
        return fail<void>(code, "Invalid Stage Node attachment: " + std::string(invalid.id));
    }
    // A Material Mesh takes its alpha mode from the Material, which the compiler checks.
    if (panel_mesh && !panel_mesh->material && !panel_mesh->transparent &&
        registry::blend_mode_requires_transparent_mesh(stage_blend_mode(node.attachments)))
        return fail<void>("spatial.blend_mode_requires_transparency",
                          "Blend Mode on a Mesh requires a transparent Mesh");
    std::set<std::uint32_t> tracked;
    for (const auto& attachment : node.attachments) {
        const auto* region = std::get_if<InputRegion>(&attachment);
        if (!region || !region->model_node)
            continue;
        if (canvas || !region_model || !region_model->playback_catalog ||
            region->canvas_bounds_linked || region->sample_visual_alpha ||
            region->has_highlight() || !region->polygon.empty())
            return fail<void>(
                "model.tracked_region_target",
                "Tracked Input Region requires explicit local geometry on a World Model.");
        const auto& catalog = *region_model->playback_catalog;
        if (std::ranges::none_of(region_model->node_keys, [&](const auto& entry) {
                return entry.second == *region->model_node;
            }))
            return fail<void>("model.tracked_region_target", "Tracked Model Node is not selected.");
        const auto ancestry = model_tracking_ancestry(catalog, *region->model_node);
        if (!ancestry || std::ranges::any_of(*ancestry, [&](auto index) {
                return catalog.blocked_tracking_nodes.contains(index);
            }))
            return fail<void>("model.tracked_region_target",
                              "Invalid tracked Model Node ancestry.");
        tracked.insert(ancestry->begin(), ancestry->end());
    }
    if (region_model && region_model->playback_catalog)
        for (const auto index : region_model->playback_catalog->socket_nodes) {
            const auto& catalog = *region_model->playback_catalog;
            const auto ancestry = model_tracking_ancestry(catalog, index);
            if (canvas || !ancestry || std::ranges::any_of(*ancestry, [&](auto ancestor) {
                    return catalog.blocked_tracking_nodes.contains(ancestor);
                }))
                return fail<void>("model.socket_target",
                                  "A Model Socket cannot follow a spring joint, its descendants or "
                                  "a Node outside the selected Model.");
            tracked.insert(ancestry->begin(), ancestry->end());
        }
    if (region_model && region_model->playback_catalog &&
        tracked != region_model->playback_catalog->gameplay_tracked_ancestors)
        return fail<void>("model.tracked_region_target",
                          "Tracked Model ancestry does not match regions and sockets.");
    const auto primitive_name = [](MeshPrimitive primitive) -> std::string_view {
        return primitive == MeshPrimitive::Plane ? "plane" : "box";
    };
    if (node.grid_mesh &&
        !registry::grid_mesh_eligible(counts, canvas, world,
                                      panel_mesh ? primitive_name(panel_mesh->primitive)
                                                 : std::string_view{}))
        return fail<void>("spatial.grid_mesh_ineligible",
                          "Grid mesh requires a Visual, a flattened group, or a World "
                          "plane: " +
                              node.id.text());
    if (layout_count &&
        (canvas || layout_count != 1 || mesh_count != 1 || !panel_mesh || panel_mesh->surface ||
         !registry::valid_layout_panel_pairing(
             primitive_name(panel_mesh->primitive), panel_mesh->material.has_value(),
             static_cast<unsigned>(regions.size()), rectangular_regions)))
        return fail<void>("spatial.invalid_layout_panel",
                          "LayoutSurface requires one plane Mesh and at most one rectangular "
                          "Input Region on the same World Stage Node");
    for (const auto& attachment : node.attachments) {
        const auto* region = std::get_if<InputRegion>(&attachment);
        if (!region || !region->has_highlight())
            continue;
        const auto owner = input_region_highlight_owner(*region, node.attachments);
        if (layout_count || !owner)
            return fail<void>(
                "spatial.invalid_region_highlight_owner",
                "A highlighted mask must align with one raster Visual or textured Plane");
        if (space)
            if (const auto* visual = std::get_if<Visual>(&node.attachments[*owner]);
                visual && !aligned_region_bounds(*region, visual->bounds, visual->source_uv,
                                                 *space == StageSpace::World3D))
                return fail<void>(
                    "spatial.invalid_region_highlight_owner",
                    "Highlight sub-envelope must use the owning Stage's UV orientation");
    }
    if (space == StageSpace::World3D && node.flatten)
        return fail<void>("spatial.cross_space_flatten", "Group flatten requires a Canvas Stage");
    return Result<void, Diagnostics>::success();
}

namespace {
const StageNode* find_node_at_path(const std::vector<StageNode>& roots, const StageNodePath& path)
{
    const auto* nodes = &roots;
    const StageNode* target = nullptr;
    for (const auto& id : path) {
        const auto node = std::ranges::find(*nodes, id, &StageNode::id);
        if (node == nodes->end())
            return static_cast<const StageNode*>(nullptr);
        target = &*node;
        nodes = &target->children;
    }
    return target;
}

// Two replace tracks that both start enabled would fight over one channel for good. Bound entries
// count with the default of their input, so an owner may still switch between variants.
Result<void, Diagnostics> validate_ambient_conflicts(const SpatialDefinitions& definitions,
                                                     const std::vector<StageNode>& roots,
                                                     std::span<const MotionTrack> inline_tracks,
                                                     const CompositionContract* contract,
                                                     const std::string& path)
{
    std::map<MotionChannel, std::string> writers;
    const auto bound = [&](const StageNode& node, const AmbientMotionEntry& entry,
                           std::string_view field) -> const CompositionValue* {
        const auto binding =
            node.bindings.find("motion." + entry.id.text() + "." + std::string(field));
        if (!contract || binding == node.bindings.end())
            return nullptr;
        const auto input = contract->inputs.find(binding->second.input);
        return input == contract->inputs.end() ? nullptr : &input->second.default_value;
    };
    Diagnostics errors;
    const auto visit = [&](const auto& self, const std::vector<StageNode>& nodes,
                           const StageNodePath& prefix, const std::string& nodes_path) -> void {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto& node = nodes[i];
            const auto node_path = nodes_path + "/" + std::to_string(i);
            auto address = prefix;
            address.push_back(node.id);
            for (std::size_t j = 0; j < node.motion.size(); ++j) {
                const auto& entry = node.motion[j];
                auto enabled = entry.enabled;
                auto ref = entry.track;
                if (const auto* value = bound(node, entry, "enabled"))
                    if (const auto* flag = std::get_if<bool>(value))
                        enabled = *flag;
                if (const auto* value = bound(node, entry, "track"))
                    if (const auto* id = std::get_if<MotionTrackId>(value))
                        ref = MotionTrackRef{MotionTrackRefKind::Record, *id};
                const auto* track = enabled && ref ? find_motion_track(definitions.motion_tracks,
                                                                       inline_tracks, *ref)
                                                   : nullptr;
                if (!track)
                    continue;
                const auto channels = motion_track_channels(*track);
                if (!channels)
                    continue;
                const auto entry_path = node_path + "/motion/" + std::to_string(j);
                for (auto channel : channels.value()) {
                    if (track->blend != MotionBlend::Replace &&
                        channel.property != MotionProperty::ModelClip)
                        continue;
                    if (ref->kind == MotionTrackRefKind::Record || channel.target.empty())
                        channel.target.insert(channel.target.begin(), address.begin(),
                                              address.end());
                    if (channel.model_node) {
                        const auto* target = find_node_at_path(roots, channel.target);
                        if (!target)
                            continue;
                        for (const auto& attachment : target->attachments)
                            if (const auto* model = std::get_if<Model>(&attachment))
                                if (const auto index = model->resolve_motion_channel(channel))
                                    channel.model_node = std::to_string(*index);
                    }
                    const auto [writer, inserted] = writers.try_emplace(channel, entry_path);
                    if (inserted || writer->second == entry_path)
                        continue;
                    errors.push_back({.code = "motion.ambient_conflict",
                                      .message = "Ambient Motion Entry '" + entry.id.text() +
                                                 "' replaces a channel that " + writer->second +
                                                 " also replaces. Only one may start enabled.",
                                      .json_pointer = entry_path});
                    break;
                }
            }
            self(self, node.children, address, node_path + "/children");
        }
    };
    visit(visit, roots, {}, path + "/nodes");
    return errors.empty() ? Result<void, Diagnostics>::success()
                          : Result<void, Diagnostics>::failure(std::move(errors));
}

// Channels that an ambient replace track always covers, with the entry that plays it.
std::map<MotionChannel, std::string>
ambient_replace_writers(const SpatialDefinitions& definitions, const std::vector<StageNode>& roots,
                        std::span<const MotionTrack> inline_tracks)
{
    std::map<MotionChannel, std::string> writers;
    const auto visit = [&](const auto& self, const std::vector<StageNode>& nodes,
                           const StageNodePath& prefix) -> void {
        for (const auto& node : nodes) {
            auto address = prefix;
            address.push_back(node.id);
            for (const auto& entry : node.motion) {
                // A bound entry can be switched off or changed, so it hides nothing for good.
                const auto field = "motion." + entry.id.text() + ".";
                if (!entry.enabled || !entry.track || node.bindings.contains(field + "enabled") ||
                    node.bindings.contains(field + "track"))
                    continue;
                const auto* track =
                    find_motion_track(definitions.motion_tracks, inline_tracks, *entry.track);
                if (!track || track->blend != MotionBlend::Replace)
                    continue;
                const auto channels = motion_track_channels(*track);
                if (!channels)
                    continue;
                for (auto channel : channels.value()) {
                    if (entry.track->kind == MotionTrackRefKind::Record || channel.target.empty())
                        channel.target.insert(channel.target.begin(), address.begin(),
                                              address.end());
                    writers.try_emplace(std::move(channel), entry.id.text());
                }
            }
            self(self, node.children, address);
        }
    };
    visit(visit, roots, {});
    return writers;
}
} // namespace

Diagnostics eased_change_diagnostics(const SpatialDefinitions& definitions,
                                     std::span<const compiled::SceneDefinition> scenes,
                                     std::span<const compiled::DialogueDefinition> dialogues)
{
    Diagnostics warnings;
    const auto check = [&](const std::string& pointer, const compiled::SceneDefinition* scene,
                           compiled::ScenePresentationOwner owner,
                           const compiled::StageMotionInstructionTarget& target,
                           const std::vector<std::pair<MotionChannel, std::string>>& channels) {
        std::set<StageId> stages;
        const auto collect = [&](const RoomId& room) {
            const auto mounts = definitions.room_mounts.find(room);
            if (mounts == definitions.room_mounts.end())
                return;
            for (const auto& mount : mounts->second)
                if (mount.slot == target.slot)
                    stages.insert(mount.stage);
        };
        if (owner == compiled::ScenePresentationOwner::Invocation) {
            const auto* staged =
                scene ? std::get_if<compiled::StagedRoomSceneStage>(&scene->stage) : nullptr;
            if (staged)
                collect(staged->room);
        } else if (owner == compiled::ScenePresentationOwner::RuntimeSession) {
            for (const auto& mount : definitions.session_stages)
                if (mount.slot == target.slot)
                    stages.insert(mount.stage);
        } else
            for (const auto& [room, _] : definitions.room_mounts)
                collect(room);
        std::map<std::string, std::string> covered;
        for (const auto& stage_id : stages) {
            const auto stage = definitions.stages.find(stage_id);
            if (stage == definitions.stages.end())
                continue;
            const auto writers = ambient_replace_writers(definitions, stage->second.nodes,
                                                         stage->second.motion_tracks);
            for (const auto& [channel, name] : channels)
                if (const auto writer = writers.find(channel); writer != writers.end())
                    covered.try_emplace(name, writer->second);
        }
        std::string node;
        for (const auto& part : target.address.terminal)
            node += (node.empty() ? "" : "/") + part.text();
        for (const auto& [name, entry] : covered)
            warnings.push_back(
                {.code = "motion.ease_returns_to_ambient",
                 .message = "Ambient Motion Entry '" + entry + "' replaces " + name + " of Node '" +
                            node + "', so the picture returns to its track when the easing ends.",
                 .severity = ErrorSeverity::Warning,
                 .json_pointer = pointer});
    };
    const auto check_transform = [&](const std::string& pointer,
                                     const compiled::SceneDefinition* scene,
                                     const compiled::StageTransformCommand& command) {
        if (command.duration_ms == 0)
            return;
        std::vector<std::pair<MotionChannel, std::string>> channels;
        for (const auto& [channel, property, name] :
             {std::tuple{StageNodeChannel::Position, MotionProperty::Position, "position"},
              std::tuple{StageNodeChannel::Rotation, MotionProperty::Rotation, "rotation"},
              std::tuple{StageNodeChannel::Scale, MotionProperty::Scale, "scale"}})
            if (command.change.sets(channel))
                channels.push_back({{command.target.address.terminal, property, {}},
                                    "channel '" + std::string(name) + "'"});
        check(pointer, scene, command.owner, command.target, channels);
    };
    for (const auto& scene : scenes) {
        const auto pointer = [&](const SceneStepId& id) {
            return "/scenes/" + scene.identity.id.text() + "/program/" + id.text();
        };
        for (const auto& instruction : scene.program.instructions) {
            if (const auto* cue =
                    std::get_if<compiled::SetCompositionInputsInstruction>(&instruction);
                cue && cue->duration_ms != 0) {
                std::vector<std::pair<MotionChannel, std::string>> channels;
                for (const auto& [name, _] : cue->set)
                    channels.push_back(
                        {{cue->target.address.terminal, MotionProperty::CompositionInput, name},
                         "input '" + name + "'"});
                check(pointer(cue->id), &scene, cue->owner, cue->target, channels);
            } else if (const auto* change =
                           std::get_if<compiled::SetStageTransformInstruction>(&instruction)) {
                check_transform(pointer(change->id), &scene, change->command);
            }
        }
    }
    for (const auto& dialogue : dialogues)
        for (const auto& block : dialogue.program.blocks)
            if (const auto* sequence = std::get_if<compiled::DialogueSequenceBlock>(&block))
                for (const auto& segment : sequence->segments)
                    if (const auto* line = std::get_if<compiled::DialogueLineSegment>(&segment))
                        for (const auto& cue : line->cues)
                            if (const auto* change =
                                    std::get_if<compiled::DialogueStageTransformCue>(&cue))
                                check_transform("/dialogues/" + dialogue.identity.id.text() +
                                                    "/cues/" + change->id.text(),
                                                nullptr, change->command);
    return warnings;
}

Diagnostics hidden_binding_diagnostics(const SpatialDefinitions& definitions)
{
    Diagnostics warnings;
    for (const auto& [id, composition] : definitions.compositions) {
        const auto writers =
            ambient_replace_writers(definitions, composition.nodes, composition.motion_tracks);
        std::vector<std::pair<MotionChannel, std::string>> bindings;
        const auto visit = [&](const auto& self, const std::vector<StageNode>& nodes,
                               const StageNodePath& prefix, const std::string& path) -> void {
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                const auto& node = nodes[i];
                const auto node_path = path + "/" + std::to_string(i);
                auto address = prefix;
                address.push_back(node.id);
                for (const auto& [target, binding] : node.bindings)
                    if (auto channel = binding_motion_channel(target)) {
                        channel->target = address;
                        bindings.emplace_back(
                            std::move(*channel),
                            composition_pointer_child(node_path + "/bindings", target));
                    }
                self(self, node.children, address, node_path + "/children");
            }
        };
        visit(visit, composition.nodes, {},
              record_path(definitions.compositions, id, "compositions") + "/nodes");
        for (const auto& [channel, path] : bindings)
            if (const auto writer = writers.find(channel); writer != writers.end())
                warnings.push_back(
                    {.code = "motion.binding_hidden",
                     .message = "Ambient Motion Entry '" + writer->second +
                                "' always replaces this value, so the binding has no effect.",
                     .severity = ErrorSeverity::Warning,
                     .json_pointer = path});
    }
    return warnings;
}

Result<void, Diagnostics> validate_stage_ambient_motion(const SpatialDefinitions& definitions,
                                                        const Stage& stage)
{
    return validate_ambient_conflicts(definitions, stage.nodes, stage.motion_tracks, nullptr,
                                      record_path(definitions.stages, stage.id, "stages"));
}

Result<void, Diagnostics> validate_stage_definition(const SpatialDefinitions& definitions,
                                                    const Stage& stage)
{
    if (auto conflicts = validate_stage_ambient_motion(definitions, stage); !conflicts)
        return conflicts;
    if (!std::isfinite(stage.spring_wind.x) || !std::isfinite(stage.spring_wind.y) ||
        !std::isfinite(stage.spring_wind.z) ||
        (stage.space == StageSpace::Canvas2D && stage.spring_wind != Vec3{}))
        return fail<void>("spatial.invalid_spring_wind",
                          "Spring wind requires a finite World3D vector");
    const auto owns = [&](const StageNodePath& path) {
        const auto* nodes = &stage.nodes;
        for (const auto& id : path) {
            const auto found = std::ranges::find(*nodes, id, &StageNode::id);
            if (found == nodes->end())
                return false;
            nodes = &found->children;
        }
        return !path.empty();
    };
    // Unlike a slot, a listener may be the Node that hosts a Composition.
    if (stage.audio_listener && (!stage.audio_listener->composition_instances.empty() ||
                                 !owns(stage.audio_listener->terminal)))
        return fail<void>("spatial.invalid_audio_listener",
                          "Audio Listener requires a Node owned by this Stage");
    auto expanded = StageExpansion(definitions, stage.space).expand(stage);
    if (!expanded)
        return Result<void, Diagnostics>::failure(std::move(expanded.error()));
    const auto& nodes = expanded.value();
    if (stage.space == StageSpace::World3D)
        for (const auto& node : nodes) {
            if (!defines_containment(node.effective().attachments))
                continue;
            for (const auto* at = &node; at;
                 at = at->parent_index ? &nodes[*at->parent_index] : nullptr)
                if (has_pitch_or_roll(at->effective().transform.rotation))
                    return fail<void>("spatial.tilted_containment",
                                      "A containment Collider must stay upright. Remove pitch and "
                                      "roll from this Node and its parents: " +
                                          address_text(node.address));
        }
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> validate_composition_definition(const SpatialDefinitions& definitions,
                                                          const Composition& composition,
                                                          const CompositionAssetKinds* assets,
                                                          const CompositionInputs& overrides)
{
    if (auto conflicts = validate_ambient_conflicts(
            definitions, composition.nodes, composition.motion_tracks, &composition.contract,
            record_path(definitions.compositions, composition.id, "compositions"));
        !conflicts)
        return conflicts;
    return StageExpansion(definitions, std::nullopt, assets)
        .validate_composition(composition, overrides);
}

Result<void, Diagnostics> visit_effective_stage_nodes(const SpatialDefinitions& definitions,
                                                      const Stage& stage,
                                                      const EffectiveStageNodeVisitor& visitor,
                                                      const CompositionAssetKinds* assets)
{
    auto expanded = StageExpansion(definitions, stage.space, assets).expand(stage);
    if (!expanded)
        return Result<void, Diagnostics>::failure(std::move(expanded.error()));
    for (const auto& node : expanded.value())
        visitor(node.effective(), node.mount_inputs);
    return Result<void, Diagnostics>::success();
}

CanvasRasterFit fit_canvas_raster(Size viewport, Size texture, compiled::BackgroundFit fit) noexcept
{
    CanvasRasterFit result{{0, 0, viewport.width, viewport.height}, {0, 0, 1, 1}};
    if (texture.width <= 0 || texture.height <= 0 || viewport.width <= 0 || viewport.height <= 0 ||
        fit == compiled::BackgroundFit::Stretch)
        return result;
    const float texture_aspect = texture.width / texture.height;
    const float viewport_aspect = viewport.width / viewport.height;
    if (fit == compiled::BackgroundFit::Cover) {
        if (texture_aspect > viewport_aspect) {
            result.source_uv.width = viewport_aspect / texture_aspect;
            result.source_uv.x = (1 - result.source_uv.width) * 0.5f;
        } else if (texture_aspect < viewport_aspect) {
            result.source_uv.height = texture_aspect / viewport_aspect;
            result.source_uv.y = (1 - result.source_uv.height) * 0.5f;
        }
        return result;
    }
    const float scale =
        fit == compiled::BackgroundFit::Contain
            ? std::min(viewport.width / texture.width, viewport.height / texture.height)
            : 1;
    result.bounds.width = texture.width * scale;
    result.bounds.height = texture.height * scale;
    result.bounds.x = (viewport.width - result.bounds.width) * 0.5f;
    result.bounds.y = (viewport.height - result.bounds.height) * 0.5f;
    return result;
}

compiled::CameraView resolve_canvas_camera_view(const compiled::WorldPresentationSpace& space,
                                                compiled::CameraView view) noexcept
{
    if (space.edge_policy != compiled::WorldPresentationEdgePolicy::Contain)
        return view;
    const auto bounds =
        space.bounds.value_or(compiled::WorldPresentationRect{0, 0, space.size.x, space.size.y});
    constexpr double degrees_to_radians = 0.017453292519943295769;
    const auto radians = view.rotation_degrees * degrees_to_radians;
    const auto cosine = std::abs(std::cos(radians));
    const auto sine = std::abs(std::sin(radians));
    const auto half_width = (cosine * space.size.x + sine * space.size.y) / (2 * view.zoom);
    const auto half_height = (sine * space.size.x + cosine * space.size.y) / (2 * view.zoom);
    const auto clamp_axis = [](double center, double start, double extent, double half_extent) {
        return half_extent * 2 >= extent
                   ? start + extent * 0.5
                   : std::clamp(center, start + half_extent, start + extent - half_extent);
    };
    view.center.x = clamp_axis(view.center.x, bounds.x, bounds.width, half_width);
    view.center.y = clamp_axis(view.center.y, bounds.y, bounds.height, half_height);
    return view;
}

Result<std::vector<std::size_t>, Diagnostics> stage_draw_order(StageSpace space,
                                                               std::span<const StageDrawItem> items)
{
    std::vector<std::size_t> result(items.size());
    std::iota(result.begin(), result.end(), 0);
    if (space == StageSpace::Canvas2D) {
        std::stable_sort(result.begin(), result.end(), [&](auto a, auto b) {
            return std::pair{items[a].canvas.plane, items[a].canvas.painter_order} <
                   std::pair{items[b].canvas.plane, items[b].canvas.painter_order};
        });
    } else {
        for (const auto& item : items)
            if (!std::isfinite(item.camera_depth))
                return fail<std::vector<std::size_t>>("spatial.invalid_depth",
                                                      "Invalid 3D draw depth");
        const auto blended = [](const StageDrawItem& item) {
            return item.transparent || item.billboard != Billboard::None;
        };
        std::stable_sort(result.begin(), result.end(), [&](auto a, auto b) {
            const auto& x = items[a];
            const auto& y = items[b];
            if (blended(x) != blended(y))
                return !blended(x);
            return blended(x) && x.camera_depth > y.camera_depth;
        });
    }
    return Result<std::vector<std::size_t>, Diagnostics>::success(std::move(result));
}

std::optional<std::size_t> pick_stage_output(const StageSnapshot& snapshot, Vec2 pointer,
                                             LayoutInputMode screen_ui, bool screen_consumed)
{
    if (screen_ui == LayoutInputMode::BlockGameplay || screen_ui == LayoutInputMode::Modal ||
        (screen_ui == LayoutInputMode::Normal && screen_consumed))
        return std::nullopt;
    for (std::size_t i = snapshot.outputs.size(); i > 0; --i) {
        const auto* viewport = std::get_if<ViewportOutput>(&snapshot.outputs[i - 1].target);
        if (viewport && viewport->visible && viewport->admits_input && valid_output(*viewport) &&
            viewport->bounds.contains(pointer))
            return i - 1;
    }
    return std::nullopt;
}

Result<void, Diagnostics>
StageOccurrences::recompose(const SpatialDefinitions& definitions,
                            const std::vector<StageMount>& mounts,
                            const std::map<StageMountKey, Stage>& resolved)
{
    auto candidate = prepare(definitions, mounts, resolved);
    if (!candidate)
        return Result<void, Diagnostics>::failure(std::move(candidate.error()));
    *this = std::move(candidate).value();
    return Result<void, Diagnostics>::success();
}

const StageNode* find_stage_slot(const Stage& stage, const StageNodePath& path)
{
    const auto* nodes = &stage.nodes;
    const StageNode* result = nullptr;
    for (const auto& id : path) {
        const auto found = std::ranges::find(*nodes, id, &StageNode::id);
        if (found == nodes->end() || found->composition)
            return nullptr;
        result = &*found;
        nodes = &result->children;
    }
    return result;
}

Result<StageMount, Diagnostics> lower_inline_room_stage(SpatialDefinitions& spatial,
                                                        const CurrentRoomPresentationOwner& owner,
                                                        const StageMountSlotId& local, Stage stage)
{
    auto identity = StageId::create_inline_stage(owner.room.text(), local.text());
    if (!identity)
        return Result<StageMount, Diagnostics>::failure(identity.error());
    const auto id = identity.value();
    const auto mounts = spatial.room_mounts.find(owner.room);
    if (spatial.stages.contains(id) ||
        (mounts != spatial.room_mounts.end() &&
         std::ranges::find(mounts->second, local, &RoomStageMount::slot) != mounts->second.end()))
        return Result<StageMount, Diagnostics>::failure(
            {Diagnostic{.code = "spatial.duplicate_inline_stage",
                        .message = "Duplicate inline Stage or Room mount slot"}});
    stage.id = id;
    stage.continuity = StageContinuity::RoomLocal;
    if (auto valid = validate_stage_definition(spatial, stage); !valid)
        return Result<StageMount, Diagnostics>::failure(std::move(valid.error()));
    spatial.stages.emplace(id, std::move(stage));
    spatial.room_mounts[owner.room].push_back(RoomStageMount{local, id});
    return Result<StageMount, Diagnostics>::success(StageMount{{owner, local}, id});
}

const Stage* resolve_focused_stage_identity(const SpatialDefinitions& spatial,
                                            std::string_view identity)
{
    if (!identity.starts_with("room:")) {
        const auto id = StageId::create(std::string(identity));
        if (!id)
            return nullptr;
        const auto stage = spatial.stages.find(id.value());
        return stage == spatial.stages.end() ? nullptr : &stage->second;
    }
    identity.remove_prefix(5);
    const auto delimiter = identity.find(':');
    if (delimiter == std::string_view::npos)
        return nullptr;
    const auto room = RoomId::create(std::string(identity.substr(0, delimiter)));
    const auto local = StageMountSlotId::create(std::string(identity.substr(delimiter + 1)));
    if (!room || !local)
        return nullptr;
    const auto id = StageId::create_inline_stage(room.value().text(), local.value().text());
    if (!id)
        return nullptr;
    const auto mounts = spatial.room_mounts.find(room.value());
    if (mounts == spatial.room_mounts.end() ||
        std::ranges::none_of(mounts->second, [&](const RoomStageMount& mount) {
            return mount.slot == local.value() && mount.stage == id.value();
        }))
        return nullptr;
    const auto stage = spatial.stages.find(id.value());
    return stage == spatial.stages.end() || stage->second.continuity != StageContinuity::RoomLocal
               ? nullptr
               : &stage->second;
}

const RoomStageMount* find_continuous_room_mount(const SpatialDefinitions& spatial,
                                                 const RoomId& room, const StageId& stage)
{
    const auto definition = spatial.stages.find(stage);
    const auto mounts = spatial.room_mounts.find(room);
    if (definition == spatial.stages.end() ||
        definition->second.continuity != StageContinuity::Continuous ||
        mounts == spatial.room_mounts.end())
        return nullptr;
    const auto mount = std::ranges::find(mounts->second, stage, &RoomStageMount::stage);
    return mount == mounts->second.end() ? nullptr : &*mount;
}

StageMountKey normalize_room_stage_mount(const SpatialDefinitions& spatial,
                                         const PresentationOwner& owner,
                                         const StageMountSlotId& slot)
{
    const auto* current = std::get_if<CurrentRoomPresentationOwner>(&owner);
    const auto* durable = std::get_if<RoomPresentationOwner>(&owner);
    if (current || durable) {
        const auto& room = current ? current->room : durable->room;
        const auto mounts = spatial.room_mounts.find(room);
        if (mounts != spatial.room_mounts.end()) {
            const auto mount = std::ranges::find(mounts->second, slot, &RoomStageMount::slot);
            if (mount != mounts->second.end() &&
                find_continuous_room_mount(spatial, room, mount->stage))
                return continuous_stage_mount_key(mount->stage);
        }
    }
    return {owner, slot};
}

const std::vector<RoomStageMount>*
room_configuration_mounts(const SpatialDefinitions& spatial, const RoomId& room,
                          const compiled::RoomDefinition* configuration)
{
    if (configuration && configuration->spatial_configuration)
        return &configuration->spatial_configuration->mounts;
    const auto found = spatial.room_mounts.find(room);
    return found == spatial.room_mounts.end() ? nullptr : &found->second;
}

const RoomStageMount* find_configured_continuous_mount(const SpatialDefinitions& spatial,
                                                       const std::vector<RoomStageMount>* mounts,
                                                       const StageId& stage)
{
    if (!mounts)
        return nullptr;
    const auto definition = spatial.stages.find(stage);
    if (definition == spatial.stages.end() ||
        definition->second.continuity != StageContinuity::Continuous)
        return nullptr;
    const auto mount = std::ranges::find(*mounts, stage, &RoomStageMount::stage);
    return mount == mounts->end() ? nullptr : &*mount;
}

const std::vector<DropSurfaceClaim>*
room_configuration_drop_surfaces(const SpatialDefinitions& spatial, const RoomId& room,
                                 const compiled::RoomDefinition* configuration)
{
    if (configuration && configuration->spatial_configuration)
        return &configuration->spatial_configuration->drop_surfaces;
    const auto found = spatial.room_drop_surfaces.find(room);
    return found == spatial.room_drop_surfaces.end() ? nullptr : &found->second;
}

StageMountKey normalize_configured_room_mount(const SpatialDefinitions& spatial,
                                              const PresentationOwner& owner,
                                              const RoomStageMount& mount)
{
    const auto stage = spatial.stages.find(mount.stage);
    if ((std::holds_alternative<CurrentRoomPresentationOwner>(owner) ||
         std::holds_alternative<RoomPresentationOwner>(owner)) &&
        stage != spatial.stages.end() && stage->second.continuity == StageContinuity::Continuous)
        return continuous_stage_mount_key(mount.stage);
    return {owner, mount.slot};
}

const StageNode* find_room_stage_node(const SpatialDefinitions& spatial, const RoomId& room,
                                      const StageMountSlotId& slot, const StageNodeAddress& address)
{
    if (!valid_stage_node_address(address))
        return nullptr;
    const auto room_mounts = spatial.room_mounts.find(room);
    if (room_mounts == spatial.room_mounts.end())
        return nullptr;
    const auto mount = std::ranges::find(room_mounts->second, slot, &RoomStageMount::slot);
    if (mount == room_mounts->second.end())
        return nullptr;
    return find_mounted_stage_node(spatial, *mount, address);
}

ScopedActorKey stage_cast_actor_key(const StageId& stage, const StageCastEntryId& cast)
{
    const auto& id = stage.text();
    std::string encoded;
    if (id.find(':') != std::string::npos) {
        constexpr std::string_view digits = "0123456789abcdef";
        for (const unsigned char byte : id) {
            encoded.push_back(digits[byte >> 4]);
            encoded.push_back(digits[byte & 15]);
        }
    }
    const std::array<std::string_view, 2> components{
        encoded.empty() ? std::string_view(id) : std::string_view(encoded), cast.text()};
    return {StrongId<ScopedActorInstanceTag>::create(
                stage_qualified_node_id(encoded.empty() ? "stage-cast" : "stage-cast-qualified",
                                        components)
                    .text())
                .value()};
}

StageNodeAddress stage_cast_model_address(const StageId& stage, const StageCastEntryId& cast,
                                          const StageNodePath& anchor)
{
    auto path = anchor;
    path.push_back(stage_actor_address(stage_cast_actor_key(stage, cast)).terminal.front());
    return {{}, std::move(path)};
}

StageNodeAddress stage_cast_model_address(const StageId& stage, const StageCastEntry& cast)
{
    return stage_cast_model_address(stage, cast.id, cast.node);
}

std::optional<std::uint32_t> resolve_model_socket_node(const Model& model,
                                                       const ModelSocket& socket)
{
    if (!model.playback_catalog)
        return std::nullopt;
    const auto& keys =
        socket.target == ModelSocket::Target::Binding ? model.node_keys : model.humanoid_bone_keys;
    const auto found = keys.find(socket.key);
    if (found == keys.end())
        return std::nullopt;
    const auto ancestry = model_tracking_ancestry(*model.playback_catalog, found->second);
    if (!ancestry || std::ranges::any_of(*ancestry, [&](auto index) {
            return model.playback_catalog->blocked_tracking_nodes.contains(index);
        }))
        return std::nullopt;
    return found->second;
}

const StageCastEntry* find_stage_cast_model_target(const SpatialDefinitions& spatial,
                                                   const StageId& stage_id,
                                                   const StageNodeAddress& address)
{
    const auto stage = spatial.stages.find(stage_id);
    if (stage == spatial.stages.end() || !address.composition_instances.empty())
        return nullptr;
    const StageCastEntry* result = nullptr;
    for (const auto& cast : stage->second.cast) {
        if (stage_cast_model_address(stage_id, cast) == address)
            return &cast;
        if (cast.node == address.terminal) {
            if (result)
                return nullptr;
            result = &cast;
        }
    }
    return result;
}

std::optional<Model> select_stage_cast_model(const CompiledProject& project,
                                             const compiled::CharacterDefinition& character,
                                             const StageCastEntry& cast)
{
    const auto profile = std::ranges::find(character.profiles,
                                           cast.profile_id.value_or(character.defaults.profile_id),
                                           &compiled::CharacterPresentationProfile::id);
    if (profile == character.profiles.end() || !profile->model)
        return std::nullopt;
    const auto& header = *profile->model;
    const auto* asset = project.find_asset(header.asset);
    if (!asset || !asset->model_spawn)
        return std::nullopt;
    auto selected = select_spawn_model(*asset->model_spawn,
                                       header.scene ? std::optional<std::string_view>{*header.scene}
                                                    : std::nullopt,
                                       header.roots, {}, {}, {});
    if (!selected || !selected.value_if()->playback_catalog)
        return std::nullopt;
    auto model = std::move(selected).value();
    model.character.emplace(
        CharacterModelPresentation{.character = character.identity.id,
                                   .profile = profile->id,
                                   .expression_smoothing = header.expression_smoothing});
    if (!apply_character_model_humanoid_profile(model, header))
        return std::nullopt;
    return model;
}

DiagnosticResult<void>
apply_character_model_humanoid_profile(Model& model, const compiled::CharacterModelProfile& profile)
{
    using R = DiagnosticResult<void>;
    const auto invalid = [](const char* message) {
        return R::failure({"character.model.humanoid", message});
    };
    if (!model.playback_catalog)
        return invalid("Character humanoid configuration requires a Model catalog.");
    const auto catalog = model.effective_playback_catalog();
    model.gaze = profile.gaze;
    model.ik.clear();
    model.spring_wind = profile.spring_wind;
    if (profile.gaze_binding) {
        const auto& binding = *profile.gaze_binding;
        const auto head = model.resolve_writable_node(binding.head);
        const auto neck = binding.neck ? model.resolve_writable_node(*binding.neck) : std::nullopt;
        const auto chest =
            binding.chest ? model.resolve_writable_node(*binding.chest) : std::nullopt;
        const auto ancestor = [&](std::uint32_t parent, std::uint32_t child) {
            const auto ancestry = model_tracking_ancestry(catalog, child);
            return parent != child && ancestry && ancestry->contains(parent);
        };
        if (!head || (binding.neck && (!neck || !ancestor(*neck, *head))) ||
            (binding.chest && (!chest || !ancestor(*chest, neck.value_or(*head)))))
            return invalid("Character gaze nodes must be writable and form an ancestral chain.");
        model.gaze_binding = ModelGazeBinding{*head, neck, chest};
    }
    if (model.gaze && !std::holds_alternative<ModelGazeNone>(model.gaze->target) &&
        !model.gaze_binding && !catalog.vrm_expression_keys)
        return invalid("Character gaze requires an explicit or VRM binding.");
    for (const auto& mapping : profile.ik) {
        auto intent = mapping.intent;
        if (mapping.nodes) {
            const auto start = model.resolve_writable_node((*mapping.nodes)[0]);
            const auto mid = model.resolve_writable_node((*mapping.nodes)[1]);
            const auto end = model.resolve_writable_node((*mapping.nodes)[2]);
            if (!start || !mid || !end)
                return invalid("Character IK nodes must be writable in the selected Model.");
            intent.chain.binding = ModelIkNodes{*start, *mid, *end};
        }
        model.ik.push_back(std::move(intent));
    }
    ModelPlayback probe;
    if ((model.gaze && std::holds_alternative<ModelGazePointer>(model.gaze->target)) ||
        !probe.set_gaze(model.gaze) || !probe.set_ik(model.ik))
        return invalid("Invalid Character gaze or IK intent.");
    if (auto checked = probe.validate(catalog); !checked)
        return checked;
    if (model.spring_wind &&
        (!std::isfinite(model.spring_wind->x) || !std::isfinite(model.spring_wind->y) ||
         !std::isfinite(model.spring_wind->z)))
        return invalid("Invalid Character spring wind.");
    return R::success();
}

const StageNode* find_mounted_stage_node(const SpatialDefinitions& spatial,
                                         const RoomStageMount& mount,
                                         const StageNodeAddress& address)
{
    if (!valid_stage_node_address(address))
        return nullptr;
    const auto stage = spatial.stages.find(mount.stage);
    if (stage == spatial.stages.end())
        return nullptr;
    const auto* nodes = &stage->second.nodes;
    for (const auto& path : address.composition_instances) {
        const auto* instance = find_node_at_path(*nodes, path);
        if (!instance || !instance->composition)
            return nullptr;
        const auto composition = spatial.compositions.find(*instance->composition);
        if (composition == spatial.compositions.end())
            return nullptr;
        nodes = &composition->second.nodes;
    }
    return find_node_at_path(*nodes, address.terminal);
}

const StageNode* find_composition_mount(const SpatialDefinitions& spatial, const RoomId& room,
                                        const StageMountSlotId& slot,
                                        const StageNodeAddress& address)
{
    const auto* target = find_room_stage_node(spatial, room, slot, address);
    return target && target->composition ? target : nullptr;
}

bool StageOccurrences::bind_region_target(const StageNodeKey& key, const InputRegionId& region,
                                          std::optional<compiled::ResolvedHotspotTarget> target,
                                          bool admits_input)
{
    const auto occurrence = m_keys.find(key);
    if (occurrence == m_keys.end())
        return false;
    const auto index = m_indices.find(occurrence->second);
    if (index == m_indices.end())
        return false;
    auto& node = m_snapshot.stages[index->second.first].nodes[index->second.second];
    for (auto& attachment : node.attachments) {
        auto* input = std::get_if<InputRegion>(&attachment);
        if (!input || input->id != region)
            continue;
        if (input->signal)
            return false;
        input->target = std::move(target);
        input->admits_input = admits_input && input->target.has_value();
        return true;
    }
    return false;
}

std::string_view stage_output_name(const StageOutput& output) noexcept
{
    if (const auto* surface = std::get_if<SurfaceOutput>(&output.target))
        return surface->surface.text();
    return output.id ? std::string_view(output.id->text()) : std::string_view{};
}

std::optional<ResolvedStageOutput>
resolve_stage_output(std::span<const StageOutput> outputs,
                     const std::optional<StageOutputId>& selector)
{
    bool primary = true;
    for (std::size_t index = 0; index < outputs.size(); ++index) {
        const auto& output = outputs[index];
        const bool primary_viewport =
            primary && std::holds_alternative<ViewportOutput>(output.target);
        if (primary_viewport)
            primary = false;
        if (selector ? stage_output_name(output) == selector->text() : primary_viewport)
            return ResolvedStageOutput{{primary_viewport ? std::nullopt : selector}, index};
    }
    return std::nullopt;
}

std::vector<ResolvedStageOutput> stage_output_keys(std::span<const StageOutput> outputs)
{
    std::vector<ResolvedStageOutput> result;
    const auto primary = resolve_stage_output(outputs, std::nullopt);
    for (std::size_t index = 0; index < outputs.size(); ++index) {
        if (primary && primary->index == index)
            result.push_back(*primary);
        else if (const auto name = stage_output_name(outputs[index]); !name.empty())
            if (auto id = StageOutputId::create(std::string(name)))
                result.push_back({{std::move(id).value()}, index});
    }
    return result;
}

const StageNodeAddress* primary_stage_camera(const SpatialDefinitions& spatial,
                                             const StageId& stage)
{
    const auto definition = spatial.stages.find(stage);
    if (definition == spatial.stages.end())
        return nullptr;
    const auto& outputs = definition->second.outputs;
    const auto output = resolve_stage_output(outputs, std::nullopt);
    return output ? &outputs[output->index].camera : nullptr;
}

bool valid_public_stage_camera(const SpatialDefinitions& spatial, const RoomStageMount& mount,
                               const StageNodeAddress& camera)
{
    const auto* node = camera.composition_instances.empty()
                           ? find_mounted_stage_node(spatial, mount, camera)
                           : nullptr;
    return node && std::ranges::any_of(node->attachments, [](const auto& attachment) {
               return std::holds_alternative<Camera>(attachment);
           });
}

bool valid_inherited_stage_camera(const SpatialDefinitions& spatial, const StageId& stage,
                                  const StageNodeAddress& camera)
{
    if (!primary_stage_camera(spatial, stage))
        return false;
    const auto key = continuous_stage_mount_key(stage);
    const auto* node = find_mounted_stage_node(spatial, {key.slot, stage}, camera);
    return node && std::ranges::any_of(node->attachments, [](const auto& attachment) {
               return std::holds_alternative<Camera>(attachment);
           });
}

bool stage_has_surface_output(const Stage& stage, const RenderSurfaceId& surface) noexcept
{
    return std::ranges::any_of(stage.outputs, [&](const StageOutput& output) {
        const auto* target = std::get_if<SurfaceOutput>(&output.target);
        return target && target->surface == surface;
    });
}

bool valid_continuous_stage_surface(const SpatialDefinitions& spatial, const StageMountKey& mount,
                                    const RenderSurfaceId& surface)
{
    if (normalize_room_stage_mount(spatial, mount.owner, mount.slot) != mount)
        return false;
    const auto* owner = std::get_if<ContinuousStagePresentationOwner>(&mount.owner);
    if (!owner)
        return true;
    const auto stage = spatial.stages.find(owner->stage);
    return mount == continuous_stage_mount_key(owner->stage) && stage != spatial.stages.end() &&
           stage->second.continuity == StageContinuity::Continuous &&
           stage_has_surface_output(stage->second, surface);
}

bool valid_continuous_stage_node(const SpatialDefinitions& spatial, const StageNodeKey& key)
{
    if (normalize_room_stage_mount(spatial, key.mount.owner, key.mount.slot) != key.mount)
        return false;
    const auto* owner = std::get_if<ContinuousStagePresentationOwner>(&key.mount.owner);
    if (!owner)
        return true;
    const auto stage = spatial.stages.find(owner->stage);
    if (key.mount != continuous_stage_mount_key(owner->stage) || stage == spatial.stages.end() ||
        stage->second.continuity != StageContinuity::Continuous ||
        !valid_stage_node_address(key.address))
        return false;
    const auto find_path = [](const std::vector<StageNode>& roots, const StageNodePath& path) {
        const auto* nodes = &roots;
        const StageNode* target = nullptr;
        for (const auto& id : path) {
            const auto node = std::ranges::find(*nodes, id, &StageNode::id);
            if (node == nodes->end())
                return static_cast<const StageNode*>(nullptr);
            target = &*node;
            nodes = &target->children;
        }
        return target;
    };
    const auto* nodes = &stage->second.nodes;
    for (const auto& path : key.address.composition_instances) {
        const auto* instance = find_path(*nodes, path);
        if (!instance || !instance->composition)
            return false;
        const auto composition = spatial.compositions.find(*instance->composition);
        if (composition == spatial.compositions.end())
            return false;
        nodes = &composition->second.nodes;
    }
    if (find_path(*nodes, key.address.terminal) != nullptr)
        return true;
    const auto* cast = find_stage_cast_model_target(spatial, owner->stage, key.address);
    return cast && stage_cast_model_address(owner->stage, *cast) == key.address;
}

Result<void, Diagnostics> validate_stage_transform_change(const StageTransformChange& change,
                                                          std::optional<StageSpace> space)
{
    if (std::ranges::none_of(stage_node_channels,
                             [&](const auto channel) { return change.names(channel); }))
        return fail<void>("spatial.empty_transform_change",
                          "Set, clear or reset at least one transform channel.");
    for (const auto channel : change.clear) {
        if (change.sets(channel))
            return fail<void>("spatial.conflicting_transform_change",
                              "One transform channel cannot be both set and cleared.");
    }
    if (change.rotation_deg && space == StageSpace::Canvas2D &&
        (change.rotation_deg->x != 0 || change.rotation_deg->y != 0))
        return fail<void>("spatial.invalid_canvas_rotation",
                          "A Canvas Node rotates around Z only. Use [0, 0, z].");
    if (change.look_at) {
        const auto& aim = *change.look_at;
        const auto finite_vector = [](const Vec3& v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        if (space == StageSpace::Canvas2D)
            return fail<void>("spatial.look_at_requires_world",
                              "lookAt works on a World3D Stage only. Set rotationDeg instead.");
        if (change.rotation_deg)
            return fail<void>("spatial.conflicting_rotation_source",
                              "Set either rotationDeg or lookAt, not both.");
        if (aim.world_point.has_value() == aim.node.has_value())
            return fail<void>("spatial.invalid_look_at_target",
                              "lookAt requires exactly one of worldPoint or node.");
        if (aim.offset && !aim.node)
            return fail<void>("spatial.invalid_look_at_offset",
                              "Only a lookAt node accepts an offset. Move worldPoint instead.");
        if (aim.node &&
            (!valid_stage_node_address(*aim.node) || !aim.node->composition_instances.empty()))
            return fail<void>("spatial.invalid_look_at_target",
                              "lookAt can target public Stage Nodes only.");
        if ((aim.world_point && !finite_vector(*aim.world_point)) ||
            (aim.offset && !finite_vector(*aim.offset)))
            return fail<void>("spatial.invalid_look_at_target",
                              "The lookAt target requires finite numbers.");
        if (!finite_vector(aim.up) || aim.up == Vec3{})
            return fail<void>("spatial.invalid_look_at_up",
                              "lookAt up must be a finite, nonzero world direction.");
    }
    if (change.lens && !valid_camera_lens(*change.lens))
        return fail<void>("spatial.invalid_camera_lens",
                          change.lens->kind == CameraLensKind::FovDeg
                              ? "fovDeg must be greater than 0 and less than 180."
                              : "A Camera lens value must be positive and finite.");
    if (!valid_stage_transform_override(apply_stage_transform_change({}, change)))
        return fail<void>("spatial.invalid_desired_transform",
                          "A transform change requires finite vectors within the valid range.");
    return Result<void, Diagnostics>::success();
}

const Camera* stage_camera(std::span<const StageAttachment> attachments) noexcept
{
    for (const auto& attachment : attachments)
        if (const auto* camera = std::get_if<Camera>(&attachment))
            return camera;
    return nullptr;
}

Result<void, Diagnostics> validate_stage_lens_change(const StageTransformChange& change,
                                                     std::span<const StageAttachment> attachments)
{
    if (!change.names(StageNodeChannel::Lens))
        return Result<void, Diagnostics>::success();
    const auto* camera = stage_camera(attachments);
    if (!camera)
        return fail<void>("spatial.invalid_lens_target",
                          "A lens change requires a Node with a Camera.");
    const auto kind = camera_lens(camera->projection).kind;
    if (change.lens && change.lens->kind != kind)
        return fail<void>("spatial.camera_lens_projection_mismatch",
                          "This Camera projection uses " + std::string(camera_lens_name(kind)) +
                              ", not " + std::string(camera_lens_name(change.lens->kind)) + ".");
    return Result<void, Diagnostics>::success();
}

TransformOverride apply_stage_transform_change(TransformOverride current,
                                               const StageTransformChange& change)
{
    const auto cleared = [&](StageNodeChannel channel) { return change.clears(channel); };
    if (cleared(StageNodeChannel::Position))
        current.position.reset();
    if (cleared(StageNodeChannel::Rotation))
        current.rotation.reset();
    if (cleared(StageNodeChannel::Scale))
        current.scale.reset();
    if (change.position)
        current.position = change.position;
    if (change.rotation_deg)
        current.rotation = euler_yxz_degrees(*change.rotation_deg);
    if (change.aimed_rotation)
        current.rotation = change.aimed_rotation;
    if (change.scale)
        current.scale = change.scale;
    return current;
}

namespace {
Result<StageTransformChange, Diagnostics>
solve_look_at_change(StageTransformChange change, const Transform& destination,
                     const std::optional<Mat4>& parent, const std::optional<Mat4>& target_world,
                     const Vec3& target_pivot)
{
    using Aimed = StageTransformChange;
    const auto& aim = *change.look_at;
    if (!parent)
        return fail<Aimed>("spatial.look_at_singular_parent",
                           "lookAt cannot invert the transform of the parent Node. Give every "
                           "ancestor a nonzero scale.");
    Vec3 point{};
    if (aim.world_point) {
        point = *aim.world_point;
    } else {
        if (!target_world)
            return fail<Aimed>("spatial.invalid_look_at_target",
                               "The lookAt target Node has no valid transform.");
        const auto offset = aim.offset.value_or(Vec3{});
        point =
            transform_point(*target_world, {target_pivot.x + offset.x, target_pivot.y + offset.y,
                                            target_pivot.z + offset.z});
    }
    const auto solution = solve_aim(destination, *parent, point, aim.up);
    if (solution.failure) {
        const auto* code = aim_failure_code(*solution.failure);
        switch (*solution.failure) {
        case AimFailure::InvalidInput:
            return fail<Aimed>(code, "The lookAt origin and target must be finite.");
        case AimFailure::SingularParent:
            return fail<Aimed>(code,
                               "lookAt cannot invert the transform of the parent Node. Give every "
                               "ancestor a nonzero scale.");
        case AimFailure::CoincidentTarget:
            return fail<Aimed>(code,
                               "The Node is already at the lookAt target. Move either one, or add "
                               "an offset to a target Node.");
        case AimFailure::InvalidUp:
            return fail<Aimed>(code, "lookAt up must be a finite, nonzero world direction.");
        case AimFailure::CollinearUp:
            return fail<Aimed>(code,
                               "lookAt up is parallel to the aim. Choose another up direction.");
        case AimFailure::Unsatisfied:
            return fail<Aimed>(code,
                               "No rotation satisfies this lookAt under the scaled or mirrored "
                               "parent. Reduce the parent's nonuniform scale.");
        }
    }
    change.look_at.reset();
    change.aimed_rotation = solution.rotation;
    return Result<Aimed, Diagnostics>::success(std::move(change));
}

// Turning a Node also moves its own subtree, so an aim inside it would miss.
Result<void, Diagnostics> validate_outside_subtree(const StageLookAt& aim,
                                                   const StageNodePath& path)
{
    if (aim.node && aim.node->terminal.size() >= path.size() &&
        std::equal(path.begin(), path.end(), aim.node->terminal.begin()))
        return fail<void>("spatial.invalid_look_at_target",
                          "A Node cannot aim at itself or at its own children.");
    return Result<void, Diagnostics>::success();
}

template<class T> Result<T, Diagnostics> missing_look_at_target()
{
    return fail<T>("spatial.invalid_look_at_target",
                   "The lookAt target must be a public Node of the same mounted Stage.");
}

// A committed rotation cannot keep aiming through a pose that keeps moving.
Result<StageTransformChange, Diagnostics> look_at_follows_model()
{
    return fail<StageTransformChange>("model.socket_target",
                                      "lookAt cannot turn or target a Node that follows a Model.");
}
} // namespace

Result<void, Diagnostics> validate_stage_look_at_target(const SpatialDefinitions& spatial,
                                                        const RoomStageMount& mount,
                                                        const StageNodeAddress& turned,
                                                        const StageTransformChange& change)
{
    if (!change.look_at || !change.look_at->node)
        return Result<void, Diagnostics>::success();
    if (auto valid = validate_outside_subtree(*change.look_at, turned.terminal); !valid)
        return valid;
    // Generated Nodes also have public-looking paths, so the authored Stage decides.
    return change.look_at->node->composition_instances.empty() &&
                   find_mounted_stage_node(spatial, mount, *change.look_at->node)
               ? Result<void, Diagnostics>::success()
               : missing_look_at_target<void>();
}

Result<StageTransformChange, Diagnostics> solve_stage_look_at(const SpatialDefinitions& spatial,
                                                              const StageSnapshot& snapshot,
                                                              const StageNodeKey& key,
                                                              StageTransformChange change)
{
    if (!change.look_at)
        return Result<StageTransformChange, Diagnostics>::success(std::move(change));
    const auto stage = std::ranges::find(snapshot.stages, key.mount, &MountedStage::key);
    if (stage == snapshot.stages.end())
        return fail<StageTransformChange>("spatial.invalid_transform_target",
                                          "lookAt requires a mounted Stage.");
    if (auto valid = validate_stage_transform_change(change, stage->space); !valid)
        return Result<StageTransformChange, Diagnostics>::failure(std::move(valid).error());
    if (auto valid = validate_stage_look_at_target(
            spatial, RoomStageMount{key.mount.slot, stage->stage}, key.address, change);
        !valid)
        return Result<StageTransformChange, Diagnostics>::failure(std::move(valid).error());
    const auto node_at = [&](const StageNodeAddress& address) {
        const auto found = std::ranges::find(stage->nodes, StageNodeKey{key.mount, address},
                                             &MountedStageNode::key);
        return found == stage->nodes.end() ? nullptr : &*found;
    };
    const auto committed = [&](const MountedStageNode& node) {
        const auto desired = snapshot.desired.find(node.key);
        return committed_transform(
            node, desired == snapshot.desired.end() ? TransformOverride{} : desired->second, {});
    };
    const auto world_of = [&](const auto& self,
                              const std::optional<StageOccurrenceId>& id) -> std::optional<Mat4> {
        if (!id)
            return identity_matrix;
        const auto node = std::ranges::find(stage->nodes, *id, &MountedStageNode::occurrence);
        if (node == stage->nodes.end())
            return std::nullopt;
        const auto parent = self(self, node->parent);
        const auto local = local_matrix(committed(*node));
        return parent && local ? std::optional{multiply(*parent, *local)} : std::nullopt;
    };
    const auto* node = node_at(key.address);
    if (!node)
        return fail<StageTransformChange>("spatial.invalid_transform_target",
                                          "lookAt requires a public Node of a mounted Stage.");
    if (node->follows_model)
        return look_at_follows_model();
    const auto saved = snapshot.desired.find(node->key);
    const auto landing = apply_stage_transform_change(
        saved == snapshot.desired.end() ? TransformOverride{} : saved->second, change);
    auto placed = *node;
    if (change.names(StageNodeChannel::Position))
        placed.inherited_camera_offset = {};
    std::optional<Mat4> target_world;
    Vec3 target_pivot{};
    if (change.look_at->node) {
        const auto* target = node_at(*change.look_at->node);
        if (!target)
            return missing_look_at_target<StageTransformChange>();
        if (target->follows_model)
            return look_at_follows_model();
        target_world = world_of(world_of, target->occurrence);
        target_pivot = committed(*target).pivot;
    }
    const auto destination = committed_transform(placed, landing, {});
    return solve_look_at_change(std::move(change), destination, world_of(world_of, node->parent),
                                target_world, target_pivot);
}

Result<StageTransformChange, Diagnostics> solve_stage_look_at(const Stage& stage,
                                                              const RoomStageResolveDraft& draft,
                                                              const StageNodePath& path,
                                                              StageTransformChange change)
{
    if (!change.look_at)
        return Result<StageTransformChange, Diagnostics>::success(std::move(change));
    if (auto valid = validate_stage_transform_change(change, stage.space); !valid)
        return Result<StageTransformChange, Diagnostics>::failure(std::move(valid).error());
    if (auto valid = validate_outside_subtree(*change.look_at, path); !valid)
        return Result<StageTransformChange, Diagnostics>::failure(std::move(valid).error());
    const auto drafted = [&](const StageNodePath& at) -> std::optional<Transform> {
        const auto* node = find_node_at_path(stage.nodes, at);
        if (!node)
            return std::nullopt;
        auto transform = node->transform;
        if (const auto fields = draft.nodes.find(at); fields != draft.nodes.end()) {
            transform.position = fields->second.position.value_or(transform.position);
            transform.rotation = fields->second.rotation.value_or(transform.rotation);
            transform.scale = fields->second.scale.value_or(transform.scale);
        }
        return transform;
    };
    const auto world_of = [&](const StageNodePath& at) -> std::optional<Mat4> {
        Mat4 world = identity_matrix;
        for (std::size_t depth = 1; depth <= at.size(); ++depth) {
            const auto transform = drafted({at.begin(), at.begin() + static_cast<long>(depth)});
            const auto local = transform ? local_matrix(*transform) : std::nullopt;
            if (!local)
                return std::nullopt;
            world = multiply(world, *local);
        }
        return world;
    };
    auto destination = drafted(path);
    if (!destination)
        return fail<StageTransformChange>("spatial.invalid_transform_target",
                                          "lookAt requires a public Stage Node.");
    const auto follows_model = [&](const StageNodePath& at) {
        for (std::size_t depth = 1; depth <= at.size(); ++depth)
            if (const auto* step = find_node_at_path(
                    stage.nodes, {at.begin(), at.begin() + static_cast<long>(depth)});
                step && step->model_socket)
                return true;
        return false;
    };
    if (follows_model(path) ||
        (change.look_at->node && follows_model(change.look_at->node->terminal)))
        return look_at_follows_model();
    destination->position = change.position.value_or(destination->position);
    destination->scale = change.scale.value_or(destination->scale);
    std::optional<Mat4> target_world;
    Vec3 target_pivot{};
    if (change.look_at->node) {
        const auto& at = change.look_at->node->terminal;
        const auto target = drafted(at);
        if (!target || !draft.nodes.contains(at))
            return missing_look_at_target<StageTransformChange>();
        target_world = world_of(at);
        target_pivot = target->pivot;
    }
    return solve_look_at_change(std::move(change), *destination,
                                world_of({path.begin(), path.end() - 1}), target_world,
                                target_pivot);
}

const StageNode* find_public_composition_mount(const SpatialDefinitions& spatial,
                                               const RoomId& room, const StageMountSlotId& slot,
                                               const StageNodeAddress& address)
{
    return address.composition_instances.empty()
               ? find_composition_mount(spatial, room, slot, address)
               : nullptr;
}

bool reads_property_input(const std::vector<StageNode>& nodes)
{
    return std::ranges::any_of(nodes, [](const auto& node) {
        return !node.input_properties.empty() || reads_property_input(node.children);
    });
}

void bind_property_inputs(
    std::vector<StageNode>& nodes,
    const std::function<std::optional<RuntimeValue>(const PropertyId&)>& value)
{
    for (auto& node : nodes) {
        for (const auto& [name, property] : node.input_properties) {
            node.inputs.erase(name);
            if (const auto current = value(property))
                if (auto input = scalar_composition_value(*current))
                    node.inputs.emplace(name, std::move(*input));
        }
        bind_property_inputs(node.children, value);
    }
}

Result<void, Diagnostics> validate_composition_mount_inputs(const CompiledProject& project,
                                                            const RoomId& room,
                                                            const StageMountSlotId& slot,
                                                            const StageNodeAddress& address,
                                                            const CompositionInputs& overrides)
{
    const auto* spatial = project.spatial();
    const auto* target =
        spatial ? find_public_composition_mount(*spatial, room, slot, address) : nullptr;
    if (!target)
        return fail<void>("composition.invalid_desired_target",
                          "Desired inputs require a public Stage Composition mount");
    return validate_composition_mount_inputs(project, *target, overrides);
}

Result<void, Diagnostics> validate_composition_mount_inputs(const CompiledProject& project,
                                                            const StageNode& target,
                                                            const CompositionInputs& overrides)
{
    const auto invalid_target = [] {
        return fail<void>("composition.invalid_desired_target",
                          "Desired inputs require a public Stage Composition mount");
    };
    const auto* spatial = project.spatial();
    if (!spatial || !target.composition)
        return invalid_target();
    const auto composition = spatial->compositions.find(*target.composition);
    if (composition == spatial->compositions.end())
        return invalid_target();
    CompositionAssetKinds kinds;
    for (const auto& asset : project.assets())
        kinds.emplace(asset.id, asset.kind);
    auto resolved = resolve_composition_inputs(composition->second.contract, target.inputs,
                                               overrides, "/compositionInputs", &kinds);
    if (!resolved)
        return Result<void, Diagnostics>::failure(std::move(resolved.error()));

    std::vector<FeatureDependency> resources;
    for (const auto& [name, value] : overrides) {
        (void)name;
        // Persist the authored color spelling; the effective value is a float Color.
        if (std::holds_alternative<Color>(value))
            return fail<void>("composition.invalid_desired_value",
                              "Desired Composition colors must use a hexadecimal string");
        std::visit(
            [&](const auto& item) {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, AssetId> || std::is_same_v<T, AnimationId> ||
                              std::is_same_v<T, MaterialId> || std::is_same_v<T, MotionTrackId> ||
                              std::is_same_v<T, TextStyleId>)
                    resources.emplace_back(item);
            },
            value);
    }
    if (!resources.empty()) {
        const auto* graph = project.feature_contract();
        if (!graph)
            return fail<void>("spatial.unadmitted_dependency",
                              "Composition resources require a declared Feature Contract");
        auto demand = graph->runtime_demand(resources);
        if (!demand)
            return Result<void, Diagnostics>::failure(std::move(demand.error()));
    }
    return Result<void, Diagnostics>::success();
}

const StageMountKey* stage_surface_mount(const StageSnapshot& snapshot,
                                         const StageMountKey& consumer,
                                         const StageSurfaceSource& source)
{
    if (!source.mount)
        return &consumer;
    const auto found = snapshot.surface_mounts.find({consumer, *source.mount});
    return found == snapshot.surface_mounts.end() ? nullptr : &found->second;
}

Diagnostics missing_surface_diagnostics(const StageSnapshot& snapshot)
{
    Diagnostics result;
    for (const auto& missing : snapshot.missing_surfaces)
        result.push_back({.code = "spatial.missing_surface_producer",
                          .message = address_text(missing.node.address) + " needs Stage output " +
                                     missing.source.surface.text() +
                                     (missing.source.mount
                                          ? " from sibling mount " + missing.source.mount->text()
                                          : std::string{}) +
                                     ", which this context does not provide"});
    return result;
}

std::set<StageMountKey> displayed_stage_mounts(const StageSnapshot& snapshot)
{
    std::set<StageMountKey> result;
    for (const auto& stage : snapshot.stages)
        if (!stage_has_viewport(stage) || stage_has_visible_viewport(stage))
            result.insert(stage.key);
    for (bool changed = true; std::exchange(changed, false);)
        for (const auto& [reference, producer] : snapshot.surface_mounts)
            if (result.contains(reference.first) && result.insert(producer).second)
                changed = true;
    return result;
}

// Resolves sibling slots and orders every surface producer before its consumers, across mounts.
// Viewports keep their stacking order.
static Result<void, Diagnostics> resolve_stage_surfaces(StageSnapshot& snapshot,
                                                        const std::vector<StageMount>& mounts)
{
    const auto declared = [](const StageMount& mount) -> const StageMountKey& {
        return mount.declared ? *mount.declared : mount.key;
    };
    std::vector<std::size_t> producers;
    std::map<std::pair<StageMountKey, RenderSurfaceId>, std::size_t> by_surface;
    for (std::size_t i = 0; i < snapshot.outputs.size(); ++i)
        if (const auto* target = std::get_if<SurfaceOutput>(&snapshot.outputs[i].target)) {
            by_surface.emplace(std::pair{snapshot.outputs[i].stage, target->surface},
                               producers.size());
            producers.push_back(i);
        }
    std::vector<std::vector<std::size_t>> inputs(producers.size());
    for (std::size_t index = 0; index < snapshot.stages.size(); ++index) {
        const auto& stage = snapshot.stages[index];
        const auto& consumer = declared(mounts[index]);
        // Parents precede children, so one pass spreads each exclusion.
        std::map<StageOccurrenceId, std::set<std::size_t>> excluded;
        for (std::size_t p = 0; p < producers.size(); ++p)
            if (snapshot.outputs[producers[p]].stage == stage.key)
                for (const auto root : snapshot.outputs[producers[p]].excluded)
                    excluded[root].insert(p);
        for (const auto& node : stage.nodes) {
            if (!excluded.empty() && node.parent)
                if (const auto parent = excluded.find(*node.parent); parent != excluded.end()) {
                    const auto inherited = parent->second;
                    excluded[node.occurrence].insert(inherited.begin(), inherited.end());
                }
            for (const auto& use : stage_surface_uses(node.attachments)) {
                if (use.source->mount) {
                    const auto sibling = std::ranges::find_if(mounts, [&](const auto& mount) {
                        const auto& key = declared(mount);
                        return key.owner == consumer.owner && key.slot == *use.source->mount;
                    });
                    if (sibling != mounts.end())
                        snapshot.surface_mounts.insert_or_assign(
                            std::pair{stage.key, *use.source->mount}, sibling->key);
                }
                const auto* mount = stage_surface_mount(snapshot, stage.key, *use.source);
                const auto source =
                    mount ? by_surface.find({*mount, use.source->surface}) : by_surface.end();
                if (source == by_surface.end()) {
                    snapshot.missing_surfaces.push_back({node.key, *use.source, use.mask});
                    continue;
                }
                const auto skipped = excluded.find(node.occurrence);
                for (std::size_t p = 0; p < producers.size(); ++p) {
                    if (snapshot.outputs[producers[p]].stage != stage.key ||
                        (skipped != excluded.end() && skipped->second.contains(p)))
                        continue;
                    inputs[p].push_back(source->second);
                }
            }
        }
    }
    const auto order = place_producers(inputs);
    const auto surface = [&](std::size_t producer) -> const RenderSurfaceId& {
        return std::get<SurfaceOutput>(snapshot.outputs[producers[producer]].target).surface;
    };
    if (order.size() < producers.size()) {
        std::string names;
        for (std::size_t p = 0; p < producers.size(); ++p)
            if (std::ranges::find(order, p) == order.end())
                names += (names.empty() ? "" : ", ") +
                         snapshot.outputs[producers[p]].stage.slot.text() + "/" + surface(p).text();
        return fail<void>("spatial.surface_cycle",
                          "Stage output surfaces depend on each other: " + names);
    }
    std::vector<StageOutputSnapshot> ordered;
    ordered.reserve(snapshot.outputs.size());
    for (const auto producer : order)
        ordered.push_back(std::move(snapshot.outputs[producers[producer]]));
    for (std::size_t i = 0; i < snapshot.outputs.size(); ++i)
        if (!std::ranges::binary_search(producers, i))
            ordered.push_back(std::move(snapshot.outputs[i]));
    snapshot.outputs = std::move(ordered);
    return Result<void, Diagnostics>::success();
}

Result<StageOccurrences, Diagnostics>
StageOccurrences::prepare(const SpatialDefinitions& definitions,
                          const std::vector<StageMount>& mounts,
                          const std::map<StageMountKey, Stage>& resolved) const
{
    return prepare_with_composition_inputs(definitions, mounts, resolved, {});
}

void StageOccurrences::bind_activity(StageSnapshot::Activity activity)
{
    for (auto& output : m_snapshot.outputs)
        if (auto* viewport = std::get_if<ViewportOutput>(&output.target))
            if (output.stage != activity.mount)
                viewport->admits_input = false;
    for (auto& stage : m_snapshot.stages)
        if (stage.key != activity.mount)
            for (auto& output : stage.outputs)
                if (auto* viewport = std::get_if<ViewportOutput>(&output.target))
                    viewport->admits_input = false;
    m_snapshot.activity = std::move(activity);
}

Result<StageOccurrences, Diagnostics> StageOccurrences::prepare_with_composition_inputs(
    const SpatialDefinitions& definitions, const std::vector<StageMount>& mounts,
    const std::map<StageMountKey, Stage>& resolved, const CompositionDesiredInputs& desired) const
{
    StageSnapshot next;
    decltype(m_keys) keys;
    decltype(m_indices) indices;
    std::set<StageMountKey> mount_keys;
    for (const auto& mount : mounts) {
        if (!mount_keys.insert(mount.key).second)
            return fail<StageOccurrences>("spatial.duplicate_mount", "Duplicate Stage mount slot");
        const auto override = resolved.find(mount.key);
        const auto found = definitions.stages.find(mount.stage);
        const Stage* definition = override != resolved.end()          ? &override->second
                                  : found != definitions.stages.end() ? &found->second
                                                                      : nullptr;
        if (!definition || definition->id != mount.stage)
            return fail<StageOccurrences>("spatial.missing_stage",
                                          "Unknown Stage: " + mount.stage.text());
        const auto& stage = *definition;
        if (const auto* continuous =
                std::get_if<ContinuousStagePresentationOwner>(&mount.key.owner);
            continuous &&
            (continuous->stage != stage.id || stage.continuity != StageContinuity::Continuous ||
             mount.key != continuous_stage_mount_key(stage.id)))
            return fail<StageOccurrences>("spatial.invalid_continuous_mount",
                                          "Invalid continuous Stage mount identity");
        StageExpansion expansion(definitions, stage.space, nullptr, &mount.key,
                                 desired.empty() ? nullptr : &desired);
        auto expanded = expansion.expand(stage);
        if (!expanded)
            return Result<StageOccurrences, Diagnostics>::failure(std::move(expanded.error()));
        MountedStage mounted(mount.key, stage.id, stage.space);
        mounted.outputs = stage.outputs;
        mounted.motion_tracks = stage.motion_tracks;
        if (stage.space == StageSpace::World3D)
            for (const auto& cast : stage.cast)
                mounted.cast_motion_targets[cast.node].push_back(
                    stage_cast_model_address(stage.id, cast));
        mounted.reset = mount.reset;
        mounted.tone_mapping = stage.tone_mapping;
        mounted.spring_wind = stage.spring_wind;
        mounted.audio_listener = stage.audio_listener;
        const auto prior = std::ranges::find(m_snapshot.stages, mount.key, &MountedStage::key);
        const bool retain_mount = prior != m_snapshot.stages.end() && prior->reset == mount.reset &&
                                  prior->stage == mount.stage;
        const auto stage_index = next.stages.size();
        for (const auto& entry : expanded.value()) {
            if (const auto* comp_id = std::get_if<CompositionId>(&entry.authored.record)) {
                if (!mounted.composition_motion_tracks.contains(*comp_id)) {
                    if (const auto comp = definitions.compositions.find(*comp_id);
                        comp != definitions.compositions.end() &&
                        !comp->second.motion_tracks.empty())
                        mounted.composition_motion_tracks.emplace(*comp_id,
                                                                  comp->second.motion_tracks);
                }
            }
            const StageNodeKey key{mount.key, entry.address};
            const auto* old = resolve(key);
            std::optional<StageOccurrenceId> parent;
            if (entry.parent_index)
                parent = mounted.nodes[*entry.parent_index].occurrence;
            // Replacing an ancestor replaces the occurrence lineage even if a child record matches.
            const bool retained =
                retain_mount && old && old->authored == entry.authored && old->parent == parent;
            const auto occurrence =
                retained ? std::optional{old->occurrence}
                         : allocate_process_identity<StageOccurrenceId>(g_next_stage_occurrence);
            if (!occurrence)
                return fail<StageOccurrences>("spatial.occurrence_exhausted",
                                              "Stage occurrence IDs exhausted");
            const auto& node = entry.effective();
            keys.emplace(key, *occurrence);
            indices.emplace(*occurrence, std::pair{stage_index, mounted.nodes.size()});
            mounted.nodes.push_back({key, entry.authored, *occurrence, parent, node.transform,
                                     node.canvas, node.attachments, node.visible,
                                     node.canvas_bounds, node.flatten, node.flatten_bounds,
                                     node.grid_mesh, node.flatten_material, node.ambient_motion,
                                     node.composition, entry.mount_inputs, node.motion,
                                     node.reactive_drivers, node.authoring_layout_placeholder});
            mounted.nodes.back().room_authoring_target = node.room_authoring_target;
            mounted.nodes.back().anchor = node.anchor;
            mounted.nodes.back().room_authoring_placement = node.room_authoring_placement;
            mounted.nodes.back().model_socket = node.model_socket;
            mounted.nodes.back().follows_model =
                node.model_socket ||
                (entry.parent_index && mounted.nodes[*entry.parent_index].follows_model);
            if (const auto* id = std::get_if<CompositionId>(&entry.authored.record)) {
                const auto composition = definitions.compositions.find(*id);
                if (composition == definitions.compositions.end())
                    return fail<StageOccurrences>("spatial.missing_composition",
                                                  "Unknown Composition: " + id->text());
                const auto& contract = composition->second.contract;
                for (const auto& [target, binding] : entry.definition->bindings) {
                    if (target == stage_blur_parameter)
                        mounted.nodes.back().reserve_blur = true;
                    if (!target.starts_with("transform.") || binding.mapping)
                        continue;
                    const auto& name = binding.input;
                    const auto input = contract.inputs.find(name);
                    if (input == contract.inputs.end())
                        continue;
                    mounted.nodes.back().transform_bindings.emplace(
                        target, CompositionTransformBinding{name, input->second.type.kind,
                                                            input->second.viewport_handle});
                }
            }
        }
        mounted.input_routes = build_input_routes(expanded.value(), definitions);
        for (const auto& [export_key, terminal_index] : expansion.surface_exports()) {
            mounted.composition_surface_exports.emplace(
                std::pair{mounted.nodes[export_key.first].occurrence, export_key.second},
                mounted.nodes[terminal_index].occurrence);
        }
        for (const auto index : expansion.output_order()) {
            const auto& output = stage.outputs[index];
            const auto camera = keys.find(StageNodeKey{mount.key, output.camera});
            if (camera == keys.end())
                return fail<StageOccurrences>("spatial.missing_camera",
                                              "Stage output has no mounted Camera");
            StageOutputSnapshot snapshot{mount.key, camera->second,        output.target, {},
                                         {},        output.color_pipeline, output.bloom};
            snapshot.authored_index = static_cast<std::uint32_t>(index);
            for (const auto& pass : output.postprocess)
                snapshot.postprocess.push_back({pass});
            if (const auto* surface = std::get_if<SurfaceOutput>(&output.target))
                for (const auto& address : surface->exclude) {
                    const auto excluded = keys.find(StageNodeKey{mount.key, address});
                    if (excluded == keys.end())
                        return fail<StageOccurrences>("spatial.missing_surface_exclusion",
                                                      "Stage output excludes an unmounted node");
                    snapshot.excluded.push_back(excluded->second);
                }
            next.outputs.push_back(std::move(snapshot));
        }
        next.stages.push_back(std::move(mounted));
    }
    if (auto resolved_surfaces = resolve_stage_surfaces(next, mounts); !resolved_surfaces)
        return Result<StageOccurrences, Diagnostics>::failure(std::move(resolved_surfaces).error());
    std::size_t attached_voices = 0;
    for (const auto& stage : next.stages)
        for (const auto& node : stage.nodes) {
            if (const auto* source = stage_audio_source(node.attachments);
                source && source->playback == AudioSourcePlayback::Loop && source->playing)
                ++attached_voices;
            // A control may start a paused video without a new revision, so it counts too.
            if (audible_stage_video(node.attachments))
                ++attached_voices;
        }
    if (attached_voices > max_attached_audio_voices)
        return fail<StageOccurrences>("spatial.audio_source_limit",
                                      "Mounted Stages play " + std::to_string(attached_voices) +
                                          " looping Audio Sources and audible videos; at most " +
                                          std::to_string(max_attached_audio_voices) +
                                          " can play at once");
    next.motion_tracks = definitions.motion_tracks;
    for (const auto& [key, inputs] : desired) {
        (void)inputs;
        if (!keys.contains(key))
            return fail<StageOccurrences>(
                "composition.invalid_desired_target",
                "Desired Composition inputs reference an unmounted Stage Node");
    }
    for (const auto& stage : next.stages)
        if (auto valid = validate_canvas_clip_motion(next, stage); !valid)
            return Result<StageOccurrences, Diagnostics>::failure(std::move(valid).error());
    StageOccurrences candidate;
    candidate.m_snapshot = std::move(next);
    candidate.m_keys = std::move(keys);
    candidate.m_indices = std::move(indices);
    return Result<StageOccurrences, Diagnostics>::success(std::move(candidate));
}

const MountedStageNode* StageOccurrences::resolve(StageOccurrenceId id) const
{
    const auto it = m_indices.find(id);
    if (it == m_indices.end())
        return nullptr;
    return &m_snapshot.stages[it->second.first].nodes[it->second.second];
}

const MountedStageNode* StageOccurrences::resolve(const StageNodeKey& key) const
{
    const auto it = m_keys.find(key);
    return it == m_keys.end() ? nullptr : resolve(it->second);
}

Result<StageOccurrences, Diagnostics> StageOccurrences::prepare_direct_transforms(
    const StageId& stage, const std::vector<std::pair<StageNodeAddress, Transform>>& edits) const
{
    if (edits.empty())
        return fail<StageOccurrences>("spatial.empty_transform_delta", "No Stage transforms");
    StageOccurrences candidate;
    candidate.m_snapshot = m_snapshot;
    candidate.m_keys = m_keys;
    candidate.m_indices = m_indices;
    std::set<StageNodeAddress> seen;
    for (const auto& [address, transform] : edits) {
        if (!address.composition_instances.empty() || address.terminal.empty() ||
            !seen.insert(address).second)
            return fail<StageOccurrences>("spatial.invalid_transform_target",
                                          "Expected a unique direct Stage Node address");
        bool found = false;
        for (auto& mounted : candidate.m_snapshot.stages) {
            if (mounted.stage != stage)
                continue;
            const auto node = std::ranges::find_if(mounted.nodes, [&](const auto& item) {
                return item.key.address == address &&
                       item.authored.record == std::variant<StageId, CompositionId>{stage};
            });
            if (node == mounted.nodes.end())
                return fail<StageOccurrences>("spatial.invalid_transform_target",
                                              "Direct Stage Node not mounted");
            StageNode definition{.id = address.terminal.back(),
                                 .transform = transform,
                                 .canvas = node->canvas,
                                 .attachments = node->attachments,
                                 .visible = node->visible,
                                 .canvas_bounds = node->canvas_bounds,
                                 .flatten = node->flatten,
                                 .flatten_bounds = node->flatten_bounds,
                                 .grid_mesh = node->grid_mesh,
                                 .flatten_material = node->flatten_material,
                                 .ambient_motion = node->ambient_motion,
                                 .reactive_drivers = node->reactive_drivers};
            auto valid = validate_stage_node(definition, mounted.space);
            if (!valid)
                return Result<StageOccurrences, Diagnostics>::failure(std::move(valid).error());
            node->authored_transform = transform;
            found = true;
        }
        if (!found)
            return fail<StageOccurrences>("spatial.invalid_transform_target", "Stage not mounted");
    }
    return Result<StageOccurrences, Diagnostics>::success(std::move(candidate));
}

Result<void, Diagnostics> StageOccurrences::bind_inherited_camera(const StageMountKey& mount,
                                                                  InheritedStageCamera inherited)
{
    const auto stage = std::ranges::find(m_snapshot.stages, mount, &MountedStage::key);
    if (stage == m_snapshot.stages.end())
        return fail<void>("spatial.camera_inherit_missing", "Inherited Camera Stage missing");
    const auto node = std::ranges::find(stage->nodes, StageNodeKey{mount, inherited.camera},
                                        &MountedStageNode::key);
    if (node == stage->nodes.end())
        return fail<void>("spatial.camera_inherit_missing", "Inherited Camera missing");
    node->inherited_camera_offset = inherited.position_offset.value_or(Vec3{});
    stage->inherited_camera = std::move(inherited);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
StageOccurrences::inherit_camera_position(const StageOccurrences& previous,
                                          const StageMountKey& mount, InheritedStageCamera outgoing,
                                          const StageDesiredState& desired)
{
    const StageNodeKey camera{mount, outgoing.camera};
    const auto stage = std::ranges::find(m_snapshot.stages, mount, &MountedStage::key);
    const auto old_stage = std::ranges::find(previous.snapshot().stages, mount, &MountedStage::key);
    if (stage == m_snapshot.stages.end() || old_stage == previous.snapshot().stages.end())
        return fail<void>("spatial.camera_inherit_missing", "Inherited Camera Stage missing");
    const auto node = std::ranges::find(stage->nodes, camera, &MountedStageNode::key);
    const auto* old_node = previous.resolve(camera);
    if (node == stage->nodes.end() || !old_node || old_node->occurrence != node->occurrence)
        return fail<void>("spatial.camera_inherit_missing", "Inherited Camera occurrence missing");
    // The previous publication may predate a write that consumed its offset.
    StageEvaluationSamples outgoing_offset;
    outgoing_offset.inherited_offset_source.emplace(old_node->occurrence,
                                                    outgoing.position_offset.value_or(Vec3{}));
    auto before = evaluate_stage(*old_stage, desired, outgoing_offset);
    auto after = evaluate_stage(*stage, desired, {}, {});
    if (!before)
        return Result<void, Diagnostics>::failure(std::move(before).error());
    if (!after)
        return Result<void, Diagnostics>::failure(std::move(after).error());
    const auto old_pose =
        std::ranges::find(*before.value_if(), node->occurrence, &EvaluatedStageNode::occurrence);
    const auto new_pose =
        std::ranges::find(*after.value_if(), node->occurrence, &EvaluatedStageNode::occurrence);
    const auto old_position = transform_point(old_pose->transform.world, {});
    const auto new_position = transform_point(new_pose->transform.world, {});
    Vec3 difference{old_position.x - new_position.x, old_position.y - new_position.y,
                    old_position.z - new_position.z};
    // Rounding from the matrix products must not leave a saved offset behind.
    const auto snap = [](float& value, float a, float b) {
        const auto scale = std::max({1.f, std::abs(a), std::abs(b)});
        if (std::abs(value) <= 4 * std::numeric_limits<float>::epsilon() * scale)
            value = 0;
    };
    snap(difference.x, old_position.x, new_position.x);
    snap(difference.y, old_position.y, new_position.y);
    snap(difference.z, old_position.z, new_position.z);
    if (node->parent) {
        const auto parent =
            std::ranges::find(*after.value_if(), *node->parent, &EvaluatedStageNode::occurrence);
        const auto inverse = inverse_affine(parent->transform.world);
        if (!inverse)
            return fail<void>("spatial.camera_inherit_invalid_parent",
                              "Inherited Camera parent is singular");
        difference = transform_vector(*inverse, difference);
    }
    outgoing.position_offset =
        difference == Vec3{} ? std::nullopt : std::optional<Vec3>{difference};
    return bind_inherited_camera(mount, std::move(outgoing));
}

Result<std::vector<StageNodeKey>, Diagnostics>
StageOccurrences::bind_desired(const StageDesiredState& desired)
{
    StageDesiredState mounted;
    std::set<PresentationOwner> owners;
    for (const auto& stage : m_snapshot.stages)
        owners.insert(stage.key.owner);
    std::vector<StageNodeKey> missing;
    for (const auto& [key, value] : desired) {
        if (resolve(key))
            mounted.emplace(key, value);
        else if (owners.contains(key.mount.owner))
            missing.push_back(key);
    }
    // Invocation-qualified inherited Scene overrides are disposable layers over
    // the retained underlying mount, not a second Stage occurrence. Apply them
    // after base desired state, in invocation order, without changing storage keys.
    for (const auto& [key, value] : desired) {
        if (!std::holds_alternative<ScenePresentationOwner>(key.mount.owner))
            continue;
        const auto alias = m_snapshot.operation_aliases.find(key);
        if (alias == m_snapshot.operation_aliases.end() ||
            alias->second.mount.owner == key.mount.owner || !resolve(alias->second))
            continue;
        auto& target = mounted[alias->second];
        if (value.position) {
            target.position = value.position;
            // The Scene position covers the inherited pose until the invocation ends. The mount
            // keeps its offset for the override underneath.
            const auto index = m_indices.find(resolve(alias->second)->occurrence)->second;
            m_snapshot.stages[index.first].nodes[index.second].inherited_camera_offset = {};
        }
        if (value.rotation)
            target.rotation = value.rotation;
        if (value.scale)
            target.scale = value.scale;
        if (value.pivot)
            target.pivot = value.pivot;
        if (value.billboard)
            target.billboard = value.billboard;
    }
    if (mounted.empty()) {
        m_snapshot.desired.clear();
        return Result<std::vector<StageNodeKey>, Diagnostics>::success(std::move(missing));
    }
    for (const auto& stage : m_snapshot.stages) {
        if (!std::ranges::any_of(mounted,
                                 [&](const auto& entry) { return entry.first.mount == stage.key; }))
            continue;
        auto evaluated = evaluate_stage(stage, mounted, {}, {});
        if (!evaluated)
            return Result<std::vector<StageNodeKey>, Diagnostics>::failure(
                std::move(evaluated).error());
        auto aligned = validate_canvas_clip_alignment(stage, m_snapshot.outputs, evaluated.value());
        if (!aligned)
            return Result<std::vector<StageNodeKey>, Diagnostics>::failure(
                std::move(aligned).error());
    }
    m_snapshot.desired = std::move(mounted);
    return Result<std::vector<StageNodeKey>, Diagnostics>::success(std::move(missing));
}

void StageOccurrences::bind_mesh_material_parameter(
    const StageNodeKey& key, const MaterialId& material,
    compiled::MaterialApplicationParameterOverride parameter, MaterialClockPolicy clock)
{
    const auto found = m_keys.find(key);
    if (found == m_keys.end())
        return;
    const auto index = m_indices.find(found->second);
    if (index == m_indices.end())
        return;
    const auto [stage_index, node_index] = index->second;
    auto& node = m_snapshot.stages[stage_index].nodes[node_index];
    for (auto& attachment : node.attachments) {
        auto* mesh = std::get_if<Mesh>(&attachment);
        if (!mesh || !mesh->material || mesh->material->material != material)
            continue;
        // The saved value sits above the bound one, animated or not.
        for (auto& [mount, inputs] : m_snapshot.stages[stage_index].input_routes)
            for (auto& [name, input] : inputs)
                std::erase_if(input.routes, [&](const StageInputRoute& route) {
                    return route.node == node_index &&
                           route.property == MotionProperty::MaterialParameter && !route.flatten &&
                           route.parameter == parameter.name;
                });
        auto& parameters = mesh->material->parameters;
        const auto prior = std::ranges::find_if(
            parameters, [&](const auto& value) { return value.name == parameter.name; });
        mesh->material_clocks.insert_or_assign(parameter.name, clock);
        if (prior != parameters.end())
            *prior = parameter;
        else
            parameters.push_back(parameter);
    }
}

void StageOccurrences::bind_output_passes(const std::function<void(StageOutputPassSnapshot&)>& bind)
{
    for (auto& output : m_snapshot.outputs)
        for (auto& pass : output.postprocess)
            bind(pass);
}

Result<void, Diagnostics> StageOccurrences::bind_desired_lights(const StageLightState& desired)
{
    StageLightState effective;
    for (const auto& [key, patch] : desired)
        if (resolve(key))
            effective.emplace(key, patch);
    for (const auto& [key, patch] : desired) {
        const auto alias = m_snapshot.operation_aliases.find(key);
        if (std::holds_alternative<ScenePresentationOwner>(key.mount.owner) &&
            alias != m_snapshot.operation_aliases.end() && alias->second != key &&
            resolve(alias->second))
            merge_light_override(effective[alias->second], patch);
    }
    // Validate the whole candidate before publishing any patch.
    for (const auto& [key, patch] : effective) {
        const auto* node = resolve(key);
        const auto found = std::ranges::find_if(node->attachments, [](const auto& attachment) {
            return std::holds_alternative<Light>(attachment);
        });
        if (node->transient || found == node->attachments.end() ||
            !apply_light_override(std::get<Light>(*found), patch, LightOverridePolicy::Sampled))
            return fail<void>("spatial.invalid_desired_light",
                              "Invalid Light override target or fields");
    }
    for (auto& stage : m_snapshot.stages)
        for (auto& node : stage.nodes) {
            const auto found = effective.find(node.key);
            node.desired_light = found == effective.end() ? LightOverride{} : found->second;
        }
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
StageOccurrences::bind_desired_parameters(const StageParameterState& desired)
{
    StageParameterState effective;
    for (const auto& [key, patch] : desired)
        if (resolve(key))
            effective.emplace(key, patch);
    for (const auto& [key, patch] : desired) {
        const auto alias = m_snapshot.operation_aliases.find(key);
        if (std::holds_alternative<ScenePresentationOwner>(key.mount.owner) &&
            alias != m_snapshot.operation_aliases.end() && alias->second != key &&
            resolve(alias->second))
            merge_stage_parameters(effective[alias->second], patch);
    }
    // Validate the whole candidate before publishing any patch.
    for (const auto& [key, patch] : effective) {
        const auto* node = resolve(key);
        auto attachments = node->attachments;
        if (node->transient || !apply_stage_parameters(attachments, node->flatten, patch))
            return fail<void>("spatial.invalid_desired_parameters",
                              "Invalid Compositing or Deformation override target or value");
    }
    for (auto& stage : m_snapshot.stages)
        for (auto& node : stage.nodes) {
            const auto found = effective.find(node.key);
            node.desired_parameters =
                found == effective.end() ? StageParameterOverride{} : found->second;
        }
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> StageOccurrences::bind_desired_audio(const StageAudioState& desired)
{
    StageAudioState effective;
    for (const auto& [key, value] : desired)
        if (resolve(key))
            effective.emplace(key, value);
    for (const auto& [key, value] : desired) {
        const auto alias = m_snapshot.operation_aliases.find(key);
        if (std::holds_alternative<ScenePresentationOwner>(key.mount.owner) &&
            alias != m_snapshot.operation_aliases.end() && alias->second != key &&
            resolve(alias->second)) {
            auto& target = effective[alias->second];
            if (value.playing)
                target.playing = value.playing;
            if (value.loop_range)
                target.loop_range = value.loop_range;
        }
    }
    // Validate the whole candidate before publishing any override.
    for (const auto& [key, value] : effective) {
        const auto* node = resolve(key);
        const auto* source = stage_audio_source(node->attachments);
        auto checked = source ? std::optional{*source} : std::nullopt;
        if (node->transient || !checked || !apply_stage_audio(*checked, value))
            return fail<void>("spatial.invalid_desired_audio",
                              "Invalid Audio Source override target or value");
    }
    for (auto& stage : m_snapshot.stages)
        for (auto& node : stage.nodes)
            if (const auto found = effective.find(node.key); found != effective.end())
                for (auto& attachment : node.attachments)
                    if (auto* source = std::get_if<AudioSource>(&attachment))
                        static_cast<void>(apply_stage_audio(*source, found->second));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
StageOccurrences::bind_desired_camera_lenses(const StageCameraLensState& desired)
{
    const auto camera_of = [&](const StageNodeKey& key) -> Camera* {
        const auto* node = resolve(key);
        if (!node || node->transient)
            return nullptr;
        const auto [stage, index] = m_indices.find(node->occurrence)->second;
        for (auto& attachment : m_snapshot.stages[stage].nodes[index].attachments)
            if (auto* camera = std::get_if<Camera>(&attachment))
                return camera;
        return nullptr;
    };
    // Validate the whole candidate before publishing any lens.
    for (const auto& [key, lens] : desired)
        if (resolve(key)) {
            const auto* camera = camera_of(key);
            if (!camera || !valid_camera_lens(lens) ||
                camera_lens(camera->projection).kind != lens.kind)
                return fail<void>("spatial.invalid_desired_camera_lens",
                                  "Invalid Camera lens override target or value");
        }
    for (const auto& [key, lens] : desired)
        if (auto* camera = camera_of(key)) {
            const auto [stage, index] = m_indices.find(resolve(key)->occurrence)->second;
            m_snapshot.stages[stage].nodes[index].underlying_lens = camera_lens(camera->projection);
            set_camera_lens(camera->projection, lens);
        }
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
StageOccurrences::bind_desired_particle_emitting(const StageParticleEmittingState& desired)
{
    StageParticleEmittingState effective;
    for (const auto& [key, value] : desired)
        if (resolve(key))
            effective.emplace(key, value);
    for (const auto& [key, value] : desired) {
        const auto alias = m_snapshot.operation_aliases.find(key);
        if (std::holds_alternative<ScenePresentationOwner>(key.mount.owner) &&
            alias != m_snapshot.operation_aliases.end() && alias->second != key &&
            resolve(alias->second))
            effective.insert_or_assign(alias->second, value);
    }
    for (const auto& [key, _] : effective) {
        const auto* node = resolve(key);
        if (node->transient || !stage_particle_emitter(node->attachments))
            return fail<void>("spatial.invalid_particle_emitting",
                              "Invalid Particle Emitter emitting override target");
    }
    for (auto& stage : m_snapshot.stages)
        for (auto& node : stage.nodes)
            if (const auto found = effective.find(node.key); found != effective.end())
                for (auto& attachment : node.attachments)
                    if (auto* emitter = std::get_if<ParticleEmitter>(&attachment))
                        emitter->emitting = found->second;
    return Result<void, Diagnostics>::success();
}

void StageOccurrences::bind_audio_triggers(const StageAudioTriggers& triggers)
{
    std::map<StageOccurrenceId, std::uint64_t> latest;
    for (const auto& [key, serial] : triggers) {
        const auto alias = m_snapshot.operation_aliases.find(key);
        const auto* node =
            alias == m_snapshot.operation_aliases.end() ? nullptr : resolve(alias->second);
        if (!node)
            node = resolve(key);
        if (node)
            latest[node->occurrence] = std::max(latest[node->occurrence], serial);
    }
    for (auto& stage : m_snapshot.stages)
        for (auto& node : stage.nodes)
            if (const auto found = latest.find(node.occurrence); found != latest.end())
                node.audio_trigger = found->second;
}

void StageOccurrences::bind_composition_input_writes(const StageCompositionInputWrites& writes)
{
    std::map<StageOccurrenceId, CompositionInputWrites> latest;
    for (const auto& [key, inputs] : writes) {
        const auto alias = m_snapshot.operation_aliases.find(key);
        const auto* node =
            alias == m_snapshot.operation_aliases.end() ? nullptr : resolve(alias->second);
        if (!node)
            node = resolve(key);
        if (!node)
            continue;
        auto& bound = latest[node->occurrence];
        for (const auto& [name, serial] : inputs)
            bound[name] = std::max(bound[name], serial);
    }
    for (auto& stage : m_snapshot.stages)
        for (auto& node : stage.nodes)
            if (const auto found = latest.find(node.occurrence); found != latest.end())
                node.composition_input_writes = found->second;
}

void StageOccurrences::bind_stage_channel_writes(const StageNodeChannelWrites& writes)
{
    std::map<StageOccurrenceId, StageChannelWrites> latest;
    for (const auto& [key, channels] : writes) {
        const auto alias = m_snapshot.operation_aliases.find(key);
        const auto* node =
            alias == m_snapshot.operation_aliases.end() ? nullptr : resolve(alias->second);
        if (!node)
            node = resolve(key);
        if (node)
            latest[node->occurrence].merge(channels);
    }
    for (auto& stage : m_snapshot.stages)
        for (auto& node : stage.nodes)
            if (const auto found = latest.find(node.occurrence); found != latest.end())
                node.channel_writes = found->second;
}

Result<std::set<StageOccurrenceId>, Diagnostics> stage_blur_writers(const StageSnapshot& snapshot,
                                                                    const MountedStage& stage)
{
    using Result = core::Result<std::set<StageOccurrenceId>, Diagnostics>;
    std::set<StageOccurrenceId> writers;
    std::map<StageOccurrenceId, const MountedStageNode*> by_occurrence;
    for (const auto& node : stage.nodes)
        by_occurrence.emplace(node.occurrence, &node);
    const auto has_same_scope_controller = [&](const MountedStageNode& node) {
        for (const auto* cursor = &node; cursor;) {
            if (cursor->key.address.composition_instances != node.key.address.composition_instances)
                return false;
            if (std::ranges::any_of(cursor->attachments, [](const auto& attachment) {
                    return std::holds_alternative<StageControllerAttachment>(attachment);
                }))
                return true;
            if (!cursor->parent)
                return false;
            const auto parent = by_occurrence.find(*cursor->parent);
            cursor = parent == by_occurrence.end() ? nullptr : parent->second;
        }
        return false;
    };
    for (const auto& node : stage.nodes) {
        if (node.flatten &&
            (node.reserve_blur || node.desired_parameters.contains(stage_blur_parameter) ||
             std::ranges::any_of(node.reactive_drivers,
                                 [](const auto& driver) {
                                     return driver.property == ReactiveProperty::StageParameter &&
                                            driver.parameter == stage_blur_parameter;
                                 }) ||
             (!node.transient && has_same_scope_controller(node))))
            writers.insert(node.occurrence);
        auto resolved = resolve_node_ambient_motions(snapshot, stage, node);
        if (!resolved)
            return Result::failure(std::move(resolved).error());
        for (const auto& [entry, track, kind] : resolved.value()) {
            const auto channels = motion_track_channels(track);
            if (!channels)
                return Result::failure(channels.error());
            for (const auto& channel : channels.value())
                if (channel.property == MotionProperty::StageParameter &&
                    channel.parameter == stage_blur_parameter)
                    if (const auto target = resolve_motion_target_occurrence(stage, node.occurrence,
                                                                             kind, channel.target))
                        writers.insert(*target);
        }
    }
    return Result::success(std::move(writers));
}

void StageOccurrences::bind_blur_reservations(const std::set<StageNodeKey>& nodes)
{
    for (auto& stage : m_snapshot.stages)
        for (auto& node : stage.nodes)
            if (nodes.contains(node.key))
                node.reserve_blur = true;
}

bool within_ambient_motion_limit(std::span<const AmbientMotionEntry> authored,
                                 const DesiredAmbientMotion& overrides) noexcept
{
    const auto added = std::ranges::count_if(overrides, [&](const auto& item) {
        const auto& [id, value] = item;
        return std::ranges::find(authored, id, &AmbientMotionEntry::id) == authored.end() &&
               !(id == idle_ambient_motion_entry() &&
                 std::holds_alternative<DisabledStageNodeMotion>(value));
    });
    return authored.size() + static_cast<std::size_t>(added) <= max_ambient_motion_entries;
}

Result<std::vector<StageNodeKey>, Diagnostics>
StageOccurrences::bind_desired_motion(const StageMotionState& desired_motion)
{
    StageMotionState mounted;
    std::set<PresentationOwner> owners;
    for (const auto& stage : m_snapshot.stages)
        owners.insert(stage.key.owner);
    std::vector<StageNodeKey> missing;
    auto effective = desired_motion;
    for (const auto& [key, value] : desired_motion) {
        if (!std::holds_alternative<ScenePresentationOwner>(key.mount.owner))
            continue;
        const auto alias = m_snapshot.operation_aliases.find(key);
        if (alias != m_snapshot.operation_aliases.end() &&
            alias->second.mount.owner != key.mount.owner && resolve(alias->second)) {
            effective.erase(key);
            auto& merged = effective[alias->second];
            for (const auto& [id, motion] : value)
                merged.insert_or_assign(id, motion);
        }
    }
    for (const auto& [key, entries] : effective) {
        const auto* node = resolve(key);
        if (!node) {
            if (owners.contains(key.mount.owner))
                missing.push_back(key);
            continue;
        }
        if (!within_ambient_motion_limit(node->motion, entries))
            return fail<std::vector<StageNodeKey>>(
                "motion.entry_limit", "A Stage Node plays at most 8 Ambient Motion Entries");
        for (const auto& [id, value] : entries) {
            if (!valid_stage_node_motion(value))
                return fail<std::vector<StageNodeKey>>("spatial.invalid_desired_motion",
                                                       "Invalid Stage Node motion override");
            if (const auto* bound = std::get_if<BoundStageNodeMotion>(&value)) {
                const auto stage = std::ranges::find_if(
                    m_snapshot.stages, [&](const auto& s) { return s.key == key.mount; });
                const auto* track = find_motion_track(m_snapshot.motion_tracks,
                                                      stage == m_snapshot.stages.end()
                                                          ? std::span<const MotionTrack>{}
                                                          : inline_motion_tracks(*stage, *node),
                                                      bound->track);
                if (!track)
                    return fail<std::vector<StageNodeKey>>(
                        "motion.missing_track",
                        std::string("Unknown ") +
                            (bound->track.kind == MotionTrackRefKind::Record ? "standalone"
                                                                             : "inline") +
                            " Motion Track: " + bound->track.id.text());
                if (stage != m_snapshot.stages.end()) {
                    auto targets = validate_attachment_motion_targets(*stage, node->occurrence,
                                                                      bound->track.kind, *track);
                    if (!targets)
                        return Result<std::vector<StageNodeKey>, Diagnostics>::failure(
                            targets.error());
                    auto aligned = validate_canvas_clip_track(*stage, node->occurrence,
                                                              bound->track.kind, *track);
                    if (!aligned)
                        return Result<std::vector<StageNodeKey>, Diagnostics>::failure(
                            std::move(aligned).error());
                }
            }
        }
        mounted.emplace(key, entries);
    }
    m_snapshot.desired_motion = std::move(mounted);
    return Result<std::vector<StageNodeKey>, Diagnostics>::success(std::move(missing));
}

Result<void, Diagnostics>
validate_model_slot_application(const Model& model, std::uint32_t slot,
                                const compiled::MaterialInterfaceResource* material_interface)
{
    const auto found = model.material_overrides.find(slot);
    if (found == model.material_overrides.end() || !found->second.application)
        return Result<void, Diagnostics>::success();
    const auto& app = *found->second.application;
    if (!material_interface || material_interface->role != compiled::MaterialRole::Engine3D ||
        material_interface->id != app.material)
        return fail<void>("model.material_role", "Model slot requires an Engine3D Material.");
    const auto accepts = [&](ModelTextureChannel channel) {
        return !material_interface->model_texture_channels ||
               std::ranges::find(*material_interface->model_texture_channels, channel) !=
                   material_interface->model_texture_channels->end();
    };
    for (const auto& [key, image] : model.textures) {
        (void)image;
        if (key.material == slot && !accepts(key.channel))
            return fail<void>("model.texture_channel_invalid",
                              "Model texture channel is incompatible with the selected Material.");
    }
    for (const auto& texture : app.textures)
        if (texture.name.starts_with("s_")) {
            const auto channel =
                parse_model_texture_channel(std::string_view(texture.name).substr(2));
            if (channel && !accepts(*channel))
                return fail<void>(
                    "model.texture_channel_invalid",
                    "Model Material sampler is incompatible with the selected Material.");
        }
    std::set<std::string> parameters;
    for (const auto& parameter : app.parameters) {
        const auto declaration = std::ranges::find(material_interface->parameters, parameter.name,
                                                   &compiled::MaterialParameterDeclaration::name);
        if (!parameters.insert(parameter.name).second ||
            declaration == material_interface->parameters.end() ||
            declaration->type != parameter.type || declaration->renderer_binding ||
            std::holds_alternative<compiled::MaterialApplicationPropertySource>(parameter.source) ||
            (std::holds_alternative<compiled::MaterialApplicationStandardFacetSource>(
                 parameter.source) &&
             parameter.type != compiled::MaterialParameterType::Float))
            return fail<void>("model.material_parameter_invalid",
                              "Invalid Model Material parameter: " + parameter.name);
    }
    return Result<void, Diagnostics>::success();
}

Result<Model, Diagnostics> select_spawn_model(const ModelSpawnCatalog& catalog,
                                              std::optional<std::string_view> scene,
                                              const std::optional<std::vector<std::string>>& roots,
                                              const NamedModelTextures& textures,
                                              const std::optional<ModelSceneOrdinal>& ordinal,
                                              const NamedModelMaterials& material_overrides)
{
    using Output = Result<Model, Diagnostics>;
    std::optional<std::uint32_t> selected;
    if (ordinal) {
        if (scene || ordinal->index >= catalog.scenes.size())
            return fail<Model>("model.scene_selection", "Invalid Model scene ordinal.");
        if (catalog.source_revision.empty() || ordinal->source_revision != catalog.source_revision)
            return fail<Model>("model.scene_stale",
                               "Model scene ordinal needs review after source revision change.");
        selected = ordinal->index;
    } else if (scene) {
        for (std::uint32_t i = 0; i < catalog.scenes.size(); ++i)
            if (catalog.scenes[i].name == *scene) {
                if (selected)
                    return fail<Model>("model.scene_selection", "Ambiguous Model scene.");
                selected = i;
            }
    } else
        selected = catalog.default_scene        ? catalog.default_scene
                   : catalog.scenes.size() == 1 ? std::optional<std::uint32_t>{0}
                                                : std::nullopt;
    if (!selected || *selected >= catalog.scenes.size())
        return fail<Model>("model.scene_selection", "Missing or ambiguous Model scene.");
    const auto& source = catalog.scenes[*selected];
    auto result = source.model;
    if (!result.playback_catalog || !result.playback_catalog->parents) {
        if (result.active_node_count == 0 && !roots && textures.empty() &&
            material_overrides.empty() && source.roots.empty() && source.node_materials.empty())
            return Output::success(std::move(result));
        return fail<Model>("model.spawn_catalog", "Model spawn metadata is incomplete.");
    }
    auto& playback = *result.playback_catalog;
    auto& parents = *playback.parents;
    if (parents.size() != playback.writable.size())
        return fail<Model>("model.spawn_catalog", "Invalid Model hierarchy catalog.");
    std::vector<std::uint32_t> selected_roots;
    if (roots) {
        for (const auto& key : *roots) {
            const auto found = source.root_keys.find(key);
            if (found == source.root_keys.end())
                return fail<Model>("model.selection_invalid", "Unknown or ambiguous Model root.");
            selected_roots.push_back(found->second);
        }
        result.occurrence.roots = selected_roots;
    } else
        selected_roots = source.roots;
    if (roots && selected_roots.empty())
        return fail<Model>("model.selection_invalid", "Empty Model root selection.");
    std::set<std::uint32_t> included;
    std::set<std::uint32_t> materials;
    auto pending = selected_roots;
    while (!pending.empty()) {
        const auto node = pending.back();
        pending.pop_back();
        const auto slots = source.node_materials.find(node);
        if (node >= parents.size() || slots == source.node_materials.end() ||
            !included.insert(node).second)
            return fail<Model>("model.selection_invalid", "Invalid or overlapping Model roots.");
        materials.insert(slots->second.begin(), slots->second.end());
        for (std::uint32_t i = 0; i < parents.size(); ++i)
            if (parents[i] == node)
                pending.push_back(i);
    }
    for (std::uint32_t i = 0; i < parents.size(); ++i)
        if (!included.contains(i)) {
            playback.writable[i] = false;
            parents[i].reset();
        } else if (parents[i] && !included.contains(*parents[i]))
            parents[i].reset();
    // Names and binding keys were resolved against the complete glTF scene.
    // Restrict the admitted keys without making an ambiguous or shadowed name valid.
    std::erase_if(result.node_keys,
                  [&](const auto& entry) { return !included.contains(entry.second); });
    std::erase_if(result.humanoid_bone_keys,
                  [&](const auto& entry) { return !included.contains(entry.second); });
    std::erase_if(playback.morph_channels,
                  [&](const auto& channel) { return !included.contains(channel.node); });
    for (auto it = playback.morph_keys.begin(); it != playback.morph_keys.end();) {
        std::erase_if(it->second, [&](const auto& channel) {
            return !playback.morph_channels.contains(channel);
        });
        if (it->second.empty())
            it = playback.morph_keys.erase(it);
        else
            ++it;
    }
    std::erase_if(result.textures,
                  [&](const auto& entry) { return !materials.contains(entry.first.material); });
    std::erase_if(result.material_overrides,
                  [&](const auto& entry) { return !materials.contains(entry.first); });
    std::set<std::uint32_t> applied;
    for (const auto& [key, override] : material_overrides) {
        const auto found = source.texture_keys.find(key);
        if (found == source.texture_keys.end() || !materials.contains(found->second) ||
            !applied.insert(found->second).second)
            return fail<Model>("model.material_slot_invalid",
                               "Unknown, duplicate or unselected Model material slot.");
        auto& slot = result.material_overrides[found->second];
        if (override.material)
            slot.application = compiled::MaterialApplication{*override.material, {}, {}};
        if (slot.application) {
            if (!override.parameters.empty())
                slot.application->parameters = override.parameters;
            if (!override.textures.empty()) {
                slot.application->textures.clear();
                for (const auto& texture : override.textures) {
                    const auto channel =
                        texture.name.starts_with("s_")
                            ? parse_model_texture_channel(std::string_view(texture.name).substr(2))
                            : std::nullopt;
                    if (channel)
                        result.textures.insert_or_assign(ModelTextureKey{found->second, *channel},
                                                         texture.source);
                    else
                        slot.application->textures.push_back(texture);
                }
            }
        } else if (!override.parameters.empty() || !override.textures.empty())
            return fail<Model>("model.material_application_missing",
                               "Model parameters and named samplers require a Material.");
        if (override.alpha_mode)
            slot.alpha_mode = override.alpha_mode;
        if (override.alpha_cutoff) {
            if (!std::isfinite(*override.alpha_cutoff) || *override.alpha_cutoff < 0 ||
                *override.alpha_cutoff > 1)
                return fail<Model>("model.material_alpha_invalid", "Invalid Model alpha cutoff.");
            slot.alpha_cutoff = override.alpha_cutoff;
        }
        if (override.double_sided)
            slot.double_sided = override.double_sided;
        if (!slot.application && !slot.alpha_mode && !slot.alpha_cutoff && !slot.double_sided)
            result.material_overrides.erase(found->second);
    }
    if (result.material_overrides.size() > model_limits::texture_slots)
        return fail<Model>("model.budget_exceeded", "Model material override budget exceeded.");
    std::set<std::uint32_t> overridden;
    for (const auto& [key, channels] : textures) {
        const auto found = source.texture_keys.find(key);
        if (found == source.texture_keys.end() || !materials.contains(found->second) ||
            !overridden.insert(found->second).second ||
            (applied.contains(found->second) && !material_overrides.contains(key)))
            return fail<Model>("model.texture_slot_invalid",
                               "Unknown, duplicate or unselected Model texture slot.");
        for (const auto& [channel, image] : channels) {
            const auto replacement = result.material_overrides.find(found->second);
            if (source.unlit_materials.contains(found->second) &&
                channel != ModelTextureChannel::BaseColor &&
                (replacement == result.material_overrides.end() ||
                 !replacement->second.application))
                return fail<Model>("model.texture_channel_invalid",
                                   "Unlit Model material only accepts baseColor.");
            result.textures.insert_or_assign(ModelTextureKey{found->second, channel}, image);
        }
    }
    if (result.textures.size() > model_limits::texture_slots)
        return fail<Model>("model.budget_exceeded", "Model texture override budget exceeded.");
    result.active_node_count = static_cast<std::uint32_t>(included.size());
    return Output::success(std::move(result));
}

bool character_model_intent_command(compiled::ModelPlaybackAction action)
{
    using Action = compiled::ModelPlaybackAction;
    return action == Action::SetGaze || action == Action::ClearGaze || action == Action::SetIk ||
           action == Action::ClearIk;
}

bool character_model_intent_only(const ModelPlayback& playback)
{
    auto snapshot = playback.save_snapshot();
    snapshot.gaze.reset();
    snapshot.gaze_settings.reset();
    snapshot.ik.clear();
    return snapshot.empty() && playback.crossfades().empty() && !playback.pointer_gaze();
}

Result<ModelPlayback, Diagnostics>
apply_model_playback_command(const Model& model, const ModelPlayback* previous,
                             const compiled::ModelPlaybackCommand& command, bool skipping,
                             const ModelPoseInputs* source, bool disposable)
{
    if (model.character && (!character_model_intent_command(command.action) ||
                            (previous && !character_model_intent_only(*previous))))
        return fail<ModelPlayback>(
            "model.character_semantic_target",
            "Character Model playback is controlled by semantic Character operations.");
    if (!model.playback_catalog)
        return fail<ModelPlayback>("model.invalid_target", "Target has no Model playback catalog.");
    const auto catalog = model.effective_playback_catalog();
    ModelPlayback next;
    if (previous) {
        const auto valid = previous->validate(catalog);
        if (!valid)
            return Result<ModelPlayback, Diagnostics>::failure({valid.error()});
        next = *previous;
    } else {
        for (const auto& initial : model.initial_clips) {
            auto started = next.play(catalog, initial);
            if (!started)
                return Result<ModelPlayback, Diagnostics>::failure({started.error()});
        }
    }
    const auto resolve = [&](const std::optional<compiled::ModelSelectorValue>& selector,
                             bool clip) -> std::optional<std::uint32_t> {
        if (!selector)
            return std::nullopt;
        if (const auto* index = std::get_if<std::uint32_t>(&*selector))
            return *index;
        const auto& name = std::get<std::string>(*selector);
        if (clip && command.clip_asset) {
            const auto keys = catalog.external_clip_keys.find(*command.clip_asset);
            if (keys != catalog.external_clip_keys.end())
                if (const auto found = keys->second.find(name); found != keys->second.end())
                    return found->second;
            return std::nullopt;
        }
        return clip ? model.resolve_clip(name) : model.resolve_node(name);
    };
    const auto clip = resolve(command.clip, true);
    const auto node = resolve(command.node, false);
    const auto external = command.clip_asset ? catalog.external_clips.find(*command.clip_asset)
                                             : catalog.external_clips.end();
    if (command.clip && (!clip || (command.clip_asset ? external == catalog.external_clips.end() ||
                                                            *clip >= external->second.size()
                                                      : *clip >= catalog.clips.size() ||
                                                            catalog.excluded.contains(*clip))))
        return fail<ModelPlayback>("model.clip_unavailable", "Unknown or excluded Model Clip.");
    const auto layer = command.layer.value_or(0);
    if (layer >= model_layer_count)
        return fail<ModelPlayback>("model.invalid_layer", "Model layer must be in [0, 7].");
    const auto entry = clip ? next.find_clip(*clip, layer, command.clip_asset) : std::nullopt;
    using Action = compiled::ModelPlaybackAction;
    if (command.clip_asset &&
        (!command.clip || (command.action != Action::Play && command.action != Action::Pause &&
                           command.action != Action::Resume && command.action != Action::Seek &&
                           command.action != Action::Stop)))
        return fail<ModelPlayback>("model.invalid_command",
                                   "clipAsset requires a clip playback action and selector.");
    if (command.fade_ms > 10000 || (command.fade_ms && command.action != Action::Play))
        return fail<ModelPlayback>("model.invalid_command",
                                   "Model fade requires play and 0..10000 ms.");
    const bool has_policy = command.mode || command.weight || command.mask;
    if (has_policy && command.action != Action::Play && command.action != Action::SetLayer)
        return fail<ModelPlayback>("model.invalid_command",
                                   "Layer policy requires play or set-layer.");
    if ((command.morph_target || command.morph_weight) &&
        command.action != Action::SetMorphWeight && command.action != Action::ClearMorphWeight)
        return fail<ModelPlayback>("model.invalid_command", "Unexpected morph override fields.");
    if (command.visible && command.action != Action::SetNodeVisibility)
        return fail<ModelPlayback>("model.invalid_command", "Unexpected Model visibility field.");
    if (command.layer && command.action != Action::Play && command.action != Action::Pause &&
        command.action != Action::Resume && command.action != Action::Seek &&
        command.action != Action::Stop && command.action != Action::SetLayer)
        return fail<ModelPlayback>("model.invalid_command", "Unexpected Model layer field.");
    if (command.node && !node)
        return fail<ModelPlayback>("model.invalid_command", "Unknown Model Node selector.");
    ModelLayerSettings settings;
    if (const auto existing = next.layers().find(layer); existing != next.layers().end())
        settings = existing->second;
    if (command.mode)
        settings.mode = *command.mode;
    if (command.weight)
        settings.weight = *command.weight;
    if (command.mask) {
        settings.mask.clear();
        for (const auto& selector : *command.mask) {
            const auto index = resolve(selector, false);
            if (!index || !settings.mask.insert(*index).second)
                return fail<ModelPlayback>("model.invalid_layer",
                                           "Unknown or duplicate Model mask node.");
        }
    }
    const bool humanoid_command =
        command.action == Action::SetGaze || command.action == Action::ClearGaze ||
        command.action == Action::SetIk || command.action == Action::ClearIk ||
        command.action == Action::SetExpression;
    if (command.gaze.has_value() != (command.action == Action::SetGaze) ||
        command.ik.has_value() != (command.action == Action::SetIk) ||
        command.expression.has_value() != (command.action == Action::SetExpression) ||
        command.expression_weight.has_value() != (command.action == Action::SetExpression) ||
        (humanoid_command && (command.clip || command.node || command.transform ||
                              command.seconds || command.additive)))
        return fail<ModelPlayback>("model.invalid_command", "Unexpected humanoid command fields.");
    bool accepted = false;
    switch (command.action) {
    case Action::Play:
        if (clip) {
            std::optional<ModelPlaybackSampleSource> sample_source;
            if (source && source->model)
                sample_source.emplace(ModelPlaybackSampleSource{
                    *source->model,
                    source->evaluator,
                    source->morph_tracks
                        ? std::span<const std::vector<ModelMorphTrack>>(*source->morph_tracks)
                        : std::span<const std::vector<ModelMorphTrack>>{},
                    source->morph_defaults,
                    {},
                    source->animation_libraries});
            auto started =
                next.play(catalog,
                          {*clip, command.loop, command.clock, command.rate, command.paused, layer,
                           has_policy ? std::optional{settings} : std::nullopt, command.clip_asset},
                          command.replace, skipping ? 0u : command.fade_ms,
                          sample_source ? &*sample_source : nullptr);
            if (!started)
                return Result<ModelPlayback, Diagnostics>::failure({started.error()});
            accepted = true;
        }
        break;
    case Action::Pause:
    case Action::Resume:
        accepted = entry && next.pause(*entry, command.action == Action::Pause);
        break;
    case Action::Seek:
        accepted = entry && command.seconds && next.seek(*entry, *command.seconds);
        break;
    case Action::Stop:
        if (command.clip)
            accepted = entry && next.stop(*entry);
        else if (command.layer) {
            std::vector<ModelEntryId> ids;
            for (const auto& [id, active] : next.entries())
                if (active.request.layer == layer)
                    ids.push_back(id);
            for (const auto id : ids)
                (void)next.stop(id);
            accepted = true;
        } else {
            next.clear_clips();
            accepted = true;
        }
        break;
    case Action::OverrideNode:
        accepted = node && command.transform &&
                   next.override_node(catalog, *node, *command.transform, command.additive);
        break;
    case Action::ClearNodeOverride:
        accepted = node && next.override_node(catalog, *node, {});
        break;
    case Action::SetLayer:
        accepted = command.layer && next.set_layer(catalog, layer, std::move(settings));
        break;
    case Action::SetMorphWeight:
        accepted = command.morph_target && command.morph_weight &&
                   next.set_morph_weight(catalog, *command.morph_target, command.morph_weight);
        break;
    case Action::ClearMorphWeight:
        accepted = command.morph_target && !command.morph_weight &&
                   next.set_morph_weight(catalog, *command.morph_target, std::nullopt);
        break;
    case Action::SetNodeVisibility:
        accepted =
            node && command.visible && next.set_node_visibility(catalog, *node, command.visible);
        break;
    case Action::ClearNodeVisibility:
        accepted = node && next.set_node_visibility(catalog, *node, std::nullopt);
        break;
    case Action::SetGaze:
        accepted =
            command.gaze &&
            (disposable || !std::holds_alternative<ModelGazePointer>(command.gaze->target)) &&
            (catalog.vrm_expression_keys || model.gaze_binding ||
             std::holds_alternative<ModelGazeNone>(command.gaze->target)) &&
            next.set_gaze(command.gaze);
        break;
    case Action::ClearGaze:
        if (disposable)
            next.clear_pointer_gaze();
        accepted = next.set_gaze(std::nullopt);
        break;
    case Action::SetIk:
        accepted = command.ik && !command.ik->empty() &&
                   (catalog.vrm_expression_keys ||
                    std::ranges::none_of(*command.ik,
                                         [](const auto& intent) {
                                             return std::holds_alternative<ModelHumanoidLimb>(
                                                 intent.chain.binding);
                                         })) &&
                   next.set_ik(*command.ik);
        break;
    case Action::ClearIk:
        accepted = next.set_ik({});
        break;
    case Action::SetExpression:
        accepted = command.expression && catalog.vrm_expression_keys &&
                   catalog.vrm_expression_keys->contains(*command.expression) &&
                   next.set_expression_weight(*command.expression, command.expression_weight);
        break;
    }
    if (!accepted)
        return fail<ModelPlayback>("model.invalid_command",
                                   "Invalid Model playback command or inactive clip.");
    if (const auto valid = next.validate(catalog); !valid)
        return Result<ModelPlayback, Diagnostics>::failure({valid.error()});
    if (skipping)
        next.skip();
    return Result<ModelPlayback, Diagnostics>::success(std::move(next));
}

void StageOccurrences::bind_controlled_playback(const ControlledStagePlaybackState& playback,
                                                const StageOccurrences& previous)
{
    m_snapshot.controlled_playback.clear();
    const auto visual = [](const MountedStageNode& node) -> const Visual* {
        for (const auto& attachment : node.attachments)
            if (const auto* value = std::get_if<Visual>(&attachment))
                return value;
        return nullptr;
    };
    for (const auto& [key, value] : playback) {
        const auto* node = resolve(key);
        const auto* current = node ? visual(*node) : nullptr;
        if (!current)
            continue;
        if (const auto* old = previous.resolve(key)) {
            const auto* source = visual(*old);
            if (!source || old->occurrence != node->occurrence ||
                source->source != current->source || source->clock != current->clock)
                continue;
        }
        m_snapshot.controlled_playback.emplace(key, value);
    }
}

Result<void, Diagnostics>
StageOccurrences::bind_model_playback(const ModelPlaybackState& model_playback)
{
    ModelPlaybackState mounted;
    for (const auto& [key, playback] : model_playback) {
        const auto* node = resolve(key);
        if (!node)
            continue;
        const Model* model = nullptr;
        for (const auto& attachment : node->attachments)
            if (const auto* candidate = std::get_if<Model>(&attachment)) {
                if (model)
                    return fail<void>("model.ambiguous_target",
                                      "Model playback target is ambiguous.");
                model = candidate;
            }
        if (model && model->character && !character_model_intent_only(playback))
            return fail<void>(
                "model.character_semantic_target",
                "Character occurrences persist only authoritative gaze and IK intents.");
        if (!model || !model->playback_catalog)
            return fail<void>("model.invalid_target", "Model playback target has no catalog.");
        const auto valid = playback.validate(model->effective_playback_catalog());
        if (!valid)
            return Result<void, Diagnostics>::failure({valid.error()});
        const auto stage =
            std::ranges::find(m_snapshot.stages, node->key.mount, &MountedStage::key);
        if (auto targets = validate_model_socket_targets(*stage, playback); !targets)
            return targets;
        mounted.emplace(key, playback);
    }
    for (const auto& stage : m_snapshot.stages)
        for (const auto& node : stage.nodes) {
            if (mounted.contains(node.key))
                continue;
            for (const auto& attachment : node.attachments) {
                const auto* model = std::get_if<Model>(&attachment);
                if (!model || model->initial_clips.empty())
                    continue;
                if (!model->playback_catalog)
                    return fail<void>("model.invalid_target",
                                      "Initial Model clips require a catalog.");
                const auto catalog = model->effective_playback_catalog();
                ModelPlayback initial;
                for (const auto& request : model->initial_clips) {
                    auto started = initial.play(catalog, request);
                    if (!started)
                        return Result<void, Diagnostics>::failure({started.error()});
                }
                if (!mounted.emplace(node.key, std::move(initial)).second)
                    return fail<void>("model.ambiguous_target",
                                      "Initial Model playback target is ambiguous.");
            }
        }
    m_snapshot.model_playback = std::move(mounted);
    return Result<void, Diagnostics>::success();
}

Result<SavedStageDesiredState, Diagnostics>
save_stage_desired_state(const StageDesiredState& desired, const SessionState& session,
                         const SavedFrameMap& frames)
{
    SavedStageDesiredState result;
    for (const auto& [key, value] : desired) {
        const auto saved = save_presentation_owner(session, frames, key.mount.owner);
        if (!saved)
            return Result<SavedStageDesiredState, Diagnostics>::failure(saved.error());
        if (saved.value()) {
            if (!result.emplace(project_key(key, *saved.value()), value).second)
                return fail<SavedStageDesiredState>("spatial.duplicate_saved_key",
                                                    "Duplicate saved Stage Node key");
        }
    }
    return Result<SavedStageDesiredState, Diagnostics>::success(std::move(result));
}

RestoredStageDesiredState restore_stage_desired_state(const SavedStageDesiredState& saved,
                                                      const StageOccurrences& mounted,
                                                      const SessionState& session,
                                                      const RestoredFrameMap& frames)
{
    RestoredStageDesiredState result;
    for (const auto& [key, value] : saved) {
        const auto owner = restore_presentation_owner(key.owner, frames, session);
        if (!owner) {
            result.diagnostics.insert(result.diagnostics.end(), owner.error().begin(),
                                      owner.error().end());
            continue;
        }
        StageNodeKey live{{owner.value(), key.slot}, key.address};
        if (!mounted.resolve(live)) {
            result.diagnostics.push_back(spatial_error(
                "spatial.saved_node_missing", "Saved Stage Node no longer exists: " +
                                                  key.slot.text() + address_text(key.address)));
            continue;
        }
        result.desired.emplace(std::move(live), value);
    }
    return result;
}

Result<std::vector<EvaluatedStageNode>, Diagnostics>
evaluate_stage(const MountedStage& stage, const StageDesiredState& desired,
               const StageTransformSamples& finite_operations,
               const StageTransformSamples& disposable)
{
    return evaluate_stage(stage, desired, {}, finite_operations, {}, disposable);
}

namespace {

CameraProjection sampled_projection_of(CameraProjection projection, StageOccurrenceId camera,
                                       const StageEvaluationSamples& samples)
{
    if (const auto eased = samples.lens_finite.find(camera); eased != samples.lens_finite.end())
        set_camera_lens(projection, eased->second);
    const auto found = samples.controllers.find(camera);
    if (found == samples.controllers.end())
        return projection;
    const auto& sample = found->second;
    if (auto* canvas = std::get_if<Canvas2D>(&projection); canvas && sample.camera_zoom)
        canvas->zoom = *sample.camera_zoom;
    if (auto* perspective = std::get_if<Perspective3D>(&projection);
        perspective && sample.camera_fov)
        perspective->vertical_fov_degrees = *sample.camera_fov;
    if (auto* orthographic = std::get_if<Orthographic3D>(&projection);
        orthographic && sample.camera_zoom)
        orthographic->vertical_size /= *sample.camera_zoom;
    return projection;
}

// Clamps the evaluated camera, not the authored transform, so motion and desired poses share one
// framing policy. Editor workspace cameras stay unconstrained.
void contain_canvas_camera(const Camera& lens, const Canvas2D& projection, Mat4& camera_world)
{
    if (!lens.canvas_containment)
        return;
    const compiled::WorldPresentationSpace space{
        .size = {projection.reference_size.width, projection.reference_size.height},
        .bounds = lens.canvas_containment,
        .edge_policy = compiled::WorldPresentationEdgePolicy::Contain,
        .views = {}};
    const auto direction = transform_vector(camera_world, {1, 0, 0});
    constexpr double radians_to_degrees = 57.295779513082320877;
    const auto view = resolve_canvas_camera_view(
        space, {{camera_world[12] + space.size.x / 2, camera_world[13] + space.size.y / 2},
                projection.zoom,
                std::atan2(direction.y, direction.x) * radians_to_degrees});
    camera_world[12] = static_cast<float>(view.center.x - space.size.x / 2);
    camera_world[13] = static_cast<float>(view.center.y - space.size.y / 2);
}

} // namespace

Rect viewport_output_rect(const ViewportOutput& output, Rect target) noexcept
{
    const auto& b = output.bounds;
    return {target.x + b.x * target.width, target.y + b.y * target.height, b.width * target.width,
            b.height * target.height};
}

std::optional<SampledCameraLens> sample_camera_lens(const MountedStage& stage,
                                                    const StageOutputSnapshot& output,
                                                    const StageEvaluationSamples& samples,
                                                    const Mat4& camera_world)
{
    const auto node = std::ranges::find(stage.nodes, output.camera, &MountedStageNode::occurrence);
    if (node == stage.nodes.end())
        return std::nullopt;
    for (const auto& attachment : node->attachments)
        if (const auto* lens = std::get_if<Camera>(&attachment)) {
            SampledCameraLens result{
                sampled_projection_of(lens->projection, output.camera, samples), camera_world};
            if (const auto* canvas = std::get_if<Canvas2D>(&result.projection))
                contain_canvas_camera(*lens, *canvas, result.world);
            return result;
        }
    return std::nullopt;
}

static void apply_input_tint(Visual& visual, StageOccurrenceId node,
                             const StageEvaluationSamples& samples)
{
    if (const auto inputs = samples.inputs.find(node);
        inputs != samples.inputs.end() && inputs->second.tint)
        visual.color = inputs->second.tint;
}

static Transform bound_transform(const MountedStageNode& node,
                                 const std::map<StageOccurrenceId, StageInputValues>& inputs)
{
    auto transform = node.authored_transform;
    if (const auto input = inputs.find(node.occurrence); input != inputs.end()) {
        const auto& values = input->second.transform;
        transform.position = values.position.value_or(transform.position);
        transform.rotation = values.rotation.value_or(transform.rotation);
        transform.scale = values.scale.value_or(transform.scale);
        transform.pivot = values.pivot.value_or(transform.pivot);
    }
    return transform;
}

Transform bound_transform(const MountedStageNode& node, const StageEvaluationSamples& samples)
{
    return bound_transform(node, samples.inputs);
}

static Transform committed_transform(const MountedStageNode& node, const TransformOverride& desired,
                                     const std::map<StageOccurrenceId, StageInputValues>& inputs,
                                     const std::map<StageOccurrenceId, Vec3>& offsets)
{
    auto transform = bound_transform(node, inputs);
    transform.position = desired.position.value_or(transform.position);
    transform.rotation = desired.rotation.value_or(transform.rotation);
    transform.scale = desired.scale.value_or(transform.scale);
    transform.pivot = desired.pivot.value_or(transform.pivot);
    transform.billboard = desired.billboard.value_or(transform.billboard);
    const auto found = offsets.find(node.occurrence);
    const auto& offset = found == offsets.end() ? node.inherited_camera_offset : found->second;
    transform.position.x += offset.x;
    transform.position.y += offset.y;
    transform.position.z += offset.z;
    return transform;
}

Transform committed_transform(const MountedStageNode& node, const TransformOverride& desired,
                              const StageEvaluationSamples& samples)
{
    return committed_transform(node, desired, samples.inputs, samples.inherited_offset_source);
}

namespace {
struct ModelSocketPose {
    PreparedModelStaticPose pose;
    ModelHumanoidChannels humanoid;
    std::optional<Vec3> gaze;
};
using ModelSocketPoses = std::map<StageOccurrenceId, ModelSocketPose>;
// Returns null while the Model has no pose inputs.
using ModelSocketSource = std::function<DiagnosticResult<const ModelSocketPose*>(
    const MountedStageNode& owner, const Mat4& owner_world)>;
} // namespace

static Result<std::vector<EvaluatedStageNode>, Diagnostics> evaluate_stage_layers(
    const MountedStage& stage, const StageDesiredState& desired,
    const StageTransformSamples& motion_replace, const StageTransformSamples& finite_operations,
    const StageTransformSamples& motion_additive, const StageTransformSamples& disposable,
    const std::map<StageOccurrenceId, StageControllerSample>& controllers,
    const std::map<StageOccurrenceId, StageInputValues>& inputs,
    const std::map<StageOccurrenceId, Vec3>& offsets, const ModelSocketSource& sockets = {},
    const std::map<StageOccurrenceId, bool>* visibility = nullptr)
{
    std::map<StageOccurrenceId, Mat4> world;
    std::map<StageOccurrenceId, std::optional<StageOccurrenceId>> owners;
    std::set<StageOccurrenceId> unresolved;
    std::vector<EvaluatedStageNode> evaluated;
    const TransformOverride empty;
    const auto eval_node_world =
        [&](const MountedStageNode& target,
            const Mat4& parent_world) -> Result<EvaluatedTransform, Diagnostics> {
        const auto d = desired.find(target.key);
        const auto f = finite_operations.find(target.occurrence);
        const auto t = disposable.find(target.occurrence);
        const auto r = motion_replace.find(target.occurrence);
        const auto a = motion_additive.find(target.occurrence);
        const auto c = controllers.find(target.occurrence);
        auto transform = evaluate_transform(
            committed_transform(target, d == desired.end() ? empty : d->second, inputs, offsets),
            empty, r == motion_replace.end() ? empty : r->second,
            f == finite_operations.end() ? empty : f->second,
            a == motion_additive.end() ? empty : a->second,
            t == disposable.end() ? empty : t->second,
            c == controllers.end() ? empty : c->second.transform, parent_world);
        if (!transform)
            return fail<EvaluatedTransform>("spatial.invalid_transform",
                                            "Invalid evaluated Stage Node transform");
        return Result<EvaluatedTransform, Diagnostics>::success(*transform);
    };
    for (const auto& node : stage.nodes) {
        const Mat4* parent = &identity_matrix;
        std::optional<StageOccurrenceId> socket_owner;
        if (node.parent) {
            const auto p = world.find(*node.parent);
            if (p == world.end())
                return fail<std::vector<EvaluatedStageNode>>("spatial.missing_parent",
                                                             "Missing evaluated parent");
            parent = &p->second;
            if (const auto o = owners.find(*node.parent); o != owners.end())
                socket_owner = o->second;
        }
        bool socket_unresolved =
            node.follows_model && node.parent && unresolved.contains(*node.parent);
        Mat4 socket_world;
        std::optional<Mat4> socket_joint;
        if (node.model_socket && !socket_unresolved) {
            const MountedStageNode* owner = nullptr;
            Mat4 owner_world = *parent;
            const Model* owner_model = nullptr;
            if (node.model_socket->cast) {
                if (node.parent) {
                    const auto anchor =
                        std::ranges::find(stage.nodes, *node.parent, &MountedStageNode::occurrence);
                    if (anchor != stage.nodes.end() &&
                        anchor->key.address.composition_instances.empty()) {
                        const auto actor_address = stage_cast_model_address(
                            stage.stage, *node.model_socket->cast, anchor->key.address.terminal);
                        const auto found = std::ranges::find_if(stage.nodes, [&](const auto& c) {
                            return c.parent == node.parent && c.key.address == actor_address;
                        });
                        if (found != stage.nodes.end()) {
                            const bool actor_visible =
                                visibility && visibility->contains(found->occurrence)
                                    ? visibility->at(found->occurrence)
                                    : found->visible;
                            for (const auto& attachment : found->attachments)
                                if (const auto* value = std::get_if<Model>(&attachment))
                                    owner_model = value;
                            if (actor_visible && owner_model) {
                                owner = &*found;
                                socket_owner = owner->occurrence;
                                if (const auto existing = world.find(owner->occurrence);
                                    existing != world.end()) {
                                    owner_world = existing->second;
                                } else {
                                    auto evaluated_owner = eval_node_world(*owner, *parent);
                                    if (!evaluated_owner)
                                        return Result<std::vector<EvaluatedStageNode>,
                                                      Diagnostics>::
                                            failure(std::move(evaluated_owner).error());
                                    owner_world = evaluated_owner.value().world;
                                }
                            }
                        }
                    }
                }
            } else if (node.parent) {
                const auto found =
                    std::ranges::find(stage.nodes, *node.parent, &MountedStageNode::occurrence);
                if (found != stage.nodes.end()) {
                    owner = &*found;
                    socket_owner = owner->occurrence;
                    for (const auto& attachment : owner->attachments)
                        if (const auto* value = std::get_if<Model>(&attachment))
                            owner_model = value;
                }
            }
            const ModelSocketPose* pose = nullptr;
            if (owner && owner_model && sockets) {
                auto result = sockets(*owner, owner_world);
                if (!result)
                    return Result<std::vector<EvaluatedStageNode>, Diagnostics>::failure(
                        {result.error()});
                pose = result.value();
            }
            if (pose && owner_model) {
                const auto target_node =
                    node.model_socket->cast
                        ? resolve_model_socket_node(*owner_model, *node.model_socket)
                        : std::optional{node.model_socket->node};
                if (!target_node)
                    return fail<std::vector<EvaluatedStageNode>>(
                        "model.socket_target",
                        "Model Socket target is missing or blocked on cast Model: " +
                            node.model_socket->key);
                const auto joint =
                    std::ranges::find(pose->pose.nodes, *target_node, &PreparedModelNodePose::node);
                if (joint == pose->pose.nodes.end())
                    return fail<std::vector<EvaluatedStageNode>>(
                        "model.socket_target",
                        "Model Socket target is outside the evaluated Model: " +
                            node.model_socket->key);
                socket_joint = joint->world;
                socket_world = multiply(owner_world, joint->world);
                parent = &socket_world;
            } else
                socket_unresolved = true;
        }
        if (socket_unresolved)
            unresolved.insert(node.occurrence);
        auto transform = eval_node_world(node, *parent);
        if (!transform)
            return Result<std::vector<EvaluatedStageNode>, Diagnostics>::failure(
                std::move(transform).error());
        world.emplace(node.occurrence, transform.value().world);
        owners.emplace(node.occurrence, socket_owner);
        evaluated.push_back({node.occurrence, transform.value()});
        evaluated.back().socket_unresolved = socket_unresolved;
        evaluated.back().socket_joint = socket_joint;
        evaluated.back().socket_owner = socket_owner;
    }
    return Result<std::vector<EvaluatedStageNode>, Diagnostics>::success(std::move(evaluated));
}

Result<std::vector<EvaluatedStageNode>, Diagnostics> evaluate_stage(
    const MountedStage& stage, const StageDesiredState& desired,
    const StageTransformSamples& motion_replace, const StageTransformSamples& finite_operations,
    const StageTransformSamples& motion_additive, const StageTransformSamples& disposable)
{
    return evaluate_stage_layers(stage, desired, motion_replace, finite_operations, motion_additive,
                                 disposable, {}, {}, {});
}

static bool model_needs_targets(const MountedStageNode& node, const StageEvaluationSamples& samples)
{
    const auto input = samples.model_pose_inputs.find(node.occurrence);
    return std::ranges::any_of(node.attachments, [&](const auto& attachment) {
        const auto* model = std::get_if<Model>(&attachment);
        const auto controller = samples.controllers.find(node.occurrence);
        return model && (model->gaze || !model->ik.empty() ||
                         (controller != samples.controllers.end() &&
                          (controller->second.model_gaze || controller->second.model_pointer_gaze ||
                           !controller->second.model_ik.empty())) ||
                         (input != samples.model_pose_inputs.end() && input->second &&
                          (input->second->gaze || !input->second->ik.empty() ||
                           input->second->pointer_gaze)));
    });
}

// Settled layers leave out Controller samples, which never move an authoritative Model pose.
// `poses` receives each Model pose that a socket used, relative to its Stage Node.
static Result<std::vector<EvaluatedStageNode>, Diagnostics>
evaluate_settled_layers(const MountedStage& stage, const StageDesiredState& desired,
                        const StageEvaluationSamples& samples,
                        const StageTransformSamples& disposable, ModelSocketPoses& poses)
{
    const auto layers = [&](const ModelSocketSource& sockets) {
        return evaluate_stage_layers(stage, desired, samples.motion_replace, samples.finite,
                                     samples.motion_additive, disposable, {}, samples.inputs,
                                     samples.inherited_offset_source, sockets, &samples.visibility);
    };
    if (std::ranges::none_of(stage.nodes, &MountedStageNode::follows_model))
        return layers({});
    // Gaze and IK targets never follow a socket, so a pass without poses places them all.
    std::optional<std::vector<EvaluatedStageNode>> ordinary;
    return layers([&](const MountedStageNode& owner,
                      const Mat4& owner_world) -> DiagnosticResult<const ModelSocketPose*> {
        using R = DiagnosticResult<const ModelSocketPose*>;
        if (const auto found = poses.find(owner.occurrence); found != poses.end())
            return R::success(&found->second);
        const auto input = samples.model_pose_inputs.find(owner.occurrence);
        if (input == samples.model_pose_inputs.end() || !input->second || !input->second->model ||
            !input->second->mesh_bounds)
            return R::success(nullptr);
        const Model* model = nullptr;
        for (const auto& attachment : owner.attachments)
            if (const auto* value = std::get_if<Model>(&attachment))
                model = value;
        if (!model)
            return R::failure(spatial_error("model.socket_parent",
                                            "A Model Socket requires a Model on its parent."));
        ModelPoseTargetContext targets;
        if (model_needs_targets(owner, samples)) {
            if (!ordinary) {
                auto placed = layers({});
                if (!placed)
                    return R::failure(placed.error().front());
                ordinary = std::move(placed).value();
            }
            targets = model_pose_target_context(stage, *ordinary, owner.occurrence, std::nullopt);
        }
        targets.model_to_world = targets.visual_model_to_world = owner_world;
        ModelSocketPose result;
        auto pose =
            evaluate_sampled_model_pose(*model, owner.occurrence, samples, identity_matrix, {},
                                        false, &targets, &result.humanoid, &result.gaze);
        if (!pose)
            return R::failure(pose.error());
        result.pose = std::move(pose).value();
        return R::success(&poses.emplace(owner.occurrence, std::move(result)).first->second);
    });
}

Result<std::vector<EvaluatedStageNode>, Diagnostics>
evaluate_settled_stage(const MountedStage& stage, const StageDesiredState& desired,
                       const StageEvaluationSamples& samples)
{
    ModelSocketPoses poses;
    return evaluate_settled_layers(stage, desired, samples, {}, poses);
}

static Result<std::vector<EvaluatedStageNode>, Diagnostics>
evaluate_stage(const MountedStage& stage, const StageDesiredState& desired,
               const StageEvaluationSamples& samples, ModelSocketPoses& poses,
               std::vector<EvaluatedStageNode>* settled_nodes)
{
    ModelSocketSource sockets;
    if (settled_nodes || std::ranges::any_of(stage.nodes, &MountedStageNode::follows_model)) {
        auto settled = evaluate_settled_layers(stage, desired, samples, samples.disposable, poses);
        if (!settled)
            return settled;
        if (settled_nodes)
            *settled_nodes = std::move(settled).value();
        sockets = [&](const MountedStageNode& owner, const Mat4&) {
            const auto found = poses.find(owner.occurrence);
            return DiagnosticResult<const ModelSocketPose*>::success(
                found == poses.end() ? nullptr : &found->second);
        };
    }
    auto result = evaluate_stage_layers(
        stage, desired, samples.motion_replace, samples.finite, samples.motion_additive,
        samples.disposable, samples.controllers, samples.inputs, samples.inherited_offset_source,
        sockets, &samples.visibility);
    if (!result)
        return result;
    for (std::size_t i = 0; i < stage.nodes.size(); ++i) {
        if (const auto* source = stage_audio_source(stage.nodes[i].attachments)) {
            auto sampled = *source;
            for (const auto& [path, value] : evaluate_stage_parameters(stage.nodes[i], samples))
                visit_audio_parameter(sampled, path, WriteStageParameter{value});
            result.value()[i].audio = StageAudioLevels{sampled.gain, sampled.pitch};
        }
        if (const auto* simulation = stage_simulation(stage.nodes[i].attachments)) {
            auto scale = simulation->time_scale;
            const auto parameters = evaluate_stage_parameters(stage.nodes[i], samples);
            if (const auto found = parameters.find(simulation_time_scale_parameter);
                found != parameters.end())
                WriteStageParameter{found->second}(scale);
            result.value()[i].simulation_time_scale = scale;
        }
        if (const auto* emitter = stage_particle_emitter(stage.nodes[i].attachments)) {
            EvaluatedParticleEmitter scales{emitter->rate_scale, emitter->speed_scale};
            const auto parameters = evaluate_stage_parameters(stage.nodes[i], samples);
            if (const auto found = parameters.find(particle_rate_scale_parameter);
                found != parameters.end())
                WriteStageParameter{found->second}(scales.rate_scale);
            if (const auto found = parameters.find(particle_speed_scale_parameter);
                found != parameters.end())
                WriteStageParameter{found->second}(scales.speed_scale);
            result.value()[i].particle_emitter = scales;
        }
    }
    return result;
}

Result<std::vector<EvaluatedStageNode>, Diagnostics>
evaluate_stage(const MountedStage& stage, const StageDesiredState& desired,
               const StageEvaluationSamples& samples)
{
    ModelSocketPoses poses;
    return evaluate_stage(stage, desired, samples, poses, nullptr);
}

std::optional<ExpressionTransition>
expression_transition(const std::optional<ExpressionChannel>& before,
                      const std::optional<ExpressionChannel>& after)
{
    const auto* from = before && before->span ? &*before->span : nullptr;
    const auto* to = after && after->span ? &*after->span : nullptr;
    if (to && (!from || from->cue != to->cue))
        return ExpressionTransition{to->fade.in_ms, to->fade.easing};
    if (from && !to)
        return ExpressionTransition{from->fade.out_ms, from->fade.easing};
    return std::nullopt;
}

std::map<std::string, float>
character_expression_weights(const std::map<std::string, float, std::less<>>& beneath,
                             const Model& model, const std::optional<CharacterExpressionFade>& fade)
{
    const auto base = [&](const std::string& name) {
        const auto value = beneath.find(name);
        return value == beneath.end() ? 0.f : value->second;
    };
    std::map<std::string, float> result;
    for (const auto& [name, weight] : model.expression_weights) {
        auto value = static_cast<float>(weight);
        if (model.character)
            if (const auto blend = model.character->expression_blends.find(name);
                blend != model.character->expression_blends.end())
                value = std::lerp(base(name), value, static_cast<float>(blend->second));
        result.insert_or_assign(name, value);
    }
    if (!fade)
        return result;
    if (fade->smoothed) {
        for (const auto& [name, value] : *fade->smoothed)
            result.insert_or_assign(name, value);
        return result;
    }
    for (const auto& [name, _] : fade->from)
        result.try_emplace(name, base(name));
    for (auto& [name, value] : result) {
        const auto from = fade->from.find(name);
        value =
            std::lerp(from == fade->from.end() ? base(name) : from->second, value, fade->progress);
    }
    return result;
}

Rect reflect_surface_uv(const StageSurfaceSource& source, Rect uv) noexcept
{
    if (source.flip_x) {
        uv.x += uv.width;
        uv.width = -uv.width;
    }
    if (source.flip_y) {
        uv.y += uv.height;
        uv.height = -uv.height;
    }
    return uv;
}

bool valid_stage_surface_size(const StageSurfaceSize& size) noexcept
{
    if (const auto* scale = std::get_if<StageSurfaceScale>(&size))
        return std::isfinite(scale->value) && scale->value > 0 && scale->value <= 2;
    const auto& fixed = std::get<StageSurfaceExtent>(size);
    return fixed.width > 0 && fixed.height > 0 && fixed.width <= max_stage_surface_axis &&
           fixed.height <= max_stage_surface_axis &&
           std::uint64_t{fixed.width} * fixed.height <= max_stage_surface_pixels;
}

DiagnosticResult<StageSurfaceExtent> resolve_stage_surface_extent(const StageSurfaceSize& size,
                                                                  double viewport_width,
                                                                  double viewport_height,
                                                                  std::uint32_t device_max_axis)
{
    using Result = DiagnosticResult<StageSurfaceExtent>;
    if (!valid_stage_surface_size(size))
        return Result::failure({"stage.surface_size_invalid", "Invalid Stage output surface size"});
    double width = 0, height = 0;
    if (const auto* scale = std::get_if<StageSurfaceScale>(&size)) {
        // Decimal scales are inexact, so do not let rounding error add a pixel.
        constexpr double exact = 1 - 1e-9;
        width = std::ceil(viewport_width * scale->value * exact);
        height = std::ceil(viewport_height * scale->value * exact);
    } else {
        const auto& fixed = std::get<StageSurfaceExtent>(size);
        width = fixed.width;
        height = fixed.height;
    }
    const double axis = std::min(device_max_axis, max_stage_surface_axis);
    if (!std::isfinite(width) || !std::isfinite(height) || width < 1 || height < 1)
        return Result::failure({"stage.surface_size_invalid", "Invalid Stage output viewport"});
    if (width > axis || height > axis)
        return Result::failure({"stage.surface_axis_limit",
                                "Stage output surface exceeds the supported texture axis"});
    if (width * height > static_cast<double>(max_stage_surface_pixels))
        return Result::failure(
            {"stage.surface_pixel_limit", "Stage output surface exceeds 16777216 pixels"});
    return Result::success({static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)});
}

Result<CanvasStageOutputFrame, Diagnostics>
evaluate_canvas_output(const MountedStage& stage, const StageOutputSnapshot& output,
                       Rect target_viewport, const StageDesiredState& desired,
                       const StageTransformSamples& finite, const StageTransformSamples& disposable,
                       const StageViewOverride* workspace_view)
{
    StageEvaluationSamples samples;
    samples.finite = finite;
    samples.disposable = disposable;
    return evaluate_canvas_output(stage, output, target_viewport, desired, samples, workspace_view);
}

Result<CanvasStageOutputFrame, Diagnostics>
evaluate_canvas_output(const MountedStage& stage, const StageOutputSnapshot& output,
                       Rect target_viewport, const StageDesiredState& desired,
                       const StageEvaluationSamples& samples,
                       const StageViewOverride* workspace_view, bool workspace_viewport)
{
    if (stage.space != StageSpace::Canvas2D || stage.key != output.stage ||
        !valid_rectangle(target_viewport))
        return fail<CanvasStageOutputFrame>("spatial.invalid_canvas_output",
                                            "Canvas output requires a matching Stage and viewport");
    bool visible = true;
    bool admits_input = false;
    if (const auto* viewport = std::get_if<ViewportOutput>(&output.target)) {
        if (!valid_output(*viewport))
            return fail<CanvasStageOutputFrame>("spatial.invalid_viewport",
                                                "Invalid normalized Stage viewport");
        const auto& bounds = viewport->bounds;
        target_viewport = {target_viewport.x + bounds.x * target_viewport.width,
                           target_viewport.y + bounds.y * target_viewport.height,
                           bounds.width * target_viewport.width,
                           bounds.height * target_viewport.height};
        visible = viewport->visible;
        admits_input = viewport->admits_input && visible;
    } else {
        admits_input = std::get<SurfaceOutput>(output.target).forward_input;
    }
    CanvasStageOutputFrame frame{stage.key, output.camera, target_viewport, admits_input, {}, {}};
    frame.tone_mapping = stage.tone_mapping;
    frame.color_pipeline = output.color_pipeline;
    frame.bloom = output.bloom;
    if (!visible)
        return Result<CanvasStageOutputFrame, Diagnostics>::success(std::move(frame));

    auto evaluated = evaluate_stage(stage, desired, samples);
    if (!evaluated)
        return Result<CanvasStageOutputFrame, Diagnostics>::failure(std::move(evaluated).error());
    const auto camera = std::ranges::find_if(
        stage.nodes, [&](const auto& node) { return node.occurrence == output.camera; });
    if (camera == stage.nodes.end())
        return fail<CanvasStageOutputFrame>("spatial.missing_camera", "Missing mounted Camera");
    const Canvas2D* projection = nullptr;
    const Camera* authored_lens = nullptr;
    for (const auto& attachment : camera->attachments)
        if (const auto* lens = std::get_if<Camera>(&attachment)) {
            authored_lens = lens;
            projection = std::get_if<Canvas2D>(&lens->projection);
        }
    if (workspace_view)
        projection = std::get_if<Canvas2D>(&workspace_view->projection);
    if (!projection)
        return fail<CanvasStageOutputFrame>("spatial.invalid_camera", "Canvas Camera is missing");
    auto sampled_projection = *projection;
    if (!workspace_view)
        sampled_projection = std::get<Canvas2D>(
            sampled_projection_of(sampled_projection, camera->occurrence, samples));
    sampled_projection.workspace_uniform_scale =
        workspace_viewport && std::holds_alternative<ViewportOutput>(output.target);
    projection = &sampled_projection;
    frame.camera_zoom = projection->zoom;
    const auto camera_index = static_cast<std::size_t>(camera - stage.nodes.begin());
    auto camera_world =
        workspace_view ? workspace_view->world : evaluated.value()[camera_index].transform.world;
    if (!workspace_view && !sampled_projection.workspace_uniform_scale && authored_lens)
        contain_canvas_camera(*authored_lens, *projection, camera_world);
    frame.projection = *projection;
    frame.camera_world = camera_world;
    if (!canvas_view_matrix(*projection, camera_world, target_viewport, 0, true))
        return fail<CanvasStageOutputFrame>("spatial.invalid_camera", "Invalid Canvas Camera pose");
    frame.evaluated_nodes = evaluated.value();

    std::map<StageOccurrenceId, bool> visibility;
    std::vector<StageDrawItem> ordering;
    ordering.reserve(stage.nodes.size());
    for (const auto& node : stage.nodes) {
        const auto parent = node.parent ? visibility.find(*node.parent) : visibility.end();
        if (node.parent && parent == visibility.end())
            return fail<CanvasStageOutputFrame>("spatial.invalid_parent",
                                                "Canvas parent must precede its child");
        const bool node_visible =
            sampled_visibility(node, samples) &&
            std::ranges::find(output.excluded, node.occurrence) == output.excluded.end();
        visibility.emplace(node.occurrence, node_visible && (!node.parent || parent->second));
        ordering.push_back({node.canvas});
    }
    auto sorted = stage_draw_order(stage.space, ordering);
    if (!sorted)
        return Result<CanvasStageOutputFrame, Diagnostics>::failure(std::move(sorted).error());
    std::vector<std::optional<Rect>> clips;
    if (uses_canvas_frames(stage)) {
        std::vector<Mat4> projected;
        projected.reserve(stage.nodes.size());
        for (std::size_t i = 0; i < stage.nodes.size(); ++i) {
            const auto& placement = stage.nodes[i].canvas;
            const auto view = canvas_view_matrix(*projection, camera_world, target_viewport,
                                                 placement.zpos, placement.zzoom);
            if (!view)
                return fail<CanvasStageOutputFrame>("spatial.invalid_parallax",
                                                    "Canvas node has invalid parallax depth");
            projected.push_back(multiply(*view, evaluated.value()[i].transform.world));
        }
        auto resolved = resolve_canvas_frames(stage, projected, frame.groups);
        if (!resolved)
            return Result<CanvasStageOutputFrame, Diagnostics>::failure(
                std::move(resolved).error());
        clips = std::move(resolved).value();
    }
    std::map<StageOccurrenceId, bool> expands_capture;
    for (const auto& node : stage.nodes) {
        if (!node.flatten)
            continue;
        const auto parameters = evaluate_stage_parameters(node, samples);
        auto& group = frame.groups[node.occurrence];
        const auto blur = parameters.find(stage_blur_parameter);
        group.blur_radius = blur == parameters.end()
                                ? stage_blur_radius(node.attachments)
                                : static_cast<float>(std::get<double>(blur->second));
        if (const auto* effects = stage_compositing(node.attachments); effects && effects->emission)
            apply_stage_parameters(group.emission.emplace(*effects->emission), parameters);
        if (const auto* mask = stage_visual_mask(node.attachments))
            apply_stage_parameters(group.visual_mask.emplace(*mask), parameters);
        if (const auto* deformation = stage_deformation(node.attachments))
            apply_stage_parameters(group.deformation.emplace(*deformation), parameters);
        expands_capture.emplace(node.occurrence,
                                group.blur_radius > 0 || group.deformation.has_value());
    }
    std::vector<std::vector<CanvasInputTarget>> input_by_node;
    for (const auto index : sorted.value()) {
        const auto& node = stage.nodes[index];
        const auto shown = visibility.find(node.occurrence);
        if (shown == visibility.end() || !shown->second)
            continue;
        const auto view = canvas_view_matrix(*projection, camera_world, target_viewport,
                                             node.canvas.zpos, node.canvas.zzoom);
        if (!view)
            return fail<CanvasStageOutputFrame>("spatial.invalid_parallax",
                                                "Canvas node has invalid parallax depth");
        const auto& world = evaluated.value()[index].transform.world;
        const auto projected = multiply(*view, world);
        std::vector<CanvasInputTarget> regions;
        for (std::size_t i = 0; i < node.attachments.size(); ++i) {
            const auto& attachment = node.attachments[i];
            if (const auto* visual = std::get_if<Visual>(&attachment)) {
                const auto& b = visual->bounds;
                const auto point = [&](float x, float y) {
                    const auto p = transform_point(projected, {x, y, 0});
                    return Vec2{p.x, p.y};
                };
                frame.sprites.push_back(
                    {node.occurrence,
                     i,
                     *visual,
                     {point(b.x, b.y), point(b.x + b.width, b.y),
                      point(b.x + b.width, b.y + b.height), point(b.x, b.y + b.height)},
                     node.canvas,
                     projected});
                apply_input_tint(frame.sprites.back().visual, node.occurrence, samples);
                if (!node.flatten) {
                    frame.sprites.back().blend_mode = stage_blend_mode(node.attachments);
                    frame.sprites.back().color_matrix = stage_color_matrix(node.attachments);
                    const auto parameters = evaluate_stage_parameters(node, samples);
                    if (const auto* effects = stage_compositing(node.attachments);
                        effects && effects->emission)
                        apply_stage_parameters(
                            frame.sprites.back().emission.emplace(*effects->emission), parameters);
                    if (const auto* mask = stage_visual_mask(node.attachments))
                        apply_stage_parameters(frame.sprites.back().visual_mask.emplace(*mask),
                                               parameters);
                    if (const auto* deformation = stage_deformation(node.attachments))
                        apply_stage_parameters(
                            frame.sprites.back().deformation.emplace(*deformation), parameters);
                }
                if (!clips.empty())
                    frame.sprites.back().clip = clips[index];
                // On a flattened Node the grid belongs to the group result.
                if (!node.flatten)
                    frame.sprites.back().grid_mesh = node.grid_mesh;
            } else if (const auto* text = std::get_if<StageText>(&attachment)) {
                const auto b = padded_text_bounds(*text, node.occurrence, samples);
                if (!valid_rectangle(b))
                    return fail<CanvasStageOutputFrame>("stage.text_bounds_invalid",
                                                        "Invalid padded Stage Text bounds");
                const auto point = [&](float x, float y) {
                    const auto p = transform_point(projected, {x, y, 0});
                    return Vec2{p.x, p.y};
                };
                frame.sprites.push_back(
                    {node.occurrence,
                     i,
                     Visual{.source = std::nullopt,
                            .material = std::nullopt,
                            .color = std::nullopt,
                            .bounds = b},
                     {point(b.x, b.y), point(b.x + b.width, b.y),
                      point(b.x + b.width, b.y + b.height), point(b.x, b.y + b.height)},
                     node.canvas,
                     projected,
                     *text});
                auto& draw = frame.sprites.back();
                if (!clips.empty())
                    draw.clip = clips[index];
                // Blur and deformation can bring off-screen text into view after capture.
                bool spreads = false;
                for (const auto* ancestor = &node; ancestor && !spreads;) {
                    const auto expansion = expands_capture.find(ancestor->occurrence);
                    spreads = expansion != expands_capture.end() && expansion->second;
                    const auto parent = ancestor->parent
                                            ? std::ranges::find(stage.nodes, *ancestor->parent,
                                                                &MountedStageNode::occurrence)
                                            : stage.nodes.end();
                    ancestor = parent == stage.nodes.end() ? nullptr : &*parent;
                }
                draw.text_culled = !spreads && outside_canvas(draw.corners, target_viewport);
            } else if (const auto* emitter = std::get_if<ParticleEmitter>(&attachment)) {
                const auto& b = particle_artwork_bounds;
                const auto point = [&](float x, float y) {
                    const auto p = transform_point(projected, {x, y, 0});
                    return Vec2{p.x, p.y};
                };
                frame.sprites.push_back(
                    {node.occurrence,
                     i,
                     Visual{.source = std::nullopt,
                            .material = std::nullopt,
                            .color = std::nullopt,
                            .bounds = b},
                     {point(b.x, b.y), point(b.x + b.width, b.y),
                      point(b.x + b.width, b.y + b.height), point(b.x, b.y + b.height)},
                     node.canvas,
                     projected});
                auto& draw = frame.sprites.back();
                draw.particles = emitter->local_space ? projected : *view;
                if (!node.flatten) {
                    draw.blend_mode = stage_blend_mode(node.attachments);
                    if (const auto* mask = stage_visual_mask(node.attachments))
                        apply_stage_parameters(draw.visual_mask.emplace(*mask),
                                               evaluate_stage_parameters(node, samples));
                }
                if (!clips.empty())
                    draw.clip = clips[index];
            } else if (const auto* region = std::get_if<InputRegion>(&attachment);
                       region && admits_input && sampled_region_admission(node, *region, samples)) {
                auto effective = *region;
                effective.admits_input = true;
                regions.push_back({node.occurrence, std::move(effective), world, *view});
            }
        }
        std::stable_sort(regions.begin(), regions.end(), [](const auto& a, const auto& b) {
            return region_order(a.region, b.region);
        });
        input_by_node.push_back(std::move(regions));
    }
    for (auto it = input_by_node.rbegin(); it != input_by_node.rend(); ++it)
        frame.regions.insert(frame.regions.end(), std::make_move_iterator(it->begin()),
                             std::make_move_iterator(it->end()));
    return Result<CanvasStageOutputFrame, Diagnostics>::success(std::move(frame));
}

Result<void, Diagnostics> validate_model_socket_targets(const MountedStage& stage,
                                                        const ModelPlayback& playback)
{
    if ((!playback.gaze() && playback.ik().empty()) ||
        std::ranges::none_of(stage.nodes, &MountedStageNode::follows_model))
        return Result<void, Diagnostics>::success();
    const auto follows = [&](const auto& matches) {
        return std::ranges::any_of(
            stage.nodes, [&](const auto& node) { return node.follows_model && matches(node); });
    };
    const auto cyclic = [&](const auto& target) {
        return std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, ModelStageNodeTarget>)
                    return follows(
                        [&](const auto& node) { return node.key.address == value.address; });
                else if constexpr (std::is_same_v<T, ModelAnchorTarget>)
                    return follows([&](const auto& node) {
                        return node.anchor && !node.key.address.terminal.empty() &&
                               node.key.address.terminal.back().text() == value.anchor.text();
                    });
                else if constexpr (std::is_same_v<T, ModelGazeActiveCamera>)
                    return follows([&](const auto& node) {
                        return std::ranges::any_of(stage.outputs, [&](const auto& output) {
                            return output.camera == node.key.address;
                        });
                    });
                else
                    return false;
            },
            target);
    };
    if ((playback.gaze() && cyclic(*playback.gaze())) ||
        std::ranges::any_of(playback.ik(), [&](const auto& ik) { return cyclic(ik.chain.target); }))
        return fail<void>("model.socket_target",
                          "Gaze and IK targets cannot follow a Model Socket.");
    return Result<void, Diagnostics>::success();
}

ModelPoseTargetContext model_pose_target_context(const MountedStage& stage,
                                                 std::span<const EvaluatedStageNode> settled,
                                                 StageOccurrenceId occurrence,
                                                 std::optional<StageOccurrenceId> camera)
{
    ModelPoseTargetContext result;
    const auto self = std::ranges::find(settled, occurrence, &EvaluatedStageNode::occurrence);
    if (self != settled.end())
        result.model_to_world = result.visual_model_to_world = self->transform.world;
    // A Model occurrence has one authoritative pose even when rendered in
    // multiple viewports. Choose the first visible authored viewport, not
    // the camera of whichever output happened to evaluate the pose first.
    for (const auto& output : stage.outputs) {
        const auto* viewport = std::get_if<ViewportOutput>(&output.target);
        if (!viewport || !viewport->visible)
            continue;
        const auto node = std::ranges::find_if(
            stage.nodes, [&](const auto& item) { return item.key.address == output.camera; });
        if (node != stage.nodes.end()) {
            camera = node->occurrence;
            break;
        }
    }
    // A target that follows a Model would depend on the pose being solved.
    if (camera && std::ranges::any_of(stage.nodes, [&](const auto& item) {
            return item.follows_model && item.occurrence == *camera;
        }))
        camera.reset();
    if (camera) {
        const auto sample = std::ranges::find(settled, *camera, &EvaluatedStageNode::occurrence);
        if (sample != settled.end())
            result.active_camera = transform_point(sample->transform.world, {});
    }
    result.resolve = [&stage, settled,
                      occurrence](const ModelIkTarget& target) -> std::optional<Vec3> {
        return std::visit(
            [&](const auto& value) -> std::optional<Vec3> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, ModelWorldPointTarget>)
                    return value.position;
                else {
                    const MountedStageNode* match = nullptr;
                    for (const auto& other : stage.nodes) {
                        bool matches = false;
                        if constexpr (std::is_same_v<T, ModelStageNodeTarget>)
                            matches = other.key.address == value.address;
                        else
                            matches =
                                other.anchor && !other.key.address.terminal.empty() &&
                                other.key.address.terminal.back().text() == value.anchor.text();
                        if (!matches)
                            continue;
                        if (match || other.occurrence == occurrence || other.follows_model)
                            return std::nullopt;
                        match = &other;
                    }
                    if (!match)
                        return std::nullopt;
                    const auto found = std::ranges::find(settled, match->occurrence,
                                                         &EvaluatedStageNode::occurrence);
                    return found == settled.end()
                               ? std::nullopt
                               : std::optional{transform_point(found->transform.world,
                                                               value.offset.value_or(Vec3{}))};
                }
            },
            target);
    };
    return result;
}

Result<WorldStageOutputFrame, Diagnostics>
evaluate_world_output(const MountedStage& stage, const StageOutputSnapshot& output,
                      Rect target_viewport, const StageDesiredState& desired,
                      const StageTransformSamples& finite, const StageTransformSamples& disposable,
                      const StageViewOverride* workspace_view)
{
    StageEvaluationSamples samples;
    samples.finite = finite;
    samples.disposable = disposable;
    return evaluate_world_output(stage, output, target_viewport, desired, samples, workspace_view);
}

Result<WorldStageOutputFrame, Diagnostics>
evaluate_world_output(const MountedStage& stage, const StageOutputSnapshot& output,
                      Rect target_viewport, const StageDesiredState& desired,
                      const StageEvaluationSamples& samples,
                      const StageViewOverride* workspace_view, const ModelSpringSampler* springs,
                      const ModelDampingSampler* damping, bool workspace_viewport,
                      bool retain_visual_model_poses, bool simulation_only)
{
    using Result = core::Result<WorldStageOutputFrame, Diagnostics>;
    if (stage.space != StageSpace::World3D || stage.key != output.stage ||
        !valid_rectangle(target_viewport))
        return fail<WorldStageOutputFrame>("spatial.invalid_world_output",
                                           "World output requires a matching Stage and viewport");
    bool visible = true;
    bool admits_input = false;
    if (const auto* viewport = std::get_if<ViewportOutput>(&output.target)) {
        if (!valid_output(*viewport))
            return fail<WorldStageOutputFrame>("spatial.invalid_viewport",
                                               "Invalid normalized Stage viewport");
        target_viewport = viewport_output_rect(*viewport, target_viewport);
        visible = viewport->visible;
        admits_input = visible && viewport->admits_input;
    } else {
        admits_input = std::get<SurfaceOutput>(output.target).forward_input;
    }
    // Resolve all targets from the same logical transform snapshot. Controller
    // transforms never participate in authoritative targeting; editor workspace
    // viewport drags (single or multi-select, in both the main workspace and the
    // toggleable Camera Preview inset) do so live gaze/IK previews track moved
    // nodes before commit.
    const bool needs_targets = std::ranges::any_of(
        stage.nodes, [&](const auto& node) { return model_needs_targets(node, samples); });
    std::vector<EvaluatedStageNode> target_nodes;
    ModelSocketPoses socket_poses;
    auto evaluated = evaluate_stage(stage, desired, samples, socket_poses,
                                    needs_targets ? &target_nodes : nullptr);
    if (!evaluated)
        return Result::failure(std::move(evaluated).error());
    const auto camera = std::ranges::find_if(
        stage.nodes, [&](const auto& node) { return node.occurrence == output.camera; });
    if (camera == stage.nodes.end())
        return fail<WorldStageOutputFrame>("spatial.missing_camera", "Missing mounted Camera");
    const Camera* lens = nullptr;
    for (const auto& attachment : camera->attachments)
        if (const auto* value = std::get_if<Camera>(&attachment))
            lens = value;
    if (!lens || std::holds_alternative<Canvas2D>(lens->projection))
        return fail<WorldStageOutputFrame>("spatial.invalid_camera", "Missing World Camera");
    auto projection = workspace_view
                          ? workspace_view->projection
                          : sampled_projection_of(lens->projection, camera->occurrence, samples);
    if (auto* orthographic = std::get_if<Orthographic3D>(&projection))
        orthographic->workspace_depth =
            workspace_viewport && std::holds_alternative<ViewportOutput>(output.target);
    const auto& camera_world =
        workspace_view ? workspace_view->world
                       : evaluated.value()[static_cast<std::size_t>(camera - stage.nodes.begin())]
                             .transform.world;
    const auto matrices = camera_matrices(projection, camera_world, target_viewport);
    if (!matrices)
        return fail<WorldStageOutputFrame>("spatial.invalid_camera", "Invalid World Camera pose");
    WorldStageOutputFrame frame{stage.key,  output.camera, target_viewport, admits_input,
                                projection, camera_world,  *matrices,       {},
                                {}};
    frame.tone_mapping = stage.tone_mapping;
    frame.color_pipeline = output.color_pipeline;
    if (!visible)
        return Result::success(std::move(frame));
    frame.evaluated_nodes = evaluated.value();
    std::map<StageOccurrenceId, bool> visibility;
    std::vector<StageDrawItem> ordering;
    for (std::size_t index = 0; index < stage.nodes.size(); ++index) {
        const auto& node = stage.nodes[index];
        const auto parent = node.parent ? visibility.find(*node.parent) : visibility.end();
        if (node.parent && parent == visibility.end())
            return fail<WorldStageOutputFrame>("spatial.invalid_parent",
                                               "World parent must precede its child");
        const bool node_visible =
            sampled_visibility(node, samples) &&
            std::ranges::find(output.excluded, node.occurrence) == output.excluded.end();
        const bool shown = node_visible && !evaluated.value()[index].socket_unresolved &&
                           (!node.parent || parent->second);
        visibility.emplace(node.occurrence, shown);
        if (!shown)
            continue;
        const auto& transform = evaluated.value()[index].transform;
        const auto world = billboard_matrix(transform.world, transform.local.billboard,
                                            camera_world, projection, transform.local.pivot);
        if (!world)
            return fail<WorldStageOutputFrame>("spatial.invalid_billboard",
                                               "Invalid evaluated World billboard");
        frame.evaluated_nodes[index].transform.world = *world;
        const LayoutSurface* layout_surface = nullptr;
        std::optional<Rect> panel;
        for (const auto& attachment : node.attachments)
            if (const auto* layout = std::get_if<LayoutSurface>(&attachment))
                layout_surface = layout;
        if (layout_surface)
            for (const auto& attachment : node.attachments)
                if (const auto* mesh = std::get_if<Mesh>(&attachment);
                    mesh && mesh->primitive == MeshPrimitive::Plane)
                    panel = Rect{-mesh->size.x / 2, -mesh->size.y / 2, mesh->size.x, mesh->size.y};
        const auto append_draw = [&](std::size_t attachment_index, auto attachment,
                                     WorldPrimitive shape, bool transparent, Vec3 center) {
            const auto depth = -transform_point(matrices->view, transform_point(*world, center)).z;
            const auto controller = samples.controllers.find(node.occurrence);
            const bool controller_transparent = controller != samples.controllers.end() &&
                                                controller->second.opacity &&
                                                *controller->second.opacity < 1.0;
            const auto* mask = stage_visual_mask(node.attachments);
            const bool blended = transparent || controller_transparent || mask ||
                                 transform.local.billboard != Billboard::None;
            ordering.push_back({node.canvas, depth, blended, transform.local.billboard});
            frame.draws.push_back(
                {node.occurrence, attachment_index, std::move(attachment), *world, shape, blended});
            frame.draws.back().blend_mode = stage_blend_mode(node.attachments);
            frame.draws.back().color_matrix = stage_color_matrix(node.attachments);
            if (const auto* effects = stage_compositing(node.attachments);
                effects && effects->emission)
                apply_stage_parameters(frame.draws.back().emission.emplace(*effects->emission),
                                       evaluate_stage_parameters(node, samples));
            if (mask)
                apply_stage_parameters(frame.draws.back().visual_mask.emplace(*mask),
                                       evaluate_stage_parameters(node, samples));
        };
        std::vector<WorldInputTarget> regions;
        for (std::size_t i = 0; i < node.attachments.size(); ++i) {
            const auto& attachment = node.attachments[i];
            if (const auto* visual = std::get_if<Visual>(&attachment)) {
                if (visual->base_visible || !visual->tracks.empty() || visual->expression_channel) {
                    const auto& b = visual->bounds;
                    auto sampled = *visual;
                    apply_input_tint(sampled, node.occurrence, samples);
                    append_draw(i, std::move(sampled), b, visual->transparent,
                                {b.x + b.width / 2, b.y + b.height / 2, 0});
                    frame.draws.back().grid_mesh = node.grid_mesh;
                    if (const auto* deformation = stage_deformation(node.attachments))
                        apply_stage_parameters(frame.draws.back().deformation.emplace(*deformation),
                                               evaluate_stage_parameters(node, samples));
                }
            } else if (const auto* model = std::get_if<Model>(&attachment)) {
                const auto parts = samples.models.find(node.occurrence);
                std::map<std::uint32_t, Mat4> local_poses;
                std::map<std::uint32_t, PreparedModelBounds> visual_bounds;
                const PreparedModel* prepared_model = nullptr;
                std::map<std::uint32_t, ModelMaterialExpressionSample> visual_materials;
                std::map<std::uint32_t, std::shared_ptr<const std::vector<Mat4>>> skin_palettes;
                std::set<std::uint32_t> hidden_model_nodes;
                ModelMorphPose visual_morphs, masked_morphs;
                float mouth_override = 0;
                if (const auto input = samples.model_pose_inputs.find(node.occurrence);
                    input != samples.model_pose_inputs.end()) {
                    if (!input->second || !input->second->model || !input->second->mesh_bounds)
                        return fail<WorldStageOutputFrame>("model.pose_invalid",
                                                           "Missing Model pose inputs.");
                    const auto& source = *input->second;
                    prepared_model = source.model.get();
                    auto targets = needs_targets
                                       ? model_pose_target_context(stage, target_nodes,
                                                                   node.occurrence, output.camera)
                                       : ModelPoseTargetContext{.model_to_world = *world};
                    targets.visual_model_to_world = *world;
                    targets.springs = springs;
                    targets.damping = damping;
                    if (const auto pointer = samples.model_pointer_targets.find(stage.key);
                        pointer != samples.model_pointer_targets.end())
                        targets.pointer = pointer->second;
                    if (model->playback_catalog &&
                        !std::ranges::includes(model->playback_catalog->blocked_tracking_nodes,
                                               model_spring_tracking_nodes(*prepared_model)))
                        return fail<WorldStageOutputFrame>(
                            "model.tracked_region_target",
                            "Compiled Model tracking exclusions omit prepared spring bones.");
                    auto visibility = model->node_visibility;
                    for (const auto& [index, visible] : source.node_visibility)
                        visibility.insert_or_assign(index, visible);
                    if (const auto controller = samples.controllers.find(node.occurrence);
                        controller != samples.controllers.end())
                        for (const auto& [index, visible] :
                             controller->second.model_node_visibility)
                            visibility.insert_or_assign(index, visible);
                    std::vector<std::uint32_t> pending;
                    for (const auto& [index, visible] : visibility) {
                        if (index >= source.model->nodes.size())
                            return fail<WorldStageOutputFrame>("model.pose_invalid",
                                                               "Invalid Model visibility node.");
                        if (!visible && hidden_model_nodes.insert(index).second)
                            pending.push_back(index);
                    }
                    while (!pending.empty()) {
                        const auto index = pending.back();
                        pending.pop_back();
                        for (const auto child : source.model->nodes[index].children) {
                            if (child >= source.model->nodes.size())
                                return fail<WorldStageOutputFrame>("model.pose_invalid",
                                                                   "Invalid Model node hierarchy.");
                            if (hidden_model_nodes.insert(child).second)
                                pending.push_back(child);
                        }
                    }
                    if (simulation_only) {
                        std::map<std::uint32_t, TransformOverride> disposable;
                        if (const auto controller = samples.controllers.find(node.occurrence);
                            controller != samples.controllers.end()) {
                            disposable = controller->second.model_clip_nodes;
                            for (const auto& [index, channels] : controller->second.model_nodes) {
                                auto& value = disposable[index];
                                if (channels.position)
                                    value.position = channels.position;
                                if (channels.rotation)
                                    value.rotation = channels.rotation;
                                if (channels.scale)
                                    value.scale = channels.scale;
                            }
                        }
                        if (const auto editor = samples.model_disposable.find(node.occurrence);
                            editor != samples.model_disposable.end()) {
                            for (const auto& [index, channels] : editor->second) {
                                auto& value = disposable[index];
                                if (channels.position)
                                    value.position = channels.position;
                                if (channels.rotation)
                                    value.rotation = channels.rotation;
                                if (channels.scale)
                                    value.scale = channels.scale;
                            }
                        }
                        const bool has_visual_simulation =
                            (prepared_model->spring_bones && springs) ||
                            (damping && (model->gaze || source.gaze || source.pointer_gaze ||
                                         !model->ik.empty() || !source.ik.empty()));
                        if (has_visual_simulation) {
                            auto evaluated = evaluate_sampled_model_pose(
                                *model, node.occurrence, samples, identity_matrix, disposable, true,
                                &targets, nullptr, nullptr, /*simulation_only=*/true);
                            if (!evaluated)
                                return Result::failure({evaluated.error()});
                        }
                        continue;
                    }
                    ModelHumanoidChannels gaze_channels;
                    std::optional<Vec3> authoritative_gaze_dir;
                    // A socket on this Model already solved the same pose.
                    const auto pose = [&]() -> DiagnosticResult<PreparedModelStaticPose> {
                        const auto solved = socket_poses.find(node.occurrence);
                        if (solved == socket_poses.end())
                            return evaluate_sampled_model_pose(
                                *model, node.occurrence, samples, identity_matrix, {}, false,
                                &targets, &gaze_channels, &authoritative_gaze_dir);
                        gaze_channels = std::move(solved->second.humanoid);
                        authoritative_gaze_dir = solved->second.gaze;
                        return DiagnosticResult<PreparedModelStaticPose>::success(
                            std::move(solved->second.pose));
                    }();
                    if (!pose)
                        return Result::failure({pose.error()});
                    if (authoritative_gaze_dir)
                        frame.authoritative_gaze_directions.insert_or_assign(
                            node.occurrence, *authoritative_gaze_dir);
                    if (model->playback_catalog && model->playback_catalog->parents) {
                        const auto& catalog = *model->playback_catalog;
                        std::set<std::uint32_t> included;
                        for (const auto& sample : pose.value().nodes)
                            included.insert(sample.node);
                        std::vector<std::optional<std::uint32_t>> actual(
                            source.model->nodes.size());
                        for (const auto index : included)
                            for (const auto child : source.model->nodes[index].children)
                                if (included.contains(child))
                                    actual[child] = index;
                        if (actual != *catalog.parents ||
                            std::ranges::any_of(catalog.gameplay_tracked_ancestors,
                                                [&](auto n) { return !included.contains(n); }))
                            return fail<WorldStageOutputFrame>(
                                "model.tracked_region_target",
                                "Compiled Model ancestry does not match prepared geometry.");
                    }
                    // All render draws use the disposable layer. Joint-tracked
                    // gameplay picking always retains the reconstructible pose.
                    std::optional<PreparedModelStaticPose> visual_pose;
                    bool disposable_morphs = false;
                    std::map<std::uint32_t, TransformOverride> disposable;
                    if (const auto controller = samples.controllers.find(node.occurrence);
                        controller != samples.controllers.end()) {
                        disposable = controller->second.model_clip_nodes;
                        for (const auto& [index, channels] : controller->second.model_nodes) {
                            auto& value = disposable[index];
                            if (channels.position)
                                value.position = channels.position;
                            if (channels.rotation)
                                value.rotation = channels.rotation;
                            if (channels.scale)
                                value.scale = channels.scale;
                        }
                        disposable_morphs =
                            !controller->second.model_clip_morphs.empty() ||
                            !controller->second.model_morph_weights.empty() ||
                            !controller->second.model_humanoid.expressions.empty() ||
                            controller->second.model_humanoid.look_at ||
                            controller->second.model_gaze ||
                            controller->second.model_pointer_gaze ||
                            !controller->second.model_ik.empty();
                    }
                    if (const auto editor = samples.model_disposable.find(node.occurrence);
                        editor != samples.model_disposable.end()) {
                        for (const auto& [index, channels] : editor->second) {
                            auto& value = disposable[index];
                            if (channels.position)
                                value.position = channels.position;
                            if (channels.rotation)
                                value.rotation = channels.rotation;
                            if (channels.scale)
                                value.scale = channels.scale;
                        }
                    }
                    if (!disposable.empty() || source.visual_clips || source.visual_clip_morphs ||
                        !source.humanoid.expressions.empty() || source.visual_humanoid ||
                        !gaze_channels.expressions.empty() || source.pointer_gaze ||
                        (prepared_model->spring_bones &&
                         (springs || samples.model_spring_rotations.contains(node.occurrence))) ||
                        !model->expression_weights.empty() || !source.expression_weights.empty() ||
                        source.character_expression_fade || disposable_morphs || model->gaze ||
                        source.gaze || !model->ik.empty() || !source.ik.empty() ||
                        !source.automatic_nodes.empty() || !source.blink_morphs.empty() ||
                        !source.automatic_morphs.empty() || !source.speech_morphs.empty() ||
                        !source.speech_fallback_morphs.empty() ||
                        !source.automatic_expressions.empty() || source.mouth.amount > 0 ||
                        samples.avatar_motion.contains(node.occurrence)) {
                        auto evaluated = evaluate_sampled_model_pose(
                            *model, node.occurrence, samples, identity_matrix, disposable, true,
                            &targets, &gaze_channels);
                        if (!evaluated)
                            return Result::failure({evaluated.error()});
                        visual_pose = std::move(evaluated).value();
                    }
                    auto morphs = evaluate_sampled_model_morphs(
                        *model, node.occurrence, samples, true, &gaze_channels, &visual_materials,
                        &masked_morphs, &mouth_override);
                    if (!morphs)
                        return Result::failure({morphs.error()});
                    visual_morphs = std::move(morphs).value();
                    for (const auto& local : (visual_pose ? *visual_pose : pose.value()).nodes) {
                        local_poses.emplace(local.node, local.world);
                        if (local.world_bounds)
                            visual_bounds.emplace(local.node, *local.world_bounds);
                    }
                    if (retain_visual_model_poses)
                        frame.visual_model_poses.emplace(
                            node.occurrence, visual_pose ? std::move(*visual_pose) : pose.value());
                    PreparedModelStaticPose world_pose;
                    for (const auto& local : pose.value().nodes) {
                        auto& sample = world_pose.nodes.emplace_back(
                            PreparedModelNodePose{local.node,
                                                  multiply(*world, local.world),
                                                  {},
                                                  false,
                                                  local.local,
                                                  local.local_trs});
                        if (!inverse_affine(sample.world))
                            return fail<WorldStageOutputFrame>("model.pose_invalid",
                                                               "Invalid Model world matrix.");
                        sample.mirrored = model_transform_mirrored(sample.world);
                        if (const auto mesh = source.model->nodes[local.node].mesh) {
                            const auto& prepared_node = source.model->nodes[local.node];
                            const bool deformed =
                                prepared_node.skin ||
                                !source.model->meshes[*mesh].morph_targets.empty();
                            // Deformed bounds already include joint and morph transforms.
                            // Keep the exact single-transform path for ordinary rigid meshes.
                            sample.world_bounds =
                                deformed
                                    ? (local.world_bounds
                                           ? transform_model_bounds(*local.world_bounds, *world)
                                           : std::nullopt)
                                    : transform_model_bounds(*(*source.mesh_bounds)[*mesh],
                                                             sample.world);
                            if (!sample.world_bounds)
                                return fail<WorldStageOutputFrame>("model.pose_invalid",
                                                                   "Invalid Model bounds.");
                            if (!world_pose.world_bounds)
                                world_pose.world_bounds = sample.world_bounds;
                            else
                                for (std::size_t axis = 0; axis < 3; ++axis) {
                                    world_pose.world_bounds->min[axis] =
                                        std::min(world_pose.world_bounds->min[axis],
                                                 sample.world_bounds->min[axis]);
                                    world_pose.world_bounds->max[axis] =
                                        std::max(world_pose.world_bounds->max[axis],
                                                 sample.world_bounds->max[axis]);
                                }
                        }
                    }
                    frame.model_poses.emplace(node.occurrence, std::move(world_pose));
                }
                if (parts == samples.models.end())
                    continue;
                for (auto part : *parts->second) {
                    if (hidden_model_nodes.contains(part.node))
                        continue;
                    if (const auto pose = local_poses.find(part.node); pose != local_poses.end())
                        part.local = pose->second;
                    if (prepared_model) {
                        const auto& prepared_node = prepared_model->nodes[part.node];
                        const auto& primitives = prepared_model->meshes[part.mesh].primitives;
                        if (part.primitive < primitives.size() &&
                            primitives[part.primitive].material) {
                            const auto& samples_by_slot = visual_materials;
                            const auto sample =
                                samples_by_slot.find(*primitives[part.primitive].material);
                            if (sample != samples_by_slot.end())
                                part.material_expression = sample->second;
                        }
                        if (prepared_node.skin && part.primitive < primitives.size() &&
                            primitives[part.primitive].has_skin_weights) {
                            part.skin = prepared_node.skin;
                            auto& palette = skin_palettes[*part.skin];
                            if (!palette) {
                                auto matrices = std::make_shared<std::vector<Mat4>>();
                                for (const auto& joint : prepared_model->skins[*part.skin].joints) {
                                    const auto joint_pose = local_poses.find(joint.node);
                                    // Joints with no influencing vertices may be outside the
                                    // selection.
                                    matrices->push_back(
                                        joint_pose == local_poses.end()
                                            ? identity_matrix
                                            : multiply(joint_pose->second, joint.inverse_bind));
                                }
                                palette = std::move(matrices);
                            }
                            part.skin_matrices = palette;
                            // A glTF skin's joint matrices already place vertices in Model-root
                            // space.
                            part.local = identity_matrix;
                            if (const auto bounds = visual_bounds.find(part.node);
                                bounds != visual_bounds.end())
                                part.bounds = bounds->second;
                        }
                    }
                    part.masked_morph_weights.clear();
                    part.mouth_override = 0;
                    for (const auto& [channel, weight] : visual_morphs) {
                        if (channel.node != part.node)
                            continue;
                        const auto yielding = masked_morphs.find(channel);
                        const bool splits = yielding != masked_morphs.end();
                        part.morph_weights.insert_or_assign(
                            channel.target, splits ? weight - yielding->second : weight);
                        if (splits)
                            part.masked_morph_weights.emplace(channel.target, yielding->second);
                    }
                    if (!part.masked_morph_weights.empty())
                        part.mouth_override = mouth_override;
                    if (prepared_model && !part.skin_matrices) {
                        // Primitive bounds remain mesh-local until draw.world is applied.
                        // Use the immutable per-primitive envelope, not a shared mesh center.
                        const auto widen = [&](std::uint32_t target, float weight) {
                            const auto& targets = prepared_model->meshes[part.mesh].morph_targets;
                            if (target >= targets.size())
                                return false;
                            const auto& delta = part.primitive_bounds
                                                    ? part.primitive_bounds->morph_deltas[target]
                                                    : targets[target].position_deltas;
                            if (!delta || weight == 0)
                                return true;
                            for (std::size_t axis = 0; axis < 3; ++axis) {
                                const auto a = delta->min[axis] * weight;
                                const auto b = delta->max[axis] * weight;
                                part.bounds.min[axis] += std::min(a, b);
                                part.bounds.max[axis] += std::max(a, b);
                            }
                            return true;
                        };
                        for (const auto* weights :
                             {&part.morph_weights, &part.masked_morph_weights})
                            for (const auto& [target, weight] : *weights)
                                if (!widen(target, weight))
                                    return fail<WorldStageOutputFrame>(
                                        "model.pose_invalid", "Invalid Model morph target.");
                    }
                    const auto& a = part.bounds.min;
                    const auto& b = part.bounds.max;
                    const auto matrix = multiply(*world, part.local);
                    const auto bounds = transform_model_bounds(part.bounds, matrix);
                    if (!bounds)
                        return fail<WorldStageOutputFrame>("model.pose_invalid",
                                                           "Invalid Model bounds.");
                    const auto& lo = bounds->min;
                    const auto& hi = bounds->max;
                    const Vec3 center{(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2,
                                      (lo[2] + hi[2]) / 2};
                    append_draw(i, part, InputBox{{a[0], a[1], a[2]}, {b[0], b[1], b[2]}},
                                part.blended, {});
                    frame.draws.back().shadows = model_shadow_participation(
                        *model, frame.draws.back().transparent, part.unlit);
                    frame.draws.back().world = matrix;
                    ordering.back().camera_depth = -transform_point(matrices->view, center).z;
                }
            } else if (const auto* mesh = std::get_if<Mesh>(&attachment)) {
                const auto& s = mesh->size;
                const WorldPrimitive shape =
                    mesh->primitive == MeshPrimitive::Plane
                        ? WorldPrimitive{Rect{-s.x / 2, -s.y / 2, s.x, s.y}}
                        : WorldPrimitive{InputBox{{-s.x / 2, -s.y / 2, -s.z / 2},
                                                  {s.x / 2, s.y / 2, s.z / 2}}};
                append_draw(i, *mesh, shape, mesh->transparent || panel.has_value(), {});
                frame.draws.back().grid_mesh = node.grid_mesh;
                if (const auto* deformation = stage_deformation(node.attachments);
                    deformation && !panel)
                    apply_stage_parameters(frame.draws.back().deformation.emplace(*deformation),
                                           evaluate_stage_parameters(node, samples));
                // Omitted Material is the legacy unlit Mesh path. The Engine3D
                // realization supplies effective slot shading when available.
                frame.draws.back().shadows = mesh_shadow_participation(
                    *mesh, frame.draws.back().transparent, !mesh->material || panel.has_value());
                if (panel && std::holds_alternative<Rect>(shape))
                    frame.draws.back().layout_surface = *layout_surface;
            } else if (const auto* text = std::get_if<StageText>(&attachment)) {
                const auto scale = static_cast<float>(1.0 / text->pixels_per_meter);
                const auto b = padded_text_bounds(*text, node.occurrence, samples);
                const Rect shape{b.x * scale, -(b.y + b.height) * scale, b.width * scale,
                                 b.height * scale};
                if (!valid_rectangle(shape))
                    return fail<WorldStageOutputFrame>("stage.text_bounds_invalid",
                                                       "Invalid padded Stage Text bounds");
                // Text sorts by node origin, independent of bounds or shader displacement.
                append_draw(i, *text, shape, true, {});
                frame.draws.back().text_culled = outside_world(shape, *world, *matrices);
            } else if (const auto* emitter = std::get_if<ParticleEmitter>(&attachment)) {
                // A pool sorts by its Node origin.
                append_draw(i, WorldParticles{emitter->local_space}, particle_artwork_bounds, true,
                            {});
            } else if (const auto* region = std::get_if<InputRegion>(&attachment);
                       region && admits_input && !evaluated.value()[index].socket_unresolved &&
                       sampled_region_admission(node, *region, samples)) {
                auto effective = *region;
                effective.admits_input = true;
                regions.push_back({node.occurrence, std::move(effective), *world, panel,
                                   evaluated.value()[index].socket_owner});
            }
        }
        // Resolve after all attachments, independent of attachment order. These
        // matrices contain only the authoritative Model pose, composed with
        // the Stage Node's own evaluated transform.
        // Imported geometry and its AABB never become implicit hit shapes.
        for (auto& region : regions) {
            if (!region.region.model_node)
                continue;
            const auto owner = std::ranges::find_if(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<Model>(attachment);
            });
            if (owner == node.attachments.end())
                return fail<WorldStageOutputFrame>("model.tracked_pose_missing",
                                                   "Tracked Input Region requires a Model.");
            const auto& catalog = std::get<Model>(*owner).playback_catalog;
            const auto ancestry = catalog
                                      ? model_tracking_ancestry(*catalog, *region.region.model_node)
                                      : std::nullopt;
            if (!ancestry || std::ranges::any_of(*ancestry, [&](auto index) {
                    return catalog->blocked_tracking_nodes.contains(index);
                }))
                return fail<WorldStageOutputFrame>("model.tracked_region_target",
                                                   "Invalid tracked Model Node ancestry.");
            const auto pose = frame.model_poses.find(node.occurrence);
            if (pose == frame.model_poses.end())
                return fail<WorldStageOutputFrame>("model.tracked_pose_missing",
                                                   "Tracked Input Region requires a Model pose.");
            const auto tracked = std::ranges::find(pose->second.nodes, *region.region.model_node,
                                                   &PreparedModelNodePose::node);
            if (tracked == pose->second.nodes.end())
                return fail<WorldStageOutputFrame>(
                    "model.tracked_pose_missing",
                    "Tracked Model Node is outside the evaluated occurrence.");
            region.world = tracked->world;
        }
        std::stable_sort(regions.begin(), regions.end(), [](const auto& a, const auto& b) {
            return region_order(a.region, b.region);
        });
        frame.regions.insert(frame.regions.end(), std::make_move_iterator(regions.begin()),
                             std::make_move_iterator(regions.end()));
    }
    auto sorted = stage_draw_order(stage.space, ordering);
    if (!sorted)
        return Result::failure(std::move(sorted).error());
    auto unsorted = std::move(frame.draws);
    frame.draws.reserve(unsorted.size());
    for (const auto index : sorted.value())
        frame.draws.push_back(std::move(unsorted[index]));
    // Use logical world transforms, not the camera-dependent billboard matrices.
    frame.lighting = evaluate_stage_lighting(stage, evaluated.value(), visibility, &samples);
    return Result::success(std::move(frame));
}

namespace {
Quaternion pose_rotation_product(Quaternion a, Quaternion b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y + a.y * b.w + a.z * b.x - a.x * b.z,
            a.w * b.z + a.z * b.w + a.x * b.y - a.y * b.x,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vec3 pose_difference(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

Vec3 pose_cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 pose_position(const Mat4& matrix) { return {matrix[12], matrix[13], matrix[14]}; }

void overlay_model_channels(TransformOverride& to, const TransformOverride& from)
{
    if (from.position)
        to.position = from.position;
    if (from.rotation)
        to.rotation = from.rotation;
    if (from.scale)
        to.scale = from.scale;
}

std::optional<ModelIkNodes> resolve_ik_binding(const PreparedModel& prepared,
                                               const ModelIkBinding& binding)
{
    if (const auto* nodes = std::get_if<ModelIkNodes>(&binding))
        return *nodes;
    if (!prepared.vrm)
        return std::nullopt;
    std::array<std::string_view, 3> names;
    switch (std::get<ModelHumanoidLimb>(binding)) {
    case ModelHumanoidLimb::LeftArm:
        names = {"leftUpperArm", "leftLowerArm", "leftHand"};
        break;
    case ModelHumanoidLimb::RightArm:
        names = {"rightUpperArm", "rightLowerArm", "rightHand"};
        break;
    case ModelHumanoidLimb::LeftLeg:
        names = {"leftUpperLeg", "leftLowerLeg", "leftFoot"};
        break;
    case ModelHumanoidLimb::RightLeg:
        names = {"rightUpperLeg", "rightLowerLeg", "rightFoot"};
        break;
    default:
        return std::nullopt;
    }
    std::array<std::uint32_t, 3> indices{};
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto* bone = vrm::find_bone(prepared.vrm->humanoid, names[i]);
        if (!bone)
            return std::nullopt;
        indices[i] = bone->node;
    }
    return ModelIkNodes{indices[0], indices[1], indices[2]};
}

std::optional<std::vector<Transform>> dense_constraint_pose(const PreparedModel& prepared,
                                                            const PreparedModelStaticPose& pose)
{
    std::vector<Transform> result;
    result.reserve(prepared.nodes.size());
    for (const auto& node : prepared.nodes) {
        const auto local = node.rest_trs ? node.rest_trs : decompose_model_rest_matrix(node.local);
        if (!local)
            return std::nullopt;
        result.push_back(*local);
    }
    for (const auto& node : pose.nodes) {
        if (node.node >= result.size() || !node.local_trs)
            return std::nullopt;
        result[node.node] = *node.local_trs;
    }
    return result;
}

template<class Apply>
bool compose_motion_clips(const Model& model, const ModelPoseInputs& source,
                          const StageEvaluationSamples& samples, StageOccurrenceId occurrence,
                          Apply&& apply)
{
    const auto avatar = samples.avatar_motion.find(occurrence);
    if (avatar == samples.avatar_motion.end() || avatar->second.clips.empty())
        return true;
    constexpr auto layers = model_layer_count;
    const auto& clips = avatar->second.clips;
    for (std::uint8_t layer = 0; layer < layers; ++layer) {
        const bool finite = std::ranges::any_of(clips, [&](const auto& clip) {
            return clip.finite && clip.sample.clip.layer == layer;
        });
        for (bool additive : {false, true}) {
            for (std::size_t i = 0; i < clips.size(); ++i) {
                const auto& [sample, is_finite] = clips[i];
                if (sample.clip.layer != layer || sample.clip.additive != additive ||
                    is_finite != finite)
                    continue;
                double remaining = 1.;
                if (!additive)
                    for (std::size_t j = i + 1; j < clips.size(); ++j) {
                        const auto& next = clips[j];
                        if (next.finite == finite && next.sample.clip.layer == layer &&
                            !next.sample.clip.additive)
                            remaining -= next.sample.weight;
                    }
                const double weight = remaining > 0 ? std::min(1., sample.weight / remaining) : 0.;
                if (weight == 0)
                    continue;
                const auto& libraries =
                    is_finite ? samples.finite_motion_libraries : source.animation_libraries;
                auto request = resolve_motion_model_clip(model, sample.clip, weight);
                if (!request || !libraries.contains(sample.clip.asset))
                    return false;
                ModelPlayback playback;
                auto id = playback.play(*model.playback_catalog, std::move(request).value());
                if (!id || !playback.seek(id.value(), sample.seconds) ||
                    !apply(playback, layer, libraries))
                    return false;
            }
        }
    }
    return true;
}

} // namespace

DiagnosticResult<PreparedModelStaticPose> evaluate_sampled_model_pose(
    const Model& model, StageOccurrenceId occurrence, const StageEvaluationSamples& samples,
    const Mat4& world, const std::map<std::uint32_t, TransformOverride>& disposable, bool visual,
    const ModelPoseTargetContext* targets, ModelHumanoidChannels* humanoid,
    std::optional<Vec3>* authoritative_gaze_dir, bool simulation_only)
{
    if (humanoid)
        *humanoid = {};
    if (authoritative_gaze_dir)
        authoritative_gaze_dir->reset();
    const auto input = samples.model_pose_inputs.find(occurrence);
    if (input == samples.model_pose_inputs.end() || !input->second || !input->second->model ||
        !input->second->mesh_bounds)
        return DiagnosticResult<PreparedModelStaticPose>::failure(
            {"model.pose_invalid", "Missing Model pose inputs."});
    const auto& source = *input->second;
    if ((!model.expression_weights.empty() || !source.expression_weights.empty()) &&
        (!source.model->vrm ||
         std::ranges::any_of(model.expression_weights,
                             [&](const auto& entry) {
                                 return !source.model->vrm->expressions.contains(entry.first);
                             }) ||
         std::ranges::any_of(source.expression_weights, [&](const auto& entry) {
             return !source.model->vrm->expressions.contains(entry.first);
         })))
        return DiagnosticResult<PreparedModelStaticPose>::failure(
            {"model.invalid_expression", "Model expression is unavailable on the prepared rig."});
    const auto layer = [&](const StageEvaluationSamples::ModelMotionSamples& values)
        -> const std::map<std::uint32_t, TransformOverride>& {
        static const std::map<std::uint32_t, TransformOverride> empty;
        const auto found = values.find(occurrence);
        return found == values.end() ? empty : found->second;
    };
    auto replace = layer(samples.model_motion_replace);
    for (const auto& [index, finite] : layer(samples.model_motion_finite)) {
        auto& value = replace[index];
        if (finite.position)
            value.position = finite.position;
        if (finite.rotation)
            value.rotation = finite.rotation;
        if (finite.scale)
            value.scale = finite.scale;
    }
    ModelMorphPose initial_morphs;
    if (!simulation_only) {
        auto morphs = evaluate_sampled_model_morphs(model, occurrence, samples, visual);
        if (!morphs)
            return DiagnosticResult<PreparedModelStaticPose>::failure(morphs.error());
        initial_morphs = std::move(morphs).value();
    }
    auto final = disposable;
    if (visual)
        for (const auto& [index, channels] : source.automatic_nodes) {
            auto& value = final[index];
            if (channels.position)
                value.position = channels.position;
            if (channels.rotation)
                value.rotation = channels.rotation;
            if (channels.scale)
                value.scale = channels.scale;
        }
    const auto& prepared = *source.model;
    const auto spring_sample = samples.model_spring_rotations.find(occurrence);
    const bool apply_springs =
        visual && prepared.spring_bones &&
        ((targets && targets->springs) || spring_sample != samples.model_spring_rotations.end());
    const auto& base_clips = visual && source.visual_clips ? *source.visual_clips : source.clips;
    std::optional<ModelClipPose> motion_clips;
    auto channels = visual && source.visual_humanoid ? *source.visual_humanoid : source.humanoid;
    if ((visual || authoritative_gaze_dir) &&
        !compose_motion_clips(
            model, source, samples, occurrence,
            [&](const auto& playback, auto layer, const auto& libraries) {
                if (visual) {
                    auto lower = motion_clips          ? std::move(*motion_clips)
                                 : !base_clips.empty() ? base_clips
                                                       : ModelClipPose(prepared.nodes.size());
                    auto pose = playback.compose_clip_layer(prepared, source.evaluator, layer,
                                                            std::move(lower), false, libraries);
                    if (!pose)
                        return false;
                    motion_clips = std::move(pose);
                }
                auto animated = playback.sample_humanoid(prepared, libraries, false, layer,
                                                         std::move(channels));
                if (!animated)
                    return false;
                channels = std::move(*animated);
                return true;
            }))
        return DiagnosticResult<PreparedModelStaticPose>::failure(
            {"motion.clip_sample", "Cannot sample Motion Track Model Clip."});
    const auto& clips = motion_clips ? *motion_clips : base_clips;
    const auto controller =
        visual ? samples.controllers.find(occurrence) : samples.controllers.end();
    const auto* visual_controller =
        controller == samples.controllers.end() ? nullptr : &controller->second;
    if (visual_controller && visual_controller->model_humanoid.look_at)
        channels.look_at = visual_controller->model_humanoid.look_at;
    const auto& ik = visual_controller && !visual_controller->model_ik.empty()
                         ? visual_controller->model_ik
                     : source.ik.empty() ? model.ik
                                         : source.ik;
    auto gaze = source.gaze ? std::visit([](const auto& value) -> ModelGazeTarget { return value; },
                                         *source.gaze)
                : model.gaze ? std::optional<ModelGazeTarget>{model.gaze->target}
                             : std::nullopt;
    auto gaze_settings = source.gaze  ? source.gaze_settings.value_or(ModelGazeSettings{})
                         : model.gaze ? model.gaze->settings()
                                      : ModelGazeSettings{};
    auto gaze_smooth = source.gaze  ? source.gaze_smooth_ms
                       : model.gaze ? model.gaze->smooth_ms
                                    : std::nullopt;
    if (visual_controller && visual_controller->model_gaze) {
        gaze = visual_controller->model_gaze->target;
        gaze_settings = visual_controller->model_gaze->settings();
        gaze_smooth = visual_controller->model_gaze->smooth_ms;
    }
    const bool pointer =
        visual &&
        (source.pointer_gaze || (visual_controller && visual_controller->model_pointer_gaze)) &&
        targets && targets->pointer;
    if (pointer) {
        const auto& active_pointer = visual_controller && visual_controller->model_pointer_gaze
                                         ? *visual_controller->model_pointer_gaze
                                         : *source.pointer_gaze;
        gaze_smooth = active_pointer.smooth_ms;
        gaze_settings = active_pointer.settings();
    }
    const auto avatar_motion = samples.avatar_motion.find(occurrence);
    const bool animated_eyes =
        avatar_motion != samples.avatar_motion.end() && avatar_motion->second.has_eyes;
    if (animated_eyes) {
        const auto base = gaze_settings.effective_eye_offset();
        gaze_settings.eye_offset_deg =
            ModelGazeEyeOffset{base.yaw_deg + avatar_motion->second.eyes.yaw_deg,
                               base.pitch_deg + avatar_motion->second.eyes.pitch_deg};
        if (!gaze && !channels.look_at)
            gaze = ModelGazeNone{};
    }
    const bool none_with_eye_offset = !pointer && gaze &&
                                      std::holds_alternative<ModelGazeNone>(*gaze) &&
                                      gaze_settings.eye_offset_deg.has_value();
    const auto eye_offset = gaze_settings.effective_eye_offset();
    const std::array<float, 3> gaze_weights{gaze_settings.effective_chest_weight(),
                                            gaze_settings.effective_neck_weight(),
                                            gaze_settings.effective_head_weight()};
    const auto damp = [&](ModelDampingKey key, ModelDampingValue value,
                          std::optional<std::uint32_t> smooth) -> ModelDampingValue {
        if (!visual || (animated_eyes && (key.first == ModelDampingPhase::Eye ||
                                          key.first == ModelDampingPhase::Expression)))
            return value;
        if (targets && targets->damping)
            return (*targets->damping)(occurrence, key, value, smooth);
        if (smooth && *smooth)
            if (const auto cached = samples.model_damping.find(occurrence);
                cached != samples.model_damping.end())
                if (const auto sample = cached->second.find(key); sample != cached->second.end())
                    return sample->second;
        return value;
    };
    if (ik.empty() && !gaze && !channels.look_at && !pointer && prepared.constraints.empty() &&
        !apply_springs) {
        if (!visual && authoritative_gaze_dir)
            *authoritative_gaze_dir = Vec3{0, 0, 1};
        if (simulation_only)
            return DiagnosticResult<PreparedModelStaticPose>::success({});
        return evaluate_model_pose(prepared, *source.mesh_bounds, model.occurrence, world, clips,
                                   source.desired, replace, layer(samples.model_motion_additive),
                                   final, initial_morphs);
    }
    using R = DiagnosticResult<PreparedModelStaticPose>;
    const auto invalid = [](const char* message) {
        return R::failure({"model.humanoid_pose_invalid", message});
    };
    std::map<std::uint32_t, TransformOverride> solved;
    const auto compose = [&](const Mat4& root,
                             const std::map<std::uint32_t, TransformOverride>& overrides,
                             const ModelMorphPose& weights, bool compute_bounds) {
        return evaluate_model_pose(prepared, *source.mesh_bounds, model.occurrence, root, clips,
                                   source.desired, replace, layer(samples.model_motion_additive),
                                   overrides, weights, compute_bounds);
    };
    auto pose = compose(identity_matrix, solved, initial_morphs, /*compute_bounds=*/false);
    if (!pose)
        return pose;
    // Keep the upstream local matrices and selected hierarchy. IK/aim can
    // update multiple chains without rebuilding joint envelopes or bounds
    // after every correction; only the final pose needs full geometry work.
    const auto missing = prepared.nodes.size();
    std::vector<std::size_t> selected(missing, missing);
    std::vector<std::size_t> parents(missing, missing);
    struct LocalSample {
        Mat4 matrix;
        std::optional<Transform> trs;
    };
    std::vector<LocalSample> upstream;
    upstream.reserve(pose.value().nodes.size());
    for (std::size_t i = 0; i < pose.value().nodes.size(); ++i) {
        const auto& node = pose.value().nodes[i];
        selected[node.node] = i;
        upstream.push_back({node.local, node.local_trs});
    }
    for (const auto& node : pose.value().nodes)
        for (const auto child : prepared.nodes[node.node].children)
            if (selected[child] != missing)
                parents[child] = node.node;
    const auto inverse = inverse_affine(targets ? targets->model_to_world : world);
    if (!inverse)
        return invalid("Invalid Model target-space transform.");
    const auto resolve_world_target = [&](const ModelIkTarget& target) -> std::optional<Vec3> {
        if (const auto* position = std::get_if<ModelWorldPointTarget>(&target))
            return position->position;
        if (targets && targets->resolve)
            return targets->resolve(target);
        return std::nullopt;
    };
    const auto resolve_target = [&](const ModelIkTarget& target) -> std::optional<Vec3> {
        const auto point = resolve_world_target(target);
        return point ? std::optional{transform_point(*inverse, *point)} : std::nullopt;
    };
    std::optional<Vec3> gaze_world;
    if (pointer)
        gaze_world = targets->pointer;
    else if (gaze)
        gaze_world = std::visit(
            [&](const auto& value) -> std::optional<Vec3> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, ModelGazeActiveCamera>)
                    return targets ? targets->active_camera : std::nullopt;
                else if constexpr (std::is_same_v<T, ModelGazeNone> ||
                                   std::is_same_v<T, ModelGazePointer>)
                    return std::nullopt;
                else
                    return resolve_world_target(ModelIkTarget{value});
            },
            *gaze);
    const bool visual_gaze =
        gaze_world && (pointer || (visual_controller && visual_controller->model_gaze));
    std::vector<std::uint32_t> gaze_changes;
    const auto find = [&](std::uint32_t node) -> const PreparedModelNodePose* {
        return node < selected.size() && selected[node] != missing
                   ? &pose.value().nodes[selected[node]]
                   : nullptr;
    };
    const auto ancestor = [&](std::uint32_t parent, std::uint32_t child) {
        if (child >= parents.size())
            return false;
        for (auto p = parents[child]; p != missing; p = parents[p])
            if (p == parent)
                return true;
        return false;
    };
    const auto writable = [&](std::uint32_t node) {
        return !model.playback_catalog || (node < model.playback_catalog->writable.size() &&
                                           model.playback_catalog->writable[node]);
    };
    const auto rotate = [&](std::uint32_t node, Quaternion correction, ModelDampingPhase phase,
                            std::optional<std::uint32_t> smooth) {
        const auto* sample = find(node);
        if (!sample || !sample->local_trs || !writable(node))
            return false;
        correction = std::get<Quaternion>(damp({phase, node}, correction, smooth));
        const auto rotation = pose_rotation_product(sample->local_trs->rotation, correction);
        solved[node].rotation = rotation;
        if (visual_gaze && (phase == ModelDampingPhase::Aim || phase == ModelDampingPhase::Eye) &&
            rotation != sample->local_trs->rotation)
            gaze_changes.push_back(node);
        return true;
    };
    const auto refresh = [&]() {
        for (std::size_t i = 0; i < pose.value().nodes.size(); ++i) {
            auto& node = pose.value().nodes[i];
            node.local = upstream[i].matrix;
            node.local_trs = upstream[i].trs;
            if (const auto override = solved.find(node.node); override != solved.end()) {
                const auto rest =
                    node.local_trs ? node.local_trs : decompose_model_rest_matrix(node.local);
                const auto evaluated =
                    rest ? evaluate_transform(*rest, override->second, {}, {}) : std::nullopt;
                if (!evaluated || !writable(node.node))
                    return false;
                node.local = evaluated->world;
                node.local_trs = evaluated->local;
            }
            const auto parent = parents[node.node];
            node.world = parent == missing
                             ? node.local
                             : multiply(pose.value().nodes[selected[parent]].world, node.local);
            if (!inverse_affine(node.world))
                return false;
        }
        return true;
    };
    for (std::size_t chain_index = 0; chain_index < ik.size(); ++chain_index) {
        const auto& intent = ik[chain_index];
        const auto phase = static_cast<ModelDampingPhase>(chain_index);
        const auto& chain = intent.chain;
        const auto nodes = resolve_ik_binding(prepared, chain.binding);
        if (!nodes)
            return invalid("Invalid Model IK binding.");
        const auto target = resolve_target(chain.target);
        if (!target)
            continue; // Missing/self target is neutral.
        const auto* start = find(nodes->start);
        const auto* mid = find(nodes->mid);
        const auto* end = find(nodes->end);
        if (!start || !mid || !end || !source.ik_evaluator.two_bone || !writable(nodes->start) ||
            !writable(nodes->mid) || !ancestor(nodes->start, nodes->mid) ||
            !ancestor(nodes->mid, nodes->end))
            return invalid("Model IK chain or evaluator is unavailable.");
        const auto mid_inverse = inverse_affine(mid->world);
        if (!mid_inverse)
            return invalid("Invalid Model IK joint transform.");
        const auto a = pose_position(start->world);
        const auto b = pose_position(mid->world);
        const auto c = pose_position(end->world);
        auto axis = transform_vector(*mid_inverse,
                                     pose_cross(pose_difference(b, a), pose_difference(c, b)));
        if (std::hypot(axis.x, axis.y, axis.z) < 1e-6f)
            axis = {0, 0, 1};
        const auto corrections =
            source.ik_evaluator.two_bone({.start = start->world,
                                          .mid = mid->world,
                                          .end = end->world,
                                          .target = *target,
                                          .pole = chain.pole.value_or(pose_difference(b, a)),
                                          .mid_axis = axis,
                                          .weight = chain.weight,
                                          .twist_angle_deg = chain.twist_angle_deg,
                                          .soften = chain.soften});
        if (!corrections || !rotate(nodes->start, corrections->start, phase, intent.smooth_ms) ||
            !rotate(nodes->mid, corrections->mid, phase, intent.smooth_ms) || !refresh())
            return invalid("Model IK evaluation failed.");
    }
    std::optional<std::vector<Transform>> before_constraints;
    const auto apply_base_constraints = [&]() -> const char* {
        if (prepared.constraints.empty())
            return nullptr;
        before_constraints = dense_constraint_pose(prepared, pose.value());
        if (!before_constraints)
            return "Invalid VRM pre-constraint pose.";
        const auto constrained = vrm::evaluate_constraints(prepared, *before_constraints);
        if (!constrained)
            return "VRM node constraint evaluation failed.";
        for (const auto& constraint : prepared.constraints)
            if (find(constraint.node)) {
                if (!writable(constraint.node) || !find(constraint.source))
                    return "VRM constraint references an excluded or locked node.";
                solved[constraint.node].rotation = (*constrained)[constraint.node].rotation;
            }
        return nullptr;
    };
    // Visual gaze follows the displayed root and constrained Model pose after
    // disposable overrides. Only constraints with changed inputs run again.
    if (visual_gaze) {
        if (const auto* error = apply_base_constraints())
            return invalid(error);
        for (const auto& [node, value] : final)
            overlay_model_channels(solved[node], value);
        if ((!final.empty() || before_constraints) && !refresh())
            return invalid("Visual gaze upstream recomposition failed.");
    }
    const auto gaze_inverse =
        visual_gaze && targets ? inverse_affine(targets->visual_model_to_world) : inverse;
    if (!gaze_inverse)
        return invalid("Invalid Model visual gaze target-space transform.");
    ModelHumanoidChannels gaze_channels;
    if (gaze || channels.look_at || pointer) {
        auto target =
            gaze_world ? std::optional{transform_point(*gaze_inverse, *gaze_world)} : std::nullopt;
        if (!visual && authoritative_gaze_dir) {
            constexpr float degrees = 180.f / std::numbers::pi_v<float>;
            constexpr float radians = std::numbers::pi_v<float> / 180.f;
            const auto from_angles = [&](float yaw_deg, float pitch_deg) -> Vec3 {
                const float yaw = yaw_deg * radians;
                const float pitch = pitch_deg * radians;
                return {std::sin(yaw) * std::cos(pitch), -std::sin(pitch),
                        std::cos(yaw) * std::cos(pitch)};
            };
            const auto angles_of = [&](Vec3 v) -> std::pair<float, float> {
                if (std::hypot(v.x, v.y, v.z) > 1e-8f)
                    return {std::atan2(v.x, v.z) * degrees,
                            std::atan2(-v.y, std::hypot(v.x, v.z)) * degrees};
                return {0.f, 0.f};
            };
            std::optional<std::pair<float, float>> base_angles;
            if (target) {
                if (prepared.vrm) {
                    if (const auto* head_bone = vrm::find_bone(prepared.vrm->humanoid, "head"))
                        if (const auto* head = find(head_bone->node)) {
                            const auto origin =
                                prepared.vrm->look_at
                                    ? transform_point(head->world,
                                                      prepared.vrm->look_at->offset_from_head)
                                    : pose_position(head->world);
                            const auto rest = head_bone->rest_world_orientation;
                            const Vec3 v{target->x - origin.x, target->y - origin.y,
                                         target->z - origin.z};
                            const auto q = local_matrix(
                                Transform{.rotation = {-rest.x, -rest.y, -rest.z, rest.w}});
                            if (q)
                                base_angles = angles_of(transform_vector(*q, v));
                        }
                } else if (model.gaze_binding) {
                    if (const auto* head = find(model.gaze_binding->head)) {
                        Quaternion rest{};
                        for (auto index = static_cast<std::size_t>(model.gaze_binding->head);
                             index != missing; index = parents[index]) {
                            const auto& node_rest = prepared.nodes[index].rest_trs;
                            if (!node_rest)
                                break;
                            rest = pose_rotation_product(node_rest->rotation, rest);
                        }
                        const auto origin = pose_position(head->world);
                        const Vec3 v{target->x - origin.x, target->y - origin.y,
                                     target->z - origin.z};
                        const auto q = local_matrix(
                            Transform{.rotation = {-rest.x, -rest.y, -rest.z, rest.w}});
                        if (q)
                            base_angles = angles_of(transform_vector(*q, v));
                    }
                }
            } else if (channels.look_at && (!gaze || none_with_eye_offset)) {
                if (const auto dir = local_matrix(Transform{.rotation = *channels.look_at}))
                    base_angles = angles_of(transform_vector(*dir, {0, 0, 1}));
            } else if (prepared.vrm || model.gaze_binding) {
                base_angles = std::pair{0.f, 0.f};
            }
            if (base_angles) {
                const float yaw = base_angles->first + std::clamp(eye_offset.yaw_deg,
                                                                  -model_gaze_eye_offset_limit_deg,
                                                                  model_gaze_eye_offset_limit_deg);
                const float pitch =
                    base_angles->second + std::clamp(eye_offset.pitch_deg,
                                                     -model_gaze_eye_offset_limit_deg,
                                                     model_gaze_eye_offset_limit_deg);
                *authoritative_gaze_dir = from_angles(yaw, pitch);
            }
        }
        if (target && !prepared.vrm) {
            if (!model.gaze_binding || !source.ik_evaluator.aim)
                return invalid("Gaze requires an explicit head binding and aim evaluator.");
            const auto& binding = *model.gaze_binding;
            if ((binding.neck && !ancestor(*binding.neck, binding.head)) ||
                (binding.chest && !ancestor(*binding.chest, binding.neck.value_or(binding.head))))
                return invalid("Explicit gaze binding is not an ancestral chain.");
            const std::array<std::optional<std::uint32_t>, 3> joints{binding.chest, binding.neck,
                                                                     binding.head};
            ModelAimInput aim{.joints = {}, .target = *target};
            for (std::size_t i = 0; i < joints.size(); ++i) {
                if (!joints[i])
                    continue;
                const auto* joint = find(*joints[i]);
                if (!joint || !writable(*joints[i]))
                    return invalid("Invalid explicit gaze joint.");
                aim.joints[i] = ModelAimJoint{.joint = joint->world,
                                              .weight = gaze_weights[i],
                                              .max_yaw_deg = i == 2 ? 60.f : 25.f,
                                              .max_pitch_deg = i == 2 ? 45.f : 15.f};
            }
            const auto corrections = source.ik_evaluator.aim(aim);
            if (!corrections)
                return invalid("Explicit gaze aim evaluation failed.");
            for (std::size_t i = 0; i < joints.size(); ++i)
                if ((*corrections)[i] &&
                    (!joints[i] ||
                     !rotate(*joints[i], *(*corrections)[i], ModelDampingPhase::Aim, gaze_smooth)))
                    return invalid("Invalid explicit gaze correction.");
            if (!refresh())
                return invalid("Explicit gaze recomposition failed.");
        }
        if (prepared.vrm &&
            (target || (!gaze && !pointer && channels.look_at) || none_with_eye_offset)) {
            const auto& avatar = *prepared.vrm;
            const auto* head_bone = vrm::find_bone(avatar.humanoid, "head");
            if (!head_bone || !find(head_bone->node))
                return invalid("Missing Model gaze head.");
            if (target) {
                if (!source.ik_evaluator.aim)
                    return invalid("Model gaze aim evaluator is unavailable.");
                ModelAimInput aim{.joints = {}, .target = *target};
                std::array<const PreparedHumanoidBone*, 3> bones{
                    vrm::find_bone(avatar.humanoid, "chest"),
                    vrm::find_bone(avatar.humanoid, "neck"), head_bone};
                if (!bones[0])
                    bones[0] = vrm::find_bone(avatar.humanoid, "upperChest");
                for (std::size_t i = 0; i < bones.size(); ++i) {
                    if (!bones[i])
                        continue;
                    const auto* joint = find(bones[i]->node);
                    if (!joint || !writable(bones[i]->node))
                        return invalid("Invalid Model gaze aim joint.");
                    const auto rest =
                        local_matrix(Transform{.rotation = bones[i]->rest_world_orientation});
                    const auto inv_rest = rest ? inverse_affine(*rest) : std::nullopt;
                    if (!inv_rest)
                        return invalid("Invalid Model gaze rest orientation.");
                    aim.joints[i] = ModelAimJoint{.joint = joint->world,
                                                  .forward = transform_vector(*inv_rest, {0, 0, 1}),
                                                  .up = transform_vector(*inv_rest, {0, 1, 0}),
                                                  .weight = gaze_weights[i],
                                                  .max_yaw_deg = i == 2 ? 60.f : 25.f,
                                                  .max_pitch_deg = i == 2 ? 45.f : 15.f};
                }
                const auto corrections = source.ik_evaluator.aim(aim);
                if (!corrections)
                    return invalid("Model gaze aim evaluation failed.");
                for (std::size_t i = 0; i < bones.size(); ++i)
                    if ((*corrections)[i] &&
                        (!bones[i] || !rotate(bones[i]->node, *(*corrections)[i],
                                              ModelDampingPhase::Aim, gaze_smooth)))
                        return invalid("Invalid Model gaze aim correction.");
                if (!refresh())
                    return invalid("Model gaze aim recomposition failed.");
            }
            if (avatar.look_at) {
                const auto* head = find(head_bone->node);
                if (!head)
                    return invalid("Invalid Model gaze head transform.");
                // Compose the local rotations independently of world scale/shear.
                Quaternion head_orientation{};
                for (auto index = static_cast<std::size_t>(head_bone->node); index != missing;
                     index = parents[index]) {
                    const auto* joint = find(static_cast<std::uint32_t>(index));
                    if (!joint || !joint->local_trs)
                        return invalid("Invalid Model gaze head rotation.");
                    head_orientation =
                        pose_rotation_product(joint->local_trs->rotation, head_orientation);
                }
                if (!target && !pointer && ((!gaze && channels.look_at) || none_with_eye_offset)) {
                    const auto rest = head_bone->rest_world_orientation;
                    const auto orientation = pose_rotation_product(
                        head_orientation, {-rest.x, -rest.y, -rest.z, rest.w});
                    const auto sample_rotation =
                        channels.look_at ? pose_rotation_product(orientation, *channels.look_at)
                                         : orientation;
                    const auto direction = local_matrix(Transform{.rotation = sample_rotation});
                    if (!direction)
                        return invalid("Invalid VRMA gaze sample.");
                    const auto origin =
                        transform_point(head->world, avatar.look_at->offset_from_head);
                    const auto forward = transform_vector(*direction, {0, 0, 1});
                    target = Vec3{origin.x + forward.x, origin.y + forward.y, origin.z + forward.z};
                }
                if (target) {
                    const auto look = vrm::evaluate_look_at(avatar, head->world, head_orientation,
                                                            *target, eye_offset);
                    if (!look)
                        return invalid("VRM look-at evaluation failed.");
                    for (const auto& [name, weight] : look->expressions)
                        gaze_channels.expressions.emplace(
                            name, std::get<float>(damp({ModelDampingPhase::Expression, name},
                                                       weight, gaze_smooth)));
                    for (const auto& [node, rotation] : look->eye_rotations) {
                        const auto* eye = find(node);
                        if (!eye || !eye->local_trs || !writable(node))
                            return invalid("VRM eye is outside the selected Model.");
                        const auto base = eye->local_trs->rotation;
                        const auto delta =
                            pose_rotation_product({-base.x, -base.y, -base.z, base.w}, rotation);
                        if (!rotate(node, delta, ModelDampingPhase::Eye, gaze_smooth))
                            return invalid("VRM eye correction is invalid.");
                    }
                    if (!refresh())
                        return invalid("VRM eye recomposition failed.");
                }
            }
        }
    }
    if (!visual_gaze)
        if (const auto* error = apply_base_constraints())
            return invalid(error);
    if (visual || !final.empty()) {
        if (!visual_gaze)
            for (const auto& [node, value] : final)
                overlay_model_channels(solved[node], value);
        if (before_constraints && (!final.empty() || !gaze_changes.empty())) {
            if (!refresh())
                return invalid("VRM visual override recomposition failed.");
            auto visual_pose = dense_constraint_pose(prepared, pose.value());
            if (!visual_pose)
                return invalid("Invalid VRM visual constraint pose.");
            std::vector<std::uint32_t> changed;
            for (const auto& [node, value] : final) {
                if (node >= before_constraints->size())
                    return invalid("Invalid VRM visual override node.");
                auto& pre = (*before_constraints)[node];
                const auto evaluated = evaluate_transform(pre, value, {}, {});
                if (!evaluated)
                    return invalid("Invalid VRM visual override.");
                pre = evaluated->local;
                changed.push_back(node);
            }
            for (const auto node : gaze_changes) {
                (*before_constraints)[node].rotation = (*visual_pose)[node].rotation;
                changed.push_back(node);
            }
            const auto constrained = vrm::reevaluate_visual_constraints(
                prepared, *before_constraints, *visual_pose, changed);
            if (!constrained)
                return invalid("VRM visual constraint evaluation failed.");
            for (const auto& constraint : prepared.constraints)
                if (find(constraint.node))
                    solved[constraint.node].rotation = (*constrained)[constraint.node].rotation;
        }
    }
    if (humanoid)
        *humanoid = gaze_channels;
    ModelMorphPose final_weights;
    if (!simulation_only) {
        auto weights =
            evaluate_sampled_model_morphs(model, occurrence, samples, visual, &gaze_channels);
        if (!weights)
            return R::failure(weights.error());
        final_weights = std::move(weights).value();
    }
    if (apply_springs) {
        std::optional<DiagnosticResult<PreparedModelStaticPose>> recomposed;
        if (!solved.empty()) {
            recomposed = compose(identity_matrix, solved, final_weights, /*compute_bounds=*/false);
            if (!*recomposed)
                return std::move(*recomposed);
        }
        const auto& upstream_pose = recomposed ? recomposed->value() : pose.value();
        ModelSpringRotations rotations;
        if (targets && targets->springs) {
            auto sampled = (*targets->springs)(occurrence, prepared, upstream_pose,
                                               targets->visual_model_to_world);
            if (!sampled)
                return R::failure(sampled.error());
            rotations = std::move(sampled).value();
        } else {
            rotations = spring_sample->second;
        }
        for (const auto& [node, rotation] : rotations) {
            if (!find(node) || !writable(node))
                return invalid("Spring correction references an excluded or locked Model Node.");
            solved[node].rotation = rotation;
        }
        if (simulation_only)
            return recomposed ? std::move(*recomposed) : std::move(pose);
    }
    if (simulation_only)
        return pose;
    return compose(world, solved, final_weights, /*compute_bounds=*/true);
}

bool sample_model_playback_inputs(ModelPoseInputs& inputs, const ModelPlayback& playback,
                                  bool visual)
{
    if (!inputs.model)
        return false;
    auto clips =
        playback.sample_clips(*inputs.model, inputs.evaluator, false, inputs.animation_libraries);
    const auto tracks = inputs.morph_tracks
                            ? std::span<const std::vector<ModelMorphTrack>>(*inputs.morph_tracks)
                            : std::span<const std::vector<ModelMorphTrack>>{};
    auto morphs = playback.sample_morphs(*inputs.model, tracks, inputs.morph_defaults);
    auto humanoid = playback.sample_humanoid(*inputs.model, inputs.animation_libraries);
    if (!clips || !morphs || !humanoid)
        return false;
    std::optional<ModelClipPose> visual_clips;
    std::optional<ModelMorphPose> visual_morphs;
    std::optional<ModelHumanoidChannels> visual_humanoid;
    if (visual && !playback.crossfades().empty()) {
        visual_clips = playback.sample_clips(*inputs.model, inputs.evaluator, true,
                                             inputs.animation_libraries);
        visual_morphs = playback.sample_morphs(*inputs.model, tracks, inputs.morph_defaults, true);
        visual_humanoid = playback.sample_humanoid(*inputs.model, inputs.animation_libraries, true);
        if (!visual_clips || !visual_morphs || !visual_humanoid)
            return false;
    }
    inputs.clips = std::move(*clips);
    inputs.clip_morphs = std::move(*morphs);
    inputs.visual_clips = std::move(visual_clips);
    inputs.visual_clip_morphs = std::move(visual_morphs);
    inputs.desired = playback.overrides();
    inputs.node_visibility = playback.node_visibility();
    inputs.morph_weights = playback.morph_weights();
    inputs.humanoid = std::move(*humanoid);
    inputs.visual_humanoid = std::move(visual_humanoid);
    inputs.expression_weights = playback.expression_weights();
    inputs.gaze = playback.gaze();
    inputs.gaze_settings = playback.gaze_settings();
    inputs.gaze_smooth_ms = playback.gaze_smooth_ms();
    inputs.ik = playback.ik();
    inputs.pointer_gaze = playback.pointer_gaze();
    return true;
}

DiagnosticResult<ModelPlayback> initial_character_model_playback(const Model& model)
{
    using R = DiagnosticResult<ModelPlayback>;
    if (!model.character || !model.playback_catalog)
        return R::failure({"model.character_pose_invalid", "Missing Character Model semantics."});
    ModelPlayback playback;
    const auto catalog = model.effective_playback_catalog();
    for (const auto& request : model.character->clips) {
        auto started = playback.play(catalog, request);
        if (!started)
            return R::failure(started.error());
    }
    return R::success(std::move(playback));
}

bool sample_character_model_playback_inputs(ModelPoseInputs& inputs,
                                            const CharacterModelPresentation& character,
                                            const ModelPlayback& playback, bool visual)
{
    if (!inputs.model)
        return false;
    const auto tracks = inputs.morph_tracks
                            ? std::span<const std::vector<ModelMorphTrack>>(*inputs.morph_tracks)
                            : std::span<const std::vector<ModelMorphTrack>>{};
    const ModelPlaybackSampleSource source{*inputs.model,
                                           inputs.evaluator,
                                           tracks,
                                           inputs.morph_defaults,
                                           {},
                                           inputs.animation_libraries};
    const std::array<ModelPoseCompositionStep, 7> steps{
        ModelPoseLayerStep{1}, character.pose,       ModelPoseLayerStep{2}, character.expression,
        ModelPoseLayerStep{3}, character.appearance, ModelPoseLayerStep{4}};
    auto settled = playback.compose_steps(source, steps);
    auto humanoid = playback.sample_humanoid(*inputs.model, inputs.animation_libraries);
    if (!settled || !humanoid)
        return false;
    std::optional<ModelComposedChannels> displayed;
    std::optional<ModelHumanoidChannels> visual_humanoid;
    if (visual && !playback.crossfades().empty()) {
        displayed = playback.compose_steps(source, steps, true);
        visual_humanoid = playback.sample_humanoid(*inputs.model, inputs.animation_libraries, true);
        if (!displayed || !visual_humanoid)
            return false;
    }
    inputs.clips = std::move(settled->trs);
    inputs.clip_morphs = std::move(settled->morphs);
    inputs.visual_clips = displayed ? std::optional{std::move(displayed->trs)} : std::nullopt;
    inputs.visual_clip_morphs =
        displayed ? std::optional{std::move(displayed->morphs)} : std::nullopt;
    inputs.humanoid = std::move(*humanoid);
    inputs.visual_humanoid = std::move(visual_humanoid);
    inputs.character_facial_expression_keys.clear();
    for (const auto& [_, entry] : playback.entries())
        if (entry.request.layer >= 3)
            inputs.character_facial_expression_keys.insert(
                entry.definition.expression_channels.begin(),
                entry.definition.expression_channels.end());
    return true;
}

DiagnosticResult<std::shared_ptr<const ModelPoseInputs>> sample_model_pose_inputs(
    const StageSnapshot& snapshot, const MountedStageNode& node,
    std::shared_ptr<const PreparedModel> model,
    std::shared_ptr<const std::vector<std::optional<PreparedModelBounds>>> bounds,
    const ModelClipEvaluator& evaluator,
    std::shared_ptr<const std::vector<std::vector<ModelMorphTrack>>> morph_tracks,
    ModelMorphPose morph_defaults, ModelAnimationLibraries libraries, ModelIkEvaluator ik_evaluator)
{
    using R = DiagnosticResult<std::shared_ptr<const ModelPoseInputs>>;
    if (!model || !bounds)
        return R::failure({"model.tracked_pose_missing", "Missing prepared Model pose source."});
    ModelPoseInputs inputs{std::move(model), std::move(bounds), {}, {}, evaluator};
    inputs.morph_tracks = std::move(morph_tracks);
    inputs.morph_defaults = std::move(morph_defaults);
    inputs.animation_libraries = std::move(libraries);
    inputs.ik_evaluator = std::move(ik_evaluator);
    const auto attachment = std::ranges::find_if(node.attachments, [](const auto& value) {
        const auto* model = std::get_if<Model>(&value);
        return model && model->character.has_value();
    });
    if (attachment != node.attachments.end()) {
        const auto& character = std::get<Model>(*attachment);
        auto playback = initial_character_model_playback(character);
        if (!playback || !sample_character_model_playback_inputs(inputs, *character.character,
                                                                 playback.value(), false))
            return R::failure(
                {"model.character_pose_invalid", "Character Model pose is unavailable."});
        if (const auto intent = snapshot.model_playback.find(node.key);
            intent != snapshot.model_playback.end()) {
            inputs.gaze = intent->second.gaze();
            inputs.gaze_settings = intent->second.gaze_settings();
            inputs.gaze_smooth_ms = intent->second.gaze_smooth_ms();
            inputs.ik = intent->second.ik();
        }
    } else if (const auto playback = snapshot.model_playback.find(node.key);
               playback != snapshot.model_playback.end()) {
        if (!sample_model_playback_inputs(inputs, playback->second))
            return R::failure({"model.pose_invalid", "Model playback sample is unavailable."});
    }
    return R::success(std::make_shared<const ModelPoseInputs>(std::move(inputs)));
}

double StageEvaluationSamples::AvatarMotion::Expression::weight(double rest) const
{
    return std::clamp(finite.value_or(replace.value_or(rest)) + additive, 0., 1.);
}

CharacterExpressionBlinkPolicy
motion_expression_blink_policy(const CharacterModelPresentation& character,
                               const StageEvaluationSamples::AvatarMotion* motion)
{
    if (!motion || motion->expressions.empty())
        return character.blink_policy;
    auto policy = character.blink_policy;
    if (character.expression_id)
        if (const auto rest = motion->expressions.find(character.expression_id->text());
            rest != motion->expressions.end() &&
            rest->second.weight(character.expression_weight) == 0)
            policy = CharacterExpressionBlinkPolicy::Inherit;
    for (const auto& [id, lane] : motion->expressions) {
        const auto mapping = character.motion_expressions.find(id);
        const auto rest = character.expression_id && character.expression_id->text() == id
                              ? character.expression_weight
                              : 0.;
        if (mapping == character.motion_expressions.end() || lane.weight(rest) <= 0)
            continue;
        if (mapping->second.blink_policy == CharacterExpressionBlinkPolicy::Block)
            return CharacterExpressionBlinkPolicy::Block;
        if (policy == CharacterExpressionBlinkPolicy::Inherit)
            policy = mapping->second.blink_policy;
    }
    return policy;
}

CharacterExpressionMouthPolicy
motion_expression_mouth_policy(const Model& model,
                               const StageEvaluationSamples::AvatarMotion* motion)
{
    using Policy = CharacterExpressionMouthPolicy;
    if (!model.character)
        return Policy::Override;
    const auto& character = *model.character;
    if (!motion || motion->expressions.empty())
        return character.mouth_policy;
    const auto resting = character.expression_id
                             ? motion->expressions.find(character.expression_id->text())
                             : motion->expressions.end();
    if (character.mouth_policy == Policy::Override &&
        (!model.expression_weights.empty() || !character.expression.morphs.empty() ||
         std::ranges::any_of(character.clips, [](const auto& clip) { return clip.layer == 3; })) &&
        (resting == motion->expressions.end() ||
         resting->second.weight(character.expression_weight) > 0))
        return Policy::Override;
    for (const auto& [id, lane] : motion->expressions) {
        const auto mapping = character.motion_expressions.find(id);
        const auto rest = character.expression_id && character.expression_id->text() == id
                              ? character.expression_weight
                              : 0.;
        if (mapping != character.motion_expressions.end() &&
            mapping->second.mouth_policy == Policy::Override && lane.weight(rest) > 0)
            return Policy::Override;
    }
    return Policy::Blend;
}

DiagnosticResult<ModelMorphPose>
evaluate_sampled_model_morphs(const Model& model, StageOccurrenceId occurrence,
                              const StageEvaluationSamples& samples, bool visual,
                              const ModelHumanoidChannels* humanoid,
                              std::map<std::uint32_t, ModelMaterialExpressionSample>* materials,
                              ModelMorphPose* masked_output, float* mouth_override)
{
    using R = DiagnosticResult<ModelMorphPose>;
    const auto found = samples.model_pose_inputs.find(occurrence);
    if (found == samples.model_pose_inputs.end() || !found->second)
        return R::failure({"model.pose_invalid", "Missing Model morph pose inputs."});
    const auto& input = *found->second;
    if (materials)
        *materials = visual ? input.material_expressions
                            : std::map<std::uint32_t, ModelMaterialExpressionSample>{};
    auto pose = input.morph_defaults;
    for (auto& [channel, weight] : pose) {
        if (!std::isfinite(weight))
            return R::failure({"model.pose_invalid", "Nonfinite Model morph default."});
        weight = std::clamp(weight, -4.0f, 4.0f);
    }
    // The Expression's share of `pose`. A later absolute write takes the channel over.
    const auto avatar =
        visual ? samples.avatar_motion.find(occurrence) : samples.avatar_motion.end();
    auto mouth_amount = input.mouth.amount;
    auto blink_policy =
        model.character ? model.character->blink_policy : CharacterExpressionBlinkPolicy::Inherit;
    if (avatar != samples.avatar_motion.end() && model.character) {
        blink_policy = motion_expression_blink_policy(*model.character, &avatar->second);
        const bool overrides = motion_expression_mouth_policy(model, &avatar->second) ==
                               CharacterExpressionMouthPolicy::Override;
        if (!avatar->second.expressions.empty())
            mouth_amount = overrides ? std::max(input.mouth.speech_presence, input.mouth.closure)
                                     : input.mouth.closure;
    }
    const bool yields = visual && mouth_amount > 0;
    if (mouth_override)
        *mouth_override = std::clamp(mouth_amount, 0.f, 1.f);
    auto masked = yields ? input.mouth.expression_morphs : ModelMorphPose{};
    bool above_expression = false;
    const auto apply_channels = [&](const ModelMorphPose& channels) {
        for (const auto& [channel, weight] : channels) {
            if (!pose.contains(channel) || !std::isfinite(weight))
                return false;
            pose.insert_or_assign(channel, std::clamp(weight, -4.0f, 4.0f));
            if (above_expression)
                masked.erase(channel);
        }
        return true;
    };
    const auto apply_keys = [&](const std::map<std::string, double>& weights,
                                bool additive = false) {
        if (weights.empty())
            return true;
        if (!model.playback_catalog)
            return false;
        std::map<ModelMorphChannel, double> deltas;
        for (const auto& [key, weight] : weights) {
            const auto targets = model.playback_catalog->morph_keys.find(key);
            if (targets == model.playback_catalog->morph_keys.end() || targets->second.empty() ||
                !std::isfinite(weight))
                return false;
            for (const auto channel : targets->second) {
                const auto current = pose.find(channel);
                if (current == pose.end())
                    return false;
                if (additive)
                    deltas[channel] += weight;
                else {
                    current->second = static_cast<float>(std::clamp(weight, -4.0, 4.0));
                    masked.erase(channel);
                }
            }
        }
        for (const auto& [channel, delta] : deltas) {
            const auto current = pose.find(channel);
            if (current == pose.end())
                return false;
            const auto value = current->second + delta;
            if (!std::isfinite(value))
                return false;
            current->second = static_cast<float>(std::clamp(value, -4.0, 4.0));
        }
        return true;
    };
    const auto apply_motion = [&](const StageEvaluationSamples::ModelMorphMotionSamples& motion,
                                  bool additive = false) {
        const auto values = motion.find(occurrence);
        return values == motion.end() || apply_keys(values->second, additive);
    };
    const auto inputs = samples.inputs.find(occurrence);
    const bool clips_applied = apply_channels(
        visual && input.visual_clip_morphs ? *input.visual_clip_morphs : input.clip_morphs);
    above_expression = true;
    if (!clips_applied || !apply_keys(model.morph_weights) ||
        (inputs != samples.inputs.end() && !apply_keys(inputs->second.morph_weights)) ||
        !apply_keys(input.morph_weights) || !apply_motion(samples.model_morph_motion_replace) ||
        !apply_motion(samples.model_morph_motion_finite) ||
        !apply_motion(samples.model_morph_motion_additive, true))
        return R::failure({"model.pose_invalid", "Invalid Model morph pose channels."});
    if (visual)
        if (const auto controller = samples.controllers.find(occurrence);
            controller != samples.controllers.end())
            if (!apply_channels(controller->second.model_clip_morphs))
                return R::failure({"model.pose_invalid", "Invalid disposable Model morph pose."});
    if (visual) {
        // Everything an Expression, a viseme or a blink accumulates on ends inside [0, 1].
        std::set<ModelMorphChannel> accumulated;
        const auto accumulate = [&](ModelMorphChannel channel, float delta) {
            const auto current = pose.find(channel);
            if (current == pose.end())
                return false;
            current->second += delta;
            accumulated.insert(channel);
            return true;
        };
        if (!apply_channels(input.automatic_morphs))
            return R::failure({"model.pose_invalid", "Invalid automatic Model morph pose."});
        if (input.model && input.model->vrm) {
            auto clip_channels = input.visual_humanoid ? *input.visual_humanoid : input.humanoid;
            if (avatar != samples.avatar_motion.end() &&
                !compose_motion_clips(model, input, samples, occurrence,
                                      [&](const auto& playback, auto layer, const auto& libraries) {
                                          auto animated = playback.sample_humanoid(
                                              *input.model, libraries, false, layer,
                                              std::move(clip_channels));
                                          if (!animated)
                                              return false;
                                          clip_channels = std::move(*animated);
                                          return true;
                                      }))
                return R::failure({"motion.clip_sample", "Cannot sample Model Clip Expressions."});
            const auto& clip_expressions = clip_channels.expressions;
            auto desired = clip_expressions;
            const bool replaces_rest =
                avatar != samples.avatar_motion.end() && model.character &&
                model.character->expression_id &&
                avatar->second.expressions.contains(model.character->expression_id->text());
            if (!replaces_rest)
                for (const auto& [name, weight] : character_expression_weights(
                         clip_expressions, model, input.character_expression_fade))
                    desired.insert_or_assign(name, weight);
            if (model.character)
                for (const auto& name : input.character_facial_expression_keys)
                    if (const auto sample = clip_expressions.find(name);
                        sample != clip_expressions.end())
                        desired.insert_or_assign(name, sample->second);
            for (const auto& [name, weight] : input.expression_weights)
                desired.insert_or_assign(name, static_cast<float>(weight));
            if (const auto controller = samples.controllers.find(occurrence);
                controller != samples.controllers.end())
                for (const auto& [name, weight] : controller->second.model_humanoid.expressions) {
                    if (!input.model->vrm->expressions.contains(name))
                        return R::failure(
                            {"model.invalid_expression", "Unknown Controller VRM expression."});
                    desired.insert_or_assign(name, weight);
                }
            if (humanoid)
                for (const auto& [name, weight] : humanoid->expressions)
                    desired.insert_or_assign(name, weight);
            if (avatar != samples.avatar_motion.end()) {
                for (const auto& [id, lane] : avatar->second.expressions) {
                    if (!model.character) {
                        const auto prior = desired.find(id);
                        const auto rest = prior != desired.end() ? prior->second : 0.f;
                        desired[id] = static_cast<float>(lane.weight(rest));
                        continue;
                    }
                    const auto& character = *model.character;
                    const auto mapping = character.motion_expressions.find(id);
                    if (mapping == character.motion_expressions.end())
                        continue;
                    const bool is_rest =
                        character.expression_id && character.expression_id->text() == id;
                    const auto weight = lane.weight(is_rest ? character.expression_weight : 0.);
                    for (const auto& [name, value] : mapping->second.expression_weights)
                        desired[name] = std::clamp(
                            desired[name] + static_cast<float>(weight * value), 0.f, 1.f);
                    for (const auto& [name, value] : mapping->second.morph_weights)
                        if (const auto keys = model.playback_catalog->morph_keys.find(name);
                            keys != model.playback_catalog->morph_keys.end())
                            for (const auto channel : keys->second) {
                                const auto prior = is_rest ? character.expression_weight : 0.;
                                const auto delta = static_cast<float>((weight - prior) * value);
                                if (accumulate(channel, delta) && yields)
                                    masked[channel] += delta;
                            }
                }
            }
            for (const auto& [name, weight] : input.automatic_expressions)
                desired[name] = std::max(desired[name], weight);
            const auto expressions =
                vrm::evaluate_expressions(*input.model->vrm, desired, blink_policy,
                                          model.character.has_value(), input.automatic_expressions);
            if (avatar != samples.avatar_motion.end() &&
                vrm::blink_blocked(*input.model->vrm, desired, blink_policy))
                blink_policy = CharacterExpressionBlinkPolicy::Block;
            if (materials) {
                auto sampled = vrm::sample_expression_materials(*input.model, expressions);
                if (!sampled)
                    return R::failure(
                        {"model.invalid_expression", "Invalid VRM material expression sample."});
                for (auto& [slot, value] : *sampled) {
                    if (model.character)
                        if (const auto override = model.material_overrides.find(slot);
                            override != model.material_overrides.end() &&
                            override->second.application) {
                            constexpr std::array<std::string_view, 6> uniforms{
                                "u_baseColorFactor",  "u_emissiveFactor", "u_mtoonShadeColor",
                                "u_mtoonMatcapColor", "u_mtoonRimColor",  "u_mtoonOutlineColor"};
                            for (const auto& parameter : override->second.application->parameters)
                                if (const auto match = std::ranges::find(uniforms, parameter.name);
                                    match != uniforms.end())
                                    value.colors[match - uniforms.begin()].reset();
                        }
                    materials->insert_or_assign(slot, std::move(value));
                }
            }
            const auto explicit_morph = [&](ModelMorphChannel channel) {
                if (!model.character)
                    return false;
                const auto& clips =
                    input.visual_clip_morphs ? *input.visual_clip_morphs : input.clip_morphs;
                if (clips.contains(channel))
                    return true;
                if (!model.playback_catalog)
                    return false;
                const auto contains = [&](const auto& weights) {
                    return std::ranges::any_of(weights, [&](const auto& entry) {
                        const auto key = model.playback_catalog->morph_keys.find(entry.first);
                        return key != model.playback_catalog->morph_keys.end() &&
                               key->second.contains(channel);
                    });
                };
                return contains(model.morph_weights) || contains(input.morph_weights);
            };
            for (const auto& [channel, delta] : expressions.morphs) {
                const auto found = expressions.automatic_morphs.find(channel);
                const auto automatic =
                    found == expressions.automatic_morphs.end() ? 0.f : found->second;
                if (automatic != 0)
                    (void)accumulate(channel, automatic);
                if (!explicit_morph(channel) && accumulate(channel, delta - automatic) && yields)
                    masked[channel] += delta - automatic;
            }
        }
        for (const auto& [channel, weight] : input.speech_morphs)
            if (!std::isfinite(weight) || !accumulate(channel, weight))
                return R::failure({"model.pose_invalid", "Invalid automatic speech morph."});
        const auto raise = [&](const ModelMorphPose& channels, bool replaces_clip) {
            for (const auto& [channel, weight] : channels) {
                const auto current = pose.find(channel);
                if (current == pose.end() || !std::isfinite(weight))
                    return false;
                // An automatic clip owns the channels it writes, except that a blink clip
                // must not freeze a speaking mouth.
                if (!input.automatic_morphs.contains(channel))
                    current->second = std::max(current->second, weight);
                else if (replaces_clip)
                    current->second = weight;
                else
                    continue;
                accumulated.insert(channel);
            }
            return true;
        };
        if (!raise(input.speech_fallback_morphs, true))
            return R::failure({"model.pose_invalid", "Invalid automatic speech morph."});
        if (blink_policy != CharacterExpressionBlinkPolicy::Block &&
            !raise(input.blink_morphs, false))
            return R::failure({"model.pose_invalid", "Invalid automatic blink morph."});
        const auto whole = [&](ModelMorphChannel channel) {
            return input.mouth.channels && input.mouth.channels->contains(channel);
        };
        for (auto entry = masked.begin(); entry != masked.end();) {
            if (whole(entry->first)) {
                pose[entry->first] -= entry->second * std::min(mouth_amount, 1.f);
                entry = masked.erase(entry);
            } else if (!input.mouth.auto_mask || entry->second == 0) {
                entry = masked.erase(entry);
            } else {
                ++entry;
            }
        }
        for (const auto channel : accumulated) {
            auto& total = pose[channel];
            const auto part = masked.find(channel);
            if (part == masked.end()) {
                total = std::clamp(total, 0.f, 1.f);
                continue;
            }
            // Speech and blink keep their weight; the Expression gives way at the limit.
            const auto rest = std::clamp(total - part->second, 0.f, 1.f);
            part->second = std::clamp(part->second, -rest, 1 - rest);
            total = rest + part->second;
        }
        if (const auto controller = samples.controllers.find(occurrence);
            controller != samples.controllers.end() &&
            !apply_keys(controller->second.model_morph_weights))
            return R::failure({"model.pose_invalid", "Invalid disposable Model morph pose."});
    }
    if (masked_output)
        *masked_output = std::move(masked);
    return R::success(std::move(pose));
}

StageNodeAddress stage_motion_address(const MotionOperationTarget& target)
{
    return std::visit(
        [](const auto& value) -> StageNodeAddress {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, EnvironmentMotionOperationTarget>) {
                return {{}, {stage_semantic_node("environment", value.environment)}};
            } else if constexpr (std::is_same_v<T, ActorLayerMotionOperationTarget>) {
                return stage_actor_layer_address(value.actor, value.layer);
            } else {
                if (!value.occurrence)
                    return {{},
                            {stage_semantic_node("interactable-placement", value.interactable,
                                                 value.placement.placement_id)}};
                return std::visit(
                    [](const auto& occurrence) -> StageNodeAddress {
                        using O = std::decay_t<decltype(occurrence)>;
                        if constexpr (std::is_same_v<O, RoomInteractableEntryId>)
                            return {{}, {stage_semantic_node("interactable-entry", occurrence)}};
                        else
                            return {{},
                                    {stage_semantic_node("interactable-dynamic",
                                                         occurrence.interactable)}};
                    },
                    *value.occurrence);
            }
        },
        target);
}

std::vector<StageNodeKey>
stage_material_operation_nodes(const StageSnapshot& stages,
                               const MaterialParameterOperationTarget& target)
{
    std::vector<StageNodeKey> result;
    const bool wide = std::holds_alternative<MaterialWideMaterialOccurrence>(target.occurrence);
    const bool definition =
        std::holds_alternative<InteractableDefinitionMaterialOccurrence>(target.occurrence);
    for (const auto& stage : stages.stages) {
        if (std::ranges::none_of(stages.outputs, [&](const auto& output) {
                const auto* viewport = std::get_if<ViewportOutput>(&output.target);
                return output.stage == stage.key && (!viewport || viewport->visible);
            }))
            continue;
        for (const auto& node : stage.nodes) {
            // Matching names on unrelated Materials are not eligible.
            if (std::ranges::none_of(node.attachments, [&](const auto& attachment) {
                    const auto* visual = std::get_if<Visual>(&attachment);
                    const auto* mesh = std::get_if<Mesh>(&attachment);
                    return (visual && visual->material &&
                            visual->material->material == target.material) ||
                           (mesh && mesh->material && mesh->material->material == target.material);
                }))
                continue;
            bool matches = wide;
            if (const auto* concrete = std::get_if<StageNodeMaterialOccurrence>(&target.occurrence))
                matches |= target.owner == stage.key.owner && concrete->slot == stage.key.slot &&
                           concrete->address == node.key.address;
            if (const auto found = stages.material_selectors.find(node.key);
                found != stages.material_selectors.end())
                matches |= std::ranges::any_of(found->second, [&](const auto& selector) {
                    return selector.occurrence == target.occurrence &&
                           (definition || selector.owner == target.owner);
                });
            if (matches)
                result.push_back(node.key);
        }
    }
    return result;
}

bool stage_has_viewport(const MountedStage& stage)
{
    return std::ranges::any_of(stage.outputs, [](const auto& output) {
        return std::holds_alternative<ViewportOutput>(output.target);
    });
}

bool stage_has_visible_viewport(const MountedStage& stage)
{
    return std::ranges::any_of(stage.outputs, [](const auto& output) {
        const auto* viewport = std::get_if<ViewportOutput>(&output.target);
        return viewport && viewport->visible;
    });
}

Result<RetainedRoomCamera, Diagnostics>
resolve_retained_room_camera(const StageSnapshot& source, const StageSnapshot& target,
                             const std::optional<StageId>& selected)
{
    const MountedStage* retained = nullptr;
    for (const auto& stage : target.stages) {
        if (!std::holds_alternative<ContinuousStagePresentationOwner>(stage.key.owner) ||
            (selected && stage.stage != *selected))
            continue;
        const auto before = std::ranges::find(source.stages, stage.key, &MountedStage::key);
        if (before == source.stages.end() || before->stage != stage.stage ||
            before->reset != stage.reset)
            continue;
        if (retained)
            return fail<RetainedRoomCamera>(
                "room_navigation.camera_stage_ambiguous",
                "Select one retained continuous Stage for Camera navigation");
        retained = &stage;
    }
    if (!retained)
        return fail<RetainedRoomCamera>("room_navigation.camera_stage_not_retained",
                                        "Camera navigation requires a retained continuous Stage");
    const auto primary = [&](const StageSnapshot& snapshot) -> const StageOutputSnapshot* {
        const auto output = std::ranges::find_if(snapshot.outputs, [&](const auto& item) {
            const auto* viewport = std::get_if<ViewportOutput>(&item.target);
            return item.stage == retained->key && viewport && viewport->visible;
        });
        return output == snapshot.outputs.end() ? nullptr : &*output;
    };
    const auto* before = primary(source);
    const auto* after = primary(target);
    const auto projection = [](const StageSnapshot& snapshot,
                               const StageOutputSnapshot* output) -> const CameraProjection* {
        if (!output)
            return nullptr;
        const auto stage = std::ranges::find(snapshot.stages, output->stage, &MountedStage::key);
        if (stage == snapshot.stages.end())
            return nullptr;
        const auto camera =
            std::ranges::find(stage->nodes, output->camera, &MountedStageNode::occurrence);
        if (camera == stage->nodes.end())
            return nullptr;
        for (const auto& attachment : camera->attachments)
            if (const auto* lens = std::get_if<Camera>(&attachment))
                return &lens->projection;
        return nullptr;
    };
    const auto* from = projection(source, before);
    const auto* to = projection(target, after);
    if (!from || !to || from->index() != to->index())
        return fail<RetainedRoomCamera>(
            "room_navigation.camera_projection_incompatible",
            "Retained Camera navigation requires compatible primary projections");
    return Result<RetainedRoomCamera, Diagnostics>::success(
        {retained->key, before->camera, after->camera});
}

Result<void, Diagnostics> validate_room_camera_track(const MotionTrack& track)
{
    auto channels = motion_track_channels(track);
    if (!channels)
        return Result<void, Diagnostics>::failure(std::move(channels).error());
    const auto valid_segment = [](const auto& self, const MotionSegment& segment) -> bool {
        return std::visit(
            [&](const auto& value) -> bool {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, MotionOscillate>)
                    return value.space == MotionSpace::Local;
                else if constexpr (std::is_same_v<T, MotionKeyframes> ||
                                   std::is_same_v<T, MotionWait>)
                    return true;
                else if constexpr (requires { value.children; })
                    return std::ranges::all_of(
                        value.children, [&](const auto& child) { return self(self, child); });
                else
                    return false;
            },
            segment.body);
    };
    if (track.loop != MotionTrackLoop::Once || track.blend != MotionBlend::Replace ||
        !track.markers.empty() || channels.value().empty() ||
        !valid_segment(valid_segment, track.root) ||
        !std::ranges::all_of(channels.value(), [](const auto& channel) {
            return !channel.model_node && channel.target.empty() &&
                   (channel.property == MotionProperty::Position ||
                    channel.property == MotionProperty::Rotation ||
                    channel.property == MotionProperty::Scale ||
                    channel.property == MotionProperty::Pivot);
        }))
        return fail<void>("room_navigation.camera_track_invalid",
                          "Camera Track must be a pure, finite replacement track of local self "
                          "transforms without markers");
    return Result<void, Diagnostics>::success();
}

Result<bool, Diagnostics> canonical_interactable_visible(const StageSnapshot& snapshot,
                                                         const InteractableInstanceId& instance,
                                                         Size reference)
{
    return canonical_interactable_visible(snapshot, instance, reference, {});
}

Result<bool, Diagnostics>
canonical_interactable_visible(const StageSnapshot& snapshot,
                               const InteractableInstanceId& instance, Size reference,
                               const StageEvaluationSamples& logical_samples)
{
    if (!std::isfinite(reference.width) || !std::isfinite(reference.height) ||
        reference.width <= 0 || reference.height <= 0)
        return fail<bool>("spatial.invalid_reference", "Invalid canonical reference resolution");
    const Rect viewport{0, 0, reference.width, reference.height};
    for (const auto& stage : snapshot.stages) {
        std::set<StageOccurrenceId> nodes;
        for (const auto& node : stage.nodes) {
            const auto binding = snapshot.semantic_bindings.find(node.key);
            if (binding != snapshot.semantic_bindings.end())
                if (const auto* interactable =
                        std::get_if<StageInteractableBinding>(&binding->second);
                    interactable && interactable->interactable == instance)
                    nodes.insert(node.occurrence);
            if (node.parent && nodes.contains(*node.parent))
                nodes.insert(node.occurrence);
        }
        if (nodes.empty())
            continue;
        for (const auto& output : snapshot.outputs) {
            const auto* target = std::get_if<ViewportOutput>(&output.target);
            if (output.stage != stage.key || !target || !target->visible)
                continue;
            if (stage.space == StageSpace::Canvas2D) {
                auto frame = evaluate_canvas_output(stage, output, viewport, snapshot.desired,
                                                    logical_samples);
                if (!frame)
                    return Result<bool, Diagnostics>::failure(std::move(frame.error()));
                for (const auto& draw : frame.value_if()->sprites)
                    if (nodes.contains(draw.node) && draw.visual.base_visible &&
                        !outside_canvas(draw.corners, frame.value_if()->viewport))
                        return Result<bool, Diagnostics>::success(true);
            } else {
                auto frame = evaluate_world_output(stage, output, viewport, snapshot.desired,
                                                   logical_samples);
                if (!frame)
                    return Result<bool, Diagnostics>::failure(std::move(frame.error()));
                for (const auto& draw : frame.value_if()->draws) {
                    if (!nodes.contains(draw.node))
                        continue;
                    const bool outside = std::visit(
                        [&](const auto& bounds) {
                            using T = std::decay_t<decltype(bounds)>;
                            if constexpr (std::is_same_v<T, Rect>)
                                return outside_world(bounds, draw.world,
                                                     frame.value_if()->matrices);
                            else
                                return outside_world_box(bounds, draw.world,
                                                         frame.value_if()->matrices);
                        },
                        draw.shape);
                    if (!outside)
                        return Result<bool, Diagnostics>::success(true);
                }
            }
        }
    }
    return Result<bool, Diagnostics>::success(false);
}

bool stage_node_visible(const MountedStage& stage, const MountedStageNode& node)
{
    const auto* current = &node;
    while (current) {
        if (!current->visible)
            return false;
        if (!current->parent)
            return true;
        const auto parent =
            std::ranges::find(stage.nodes, *current->parent, &MountedStageNode::occurrence);
        if (parent == stage.nodes.end())
            return false;
        current = &*parent;
    }
    return false;
}

const MountedStageNode* mounted_stage_node(const StageSnapshot& stages, const StageNodeKey& key)
{
    const auto stage = std::ranges::find(stages.stages, key.mount, &MountedStage::key);
    if (stage == stages.stages.end())
        return nullptr;
    const auto node = std::ranges::find(stage->nodes, key, &MountedStageNode::key);
    return node == stage->nodes.end() ? nullptr : &*node;
}

std::optional<MountedCompositionSignal>
resolve_mounted_composition_signal(const StageSnapshot& snapshot, const StageNodeKey& source,
                                   const CompositionSignalEmission& emission, bool source_is_mount)
{
    const auto* source_node = mounted_stage_node(snapshot, source);
    if (!source_node)
        return std::nullopt;
    auto instance = source;
    if (!source_is_mount) {
        if (instance.address.composition_instances.empty())
            return std::nullopt;
        instance.address.terminal = std::move(instance.address.composition_instances.back());
        instance.address.composition_instances.pop_back();
    }
    const auto* mount = mounted_stage_node(snapshot, instance);
    if (!mount || !mount->composition)
        return std::nullopt;
    CompositionInputs payload;
    for (const auto& [name, value] : emission.payload) {
        if (const auto* literal = std::get_if<CompositionValue>(&value))
            payload.emplace(name, *literal);
        else {
            const auto& reference = std::get<CompositionInputReference>(value);
            const auto input = mount->composition_inputs.find(reference.input);
            if (input == mount->composition_inputs.end())
                return std::nullopt;
            payload.emplace(name, input->second);
        }
    }
    return MountedCompositionSignal{std::move(instance), mount->occurrence, *mount->composition,
                                    emission.name, std::move(payload)};
}

std::optional<MountedCompositionSignal> resolve_stage_region_signal(const StageSnapshot& snapshot,
                                                                    const SpatialHitResult& hit)
{
    for (const auto& stage : snapshot.stages) {
        const auto node = std::ranges::find(stage.nodes, hit.node, &MountedStageNode::occurrence);
        if (node == stage.nodes.end())
            continue;
        if (node->transient || !stage_node_visible(stage, *node))
            return std::nullopt;
        for (const auto& attachment : node->attachments)
            if (const auto* region = std::get_if<InputRegion>(&attachment);
                region && region->id == hit.region && region->admits_input && region->signal)
                return resolve_mounted_composition_signal(snapshot, node->key, *region->signal,
                                                          false);
        return std::nullopt;
    }
    return std::nullopt;
}

Result<void, Diagnostics>
validate_mounted_composition_signal(const CompiledProject& project, const StageSnapshot& snapshot,
                                    const MountedCompositionSignal& signal)
{
    return validate_mounted_composition_signal(StageControllerResourceView(&project), snapshot,
                                               signal);
}

Result<void, Diagnostics>
validate_mounted_composition_signal(const StageControllerResourceView& project,
                                    const StageSnapshot& snapshot,
                                    const MountedCompositionSignal& signal)
{
    const auto* node = mounted_stage_node(snapshot, signal.instance);
    if (!node || node->occurrence != signal.occurrence || node->composition != signal.composition)
        return fail<void>("composition.stale_signal",
                          "Composition Signal belongs to a stale mount");
    const auto* spatial = project.spatial();
    if (!spatial)
        return fail<void>("composition.invalid_signal", "No Composition definitions");
    const auto composition = spatial->compositions.find(signal.composition);
    if (composition == spatial->compositions.end())
        return fail<void>("composition.invalid_signal", "Unknown Composition Signal owner");
    CompositionSignalEmission emission{signal.signal, {}};
    for (const auto& [name, value] : signal.payload)
        emission.payload.emplace(name, value);
    CompositionAssetKinds kinds;
    for (const auto& asset : project.assets())
        kinds.emplace(asset.id, asset.kind);
    auto checked =
        resolve_composition_signal(composition->second.contract, node->composition_inputs, emission,
                                   "/compositionSignal", &kinds);
    if (!checked)
        return Result<void, Diagnostics>::failure(std::move(checked.error()));
    std::vector<FeatureDependency> resources;
    for (const auto& [name, value] : signal.payload) {
        (void)name;
        std::visit(
            [&](const auto& item) {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, AssetId> || std::is_same_v<T, AnimationId> ||
                              std::is_same_v<T, MaterialId> || std::is_same_v<T, MotionTrackId> ||
                              std::is_same_v<T, TextStyleId>)
                    resources.emplace_back(item);
            },
            value);
    }
    if (!resources.empty()) {
        if (!project.feature_contract())
            return fail<void>("spatial.unadmitted_dependency", "Signal resource is not admitted");
        auto demand = project.feature_contract()->runtime_demand(resources);
        if (!demand)
            return Result<void, Diagnostics>::failure(std::move(demand.error()));
    }
    return Result<void, Diagnostics>::success();
}

bool matches_composition_signal(const MountedCompositionSignal& signal,
                                const PresentationOwner& owner,
                                const compiled::CompositionSignalSelector& selector,
                                std::string_view name)
{
    if (signal.instance.mount.owner != owner || signal.signal != name)
        return false;
    if (const auto* target = std::get_if<compiled::CompositionSignalInstanceTarget>(&selector))
        return signal.instance.mount.slot == target->slot &&
               signal.instance.address == target->address;
    return signal.composition == std::get<CompositionId>(selector);
}

std::optional<compiled::ResolvedHotspotTarget> room_composition_signal_target(
    const CompiledProject& project, const MountedCompositionSignal& signal,
    const CurrentRoomPresentationOwner& current, const compiled::RoomDefinition* configuration)
{
    const auto* spatial = project.spatial();
    if (!spatial)
        return std::nullopt;
    const auto* mounts = room_configuration_mounts(*spatial, current.room, configuration);
    if (!mounts)
        return std::nullopt;
    const auto mount = std::ranges::find_if(*mounts, [&](const auto& candidate) {
        return normalize_configured_room_mount(*spatial, PresentationOwner{current}, candidate) ==
               signal.instance.mount;
    });
    if (mount == mounts->end())
        return std::nullopt;
    const auto binding = std::ranges::find_if(mount->signal_bindings, [&](const auto& value) {
        return value.instance == signal.instance.address && value.signal == signal.signal;
    });
    if (binding == mount->signal_bindings.end())
        return std::nullopt;
    if (const auto* feature = std::get_if<FeatureId>(&binding->target))
        return compiled::InteractionSubject{
            compiled::FeatureInteractionSubject{RoomFeatureRef{current.room, *feature}}};
    return compiled::RoomExitRef{current.room, std::get<RoomExitId>(binding->target)};
}

StageSemanticCounts stage_semantic_counts(const StageSnapshot* stages)
{
    StageSemanticCounts counts;
    if (!stages)
        return counts;
    for (const auto& stage : stages->stages) {
        if (!stage_has_visible_viewport(stage))
            continue;
        for (const auto& node : stage.nodes) {
            const auto binding = stages->semantic_bindings.find(node.key);
            if (binding == stages->semantic_bindings.end())
                continue;
            std::visit(
                [&](const auto& value) {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T, StageCharacterBinding>)
                        ++counts.characters;
                    else if constexpr (std::is_same_v<T, StageInteractableBinding>)
                        ++counts.interactables;
                    else if constexpr (std::is_same_v<T, StagePropBinding>)
                        ++counts.props;
                    else
                        ++counts.environments;
                },
                binding->second);
        }
    }
    return counts;
}

namespace {
template<class Snapshot>
auto mounted_motion_visual_impl(Snapshot& snapshot, const MotionOperationTarget& target)
    -> std::conditional_t<std::is_const_v<Snapshot>, const compiled::AnimationVisual*,
                          compiled::AnimationVisual*>
{
    using Result = std::conditional_t<std::is_const_v<Snapshot>, const compiled::AnimationVisual*,
                                      compiled::AnimationVisual*>;
    const auto address = stage_motion_address(target);
    Result result = nullptr;
    bool resolved = false;
    for (auto& stage : snapshot.stages) {
        if (!std::ranges::any_of(snapshot.outputs, [&](const auto& output) {
                const auto* viewport = std::get_if<ViewportOutput>(&output.target);
                return output.stage == stage.key && viewport && viewport->visible;
            }))
            continue;
        StageNodeKey key{stage.key, address};
        if (const auto alias = snapshot.operation_aliases.find(key);
            alias != snapshot.operation_aliases.end())
            key = alias->second;
        const auto node = std::ranges::find(stage.nodes, key, &MountedStageNode::key);
        if (node == stage.nodes.end())
            continue;
        if (resolved)
            return nullptr;
        resolved = true;
        // As with evaluated output geometry, hidden ancestors suppress the
        // occurrence even if the target's own visibility flag is true.
        auto ancestor = node;
        for (;;) {
            if (!ancestor->visible)
                return nullptr;
            if (!ancestor->parent)
                break;
            ancestor =
                std::ranges::find(stage.nodes, *ancestor->parent, &MountedStageNode::occurrence);
            if (ancestor == stage.nodes.end())
                return nullptr;
        }
        for (auto& attachment : node->attachments) {
            auto* visual = std::get_if<Visual>(&attachment);
            if (!visual || !visual->source)
                continue;
            auto* animation = std::get_if<compiled::AnimationVisual>(&*visual->source);
            if (!animation)
                continue;
            if (result)
                return nullptr;
            result = animation;
        }
    }
    return result;
}
} // namespace

const compiled::AnimationVisual* mounted_motion_visual(const StageSnapshot& stages,
                                                       const MotionOperationTarget& target)
{
    return mounted_motion_visual_impl(stages, target);
}

compiled::AnimationVisual* mounted_motion_visual(StageSnapshot& stages,
                                                 const MotionOperationTarget& target)
{
    return mounted_motion_visual_impl(stages, target);
}

namespace {
bool is_pointer_ripple(const std::optional<Deformation>& deformation) noexcept
{
    if (!deformation)
        return false;
    const auto* ripple = std::get_if<InteractiveRippleDeformation>(&deformation->behavior);
    return ripple && ripple->center_mode == RippleCenterMode::pointer;
}
} // namespace

namespace {
std::map<StageOccurrenceId, Vec2>
resolve_pointer_uvs(std::span<const RipplePointerOutput> outputs, std::optional<Vec2> pointer,
                    bool ripple_only, const std::map<StageOccurrenceId, Rect>& explicit_bounds)
{
    std::map<StageOccurrenceId, Vec2> result;
    if (!pointer || !std::isfinite(pointer->x) || !std::isfinite(pointer->y))
        return result;
    const auto canvas_uv = [&](StageOccurrenceId node, const Mat4& inverse, const Rect& bounds) {
        const auto local = transform_point(inverse, {pointer->x, pointer->y, 0});
        if (bounds.width > 0 && bounds.height > 0 && bounds.contains({local.x, local.y}))
            result.emplace(node, Vec2{(local.x - bounds.x) / bounds.width,
                                      (local.y - bounds.y) / bounds.height});
    };
    // A miss in the topmost input-admitting viewport never falls through.
    for (auto it = outputs.rbegin(); it != outputs.rend(); ++it) {
        if (!it->admits_input || !it->viewport.contains(*pointer))
            continue;
        if (it->world) {
            const auto& world = *it->world;
            const auto ray =
                camera_ray(world.projection, world.camera_world, world.viewport, *pointer);
            if (!ray)
                break;
            const auto plane_uv = [&](StageOccurrenceId node, const Mat4& transform, Rect bounds) {
                if (const auto hit = intersect_rectangle(*ray, transform, bounds); hit && hit->uv)
                    result.emplace(node, *hit->uv);
            };
            for (const auto& draw : world.draws) {
                if (explicit_bounds.contains(draw.node) ||
                    (ripple_only ? !is_pointer_ripple(draw.deformation)
                                 : !std::holds_alternative<Mesh>(draw.attachment)))
                    continue;
                if (const auto* plane = std::get_if<Rect>(&draw.shape))
                    plane_uv(draw.node, draw.world, *plane);
            }
            for (const auto& node : world.evaluated_nodes)
                if (const auto bounds = explicit_bounds.find(node.occurrence);
                    bounds != explicit_bounds.end())
                    plane_uv(node.occurrence, node.transform.world, bounds->second);
        } else if (it->canvas) {
            const auto& canvas = *it->canvas;
            for (const auto& sprite : canvas.sprites) {
                if (explicit_bounds.contains(sprite.node) ||
                    (ripple_only ? !is_pointer_ripple(sprite.deformation)
                                 : sprite.text.has_value() || sprite.particles.has_value()))
                    continue;
                if (const auto inverse = inverse_affine(sprite.projected)) {
                    const auto& b = sprite.visual.bounds;
                    const auto fit = it->content_rect ? it->content_rect(sprite) : Rect{0, 0, 1, 1};
                    canvas_uv(sprite.node, *inverse,
                              {b.x + b.width * fit.x, b.y + b.height * fit.y, b.width * fit.width,
                               b.height * fit.height});
                }
            }
            for (const auto& [node, group] : canvas.groups)
                if (!explicit_bounds.contains(node) &&
                    (!ripple_only || is_pointer_ripple(group.deformation)) && group.frame_inverse &&
                    group.bounds)
                    canvas_uv(node, *group.frame_inverse, *group.bounds);
            if (!explicit_bounds.empty() && it->mounted)
                for (const auto& evaluated : canvas.evaluated_nodes) {
                    const auto bounds = explicit_bounds.find(evaluated.occurrence);
                    if (bounds == explicit_bounds.end())
                        continue;
                    const auto node = std::ranges::find(it->mounted->nodes, evaluated.occurrence,
                                                        &MountedStageNode::occurrence);
                    if (node == it->mounted->nodes.end())
                        continue;
                    const auto view =
                        canvas_view_matrix(canvas.projection, canvas.camera_world, canvas.viewport,
                                           node->canvas.zpos, node->canvas.zzoom);
                    if (view)
                        if (const auto inverse =
                                inverse_affine(multiply(*view, evaluated.transform.world)))
                            canvas_uv(evaluated.occurrence, *inverse, bounds->second);
                }
        }
        break;
    }
    return result;
}
} // namespace

std::map<StageOccurrenceId, Vec2>
resolve_ripple_pointer_uvs(std::span<const RipplePointerOutput> outputs,
                           std::optional<Vec2> pointer, bool admitted, bool capture_active)
{
    return resolve_pointer_uvs(outputs, admitted && !capture_active ? pointer : std::nullopt, true,
                               {});
}

std::map<StageOccurrenceId, Vec2>
resolve_local_pointer_uvs(std::span<const RipplePointerOutput> outputs, std::optional<Vec2> pointer,
                          const std::map<StageOccurrenceId, Rect>& explicit_bounds)
{
    return resolve_pointer_uvs(outputs, pointer, false, explicit_bounds);
}

MountedStage::MountedStage(StageMountKey key_value, StageId stage_value, StageSpace space_value)
    : key(std::move(key_value)), stage(std::move(stage_value)), space(space_value)
{
}

MountedStage::~MountedStage() = default;
MountedStage::MountedStage(const MountedStage&) = default;
MountedStage& MountedStage::operator=(const MountedStage&) = default;
MountedStage::MountedStage(MountedStage&&) noexcept = default;
MountedStage& MountedStage::operator=(MountedStage&&) noexcept = default;

StageSnapshot::StageSnapshot() = default;
StageSnapshot::~StageSnapshot() = default;
StageSnapshot::StageSnapshot(const StageSnapshot&) = default;
StageSnapshot& StageSnapshot::operator=(const StageSnapshot&) = default;
StageSnapshot::StageSnapshot(StageSnapshot&&) noexcept = default;
StageSnapshot& StageSnapshot::operator=(StageSnapshot&&) noexcept = default;

} // namespace noveltea::core
